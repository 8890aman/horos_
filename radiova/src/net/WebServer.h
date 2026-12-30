#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>

class QThread;

// People who may sign in to the web server. Passwords are kept only as
// salted PBKDF2 hashes.
class WebAccounts
{
public:
    static QStringList users();
    static bool setPassword(const QString &user, const QString &password, QString *errorMessage = nullptr);
    static void remove(const QString &user);
    static bool check(const QString &user, const QString &password);
};

// Shows the local database in a browser and answers DICOMweb (QIDO-RS and
// WADO-RS). Every page needs a sign-in. Without `network` only this computer
// can connect; with it, connections are always encrypted.
class WebServer : public QObject
{
    Q_OBJECT

public:
    struct Settings
    {
        quint16 port = 8080;
        bool network = false;
        QString databasePath;
        QString certificateFile; // PEM with key; made on first use when empty
    };

    explicit WebServer(QObject *parent = nullptr);
    ~WebServer() override;

    bool start(const Settings &settings, QString *errorMessage = nullptr);
    void stop();
    bool isRunning() const { return m_running; }
    quint16 port() const { return m_port; }

    // Addresses to type into a browser for these settings.
    static QStringList addresses(quint16 port, bool network);

private:
    class Worker;
    QThread *m_thread = nullptr;
    Worker *m_worker = nullptr;
    bool m_running = false;
    quint16 m_port = 0;
};
