#include "DicomSender.h"
#include "core/DicomTranscode.h"

#include <QDir>
#include <QHash>
#include <QTemporaryDir>
#include "net/DicomTls.h"

#include "TransferLog.h"

#include <dcmtk/dcmdata/dcuid.h>
#include <dcmtk/dcmnet/dstorscu.h>

#include <QFileInfo>
#include <QThread>

#include <algorithm>

namespace
{

QString fromOF(const OFCondition &cond)
{
    return QString::fromLatin1(cond.text());
}

QString peerDescription(const DicomNode &node)
{
    return QStringLiteral("%1@%2:%3").arg(node.calledAeTitle, node.host).arg(node.port);
}

// DcmStorageSCU subclass that reports per-instance results and honours a
// cancellation flag between C-STORE sub-operations.
class ReportingStoreSCU : public DcmStorageSCU
{
public:
    ReportingStoreSCU(const std::atomic_bool *cancelFlag,
                      const DicomSender::ProgressCallback &progress,
                      QVector<DicomSendResult> *results,
                      int totalFiles)
        : m_cancel(cancelFlag)
        , m_progress(progress)
        , m_results(results)
        , m_total(totalFiles)
    {
    }

    void notifySOPInstanceSent(const TransferEntry &entry) override
    {
        DicomSendResult result;
        result.filePath = entry.Filename.getCharPointer()
                              ? QString::fromUtf8(entry.Filename.getCharPointer())
                              : QString();
        result.dimseStatus = entry.ResponseStatusCode;
        result.success = (entry.ResponseStatusCode == 0x0000 || entry.ResponseStatusCode == 0xb000
                          || (entry.ResponseStatusCode & 0xf000) == 0xb000);
        result.message = result.success
            ? QStringLiteral("Stored (status 0x%1)").arg(entry.ResponseStatusCode, 4, 16, QLatin1Char('0'))
            : QStringLiteral("C-STORE rejected with status 0x%1").arg(entry.ResponseStatusCode, 4, 16, QLatin1Char('0'));
        m_results->append(result);
        if (m_progress)
            m_progress(m_results->size(), m_total, result.filePath);
    }

    OFBool shouldStopAfterCurrentSOPInstance() override
    {
        return (m_cancel && m_cancel->load()) ? OFTrue : OFFalse;
    }

private:
    const std::atomic_bool *m_cancel;
    DicomSender::ProgressCallback m_progress;
    QVector<DicomSendResult> *m_results;
    int m_total;
};

// One association, files exactly as they are stored.
QVector<DicomSendResult> sendAsStored(const DicomNode &node, const QStringList &filePaths,
                                      const DicomSender::ProgressCallback &progress,
                                      const std::atomic_bool *cancelFlag, QString *errorMessage,
                                      bool *unreachable)
{
    const QString peer = peerDescription(node);
    QVector<DicomSendResult> results;

    const auto fail = [&](const QString &message) {
        if (errorMessage)
            *errorMessage = message;
        for (const QString &file : filePaths) {
            const bool alreadyReported = std::any_of(results.cbegin(), results.cend(),
                                                     [&](const DicomSendResult &r) { return r.filePath == file; });
            if (!alreadyReported) {
                DicomSendResult r;
                r.filePath = file;
                r.message = message;
                results.append(r);
            }
        }
        return results;
    };

    if (node.host.trimmed().isEmpty() || node.port <= 0 || node.port > 65535)
        return fail(QStringLiteral("A valid PACS host and port are required."));
    if (filePaths.isEmpty())
        return fail(QStringLiteral("No DICOM files were queued for sending."));

    std::unique_ptr<DcmTLSTransportLayer> tlsLayer;
    ReportingStoreSCU scu(cancelFlag, progress, &results, filePaths.size());
    scu.setAETitle(node.callingAeTitle.trimmed().toUtf8().constData());
    scu.setPeerHostName(node.host.trimmed().toUtf8().constData());
    scu.setPeerPort(static_cast<Uint16>(node.port));
    scu.setPeerAETitle(node.calledAeTitle.trimmed().toUtf8().constData());
    scu.setACSETimeout(10);
    scu.setDIMSETimeout(60);
    scu.setConnectionTimeout(10);
    scu.setMaxReceivePDULength(ASC_DEFAULTMAXPDU);
    scu.setHaltOnInvalidFileMode(OFFalse);
    scu.setHaltOnUnsuccessfulStoreMode(OFFalse);
    scu.setDecompressionMode(DcmStorageSCU::DM_never);

    // Build the transfer list. Files that cannot be read or lack a SOP
    // instance are reported immediately and skipped.
    QStringList sendableFiles;
    for (const QString &file : filePaths) {
        if (cancelFlag && cancelFlag->load()) {
            DicomSendResult r;
            r.filePath = file;
            r.cancelled = true;
            r.message = QStringLiteral("Cancelled before send.");
            results.append(r);
            continue;
        }
        const OFCondition cond = scu.addDicomFile(OFFilename(file.toUtf8().constData()), ERM_autoDetect, OFFalse);
        if (cond.bad()) {
            DicomSendResult r;
            r.filePath = file;
            r.message = QStringLiteral("Cannot add file to transfer list: %1").arg(fromOF(cond));
            results.append(r);
            TransferLog::instance().warning(
                QStringLiteral("Skipping %1: %2").arg(QFileInfo(file).fileName(), fromOF(cond)),
                QStringLiteral("Send"), peer, QStringLiteral("Failed"));
        } else {
            sendableFiles << file;
        }
    }

    if (sendableFiles.isEmpty())
        return fail(QStringLiteral("None of the queued files is a sendable DICOM object."));

    // Propose presentation contexts derived from the transfer list: each
    // file's native transfer syntax plus the uncompressed syntaxes.
    // NB: must run before initNetwork(), which converts the context list
    // into the association request parameters.
    OFCondition cond = scu.addPresentationContexts();
    if (cond.bad())
        return fail(QStringLiteral("Cannot build presentation contexts: %1").arg(fromOF(cond)));

    cond = DicomTls::initNetwork(scu, node, tlsLayer);
    if (cond.bad()) {
        scu.freeNetwork();
        return fail(QStringLiteral("Cannot initialise the network: %1").arg(fromOF(cond)));
    }

    cond = scu.negotiateAssociation();
    if (cond.bad()) {
        scu.freeNetwork();
        if (unreachable)
            *unreachable = cond != NET_EC_NoAcceptablePresentationContexts;
        return fail(QStringLiteral("Association to %1 was rejected: %2").arg(peer, fromOF(cond)));
    }

    cond = scu.sendSOPInstances();
    const OFCondition sendError = cond; // keep for reporting after release

    OFCondition releaseCond = scu.releaseAssociation();
    if (sendError.bad()) {
        scu.freeNetwork();
        return fail(QStringLiteral("C-STORE transfer failed: %1").arg(fromOF(sendError)));
    }
    if (releaseCond.bad()) {
        scu.freeNetwork();
        return fail(QStringLiteral("Could not release the association cleanly: %1").arg(fromOF(releaseCond)));
    }
    scu.freeNetwork();

    // Any file never transmitted (cancelled mid-transfer) is reported now.
    for (const QString &file : filePaths) {
        const bool reported = std::any_of(results.cbegin(), results.cend(),
                                          [&](const DicomSendResult &r) { return r.filePath == file; });
        if (!reported) {
            DicomSendResult r;
            r.filePath = file;
            r.cancelled = cancelFlag && cancelFlag->load();
            r.message = r.cancelled ? QStringLiteral("Cancelled.") : QStringLiteral("Not sent.");
            results.append(r);
        }
    }
    return results;
}
} // namespace

QVector<DicomSendResult> DicomSender::sendFiles(const DicomNode &node, const QStringList &filePaths,
                                               const ProgressCallback &progress,
                                               const std::atomic_bool *cancelFlag, QString *errorMessage)
{
    bool unreachable = false;
    QString error;
    QVector<DicomSendResult> results = sendAsStored(node, filePaths, progress, cancelFlag, &error, &unreachable);

    // Receivers that take only uncompressed images turn compressed ones down.
    // Send those again, decompressed; the pixels are unchanged.
    QTemporaryDir scratch;
    QStringList copies;
    QHash<QString, int> failedResult; // copy -> index in results
    for (int i = 0; i < results.size() && !unreachable && !(cancelFlag && cancelFlag->load()); ++i) {
        if (results[i].success || results[i].cancelled)
            continue;
        const QString folder = scratch.filePath(QString::number(i));
        QDir().mkpath(folder);
        const QString copy = DicomTranscode::uncompressedCopy(results[i].filePath, folder);
        if (!copy.isEmpty()) {
            copies << copy;
            failedResult.insert(copy, i);
        }
    }
    if (!copies.isEmpty()) {
        QString retryError;
        const auto retried = sendAsStored(node, copies, {}, cancelFlag, &retryError, nullptr);
        for (const DicomSendResult &result : retried) {
            const int i = failedResult.value(result.filePath, -1);
            if (i >= 0) {
                const QString original = results[i].filePath;
                results[i] = result;
                results[i].filePath = original;
            }
        }
        if (std::all_of(results.cbegin(), results.cend(), [](const DicomSendResult &r) { return r.success; }))
            error.clear();
    }
    if (errorMessage && !error.isEmpty())
        *errorMessage = error;
    return results;
}

// ---------------------------------------------------------------------------

class DicomSendJob::SendThread : public QThread
{
public:
    explicit SendThread(DicomSendJob *job)
        : m_job(job)
    {
    }

    void run() override { m_job->runJob(); }

private:
    DicomSendJob *m_job;
};

DicomSendJob::DicomSendJob(const DicomNode &node, const QStringList &files, QObject *parent)
    : QObject(parent)
    , m_node(node)
    , m_files(files)
{
    qRegisterMetaType<DicomSendResult>("DicomSendResult");
    qRegisterMetaType<QVector<DicomSendResult>>("QVector<DicomSendResult>");
}

DicomSendJob::~DicomSendJob()
{
    cancel();
    if (m_thread) {
        m_thread->wait();
        delete m_thread;
    }
}

void DicomSendJob::start()
{
    if (m_running.load() || m_thread)
        return;
    m_running.store(true);
    m_thread = new SendThread(this);
    m_thread->start();
}

void DicomSendJob::cancel()
{
    m_cancel.store(true);
}

bool DicomSendJob::isRunning() const
{
    return m_running.load();
}

QString DicomSendJob::description() const
{
    return QStringLiteral("%1 file(s) to %2@%3:%4")
        .arg(m_files.size())
        .arg(m_node.calledAeTitle, m_node.host)
        .arg(m_node.port);
}

void DicomSendJob::runJob()
{
    const QString peer = peerDescription(m_node);
    TransferLog::instance().info(
        QStringLiteral("Sending %1 file(s) to %2").arg(m_files.size()).arg(peer),
        QStringLiteral("Send"), peer, QStringLiteral("In progress"));

    QString error;
    const DicomSender::ProgressCallback cb = [this](int sent, int total, const QString &file) {
        emit progress(sent, total, file);
    };
    const QVector<DicomSendResult> results = DicomSender::sendFiles(m_node, m_files, cb, &m_cancel, &error);

    for (const DicomSendResult &result : results)
        emit fileFinished(result);

    const int ok = static_cast<int>(std::count_if(results.cbegin(), results.cend(),
                                                  [](const DicomSendResult &r) { return r.success; }));
    if (results.isEmpty() && !error.isEmpty()) {
        TransferLog::instance().error(QStringLiteral("Send to %1 failed: %2").arg(peer, error),
                                      QStringLiteral("Send"), peer, QStringLiteral("Failed"));
        emit failed(error);
    } else if (m_cancel.load()) {
        TransferLog::instance().warning(
            QStringLiteral("Send to %1 cancelled (%2/%3 stored)").arg(peer).arg(ok).arg(results.size()),
            QStringLiteral("Send"), peer, QStringLiteral("Cancelled"));
        emit finished(results);
    } else {
        TransferLog::instance().info(
            QStringLiteral("Send to %1 finished: %2/%3 stored").arg(peer).arg(ok).arg(results.size()),
            QStringLiteral("Send"), peer,
            ok == results.size() ? QStringLiteral("Success") : QStringLiteral("Failed"));
        emit finished(results);
    }

    m_running.store(false);
}
