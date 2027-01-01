#pragma once

#include <QMutex>
#include <QObject>
#include <QString>
#include <QVector>

struct ActivityItem
{
    QString id;
    QString title;
    QString detail;
    int done = 0;
    int total = 0; // 0 means the work has no known size, so the bar animates
    bool finished = false;
    bool transfer = false; // retrieve / receive: show received and remaining
    qint64 startedMs = 0;
    qint64 finishedMs = 0;
};

// Live jobs shown in the database Activity panel: query, retrieve, send, receive.
class ActivityCenter : public QObject
{
    Q_OBJECT

public:
    static ActivityCenter &instance();

    QString begin(const QString &title, bool transfer = false);
    void setProgress(const QString &id, int done, int total);
    void setDetail(const QString &id, const QString &detail);
    // remaining < 0 keeps the previous total and only updates how many arrived.
    void setCounts(const QString &id, int received, int remaining);
    void setRemaining(const QString &id, int remaining);
    // countFiles false keeps the watching row, but leaves the received count
    // to the retrieve progress instead of adding one for every stored file.
    void watchIncoming(const QString &id, bool countFiles = true);
    void clearIncoming(const QString &id);
    // Count one image that just arrived on the listener. Returns false when
    // no retrieve is watching, so the caller can drive a receive row instead.
    bool noteIncoming();
    void end(const QString &id);
    QVector<ActivityItem> items() const;

signals:
    void changed();

private:
    explicit ActivityCenter(QObject *parent = nullptr);
    void trimFinishedLocked();

    mutable QMutex m_mutex;
    QVector<ActivityItem> m_items;
    QString m_incomingId;
    bool m_countIncoming = true;
};
