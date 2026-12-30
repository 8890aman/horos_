#include "TransferLog.h"
#include <QSettings>

#include <QMutexLocker>

TransferLog::TransferLog(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<TransferLogEntry>("TransferLogEntry");
}

TransferLog &TransferLog::instance()
{
    static TransferLog log;
    return log;
}

void TransferLog::log(const QString &level, const QString &message,
                      const QString &direction, const QString &peer, const QString &status)
{
    // "Generate logs for DICOM Network events"
    if (direction != QLatin1String("System") && !QSettings().value(QStringLiteral("listener/logs"), true).toBool())
        return;
    TransferLogEntry entry;
    entry.timestamp = QDateTime::currentDateTime();
    entry.level = level;
    entry.direction = direction;
    entry.peer = peer;
    entry.status = status;
    entry.message = message;

    {
        QMutexLocker locker(&m_mutex);
        m_entries.append(entry);
        if (m_entries.size() > m_maxEntries)
            m_entries.remove(0, m_entries.size() - m_maxEntries);
    }
    emit newEntry(entry);
}

void TransferLog::info(const QString &message, const QString &direction,
                       const QString &peer, const QString &status)
{
    log(QStringLiteral("Info"), message, direction, peer, status);
}

void TransferLog::warning(const QString &message, const QString &direction,
                          const QString &peer, const QString &status)
{
    log(QStringLiteral("Warning"), message, direction, peer, status);
}

void TransferLog::error(const QString &message, const QString &direction,
                        const QString &peer, const QString &status)
{
    log(QStringLiteral("Error"), message, direction, peer, status);
}

QVector<TransferLogEntry> TransferLog::entries() const
{
    QMutexLocker locker(&m_mutex);
    return m_entries;
}

int TransferLog::count() const
{
    QMutexLocker locker(&m_mutex);
    return m_entries.size();
}

void TransferLog::clear()
{
    {
        QMutexLocker locker(&m_mutex);
        m_entries.clear();
    }
    emit cleared();
}

int TransferLog::maxEntries() const
{
    QMutexLocker locker(&m_mutex);
    return m_maxEntries;
}

void TransferLog::setMaxEntries(int maxEntries)
{
    QMutexLocker locker(&m_mutex);
    m_maxEntries = qMax(1, maxEntries);
    if (m_entries.size() > m_maxEntries)
        m_entries.remove(0, m_entries.size() - m_maxEntries);
}
