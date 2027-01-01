#pragma once

#include "core/DicomNetworkClient.h"

#include <QMutex>
#include <QObject>
#include <QString>

#include <atomic>

// Persistent DICOM SCP built on DCMTK's DcmSCP. Runs an
// association-accept loop on a dedicated QThread; accepts C-STORE for
// every storage SOP class (and C-ECHO for verification) and writes
// received instances into a per-association subdirectory below the
// configured inbox directory. When enabled it also answers C-FIND,
// C-MOVE and C-GET from the local database (see DicomQueryServer).
//
// Usage:
//   auto *listener = new DicomListener(this);
//   listener->setSettings({port, aeTitle, acceptAny, inboxDir});
//   connect(listener, &DicomListener::studyReceived, ...);  // import dir
//   listener->start();
class DicomListener : public QObject
{
    Q_OBJECT

public:
    struct Settings
    {
        int port = 11112;
        QString aeTitle = QStringLiteral("RADIOVA");
        bool acceptAnyCalledAETitle = true;
        QString inboxDir; // empty -> default inbox below the app data dir
        bool cfind = false; // answer C-FIND and C-MOVE
        bool cget = false;  // answer C-GET
        // A second, encrypted port next to the plain one.
        bool tls = false;
        int tlsPort = 2762;
        QString tlsAeTitle;
        DicomNode security; // certificate, trust and ciphers for that port
    };

    explicit DicomListener(QObject *parent = nullptr);
    ~DicomListener() override;

    bool start(QString *errorMessage = nullptr); // uses current settings
    bool start(const Settings &settings, QString *errorMessage = nullptr);
    void stop();
    bool isRunning() const;
    bool isListening() const;

    Settings settings() const;
    void setSettings(const Settings &settings);

    // Default settings: port 11112, AE title "RADIOVA", inbox below the
    // application data location. Persisted in QSettings via load/save.
    static Settings defaultSettings();
    static Settings loadSettings();
    void saveSettings() const;

    QString inboxDir() const; // resolved (never empty) inbox directory
    // Database searched by queries; may change while listening.
    void setDatabasePath(const QString &path);

signals:
    void started();
    void stopped();
    void instanceReceived(const QString &filePath);
    // Emitted once per association that delivered at least one instance;
    // directory is the per-association subdirectory inside the inbox.
    void studyReceived(const QString &directory);
    void errorOccurred(const QString &message);

private:
    class ListenerThread;
    ListenerThread *createThread(const Settings &settings, const QString &inbox);
    ListenerThread *m_thread = nullptr;
    ListenerThread *m_secureThread = nullptr;
    Settings m_settings;
    mutable QMutex m_databaseMutex;
    QString m_databasePath;
    std::atomic_bool m_running{false};
    std::atomic_bool m_stopRequested{false};
};
