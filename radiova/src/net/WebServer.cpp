#include "WebServer.h"

#include "DicomQueryServer.h"
#include "SelfSignedCertificate.h"
#include "../core/DicomDocument.h"
#include "../core/DatabaseStore.h"
#include "../core/DicomImageReader.h"

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dctk.h>
#include <dcmtk/dcmdata/dcjson.h>

#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QHostInfo>
#include <QNetworkInterface>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QSettings>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <functional>
#include <memory>
#include <sstream>

namespace
{
constexpr int kIterations = 200000;
constexpr int kMaxHeader = 16 * 1024;
constexpr int kMaxBody = 16 * 1024;
constexpr int kMaxConnections = 64;
constexpr qint64 kSessionMs = 8 * 60 * 60 * 1000;

QString accountKey(const QString &user)
{
    return QStringLiteral("web/accounts/")
        + QString::fromLatin1(user.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QByteArray derive(const QString &password, const QByteArray &salt, int iterations)
{
    return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256, password.toUtf8(), salt, iterations, 32);
}

QByteArray randomBytes(int count)
{
    QByteArray bytes(count, Qt::Uninitialized);
    for (char &c : bytes)
        c = char(QRandomGenerator::system()->bounded(256));
    return bytes;
}

bool sameBytes(const QByteArray &a, const QByteArray &b)
{
    if (a.size() != b.size())
        return false;
    int difference = 0;
    for (qsizetype i = 0; i < a.size(); ++i)
        difference |= a[i] ^ b[i];
    return difference == 0;
}

QString storedAccount(const QString &user)
{
    return QSettings().value(accountKey(user)).toString();
}

struct Request
{
    QByteArray method;
    QString path;
    QUrlQuery query;
    QHash<QByteArray, QByteArray> headers;
    QByteArray body;
    QString peer;
};

struct Part
{
    QByteArray bytes;
    QString file; // sent after bytes when set
};

struct Reply
{
    int status = 200;
    QByteArray type = "text/html; charset=utf-8";
    QByteArray body;
    QVector<Part> parts; // instead of body
    QList<QPair<QByteArray, QByteArray>> headers;
};

QByteArray reasonFor(int status)
{
    switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 303: return "See Other";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Content Too Large";
    case 429: return "Too Many Requests";
    default: return "Error";
    }
}

// One browser connection; answers requests one after another.
class HttpConnection : public QObject
{
public:
    using Handler = std::function<Reply(const Request &)>;

    HttpConnection(QTcpSocket *socket, Handler handler)
        : QObject(socket), m_socket(socket), m_handler(std::move(handler))
    {
        m_idle.setSingleShot(true);
        m_idle.setInterval(30000);
        connect(&m_idle, &QTimer::timeout, socket, [socket]() { socket->abort(); });
        connect(socket, &QTcpSocket::readyRead, this, [this]() { read(); });
        connect(socket, &QTcpSocket::bytesWritten, this, [this]() {
            m_idle.start();
            pump();
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        m_idle.start();
        read();
    }

private:
    void read()
    {
        if (m_sending)
            return; // left in the socket until the current answer is out
        m_buffer += m_socket->read(kMaxHeader + kMaxBody + 4 - m_buffer.size());
        const qsizetype end = m_buffer.indexOf("\r\n\r\n");
        if (end < 0) {
            if (m_buffer.size() > kMaxHeader)
                refuse(413);
            return;
        }
        Request request;
        QList<QByteArray> lines = m_buffer.left(end).split('\n');
        const QList<QByteArray> first = lines.takeFirst().trimmed().split(' ');
        if (first.size() != 3 || !first[2].startsWith("HTTP/1.") || !first[1].startsWith('/'))
            return refuse(400);
        for (const QByteArray &line : lines) {
            const qsizetype colon = line.indexOf(':');
            if (colon > 0)
                request.headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
        }
        if (request.headers.contains("transfer-encoding"))
            return refuse(400);
        bool ok = true;
        const qsizetype length = request.headers.contains("content-length") ? request.headers["content-length"].toLongLong(&ok) : 0;
        if (!ok || length < 0)
            return refuse(400);
        if (length > kMaxBody)
            return refuse(413);
        if (m_buffer.size() < end + 4 + length)
            return;
        const QUrl url = QUrl::fromEncoded("http://localhost" + first[1]);
        request.method = first[0];
        request.path = url.path(QUrl::FullyDecoded);
        request.query = QUrlQuery(url.query(QUrl::FullyEncoded).replace(QLatin1Char('+'), QStringLiteral("%20")));
        request.body = m_buffer.mid(end + 4, length);
        request.peer = m_socket->peerAddress().toString();
        m_buffer.remove(0, end + 4 + length);
        m_close = request.headers.value("connection").toLower() == "close" || first[2] == "HTTP/1.0";
        send(m_handler(request), request.method == "HEAD");
    }

    void refuse(int status)
    {
        m_close = true;
        m_buffer.clear();
        Reply reply;
        reply.status = status;
        reply.type = "text/plain";
        reply.body = reasonFor(status);
        send(reply, false);
    }

    void send(Reply reply, bool headOnly)
    {
        if (reply.parts.isEmpty())
            reply.parts << Part{reply.body, {}};
        qint64 length = 0;
        for (const Part &part : std::as_const(reply.parts))
            length += part.bytes.size() + (part.file.isEmpty() ? 0 : QFileInfo(part.file).size());
        QByteArray head = "HTTP/1.1 " + QByteArray::number(reply.status) + ' ' + reasonFor(reply.status) + "\r\n";
        head += "Content-Type: " + reply.type + "\r\nContent-Length: " + QByteArray::number(length) + "\r\n";
        head += "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nX-Frame-Options: DENY\r\n"
                "Content-Security-Policy: default-src 'self'; frame-ancestors 'none'; base-uri 'none'\r\n"
                "Cache-Control: no-store\r\n";
        for (const auto &[name, value] : reply.headers)
            head += name + ": " + value + "\r\n";
        head += m_close ? "Connection: close\r\n\r\n" : "\r\n";
        m_sending = true;
        m_parts = headOnly ? QVector<Part>() : reply.parts;
        m_socket->write(head);
        pump();
    }

    // Keeps about a megabyte queued, so a whole study is never in memory.
    void pump()
    {
        if (!m_sending)
            return;
        while (m_socket->bytesToWrite() < 1024 * 1024) {
            if (m_file) {
                const QByteArray chunk = m_file->read(256 * 1024);
                if (!chunk.isEmpty()) {
                    m_fileLeft -= chunk.size();
                    m_socket->write(chunk);
                    continue;
                }
                if (m_fileLeft != 0)
                    return m_socket->abort(); // the promised length is wrong now
                m_file.reset();
            }
            if (m_parts.isEmpty()) {
                m_sending = false;
                if (m_close)
                    m_socket->disconnectFromHost();
                else
                    QTimer::singleShot(0, this, [this]() { read(); });
                return;
            }
            const Part part = m_parts.takeFirst();
            m_socket->write(part.bytes);
            if (!part.file.isEmpty()) {
                m_file = std::make_unique<QFile>(part.file);
                m_fileLeft = QFileInfo(part.file).size();
                if (!m_file->open(QIODevice::ReadOnly))
                    return m_socket->abort();
            }
        }
    }

    QTcpSocket *m_socket;
    Handler m_handler;
    QTimer m_idle;
    QByteArray m_buffer;
    QVector<Part> m_parts;
    std::unique_ptr<QFile> m_file;
    qint64 m_fileLeft = 0;
    bool m_sending = false;
    bool m_close = false;
};

QString page(const QString &title, const QString &body, bool signedIn = true)
{
    return QStringLiteral("<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\">"
                          "<title>%1</title><link rel=\"stylesheet\" href=\"/style.css\"></head><body><header><a href=\"/\">Radiova</a>%2</header>"
                          "<main>%3</main><footer>Not for diagnostic use</footer></body></html>")
        .arg(title.toHtmlEscaped(),
             signedIn ? QStringLiteral("<form method=\"post\" action=\"/logout\"><button>Sign out</button></form>") : QString(), body);
}

const char *kStyle = R"(body{margin:0;font:14px system-ui,sans-serif;background:#16191c;color:#e6e8ea}
header{display:flex;justify-content:space-between;align-items:center;padding:10px 16px;background:#22272b}
a{color:#8cc4ff;text-decoration:none}main{padding:16px}footer{padding:8px 16px;color:#a5adb5;font-size:12px}
table{width:100%;border-collapse:collapse}th,td{text-align:left;padding:7px 8px;border-bottom:1px solid #30363b}
input,button{font:inherit;padding:6px 10px;border-radius:4px;border:1px solid #4a525a;background:#22272b;color:inherit}
.login{max-width:260px;margin:10vh auto;display:grid;gap:10px}.error{color:#ff9d8f}
.series{display:grid;grid-template-columns:repeat(auto-fill,minmax(170px,1fr));gap:14px}
.series img{width:100%;aspect-ratio:1;object-fit:contain;background:#000}
#picture{display:block;margin:auto;max-width:100%;height:76vh;object-fit:contain;background:#000;touch-action:none}
#slice{width:100%}
)";

const char *kViewer = R"(const p=document.getElementById('picture'),s=document.getElementById('slice'),t=document.getElementById('info');
let c=+p.dataset.center,w=+p.dataset.width,busy=false,again=false,drag=null;
function show(){if(busy){again=true;return}busy=true;
p.src='/image?series='+encodeURIComponent(p.dataset.series)+'&index='+s.value+'&center='+c+'&width='+w;
t.textContent='Image '+(+s.value+1)+' of '+(+s.max+1)+'   WL '+Math.round(c)+'   WW '+Math.round(w)}
p.onload=p.onerror=()=>{busy=false;if(again){again=false;show()}};
s.oninput=show;
p.addEventListener('wheel',e=>{e.preventDefault();s.value=+s.value+(e.deltaY>0?1:-1);show()},{passive:false});
p.onpointerdown=e=>{drag=[e.clientX,e.clientY,c,w];p.setPointerCapture(e.pointerId)};
p.onpointermove=e=>{if(!drag)return;const k=Math.max(1,drag[3])/300;
w=Math.max(1,drag[3]+(e.clientX-drag[0])*k);c=drag[2]+(e.clientY-drag[1])*k;show()};
p.onpointerup=()=>{drag=null};
show();
)";
}

QStringList WebAccounts::users()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("web/accounts"));
    QStringList names;
    for (const QString &key : settings.childKeys())
        names << QString::fromUtf8(QByteArray::fromBase64(key.toLatin1(), QByteArray::Base64UrlEncoding));
    names.sort();
    return names;
}

bool WebAccounts::setPassword(const QString &user, const QString &password, QString *errorMessage)
{
    const auto refuse = [errorMessage](const QString &text) {
        if (errorMessage)
            *errorMessage = text;
        return false;
    };
    if (user.trimmed().isEmpty() || user.contains(QLatin1Char(':')))
        return refuse(QStringLiteral("Enter a user name without a colon."));
    if (password.size() < 10)
        return refuse(QStringLiteral("Use a password of at least 10 characters."));
    const QByteArray salt = randomBytes(16);
    QSettings settings;
    settings.setValue(accountKey(user.trimmed()),
                      QStringLiteral("%1$%2$%3").arg(QString::number(kIterations), QString::fromLatin1(salt.toHex()),
                                                     QString::fromLatin1(derive(password, salt, kIterations).toHex())));
    settings.sync();
    return true;
}

void WebAccounts::remove(const QString &user)
{
    QSettings().remove(accountKey(user));
}

bool WebAccounts::check(const QString &user, const QString &password)
{
    const QStringList stored = storedAccount(user).split(QLatin1Char('$'));
    if (stored.size() != 3) {
        derive(password, "no such user", kIterations); // same delay as a wrong password
        return false;
    }
    return sameBytes(derive(password, QByteArray::fromHex(stored[1].toLatin1()), stored[0].toInt()),
                     QByteArray::fromHex(stored[2].toLatin1()));
}

class WebServer::Worker : public QObject
{
public:
    explicit Worker(const Settings &settings) : m_settings(settings) { m_clock.start(); }

    QString listen(quint16 *port)
    {
        if (m_settings.network) {
            QString error;
            QSslConfiguration tls;
            if (!certificate(tls, &error))
                return error;
            auto *server = new QSslServer(this);
            server->setSslConfiguration(tls);
            m_server = server;
        } else {
            m_server = new QTcpServer(this);
        }
        connect(m_server, &QTcpServer::pendingConnectionAvailable, this, [this]() {
            while (QTcpSocket *socket = m_server->nextPendingConnection()) {
                if (m_server->findChildren<QTcpSocket *>().size() > kMaxConnections) {
                    socket->abort();
                    socket->deleteLater();
                    continue;
                }
                new HttpConnection(socket, [this](const Request &request) { return answer(request); });
            }
        });
        if (!m_server->listen(m_settings.network ? QHostAddress(QHostAddress::Any) : QHostAddress(QHostAddress::LocalHost), m_settings.port))
            return m_server->errorString();
        *port = m_server->serverPort();
        return {};
    }

private:
    struct Session { QString user; QString account; qint64 expires; };
    struct Failures { int count = 0; qint64 blockedUntil = 0; };

    bool certificate(QSslConfiguration &tls, QString *error)
    {
        QString path = m_settings.certificateFile;
        if (path.isEmpty())
            path = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("web-server.pem"));
        const auto load = [&]() {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return false;
            const QByteArray pem = file.readAll();
            const QList<QSslCertificate> chain = QSslCertificate::fromData(pem, QSsl::Pem);
            const QSslKey key(pem, QSsl::Rsa, QSsl::Pem);
            if (chain.isEmpty() || key.isNull() || chain.first().expiryDate() < QDateTime::currentDateTime())
                return false;
            tls = QSslConfiguration::defaultConfiguration();
            tls.setLocalCertificateChain(chain);
            tls.setPrivateKey(key);
            tls.setPeerVerifyMode(QSslSocket::VerifyNone); // browsers sign in with a password
            tls.setProtocol(QSsl::TlsV1_2OrLater);
            return true;
        };
        if (load())
            return true;
        if (!m_settings.certificateFile.isEmpty()) {
            *error = QStringLiteral("The web server certificate cannot be read or has expired.");
            return false;
        }
        QStringList names{QStringLiteral("localhost"), QHostInfo::localHostName()};
        QStringList numbers{QStringLiteral("127.0.0.1")};
        for (const QHostAddress &address : QNetworkInterface::allAddresses()) {
            if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback())
                numbers << address.toString();
        }
        QDir().mkpath(QFileInfo(path).absolutePath());
        if (!writeSelfSignedCertificate(path, names, numbers, error))
            return false;
        if (load())
            return true;
        *error = QStringLiteral("This computer cannot use the web server's encryption certificate.");
        return false;
    }

    static Reply html(const QString &title, const QString &body, int status = 200, bool signedIn = true)
    {
        Reply reply;
        reply.status = status;
        reply.body = page(title, body, signedIn).toUtf8();
        return reply;
    }
    static Reply plain(int status)
    {
        Reply reply;
        reply.status = status;
        reply.type = "text/plain";
        reply.body = reasonFor(status);
        return reply;
    }
    static Reply redirect(const QByteArray &to)
    {
        Reply reply = plain(303);
        reply.headers << qMakePair(QByteArray("Location"), to);
        return reply;
    }

    static QByteArray cookie(const Request &request)
    {
        for (const QByteArray &one : request.headers.value("cookie").split(';')) {
            if (one.trimmed().startsWith("radiova="))
                return one.trimmed().mid(8);
        }
        return {};
    }

    // A session ends when it expires, or its account is changed or removed.
    bool sessionValid(const QByteArray &token)
    {
        const auto it = m_sessions.find(token);
        if (token.isEmpty() || it == m_sessions.end())
            return false;
        if (it->expires < m_clock.elapsed() || it->account != storedAccount(it->user)) {
            m_sessions.erase(it);
            return false;
        }
        return true;
    }

    bool blocked(const QString &peer) const { return m_failures.value(peer).blockedUntil > m_clock.elapsed(); }

    bool signIn(const QString &peer, const QString &user, const QString &password)
    {
        if (WebAccounts::check(user, password)) {
            m_failures.remove(peer);
            return true;
        }
        Failures &failures = m_failures[peer];
        if (++failures.count >= 5) {
            failures.count = 0;
            failures.blockedUntil = m_clock.elapsed() + 60000;
        }
        return false;
    }

    QByteArray newSession(const QString &user, const QByteArray &token)
    {
        for (auto it = m_sessions.begin(); it != m_sessions.end();)
            it = it->expires < m_clock.elapsed() ? m_sessions.erase(it) : std::next(it);
        m_sessions.insert(token, Session{user, storedAccount(user), m_clock.elapsed() + kSessionMs});
        return token;
    }

    // Programs send the password with every request; it is checked once and
    // then remembered under a hash of the header.
    int basicAuth(const Request &request)
    {
        const QByteArray header = request.headers.value("authorization");
        if (!header.toLower().startsWith("basic "))
            return 401;
        const QByteArray token = "basic-" + QCryptographicHash::hash(m_secret + header, QCryptographicHash::Sha256).toHex();
        if (sessionValid(token))
            return 200;
        if (blocked(request.peer))
            return 429;
        const QString text = QString::fromUtf8(QByteArray::fromBase64(header.mid(6)));
        const QString user = text.section(QLatin1Char(':'), 0, 0);
        if (!signIn(request.peer, user, text.section(QLatin1Char(':'), 1)))
            return 401;
        newSession(user, token);
        return 200;
    }

    Reply loginPage(const QString &error = {}, int status = 200)
    {
        return html(QStringLiteral("Sign in"),
                    QStringLiteral("<form class=\"login\" method=\"post\" action=\"/login\"><h1>Sign in</h1>%1"
                                   "<label>User <input name=\"user\" autocomplete=\"username\" autofocus></label>"
                                   "<label>Password <input name=\"password\" type=\"password\" autocomplete=\"current-password\"></label>"
                                   "<button>Sign in</button></form>")
                        .arg(error.isEmpty() ? QString() : QStringLiteral("<p class=\"error\">%1</p>").arg(error)),
                    status, false);
    }

    Reply answer(const Request &request)
    {
        const bool reading = request.method == "GET" || request.method == "HEAD";
        if (!reading && request.method != "POST")
            return plain(405);
        if (request.path == QLatin1String("/style.css")) {
            Reply reply;
            reply.type = "text/css";
            reply.body = kStyle;
            return reply;
        }
        const QByteArray token = cookie(request);
        const bool signedIn = !token.startsWith("basic-") && sessionValid(token);
        if (request.path == QLatin1String("/login")) {
            if (reading)
                return signedIn ? redirect("/") : loginPage();
            if (blocked(request.peer))
                return loginPage(QStringLiteral("Too many attempts. Try again in a minute."), 429);
            const QUrlQuery form(QString::fromUtf8(request.body).replace(QLatin1Char('+'), QStringLiteral("%20")));
            const QString user = form.queryItemValue(QStringLiteral("user"), QUrl::FullyDecoded).trimmed();
            if (!signIn(request.peer, user, form.queryItemValue(QStringLiteral("password"), QUrl::FullyDecoded)))
                return loginPage(QStringLiteral("The user name or password is wrong."), 401);
            Reply reply = redirect("/");
            reply.headers << qMakePair(QByteArray("Set-Cookie"),
                                       "radiova=" + newSession(user, randomBytes(32).toHex()) + "; HttpOnly; SameSite=Strict; Path=/"
                                           + (m_settings.network ? "; Secure" : ""));
            return reply;
        }
        const bool web = request.path == QLatin1String("/dicomweb") || request.path.startsWith(QLatin1String("/dicomweb/"));
        if (!signedIn) {
            const int status = web ? basicAuth(request) : 0;
            if (web && status != 200) {
                Reply reply = plain(status);
                if (status == 401)
                    reply.headers << qMakePair(QByteArray("WWW-Authenticate"), QByteArray("Basic realm=\"Radiova\", charset=\"UTF-8\""));
                return reply;
            }
            if (!web)
                return redirect("/login");
        }
        if (request.path == QLatin1String("/logout")) {
            if (reading)
                return plain(405);
            m_sessions.remove(token);
            return redirect("/login");
        }
        if (!reading)
            return plain(405);
        if (web)
            return dicomWeb(request);
        if (request.path == QLatin1String("/"))
            return studyList(request);
        if (request.path == QLatin1String("/study"))
            return studyPage(request);
        if (request.path == QLatin1String("/view"))
            return viewerPage(request);
        if (request.path == QLatin1String("/image"))
            return image(request);
        if (request.path == QLatin1String("/viewer.js")) {
            Reply reply;
            reply.type = "text/javascript";
            reply.body = kViewer;
            return reply;
        }
        return plain(404);
    }

    static QString value(const Request &request, const char *name)
    {
        return request.query.queryItemValue(QLatin1String(name), QUrl::FullyDecoded);
    }
    static QString link(const QString &path, const QString &key)
    {
        return path + QString::fromLatin1(QUrl::toPercentEncoding(key));
    }
    static QString studyKey(const StudyRecord &record)
    {
        return record.studyInstanceUid.isEmpty() ? record.seriesKey : record.studyInstanceUid;
    }

    const QVector<StudyRecord> &records()
    {
        if (m_recordsRead < 0 || m_clock.elapsed() - m_recordsRead > 3000) {
            DatabaseStore database(QStringLiteral("radiova-web-server"));
            m_records = database.openAt(m_settings.databasePath) ? database.loadSeries() : QVector<StudyRecord>();
            m_recordsRead = m_clock.elapsed();
        }
        return m_records;
    }

    Reply studyList(const Request &request)
    {
        const QString search = value(request, "q").trimmed();
        struct Row { const StudyRecord *first; QStringList modalities; int series = 0; int images = 0; };
        QHash<QString, Row> rows;
        for (const StudyRecord &record : records()) {
            const QString text = record.displayPatient() + QLatin1Char(' ') + record.patientId + QLatin1Char(' ')
                + record.studyDescription + QLatin1Char(' ') + record.accessionNumber;
            if (!search.isEmpty() && !text.contains(search, Qt::CaseInsensitive))
                continue;
            Row &row = rows[studyKey(record)];
            if (!row.series)
                row.first = &record;
            ++row.series;
            row.images += record.imageCount();
            if (!row.modalities.contains(record.modality))
                row.modalities << record.modality;
        }
        QVector<Row> sorted(rows.cbegin(), rows.cend());
        std::sort(sorted.begin(), sorted.end(), [](const Row &a, const Row &b) {
            return a.first->studyDate + a.first->studyTime > b.first->studyDate + b.first->studyTime;
        });
        QString body = QStringLiteral("<form><input name=\"q\" value=\"%1\" placeholder=\"Name, ID or description\"> <button>Search</button></form>"
                                      "<table><tr><th>Patient</th><th>ID</th><th>Study</th><th>Modality</th><th>Date</th><th>Series</th><th>Images</th></tr>")
                           .arg(search.toHtmlEscaped());
        for (const Row &row : std::as_const(sorted)) {
            body += QStringLiteral("<tr><td><a href=\"%1\">%2</a></td><td>%3</td><td>%4</td><td>%5</td><td>%6</td><td>%7</td><td>%8</td></tr>")
                        .arg(link(QStringLiteral("/study?uid="), studyKey(*row.first)), row.first->displayPatient().toHtmlEscaped(),
                             row.first->patientId.toHtmlEscaped(), row.first->studyDescription.toHtmlEscaped(),
                             row.modalities.join(QStringLiteral(", ")).toHtmlEscaped(), row.first->displayDate().toHtmlEscaped(),
                             QString::number(row.series), QString::number(row.images));
        }
        body += QStringLiteral("</table>");
        if (sorted.isEmpty())
            body += QStringLiteral("<p>No studies found.</p>");
        return html(QStringLiteral("Studies"), body);
    }

    Reply studyPage(const Request &request)
    {
        const QString uid = value(request, "uid");
        QString body;
        for (const StudyRecord &record : records()) {
            if (studyKey(record) != uid)
                continue;
            if (body.isEmpty())
                body = QStringLiteral("<h1>%1</h1><p>%2, %3</p><div class=\"series\">")
                           .arg(record.displayPatient().toHtmlEscaped(), record.studyDescription.toHtmlEscaped(), record.displayDate().toHtmlEscaped());
            if (record.rows <= 0) { // a report or PDF, not images
                body += QStringLiteral("<a href=\"%1\">%2<br>%3</a>")
                            .arg(link(QStringLiteral("/view?series="), record.seriesKey), record.modality.toHtmlEscaped(),
                                 record.seriesDescription.isEmpty() ? QStringLiteral("Document") : record.seriesDescription.toHtmlEscaped());
                continue;
            }
            body += QStringLiteral("<a href=\"%1\"><img loading=\"lazy\" alt=\"\" src=\"%2\"><br>%3 %4<br>%5 images</a>")
                        .arg(link(QStringLiteral("/view?series="), record.seriesKey), link(QStringLiteral("/image?size=200&amp;series="), record.seriesKey),
                             record.modality.toHtmlEscaped(), record.seriesDescription.toHtmlEscaped(), QString::number(record.imageCount()));
        }
        return body.isEmpty() ? plain(404) : html(QStringLiteral("Study"), body + QStringLiteral("</div>"));
    }

    // Opens a series, keeping the last few ready for scrolling.
    std::shared_ptr<DicomImageReader> reader(const QString &seriesKey)
    {
        for (qsizetype i = 0; i < m_readers.size(); ++i) {
            if (m_readers[i].first == seriesKey) {
                m_readers.move(i, 0);
                return m_readers.first().second;
            }
        }
        for (const StudyRecord &record : records()) {
            if (record.seriesKey != seriesKey)
                continue;
            auto one = std::make_shared<DicomImageReader>();
            if (!one->loadSeries(record.filePaths))
                return {};
            m_readers.prepend(qMakePair(seriesKey, one));
            while (m_readers.size() > 3)
                m_readers.removeLast();
            return one;
        }
        return {};
    }

    static Reply document(const StudyRecord &record, const QString &back)
    {
        const QString path = record.filePaths.value(0);
        if (DicomDocument::kindOf(path) == DicomDocument::Kind::Pdf) {
            Reply reply;
            reply.type = "application/pdf";
            reply.body = DicomDocument::pdf(path);
            return reply.body.isEmpty() ? plain(404) : reply;
        }
        QString report = DicomDocument::reportHtml(path);
        if (report.isEmpty())
            return plain(404);
        // Keep what is inside the body of the report's own page.
        const qsizetype open = report.indexOf(QLatin1String("<body"));
        const qsizetype start = open < 0 ? 0 : report.indexOf(QLatin1Char('>'), open) + 1;
        const qsizetype end = report.lastIndexOf(QLatin1String("</body>"));
        report = report.mid(start, end < start ? -1 : end - start);
        return html(record.displayPatient(), QStringLiteral("<p><a href=\"") + back + QStringLiteral("\">Back to study</a></p>") + report);
    }

    Reply viewerPage(const Request &request)
    {
        const QString key = value(request, "series");
        for (const StudyRecord &record : records()) {
            if (record.seriesKey == key && record.rows <= 0)
                return document(record, link(QStringLiteral("/study?uid="), studyKey(record)));
        }
        const auto images = reader(key);
        if (!images)
            return plain(404);
        QString back, title;
        for (const StudyRecord &record : records()) {
            if (record.seriesKey == key) {
                back = link(QStringLiteral("/study?uid="), studyKey(record));
                title = record.displayPatient() + QStringLiteral(", ") + record.seriesDescription;
            }
        }
        return html(title, QStringLiteral("<p><a href=\"%1\">Back to study</a> &nbsp; %2</p>"
                                          "<img id=\"picture\" alt=\"\" draggable=\"false\" data-series=\"%3\" data-center=\"%4\" data-width=\"%5\">"
                                          "<input id=\"slice\" type=\"range\" min=\"0\" max=\"%6\" value=\"0\"><p id=\"info\"></p><script src=\"/viewer.js\"></script>")
                               .arg(back, title.toHtmlEscaped(), key.toHtmlEscaped(), QString::number(images->defaultWindowCenter()),
                                    QString::number(images->defaultWindowWidth()), QString::number(images->frameCount() - 1)));
    }

    static Reply png(const QImage &image)
    {
        if (image.isNull())
            return plain(404);
        Reply reply;
        reply.type = "image/png";
        QBuffer buffer(&reply.body);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG", 80);
        return reply;
    }

    Reply image(const Request &request)
    {
        const auto images = reader(value(request, "series"));
        if (!images)
            return plain(404);
        const int size = value(request, "size").toInt();
        bool okIndex = false, okCenter = false, okWidth = false;
        int index = value(request, "index").toInt(&okIndex);
        double center = value(request, "center").toDouble(&okCenter);
        double width = value(request, "width").toDouble(&okWidth);
        if (!okIndex)
            index = images->frameCount() / 2;
        if (!okCenter || !okWidth || !(width > 0.0)) {
            center = images->defaultWindowCenter();
            width = images->defaultWindowWidth();
        }
        QImage picture = images->frameAt(index, center, width);
        if (size > 0 && !picture.isNull())
            picture = picture.scaled(std::min(size, 1024), std::min(size, 1024), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        return png(picture);
    }

    // /dicomweb/studies[/{study}[/series[/{series}[/instances[/{instance}]]]]]
    // An address ending in a word is a search; one ending in a UID fetches files.
    Reply dicomWeb(const Request &request)
    {
        QStringList path = request.path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        path.removeFirst();
        const QStringList words{QStringLiteral("studies"), QStringLiteral("series"), QStringLiteral("instances")};
        const DcmTagKey keys[] = {DCM_StudyInstanceUID, DCM_SeriesInstanceUID, DCM_SOPInstanceUID};
        if (path.isEmpty() || path.size() > 6)
            return plain(404);
        DcmDataset query;
        for (int i = 0; i < path.size(); ++i) {
            if (i % 2 == 0 && path[i] != words[i / 2])
                return plain(404);
            if (i % 2 == 1) {
                for (const QChar c : path[i]) {
                    if (!c.isDigit() && c != QLatin1Char('.'))
                        return plain(400);
                }
                query.putAndInsertString(keys[i / 2], path[i].toLatin1().constData());
            }
        }
        const char *levels[] = {"STUDY", "SERIES", "IMAGE"};
        query.putAndInsertString(DCM_QueryRetrieveLevel, levels[(path.size() - 1) / 2]);
        const DicomQueryServer database(m_settings.databasePath, QStringLiteral("RADIOVA"));
        return path.size() % 2 ? search(request, query, (int(path.size()) - 1) / 2, database) : files(query, database);
    }

    static Reply files(DcmDataset &query, const DicomQueryServer &database)
    {
        const QStringList found = database.files(query);
        if (found.isEmpty())
            return plain(404);
        const QByteArray boundary = "radiova-" + randomBytes(12).toHex();
        Reply reply;
        reply.type = "multipart/related; type=\"application/dicom\"; boundary=" + boundary;
        QByteArray before;
        for (const QString &file : found) {
            reply.parts << Part{before + "--" + boundary + "\r\nContent-Type: application/dicom\r\n\r\n", file};
            before = "\r\n";
        }
        reply.parts << Part{"\r\n--" + boundary + "--\r\n", {}};
        return reply;
    }

    static Reply search(const Request &request, DcmDataset &query, int level, const DicomQueryServer &database)
    {
        const auto want = [&query](std::initializer_list<DcmTagKey> tags) {
            for (const DcmTagKey &tag : tags) {
                if (!query.tagExists(tag))
                    query.insertEmptyElement(tag);
            }
        };
        want({DCM_StudyDate, DCM_StudyTime, DCM_AccessionNumber, DCM_ModalitiesInStudy, DCM_ReferringPhysicianName, DCM_PatientName,
              DCM_PatientID, DCM_PatientBirthDate, DCM_StudyID, DCM_StudyDescription});
        if (level == 0)
            want({DCM_NumberOfStudyRelatedSeries, DCM_NumberOfStudyRelatedInstances});
        if (level >= 1)
            want({DCM_Modality, DCM_SeriesNumber, DCM_SeriesDescription, DCM_NumberOfSeriesRelatedInstances});
        if (level == 2)
            want({DCM_SOPClassUID, DCM_InstanceNumber});
        qsizetype limit = 1000, offset = 0;
        for (const auto &[name, raw] : request.query.queryItems(QUrl::FullyDecoded)) {
            if (name == QLatin1String("limit"))
                limit = std::clamp<qsizetype>(raw.toLongLong(), 0, 10000);
            else if (name == QLatin1String("offset"))
                offset = std::max<qsizetype>(0, raw.toLongLong());
            else if (name != QLatin1String("includefield") && name != QLatin1String("fuzzymatching")) {
                DcmTag tag;
                bool hex = false;
                const uint number = name.size() == 8 ? name.toUInt(&hex, 16) : 0;
                if (hex)
                    tag = DcmTag(Uint16(number >> 16), Uint16(number & 0xffff));
                else if (DcmTag::findTagFromName(name.toLatin1().constData(), tag).bad())
                    return plain(400);
                query.putAndInsertString(tag, raw.toUtf8().constData());
            }
        }
        const auto found = database.find(query);
        std::ostringstream out;
        out << '[';
        for (size_t i = size_t(offset); i < found.size() && qsizetype(i) < offset + limit; ++i) {
            if (i > size_t(offset))
                out << ',';
            DcmJsonFormatCompact format;
            found[i]->remove(DCM_QueryRetrieveLevel);
            // A bare dataset is written without the braces around it.
            out << '{';
            found[i]->writeJson(out, format);
            out << '}';
        }
        out << ']';
        Reply reply;
        reply.type = "application/dicom+json";
        reply.body = QByteArray::fromStdString(out.str());
        return reply;
    }

    Settings m_settings;
    QTcpServer *m_server = nullptr;
    QElapsedTimer m_clock;
    const QByteArray m_secret = randomBytes(32);
    QHash<QByteArray, Session> m_sessions;
    QHash<QString, Failures> m_failures;
    QVector<StudyRecord> m_records;
    qint64 m_recordsRead = -1;
    QList<QPair<QString, std::shared_ptr<DicomImageReader>>> m_readers;
};

WebServer::WebServer(QObject *parent) : QObject(parent) {}

WebServer::~WebServer()
{
    stop();
}

bool WebServer::start(const Settings &settings, QString *errorMessage)
{
    stop();
    if (WebAccounts::users().isEmpty()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("Add a user first; the web server does not open without one.");
        return false;
    }
    m_thread = new QThread(this);
    m_worker = new Worker(settings);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread->start();
    QString error;
    QMetaObject::invokeMethod(m_worker, [this, &error]() { error = m_worker->listen(&m_port); }, Qt::BlockingQueuedConnection);
    m_running = error.isEmpty();
    if (!m_running) {
        stop();
        if (errorMessage)
            *errorMessage = error;
    }
    return m_running;
}

void WebServer::stop()
{
    m_running = false;
    if (!m_thread)
        return;
    m_thread->quit();
    m_thread->wait();
    delete m_thread;
    m_thread = nullptr;
    m_worker = nullptr;
}

QStringList WebServer::addresses(quint16 port, bool network)
{
    if (!network)
        return {QStringLiteral("http://127.0.0.1:%1/").arg(port)};
    QStringList list;
    for (const QHostAddress &address : QNetworkInterface::allAddresses()) {
        if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback())
            list << QStringLiteral("https://%1:%2/").arg(address.toString()).arg(port);
    }
    return list;
}
