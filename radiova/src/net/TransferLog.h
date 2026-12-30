#pragma once

#include <QDateTime>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QVector>

struct TransferLogEntry
{
    QDateTime timestamp;
    QString level;     // "Info", "Warning", "Error"
    QString direction; // "Send", "Receive", "Query", "System"
    QString peer;      // remote AE title / host:port (may be empty)
    QString status;    // "Success", "Failed", "In progress", "Cancelled" (may be empty)
    QString message;
};

Q_DECLARE_METATYPE(TransferLogEntry)

// Application-wide transfer log for DICOM network activity (send jobs,
// storage listener, auto query/retrieve, routing). Singleton; all mutating
// methods are thread-safe and may be called from worker threads.
class TransferLog : public QObject
{
    Q_OBJECT

public:
    static TransferLog &instance();

    void log(const QString &level, const QString &message,
             const QString &direction = QStringLiteral("System"),
             const QString &peer = QString(),
             const QString &status = QString());
    void info(const QString &message, const QString &direction = QStringLiteral("System"),
              const QString &peer = QString(), const QString &status = QString());
    void warning(const QString &message, const QString &direction = QStringLiteral("System"),
                 const QString &peer = QString(), const QString &status = QString());
    void error(const QString &message, const QString &direction = QStringLiteral("System"),
               const QString &peer = QString(), const QString &status = QString());

    QVector<TransferLogEntry> entries() const;
    int count() const;
    void clear();

    int maxEntries() const;
    void setMaxEntries(int maxEntries);

signals:
    void newEntry(const TransferLogEntry &entry);
    void cleared();

private:
    explicit TransferLog(QObject *parent = nullptr);

    mutable QMutex m_mutex;
    QVector<TransferLogEntry> m_entries;
    int m_maxEntries = 2000;
};
