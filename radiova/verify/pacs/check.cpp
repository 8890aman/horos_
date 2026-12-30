// Radiova against a PACS written by someone else (Orthanc). See run.sh.
#include "../../tests/TestDicom.h"

#include "core/DicomNetworkClient.h"
#include "core/DicomScanner.h"
#include "net/DicomListener.h"
#include "net/DicomRetrieve.h"
#include "net/DicomSender.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QMap>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

#include <cstdio>

static int failures = 0;

static void check(const char *what, bool ok, const QString &detail = {})
{
    std::printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.isEmpty() ? "" : ": ", qPrintable(detail));
    std::fflush(stdout);
    failures += !ok;
}

// Every image by its UID with a fingerprint of its pixels.
static QMap<QString, QByteArray> pixels(const QString &folder)
{
    QMap<QString, QByteArray> found;
    QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        DcmFileFormat file;
        if (file.loadFile(it.next().toUtf8().constData()).bad())
            continue;
        OFString uid;
        const Uint16 *words = nullptr;
        unsigned long count = 0;
        file.getDataset()->chooseRepresentation(EXS_LittleEndianExplicit, nullptr);
        file.getDataset()->findAndGetOFString(DCM_SOPInstanceUID, uid);
        file.getDataset()->findAndGetUint16Array(DCM_PixelData, words, &count);
        found[QString::fromLatin1(uid.c_str())] =
            QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(words), qsizetype(count) * 2), QCryptographicHash::Sha1);
    }
    return found;
}

static void run(DicomNode node, const QString &scan, const QString &work, int listenPort, const DicomNode &security)
{
    QString error;
    check("echo", DicomNetworkClient::echo(node, &error), error);

    const auto original = pixels(scan);
    const auto records = DicomScanner::scanPaths({scan});
    if (records.isEmpty()) {
        check("scan has images", false);
        return;
    }
    const StudyRecord &record = records.first();
    QStringList files;
    for (const StudyRecord &series : records)
        files << series.filePaths;

    QElapsedTimer clock;
    clock.start();
    int sent = 0;
    for (const DicomSendResult &result : DicomSender::sendFiles(node, files, {}, nullptr, &error))
        sent += result.success;
    check("send", sent == files.size(), QStringLiteral("%1 of %2 images in %3 s %4").arg(sent).arg(files.size()).arg(clock.elapsed() / 1000.0).arg(error));

    TestImage accented;
    accented.patientId = QStringLiteral("ACCENT1");
    accented.study = QStringLiteral("1.2.826.0.1.3680043.9.7777.88");
    accented.series = accented.study + QStringLiteral(".1");
    const QString named = work + QStringLiteral("/named.dcm");
    accented.write(named);
    DcmFileFormat file;
    file.loadFile(named.toUtf8().constData());
    file.getDataset()->putAndInsertString(DCM_SpecificCharacterSet, "ISO_IR 100");
    file.getDataset()->putAndInsertString(DCM_PatientName, "M\xfcller^Zo\xeb");
    file.saveFile(named.toUtf8().constData(), EXS_LittleEndianExplicit);
    DicomSender::sendFiles(node, {named}, {}, nullptr, &error);

    const auto search = [&](const char *what, const StudyQueryFilter &filter, const QString &uid, const QString &name = {}) {
        QVector<RemoteStudy> studies;
        error.clear();
        const bool answered = DicomNetworkClient::findStudies(node, filter, studies, &error);
        const auto hit = std::find_if(studies.cbegin(), studies.cend(), [&](const RemoteStudy &study) { return study.studyInstanceUid == uid; });
        const bool found = answered && hit != studies.cend();
        check(what, found && (name.isEmpty() || hit->patientName == name),
              found ? hit->patientName : QStringLiteral("%1 studies %2").arg(studies.size()).arg(error));
    };
    StudyQueryFilter filter;
    search("search everything", filter, record.studyInstanceUid);
    filter.patientId = record.patientId;
    search("search by ID", filter, record.studyInstanceUid);
    filter = {};
    filter.studyDate = record.studyDate;
    search("search by date", filter, record.studyInstanceUid);
    filter = {};
    filter.modality = record.modality;
    search("search by modality", filter, record.studyInstanceUid);
    filter = {};
    filter.patientId = QStringLiteral("ACCENT1");
    search("accented name comes back", filter, accented.study, QStringLiteral("Müller Zoë"));
    filter = {};
    filter.patientName = QStringLiteral("Müller*");
    search("search by accented name", filter, accented.study);
    filter = {};
    filter.patientId = QStringLiteral("NOBODY-HAS-THIS");
    QVector<RemoteStudy> none;
    check("search without a match", DicomNetworkClient::findStudies(node, filter, none, &error) && none.isEmpty(), error);

    bool ok = false;
    QVector<RemoteSeries> series;
    ok = DicomNetworkClient::findSeries(node, record.studyInstanceUid, series, &error);
    check("list series", ok && series.size() == records.size(),
          QStringLiteral("%1 %2").arg(series.size()).arg(error));
    QVector<RemoteInstance> images;
    ok = DicomNetworkClient::findInstances(node, record.studyInstanceUid, record.seriesInstanceUid, images, &error);
    check("list images", ok && images.size() == record.imageCount(), QStringLiteral("%1 %2").arg(images.size()).arg(error));

    const RetrieveTarget study(record.studyInstanceUid);
    const RetrieveTarget two(record.studyInstanceUid, record.seriesInstanceUid,
                             images.size() < 2 ? QStringList() : QStringList{images[0].sopInstanceUid, images[1].sopInstanceUid});
    QDir().mkpath(work + QStringLiteral("/get"));
    QDir().mkpath(work + QStringLiteral("/two"));
    error.clear();
    ok = DicomRetrieve::getStudy(node, study, work + QStringLiteral("/get"), &error);
    check("C-GET study, pixels unchanged", ok && pixels(work + QStringLiteral("/get")) == original, error);
    ok = DicomRetrieve::getStudy(node, two, work + QStringLiteral("/two"), &error);
    check("C-GET two images", ok && pixels(work + QStringLiteral("/two")).size() == 2, error);

    // The PACS sends to Radiova's own listener, as a hospital's does.
    DicomListener listener;
    DicomListener::Settings settings = DicomListener::defaultSettings();
    settings.port = listenPort;
    settings.inboxDir = work + QStringLiteral("/inbox");
    if (node.tls) {
        settings.port = listenPort + 1;
        settings.tls = true;
        settings.tlsPort = listenPort;
        settings.security = security;
    }
    error.clear();
    check("listener starts", listener.start(settings, &error), error);
    ok = DicomRetrieve::moveStudyToAe(node, study, settings.aeTitle, &error, listenPort);
    QThread::msleep(500);
    check("C-MOVE study, pixels unchanged", ok && pixels(settings.inboxDir) == original,
          QStringLiteral("%1 images %2").arg(pixels(settings.inboxDir).size()).arg(error));
    error.clear();
    check("C-MOVE to an unknown name is refused", !DicomRetrieve::moveStudyToAe(node, study, QStringLiteral("NOBODY"), &error, listenPort) && !error.isEmpty(), error);
    listener.stop();
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(QStringLiteral("RadiovaTests"));
    QCoreApplication::setApplicationName(QStringLiteral("PacsCheck"));
    QSettings().clear();
    const QStringList arguments = app.arguments();
    if (arguments.size() < 5) {
        std::puts("usage: pacs-check <pacs port> <listen port> <scan folder> <work folder> [certificate.pem trusted.pem]");
        return 2;
    }
    DicomNode node;
    node.host = QStringLiteral("127.0.0.1");
    node.port = arguments[1].toInt();
    node.calledAeTitle = QStringLiteral("ORTHANC");
    DicomNode security;
    if (arguments.size() > 6) {
        security.tls = true;
        security.tlsCertificate = arguments[5];
        security.tlsTrusted = arguments[6];
        security.tlsVerify = 2;
        node.tls = true;
        node.tlsCertificate = security.tlsCertificate;
        node.tlsTrusted = security.tlsTrusted;
        node.tlsVerify = 2;
    }
    run(node, arguments[3], arguments[4], arguments[2].toInt(), security);
    std::printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
