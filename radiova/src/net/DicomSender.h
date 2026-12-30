#pragma once

#include "../core/DicomNetworkClient.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>

struct DicomSendResult
{
    QString filePath;
    bool success = false;
    bool cancelled = false;
    unsigned short dimseStatus = 0; // C-STORE response status (0x0000 = success)
    QString message;
};

Q_DECLARE_METATYPE(DicomSendResult)
Q_DECLARE_METATYPE(QVector<DicomSendResult>)

// Synchronous C-STORE SCU engine built on DCMTK's DcmStorageSCU
// (modelled after the storescu utility). All methods are blocking and
// must be called from a worker thread — use DicomSendJob for that.
class DicomSender
{
public:
    using ProgressCallback = std::function<void(int filesSent, int totalFiles, const QString &filePath)>;

    // Sends every file in one association. Presentation contexts are built
    // from the transfer list: the source transfer syntax is always
    // proposed, plus the uncompressed syntaxes. Returns one result per
    // input file. cancelFlag may be polled between/inside C-STORE
    // sub-operations to abort the transfer.
    static QVector<DicomSendResult> sendFiles(const DicomNode &node,
                                              const QStringList &filePaths,
                                              const ProgressCallback &progress = ProgressCallback(),
                                              const std::atomic_bool *cancelFlag = nullptr,
                                              QString *errorMessage = nullptr);
};

// QObject wrapper that runs a DicomSender transfer on its own QThread.
// Create on the GUI thread, call start(), connect to the signals
// (they are emitted from the worker thread, so use queued connections —
// the default when sender and receiver live in different threads).
class DicomSendJob : public QObject
{
    Q_OBJECT

public:
    DicomSendJob(const DicomNode &node, const QStringList &files, QObject *parent = nullptr);
    ~DicomSendJob() override;

    void start();
    void cancel();
    bool isRunning() const;
    QString description() const;

signals:
    void progress(int filesSent, int totalFiles, const QString &filePath);
    void fileFinished(const DicomSendResult &result);
    void finished(const QVector<DicomSendResult> &results);
    void failed(const QString &message);

private:
    void runJob();

    class SendThread;
    SendThread *m_thread = nullptr;
    DicomNode m_node;
    QStringList m_files;
    std::atomic_bool m_cancel{false};
    std::atomic_bool m_running{false};
};
