#include "TestDicom.h"

#include <dcmtk/dcmsr/dsrdoc.h>

#include "core/DatabaseStore.h"
#include "core/DicomNetworkClient.h"
#include "core/DicomScanner.h"
#include "net/DicomListener.h"
#include "net/DicomRetrieve.h"
#include "net/WebServer.h"

#include <QDirIterator>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSettings>
#include <QSslError>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QtTest>

namespace
{
const QString kStudy = QStringLiteral("1.2.826.0.1.3680043.9.7777.1");
const QString kPassword = QStringLiteral("correct horse 1");

quint16 freePort()
{
    QTcpServer server;
    server.listen(QHostAddress::LocalHost);
    return server.serverPort();
}

int dicomFiles(const QString &folder)
{
    int count = 0;
    QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext())
        count += DcmFileFormat().loadFile(it.next().toUtf8().constData()).good();
    return count;
}
}

const char kReportStudy[] = "1.2.826.0.1.3680043.9.7777.70";
const char kReportSeries[] = "1.2.826.0.1.3680043.9.7777.70.1";

// Query, retrieve and the web server against a real Radiova listener.
class NetworkTests : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;
    DicomListener m_listener;
    DicomNode m_node;
    WebServer m_web;
    QString m_base;
    QNetworkAccessManager m_browser;

    QString series(int number) const { return kStudy + QStringLiteral(".%1").arg(number); }
    QString output(const char *name) const { return m_dir.filePath(QLatin1String(name)); }

    QNetworkReply *request(const QString &path, const QByteArray &post = {}, const QByteArray &authorization = {}, bool withCookie = true)
    {
        QNetworkRequest request(QUrl(m_base + path));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        if (!withCookie)
            request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        if (!authorization.isEmpty())
            request.setRawHeader("Authorization", "Basic " + authorization.toBase64());
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
        QNetworkReply *reply = post.isEmpty() ? m_browser.get(request) : m_browser.post(request, post);
        reply->setParent(this);
        connect(reply, &QNetworkReply::sslErrors, reply, qOverload<>(&QNetworkReply::ignoreSslErrors));
        QSignalSpy done(reply, &QNetworkReply::finished);
        if (!reply->isFinished())
            done.wait(20000);
        return reply;
    }
    static int status(QNetworkReply *reply) { return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(); }
    static QByteArray login(const QString &password)
    {
        return "user=aman&password=" + QUrl::toPercentEncoding(password);
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("RadiovaTests"));
        QCoreApplication::setApplicationName(QStringLiteral("NetworkTests"));
        QSettings().clear();

        QDir().mkpath(output("in"));
        TestImage image;
        for (int number = 1; number <= 3; ++number) {
            image.series = series(number);
            image.seriesNumber = number;
            image.description = QStringLiteral("Series <%1>").arg(number);
            image.value = [](double x, double, double) { return x * 10; };
            for (int i = 1; i <= 4; ++i) {
                image.instance = i;
                image.position[2] = i;
                QVERIFY(image.write(output("in") + QStringLiteral("/%1-%2.dcm").arg(number).arg(i)));
            }
        }
        {
            DSRDocument report(DSRTypes::DT_BasicTextSR);
            DSRDocumentTree &tree = report.getTree();
            tree.addContentItem(DSRTypes::RT_isRoot, DSRTypes::VT_Container);
            tree.getCurrentContentItem().setConceptName(DSRCodedEntryValue("121111", "DCM", "Summary"));
            tree.addContentItem(DSRTypes::RT_contains, DSRTypes::VT_Text, DSRTypes::AM_belowCurrent);
            tree.getCurrentContentItem().setConceptName(DSRCodedEntryValue("121071", "DCM", "Finding"));
            tree.getCurrentContentItem().setStringValue("All clear <script>alert(1)</script>");
            DcmFileFormat file;
            QVERIFY(report.write(*file.getDataset()).good());
            file.getDataset()->putAndInsertString(DCM_StudyInstanceUID, kReportStudy);
            file.getDataset()->putAndInsertString(DCM_SeriesInstanceUID, kReportSeries);
            file.getDataset()->putAndInsertString(DCM_PatientName, "TEST^REPORT");
            QVERIFY(file.saveFile((output("in") + QStringLiteral("/report.dcm")).toLocal8Bit().constData(), EXS_LittleEndianExplicit).good());
        }
        const QString database = output("radiova.sqlite");
        {
            DatabaseStore store(QStringLiteral("setup"));
            QVERIFY(store.openAt(database));
            QVERIFY(store.saveSeries(DicomScanner::scanPaths({output("in")})));
        }
        DicomListener::Settings settings = DicomListener::defaultSettings();
        settings.port = freePort();
        settings.inboxDir = output("inbox");
        settings.cfind = settings.cget = true;
        m_listener.setDatabasePath(database);
        QString error;
        QVERIFY2(m_listener.start(settings, &error), qPrintable(error));
        m_node.host = QStringLiteral("127.0.0.1");
        m_node.port = settings.port;
        m_node.callingAeTitle = QStringLiteral("TESTER");
        m_node.calledAeTitle = settings.aeTitle;

        WebServer::Settings web;
        web.port = 0;
        web.databasePath = database;
        QVERIFY(!m_web.start(web)); // never open without an account
        QVERIFY(!WebAccounts::setPassword(QStringLiteral("aman"), QStringLiteral("short")));
        QVERIFY(WebAccounts::setPassword(QStringLiteral("aman"), kPassword));
        QVERIFY2(m_web.start(web, &error), qPrintable(error));
        m_base = QStringLiteral("http://127.0.0.1:%1").arg(m_web.port());
    }

    void cleanupTestCase()
    {
        m_web.stop();
        m_listener.stop();
        QSettings().clear();
    }

    void queryDownToImages()
    {
        QString error;
        QVector<RemoteStudy> studies;
        QVERIFY2(DicomNetworkClient::findStudies(m_node, {}, studies, &error), qPrintable(error));
        QCOMPARE(studies.size(), 2); // the images and the report
        StudyQueryFilter filter;
        filter.patientId = QStringLiteral("T-1");
        studies.clear();
        QVERIFY2(DicomNetworkClient::findStudies(m_node, filter, studies, &error), qPrintable(error));
        QCOMPARE(studies.size(), 1);
        QVector<RemoteSeries> found;
        QVERIFY2(DicomNetworkClient::findSeries(m_node, kStudy, found, &error), qPrintable(error));
        QCOMPARE(found.size(), 3);
        QCOMPARE(found[1].seriesInstanceUid, series(2));
        QCOMPARE(found[1].description, QStringLiteral("Series <2>"));
        QCOMPARE(found[1].instanceCount, QStringLiteral("4"));
        QVector<RemoteInstance> images;
        QVERIFY2(DicomNetworkClient::findInstances(m_node, kStudy, series(2), images, &error), qPrintable(error));
        QCOMPARE(images.size(), 4);
        QCOMPARE(images[2].instanceNumber, QStringLiteral("3"));
    }

    void getOneSeriesOrOneImage()
    {
        QString error;
        QVERIFY2(DicomRetrieve::getStudy(m_node, RetrieveTarget(kStudy), output("whole"), &error), qPrintable(error));
        QCOMPARE(dicomFiles(output("whole")), 12);
        QVERIFY2(DicomRetrieve::getStudy(m_node, RetrieveTarget(kStudy, series(2)), output("series"), &error), qPrintable(error));
        QCOMPARE(dicomFiles(output("series")), 4);
        QVERIFY2(DicomRetrieve::getStudy(m_node, RetrieveTarget(kStudy, series(2), {series(2) + QStringLiteral(".1"), series(2) + QStringLiteral(".3")}),
                                         output("images"), &error), qPrintable(error));
        QCOMPARE(dicomFiles(output("images")), 2);
        // Without its series an image request is refused, not widened.
        QVERIFY(!DicomRetrieve::getStudy(m_node, RetrieveTarget(kStudy, {}, {QStringLiteral("1.2")}), output("none"), &error));
        QCOMPARE(dicomFiles(output("none")), 0);
    }

    void webNeedsASignIn()
    {
        for (const char *path : {"/", "/study?uid=1", "/view?series=1", "/image?series=1", "/viewer.js"}) {
            QNetworkReply *reply = request(QLatin1String(path));
            QCOMPARE(status(reply), 303);
            QCOMPARE(reply->rawHeader("Location"), QByteArray("/login"));
        }
        QCOMPARE(status(request(QStringLiteral("/dicomweb/studies"))), 401);
        QCOMPARE(status(request(QStringLiteral("/login"), login(QStringLiteral("wrong password")))), 401);
        QNetworkReply *reply = request(QStringLiteral("/login"), login(kPassword));
        QCOMPARE(status(reply), 303);
        QVERIFY(reply->rawHeader("Set-Cookie").contains("HttpOnly; SameSite=Strict"));
    }

    void webShowsStudiesAndImages()
    {
        QByteArray body = request(QStringLiteral("/"))->readAll();
        QVERIFY(body.contains("TEST FUSION"));
        QVERIFY(!request(QStringLiteral("/?q=nobody"))->readAll().contains("TEST FUSION"));
        body = request(QStringLiteral("/study?uid=") + kStudy)->readAll();
        QVERIFY(body.contains("Series &lt;2&gt;"));
        QVERIFY(!body.contains("Series <2>"));
        QCOMPARE(status(request(QStringLiteral("/view?series=") + series(1))), 200);
        QNetworkReply *reply = request(QStringLiteral("/image?index=1&center=80&width=160&series=") + series(1));
        const QImage image = QImage::fromData(reply->readAll(), "PNG");
        QCOMPARE(image.size(), QSize(16, 16));
        QVERIFY(qGray(image.pixel(15, 3)) > qGray(image.pixel(2, 3)) + 100);
        QCOMPARE(status(request(QStringLiteral("/image?series=../../etc/passwd"))), 404);
        QCOMPARE(status(request(QStringLiteral("/image?index=99&series=") + series(1))), 404);
    }

    void webShowsReports()
    {
        const QByteArray study = request(QStringLiteral("/study?uid=") + QLatin1String(kReportStudy))->readAll();
        QVERIFY(study.contains(kReportSeries));
        QVERIFY(!study.contains("/image?"));
        QNetworkReply *reply = request(QStringLiteral("/view?series=") + QLatin1String(kReportSeries));
        QCOMPARE(status(reply), 200);
        const QByteArray body = reply->readAll();
        QVERIFY(body.contains("All clear"));
        QVERIFY(!body.contains("<script>alert"));
    }

    void dicomWebFindsAndSendsFiles()
    {
        const QByteArray who = "aman:" + kPassword.toUtf8();
        const auto list = [&](const QString &path) {
            return QJsonDocument::fromJson(request(QStringLiteral("/dicomweb/") + path, {}, who, false)->readAll()).array();
        };
        QCOMPARE(list(QStringLiteral("studies?PatientID=T-1")).size(), 1);
        QCOMPARE(list(QStringLiteral("studies?00100020=other")).size(), 0);
        QCOMPARE(list(QStringLiteral("studies/%1/series?limit=2").arg(kStudy)).size(), 2);
        const QJsonArray images = list(QStringLiteral("studies/%1/series/%2/instances").arg(kStudy, series(3)));
        QCOMPARE(images.size(), 4);
        QVERIFY(images[0].toObject().contains(QStringLiteral("00080018")));

        // Radiova's own WADO client against Radiova's own server.
        PacsNode node;
        node.host = QStringLiteral("127.0.0.1");
        node.wadoPort = m_web.port();
        node.wadoHttps = false;
        node.wadoPath = QStringLiteral("dicomweb");
        node.wadoUsername = QStringLiteral("aman");
        node.wadoPassword = kPassword;
        QString error;
        QVERIFY2(DicomRetrieve::retrieveWado(node, RetrieveTarget(kStudy), output("w1"), &error), qPrintable(error));
        QCOMPARE(dicomFiles(output("w1")), 12);
        QVERIFY2(DicomRetrieve::retrieveWado(node, RetrieveTarget(kStudy, series(1)), output("w2"), &error), qPrintable(error));
        QCOMPARE(dicomFiles(output("w2")), 4);
        QVERIFY2(DicomRetrieve::retrieveWado(node, RetrieveTarget(kStudy, series(1), {series(1) + QStringLiteral(".1"), series(1) + QStringLiteral(".2")}),
                                             output("w3"), &error), qPrintable(error));
        QCOMPARE(dicomFiles(output("w3")), 2);
        QCOMPARE(status(request(QStringLiteral("/dicomweb/studies/*"), {}, who, false)), 400);
        QCOMPARE(status(request(QStringLiteral("/dicomweb/studies/9.9"), {}, who, false)), 404);
    }

    void removedUsersAreSignedOut()
    {
        QCOMPARE(status(request(QStringLiteral("/"))), 200);
        QVERIFY(WebAccounts::setPassword(QStringLiteral("aman"), QStringLiteral("another password")));
        QCOMPARE(status(request(QStringLiteral("/"))), 303);
        QCOMPARE(status(request(QStringLiteral("/login"), login(kPassword))), 401);
    }

    void networkModeIsEncryptedAndGuessingIsSlowed()
    {
        WebServer::Settings web;
        web.port = 0;
        web.network = true;
        web.databasePath = output("radiova.sqlite");
        QString error;
        QVERIFY2(m_web.start(web, &error), qPrintable(error));
        m_base = QStringLiteral("http://127.0.0.1:%1").arg(m_web.port());
        QVERIFY(request(QStringLiteral("/login"))->error() != QNetworkReply::NoError); // no plain HTTP
        m_base.replace(QStringLiteral("http:"), QStringLiteral("https:"));
        QNetworkReply *reply = request(QStringLiteral("/login"), login(QStringLiteral("another password")));
        QCOMPARE(status(reply), 303);
        QVERIFY(reply->rawHeader("Set-Cookie").contains("Secure"));
        for (int i = 0; i < 5; ++i)
            QCOMPARE(status(request(QStringLiteral("/login"), login(QStringLiteral("guess")))), 401);
        QCOMPARE(status(request(QStringLiteral("/login"), login(QStringLiteral("another password")))), 429);
    }
};

QTEST_GUILESS_MAIN(NetworkTests)
#include "NetworkTests.moc"
