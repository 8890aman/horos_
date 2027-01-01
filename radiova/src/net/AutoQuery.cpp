#include "AutoQuery.h"

#include "../core/DatabaseStore.h"
#include "DicomRetrieve.h"
#include "TransferLog.h"

#include <QDate>
#include <QDir>
#include <QSet>
#include <QTimer>

#include <atomic>

namespace
{

QString peerDescription(const DicomNode &node)
{
    return QStringLiteral("%1@%2:%3").arg(node.calledAeTitle, node.host).arg(node.port);
}

QSet<QString> localStudyUids()
{
    QSet<QString> ids;
    DatabaseStore store(QStringLiteral("radiova-autoquery"));
    if (!store.open())
        return ids;
    for (const StudyRecord &record : store.loadSeries()) {
        if (!record.studyInstanceUid.isEmpty())
            ids.insert(record.studyInstanceUid);
    }
    return ids;
}

bool pullStudy(const AutoQuery::Options &options, const QString &studyInstanceUid, QString *error,
               const RetrieveProgress &progress)
{
    const RetrieveTarget target(studyInstanceUid);
    if (options.pacs.retrieveMode == 1)
        return DicomRetrieve::getStudy(options.node, target, options.outputDirectory, error, progress);
    if (options.pacs.retrieveMode == 2)
        return DicomRetrieve::retrieveWado(options.pacs, target, options.outputDirectory, error, progress);
    if (options.moveDestinationAeTitle.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("Auto pull needs the local listener AE title for C-MOVE.");
        return false;
    }
    return DicomRetrieve::moveStudyToAe(options.node, target, options.moveDestinationAeTitle, error,
                                        options.listenerPort, progress);
}

} // namespace

class AutoQuery::Worker : public QObject
{
    Q_OBJECT

public:
    explicit Worker(const AutoQuery::Options &options)
        : m_options(options)
    {
        // The timer must belong to this worker. A timer created on the GUI
        // thread stops being reliable once the window is minimized or covered,
        // and time-based retrieval has to keep polling in the background.
        m_timer.setParent(this);
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(qMax(30, options.intervalSeconds) * 1000);
        m_timer.setSingleShot(false);
        connect(&m_timer, &QTimer::timeout, this, [this]() { pollCycle(); });
    }

    Q_INVOKABLE void start()
    {
        m_timer.start();
        pollCycle();
    }

    Q_INVOKABLE void cancel()
    {
        m_cancel.store(true);
        m_timer.stop();
    }

    Q_INVOKABLE void pollCycle()
    {
        if (m_busy.exchange(true))
            return;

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

        const QSet<QString> local = localStudyUids();
        QVector<RemoteStudy> fresh;
        for (const RemoteStudy &study : studies) {
            if (study.studyInstanceUid.isEmpty())
                continue;
            if (local.contains(study.studyInstanceUid)) {
                m_seenUids.insert(study.studyInstanceUid);
                continue;
            }
            if (!m_seenUids.contains(study.studyInstanceUid))
                fresh << study;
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

        if (m_options.autoRetrieve && !fresh.isEmpty()) {
            if ((m_options.pacs.retrieveMode == 1 || m_options.pacs.retrieveMode == 2)
                && !m_options.outputDirectory.isEmpty())
                QDir().mkpath(m_options.outputDirectory);
            const bool usesListener = m_options.pacs.retrieveMode == 0;
            emit pullStarted(fresh.size(), usesListener);
            int expected = 0;
            for (const RemoteStudy &study : fresh)
                expected += study.instanceCount.toInt();
            if (expected > 0)
                emit pullProgress(0, expected);
            int already = 0;
            for (const RemoteStudy &study : fresh) {
                if (m_cancel.load())
                    break;
                QString moveError;
                int studyReceived = 0;
                const int studyExpected = study.instanceCount.toInt();
                const bool success = pullStudy(m_options, study.studyInstanceUid, &moveError,
                    [this, already, studyExpected, &studyReceived](int received, int remaining) {
                        studyReceived = qMax(studyReceived, received);
                        int left = remaining;
                        if (left < 0 && studyExpected > 0)
                            left = qMax(0, studyExpected - received);
                        emit pullProgress(already + received, left);
                    });
                already += studyReceived;
                if (success)
                    m_seenUids.insert(study.studyInstanceUid);
                const QString message = success
                    ? QStringLiteral("Auto pull finished")
                    : moveError;
                TransferLog::instance().log(success ? QStringLiteral("Info") : QStringLiteral("Error"),
                                            QStringLiteral("Auto pull %1: %2").arg(study.studyInstanceUid, message),
                                            QStringLiteral("Query"), peer,
                                            success ? QStringLiteral("Success") : QStringLiteral("Failed"));
                emit studyRetrieveFinished(study.studyInstanceUid, success, message);
            }
            emit pullFinished();
        } else {
            for (const RemoteStudy &study : fresh)
                m_seenUids.insert(study.studyInstanceUid);
        }

        m_busy.store(false);
    }

signals:
    void pollFinished(int totalStudies, int newStudies);
    void newStudiesAvailable(const QVector<RemoteStudy> &studies);
    void pullStarted(int studies, bool usesListener);
    void pullProgress(int received, int remaining);
    void studyRetrieveFinished(const QString &studyInstanceUid, bool success, const QString &message);
    void pullFinished();
    void errorOccurred(const QString &message);

private:
    AutoQuery::Options m_options;
    QTimer m_timer;
    QSet<QString> m_seenUids;
    std::atomic_bool m_cancel{false};
    std::atomic_bool m_busy{false};
};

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

    m_options = options;
    m_worker = new Worker(options);
    m_worker->moveToThread(&m_thread);

    connect(&m_thread, &QThread::started, m_worker, [this]() { m_worker->start(); });
    connect(m_worker, &Worker::pollFinished, this, &AutoQuery::pollFinished);
    connect(m_worker, &Worker::newStudiesAvailable, this, &AutoQuery::newStudiesAvailable);
    connect(m_worker, &Worker::pullStarted, this, &AutoQuery::pullStarted);
    connect(m_worker, &Worker::pullProgress, this, &AutoQuery::pullProgress);
    connect(m_worker, &Worker::studyRetrieveFinished, this, &AutoQuery::studyRetrieveFinished);
    connect(m_worker, &Worker::pullFinished, this, &AutoQuery::pullFinished);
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
        m_thread.terminate();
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

AutoQuery::Options AutoQuery::options() const
{
    return m_options;
}

void AutoQuery::triggerNow()
{
    if (m_worker)
        QMetaObject::invokeMethod(m_worker, "pollCycle", Qt::QueuedConnection);
}

#include "AutoQuery.moc"
