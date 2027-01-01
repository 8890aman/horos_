#include "ActivityCenter.h"

#include <QDateTime>
#include <QTimer>
#include <QUuid>

ActivityCenter::ActivityCenter(QObject *parent)
    : QObject(parent)
{
}

ActivityCenter &ActivityCenter::instance()
{
    static ActivityCenter center;
    return center;
}

QString ActivityCenter::begin(const QString &title, bool transfer)
{
    ActivityItem item;
    item.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    item.title = title;
    item.transfer = transfer;
    item.startedMs = QDateTime::currentMSecsSinceEpoch();
    {
        QMutexLocker lock(&m_mutex);
        m_items.append(item);
        trimFinishedLocked();
    }
    emit changed();
    return item.id;
}

void ActivityCenter::setProgress(const QString &id, int done, int total)
{
    {
        QMutexLocker lock(&m_mutex);
        for (ActivityItem &item : m_items) {
            if (item.id == id) {
                item.done = done;
                item.total = total;
                break;
            }
        }
    }
    emit changed();
}

void ActivityCenter::setDetail(const QString &id, const QString &detail)
{
    {
        QMutexLocker lock(&m_mutex);
        for (ActivityItem &item : m_items) {
            if (item.id == id) {
                item.detail = detail;
                break;
            }
        }
    }
    emit changed();
}

void ActivityCenter::setCounts(const QString &id, int received, int remaining)
{
    {
        QMutexLocker lock(&m_mutex);
        for (ActivityItem &item : m_items) {
            if (item.id != id)
                continue;
            item.transfer = true;
            item.done = qMax(0, received);
            if (remaining >= 0)
                item.total = item.done + remaining;
            break;
        }
    }
    emit changed();
}

void ActivityCenter::setRemaining(const QString &id, int remaining)
{
    {
        QMutexLocker lock(&m_mutex);
        for (ActivityItem &item : m_items) {
            if (item.id != id)
                continue;
            item.transfer = true;
            if (remaining >= 0)
                item.total = item.done + remaining;
            break;
        }
    }
    emit changed();
}

void ActivityCenter::watchIncoming(const QString &id, bool countFiles)
{
    QMutexLocker lock(&m_mutex);
    m_incomingId = id;
    m_countIncoming = countFiles;
}

void ActivityCenter::clearIncoming(const QString &id)
{
    QMutexLocker lock(&m_mutex);
    if (m_incomingId == id)
        m_incomingId.clear();
}

bool ActivityCenter::noteIncoming()
{
    QString id;
    {
        QMutexLocker lock(&m_mutex);
        id = m_incomingId;
        if (id.isEmpty())
            return false;
        if (!m_countIncoming)
            return true;
        for (ActivityItem &item : m_items) {
            if (item.id != id)
                continue;
            item.transfer = true;
            ++item.done;
            if (item.total > 0 && item.done > item.total)
                item.total = item.done;
            break;
        }
    }
    emit changed();
    return true;
}

void ActivityCenter::trimFinishedLocked()
{
    int finished = 0;
    for (const ActivityItem &item : m_items) {
        if (item.finished)
            ++finished;
    }
    for (int i = 0; i < m_items.size() && finished > 20; ) {
        if (m_items[i].finished) {
            m_items.removeAt(i);
            --finished;
        } else {
            ++i;
        }
    }
}

void ActivityCenter::end(const QString &id)
{
    bool found = false;
    {
        QMutexLocker lock(&m_mutex);
        if (m_incomingId == id)
            m_incomingId.clear();
        for (ActivityItem &item : m_items) {
            if (item.id != id)
                continue;
            item.finished = true;
            item.finishedMs = QDateTime::currentMSecsSinceEpoch();
            if (item.total > 0)
                item.done = item.total;
            found = true;
            break;
        }
        trimFinishedLocked();
    }
    if (!found)
        return;
    emit changed();
    QTimer::singleShot(20000, this, [this, id]() {
        {
            QMutexLocker lock(&m_mutex);
            for (int i = 0; i < m_items.size(); ++i) {
                if (m_items[i].id == id && m_items[i].finished) {
                    m_items.removeAt(i);
                    break;
                }
            }
        }
        emit changed();
    });
}

QVector<ActivityItem> ActivityCenter::items() const
{
    QMutexLocker lock(&m_mutex);
    return m_items;
}
