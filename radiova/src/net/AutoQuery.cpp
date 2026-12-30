#include "AutoQuery.h"
#include "net/DicomTls.h"

#include "TransferLog.h"

#include <dcmtk/dcmdata/dctag.h>
#include <dcmtk/dcmdata/dctk.h>
#include <dcmtk/dcmdata/dcuid.h>
#include <dcmtk/dcmnet/scu.h>

#include <QDate>
#include <QSet>
#include <QTimer>

#include <atomic>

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

// Sends a study-level C-MOVE to the node; the move destination AE title is
// normally our own DicomListener so the PACS pushes the instances back.
// Returns the number of completed sub-operations, or -1 on failure.
int moveStudyTo(const DicomNode &node, const QString &studyInstanceUid,
                const QString &moveDestinationAe, QString *errorMessage)
{
    std::unique_ptr<DcmTLSTransportLayer> tlsLayer;
    DcmSCU scu;
    scu.setAETitle(node.callingAeTitle.trimmed().toUtf8().constData());
    scu.setPeerHostName(node.host.trimmed().toUtf8().constData());
    scu.setPeerPort(static_cast<Uint16>(node.port));
    scu.setPeerAETitle(node.calledAeTitle.trimmed().toUtf8().constData());
    scu.setACSETimeout(15);
    scu.setDIMSETimeout(0); // unbounded: large studies take a while to move
    scu.setConnectionTimeout(15);
    scu.setMaxReceivePDULength(ASC_DEFAULTMAXPDU);

    OFList<OFString> syntaxes;
    syntaxes.push_back(OFString(UID_LittleEndianExplicitTransferSyntax));
    syntaxes.push_back(OFString(UID_BigEndianExplicitTransferSyntax));
    syntaxes.push_back(OFString(UID_LittleEndianImplicitTransferSyntax));
    if (scu.addPresentationContext(UID_MOVEStudyRootQueryRetrieveInformationModel, syntaxes).bad()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("Cannot build the C-MOVE presentation context.");
        return -1;
    }

    const auto fail = [&](const QString &message) {
        if (errorMessage)
            *errorMessage = message;
        scu.freeNetwork();
        return -1;
    };

    OFCondition link = DicomTls::initNetwork(scu, node, tlsLayer);
    if (link.bad())
        return fail(QStringLiteral("Cannot initialise the network for C-MOVE: %1").arg(QString::fromUtf8(link.text())));
    if ((link = scu.negotiateAssociation()).bad())
        return fail(QStringLiteral("The PACS rejected the C-MOVE association: %1").arg(QString::fromUtf8(link.text())));

    const T_ASC_PresentationContextID presId =
        scu.findPresentationContextID(UID_MOVEStudyRootQueryRetrieveInformationModel, OFString(""));
    if (presId == 0) {
        scu.releaseAssociation();
        return fail(QStringLiteral("The PACS did not accept Study Root C-MOVE presentation contexts."));
    }

    DcmDataset identifier;
    identifier.putAndInsertString(DCM_QueryRetrieveLevel, "STUDY");
    identifier.putAndInsertString(DCM_StudyInstanceUID,
                                  studyInstanceUid.trimmed().toUtf8().constData());

    OFList<RetrieveResponse *> responses;
    OFCondition cond = scu.sendMOVERequest(presId,
                                           OFString(moveDestinationAe.trimmed().toUtf8().constData()),
                                           &identifier, &responses);
    scu.releaseAssociation();
    scu.freeNetwork();

    int completed = -1;
    if (cond.good() && !responses.empty()) {
        RetrieveResponse *final = responses.back();
        completed = 0;
        for (RetrieveResponse *rsp : responses)
            completed += rsp->m_numberOfCompletedSubops;
        if (final->m_status != STATUS_Success && (final->m_status & 0xf000) != 0xb000) {
            if (errorMessage)
                *errorMessage = QStringLiteral("C-MOVE ended with DIMSE status 0x%1")
                                    .arg(final->m_status, 4, 16, QLatin1Char('0'));
            completed = -1;
        }
    } else if (errorMessage) {
        *errorMessage = cond.bad()
            ? QStringLiteral("C-MOVE failed: %1").arg(fromOF(cond))
            : QStringLiteral("C-MOVE returned no responses.");
    }

    for (RetrieveResponse *rsp : responses)
        delete rsp;
    return completed;
}

} // namespace

// ---------------------------------------------------------------------------

class AutoQuery::Worker : public QObject
{
    Q_OBJECT

public:
    explicit Worker(const AutoQuery::Options &options)
        : m_options(options)
    {
        m_timer.setInterval(qMax(30, options.intervalSeconds) * 1000);
        m_timer.setSingleShot(false);
        connect(&m_timer, &QTimer::timeout, this, [this]() { pollCycle(); });
    }

    Q_INVOKABLE void start()
    {
        m_timer.start();
        pollCycle(); // immediate first poll
    }

    Q_INVOKABLE void cancel()
    {
        m_cancel.store(true);
        m_timer.stop();
    }

    Q_INVOKABLE void pollCycle()
    {
        if (m_busy.exchange(true))
            return; // previous poll still running

        const QString peer = peerDescription(m_options.node);
        StudyQueryFilter filter = m_options.filter;
        if (filter.studyDate.compare(QStringLiteral("today"), Qt::CaseInsensitive) == 0)
            filter.studyDate = QDate::currentDate().toString(QStringLiteral("yyyyMMdd"));

        QVector<RemoteStudy> studies;
        QString error;
        const bool ok = DicomNetworkClient::findStudies(m_options.node, filter, studies, &error);
        if (!ok) {
            TransferLog::instance().error(QStringLiteral("Auto query C-FIND failed: %1").arg(error),
                                          QStringLiteral("Query"), peer, QStringLiteral("Failed"));
            emit errorOccurred(error);
            m_busy.store(false);
            return;
        }

        QVector<RemoteStudy> fresh;
        for (const RemoteStudy &study : studies) {
            if (study.studyInstanceUid.isEmpty())
                continue;
            if (!m_seenUids.contains(study.studyInstanceUid)) {
                m_seenUids.insert(study.studyInstanceUid);
                fresh << study;
            }
        }

        TransferLog::instance().info(
            QStringLiteral("Auto query: %1 study(ies) on %2, %3 new")
                .arg(studies.size())
                .arg(peer)
                .arg(fresh.size()),
            QStringLiteral("Query"), peer,
            QStringLiteral("Success"));
        emit pollFinished(studies.size(), fresh.size());
        if (!fresh.isEmpty())
            emit newStudiesAvailable(fresh);

        if (m_options.autoRetrieve && !m_options.moveDestinationAeTitle.trimmed().isEmpty()) {
            for (const RemoteStudy &study : fresh) {
                if (m_cancel.load())
                    break;
                QString moveError;
                const int moved = moveStudyTo(m_options.node, study.studyInstanceUid,
                                              m_options.moveDestinationAeTitle, &moveError);
                const bool success = moved >= 0;
                const QString message = success
                    ? QStringLiteral("C-MOVE accepted (%1 instance(s) announced)").arg(moved)
                    : moveError;
                TransferLog::instance().log(success ? QStringLiteral("Info") : QStringLiteral("Error"),
                                            QStringLiteral("C-MOVE %1 (%2): %3")
                                                .arg(study.studyInstanceUid, study.patientName, message),
                                            QStringLiteral("Query"), peer,
                                            success ? QStringLiteral("Success") : QStringLiteral("Failed"));
                emit studyRetrieveFinished(study.studyInstanceUid, success, message);
            }
        }

        m_busy.store(false);
    }

signals:
    void pollFinished(int totalStudies, int newStudies);
    void newStudiesAvailable(const QVector<RemoteStudy> &studies);
    void studyRetrieveFinished(const QString &studyInstanceUid, bool success, const QString &message);
    void errorOccurred(const QString &message);

private:
    AutoQuery::Options m_options;
    QTimer m_timer;
    QSet<QString> m_seenUids;
    std::atomic_bool m_cancel{false};
    std::atomic_bool m_busy{false};
};

// ---------------------------------------------------------------------------

AutoQuery::AutoQuery(QObject *parent)
    : QObject(parent)
{
}

AutoQuery::~AutoQuery()
{
    stop();
}

void AutoQuery::start(const Options &options)
{
    if (m_running)
        stop();
    if (m_running)
        return;

    m_worker = new Worker(options);
    m_worker->moveToThread(&m_thread);

    connect(&m_thread, &QThread::started, m_worker, [this]() { m_worker->start(); });
    connect(m_worker, &Worker::pollFinished, this, &AutoQuery::pollFinished);
    connect(m_worker, &Worker::newStudiesAvailable, this, &AutoQuery::newStudiesAvailable);
    connect(m_worker, &Worker::studyRetrieveFinished, this, &AutoQuery::studyRetrieveFinished);
    connect(m_worker, &Worker::errorOccurred, this, &AutoQuery::errorOccurred);
    connect(&m_thread, &QThread::finished, this, [this]() {
        m_running = false;
        emit stopped();
    });

    m_running = true;
    emit started();
    m_thread.start();
}

void AutoQuery::stop()
{
    if (!m_worker)
        return;
    QMetaObject::invokeMethod(m_worker, "cancel", Qt::QueuedConnection);
    m_thread.quit();
    if (!m_thread.wait(8000)) {
        m_thread.terminate(); // last resort: a blocking C-FIND/C-MOVE
        m_thread.wait(2000);
    }
    m_worker->deleteLater();
    m_worker = nullptr;
    m_running = false;
}

bool AutoQuery::isRunning() const
{
    return m_running;
}

void AutoQuery::triggerNow()
{
    if (m_worker)
        QMetaObject::invokeMethod(m_worker, "pollCycle", Qt::QueuedConnection);
}

#include "AutoQuery.moc"
