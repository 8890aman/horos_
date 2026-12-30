#pragma once

#include "../core/DicomNetworkClient.h"

#include <QObject>
#include <QString>
#include <QThread>
#include <QVector>

// Periodic auto query/retrieve against a PACS node. A worker QThread polls
// the node with C-FIND (reusing DicomNetworkClient::findStudies) on a
// configurable interval, diffs the result set against studies seen so far,
// and emits newStudiesAvailable() for newly discovered studies.
//
// If Options::autoRetrieve is set, each new study is additionally
// retrieved with a DCMTK C-MOVE whose move destination is
// moveDestinationAeTitle — normally the AE title of a running
// DicomListener, which receives and writes the instances.
//
// Typical usage (integrator):
//   AutoQuery::Options o;
//   o.node = node.toDicomNode();               // PACS to poll
//   o.filter.studyDate = "today";              // or a yyyyMMdd/range value
//   o.filter.modality = "CT";
//   o.intervalSeconds = 300;
//   o.autoRetrieve = true;
//   o.moveDestinationAeTitle = listener->settings().aeTitle;
//   autoQuery->start(o);
class AutoQuery : public QObject
{
    Q_OBJECT

public:
    struct Options
    {
        DicomNode node;
        StudyQueryFilter filter;          // studyDate may be "today" (resolved per poll)
        int intervalSeconds = 300;
        bool autoRetrieve = false;
        QString moveDestinationAeTitle;   // our storage SCP's AE title
    };

    explicit AutoQuery(QObject *parent = nullptr);
    ~AutoQuery() override;

    void start(const Options &options);
    void stop();
    bool isRunning() const;

    // Run one poll cycle immediately (queued onto the worker thread).
    void triggerNow();

signals:
    void pollFinished(int totalStudies, int newStudies);
    void newStudiesAvailable(const QVector<RemoteStudy> &studies);
    void studyRetrieveFinished(const QString &studyInstanceUid, bool success, const QString &message);
    void errorOccurred(const QString &message);
    void started();
    void stopped();

private:
    class Worker;
    QThread m_thread;
    Worker *m_worker = nullptr;
    bool m_running = false;
};
