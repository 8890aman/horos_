#pragma once

#include "../core/DicomNetworkClient.h"
#include "PacsNodes.h"

#include <QObject>
#include <QString>
#include <QThread>
#include <QVector>

// Periodic auto query/retrieve against a PACS node. A worker QThread polls
// the node with C-FIND, skips studies already in the local database, and
// pulls each new study with the node's retrieve mode (C-MOVE, C-GET, or WADO).
class AutoQuery : public QObject
{
    Q_OBJECT

public:
    struct Options
    {
        DicomNode node;
        PacsNode pacs;
        StudyQueryFilter filter;          // studyDate may be "today" (resolved per poll)
        int intervalSeconds = 300;
        bool autoRetrieve = false;
        QString moveDestinationAeTitle;   // our storage SCP's AE title
        int listenerPort = 11112;
        QString outputDirectory;          // C-GET / WADO write here
    };

    explicit AutoQuery(QObject *parent = nullptr);
    ~AutoQuery() override;

    void start(const Options &options);
    void stop();
    bool isRunning() const;
    Options options() const;

    // Run one poll cycle immediately (queued onto the worker thread).
    void triggerNow();

signals:
    void pollFinished(int totalStudies, int newStudies);
    void newStudiesAvailable(const QVector<RemoteStudy> &studies);
    void pullStarted(int studies, bool usesListener);
    void pullProgress(int received, int remaining);
    void studyRetrieveFinished(const QString &studyInstanceUid, bool success, const QString &message);
    void pullFinished();
    void errorOccurred(const QString &message);
    void started();
    void stopped();

private:
    class Worker;
    QThread m_thread;
    Worker *m_worker = nullptr;
    Options m_options;
    bool m_running = false;
};
