#include "EmailSender.h"

#include "BatchExporter.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUrl>
#include <QUrlQuery>

namespace
{

quint32 crc32OfFile(const QString &path, QByteArray *data)
{
    static quint32 table[256];
    static bool init = false;
    if (!init) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    *data = f.readAll();
    quint32 crc = 0xFFFFFFFFu;
    for (char ch : *data)
        crc = table[(crc ^ static_cast<unsigned char>(ch)) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

class ZipSink
{
public:
    void u16(quint16 v) { bytes.append(char(v)).append(char(v >> 8)); }
    void u32(quint32 v) { bytes.append(char(v)).append(char(v >> 8)).append(char(v >> 16)).append(char(v >> 24)); }
    QByteArray bytes;
};

void dosTime(const QDateTime &dt, quint16 &time, quint16 &date)
{
    const QTime t = dt.time();
    const QDate d = dt.date();
    time = static_cast<quint16>((t.hour() << 11) | (t.minute() << 5) | (t.second() / 2));
    date = static_cast<quint16>(((d.year() - 1980) << 9) | (d.month() << 5) | d.day());
}

} // namespace

EmailSender::EmailSender(QObject *parent)
    : QObject(parent)
{
}

QString EmailSender::zipDirectory(const QString &dirPath, const QString &zipPath)
{
    QStringList entries;
    QDirIterator it(dirPath, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext())
        entries << it.next();
    if (entries.isEmpty())
        return QStringLiteral("Nothing to zip in %1").arg(dirPath);

    QFile out(zipPath);
    if (!out.open(QIODevice::WriteOnly))
        return QStringLiteral("Could not create %1").arg(zipPath);

    const QDir root(dirPath);
    QByteArray central;
    quint32 count = 0;

    for (const QString &path : entries) {
        QByteArray payload;
        const quint32 crc = crc32OfFile(path, &payload);
        const QByteArray name = root.relativeFilePath(path).toUtf8();
        quint16 dostime = 0, dosdate = 0;
        dosTime(QFileInfo(path).lastModified(), dostime, dosdate);

        ZipSink hdr;
        hdr.u32(0x04034b50); hdr.u16(20); hdr.u16(0); hdr.u16(0); // sig, ver, flags, method=stored
        hdr.u16(dostime); hdr.u16(dosdate);
        hdr.u32(crc); hdr.u32(static_cast<quint32>(payload.size())); hdr.u32(static_cast<quint32>(payload.size()));
        hdr.u16(static_cast<quint16>(name.size())); hdr.u16(0);
        const quint32 offset = static_cast<quint32>(out.pos());
        out.write(hdr.bytes);
        out.write(name);
        out.write(payload);

        ZipSink cen;
        cen.u32(0x02014b50); cen.u16(20); cen.u16(20); cen.u16(0); cen.u16(0);
        cen.u16(dostime); cen.u16(dosdate);
        cen.u32(crc); cen.u32(static_cast<quint32>(payload.size())); cen.u32(static_cast<quint32>(payload.size()));
        cen.u16(static_cast<quint16>(name.size())); cen.u16(0); cen.u16(0); cen.u16(0);
        cen.u16(0); cen.u32(0); cen.u32(offset);
        cen.bytes.append(name);
        central.append(cen.bytes);
        ++count;
    }

    const quint32 cdOffset = static_cast<quint32>(out.pos());
    out.write(central);
    ZipSink end;
    end.u32(0x06054b50); end.u16(0); end.u16(0); end.u16(count); end.u16(count);
    end.u32(static_cast<quint32>(central.size())); end.u32(cdOffset); end.u16(0);
    out.write(end.bytes);
    out.close();
    if (out.error() != QFile::NoError)
        return QStringLiteral("Write error in %1").arg(zipPath);
    return {};
}

QString EmailSender::packageAndCompose(const QVector<StudyRecord> &records,
                                       const QString &subject, const QString &body,
                                       const ProgressCallback &progressCb,
                                       QString *error)
{
    auto fail = [this, error](const QString &message) {
        if (error)
            *error = message;
        emit failed(message);
        return QString();
    };

    if (records.isEmpty())
        return fail(QStringLiteral("No study selected for e-mail export."));

    // Persistent temp folder (left on disk so the user can attach the ZIP).
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss"));
    const QString dirPath = QDir::temp().filePath(QStringLiteral("radiova-email-%1").arg(stamp));
    if (!QDir().mkpath(dirPath))
        return fail(QStringLiteral("Could not create temp folder %1").arg(dirPath));

    BatchExporter exporter(this);
    int index = 0;
    for (const StudyRecord &record : records) {
        const QString sub = dirPath + QStringLiteral("/series%1").arg(++index, 2, 10, QLatin1Char('0'));
        QString err = exporter.exportImages(record, BatchExporter::ImageFormat::Jpeg, sub, progressCb);
        if (!err.isEmpty())
            return fail(err);
    }

    const QString zipPath = dirPath + QStringLiteral("/radiova-images-%1.zip").arg(stamp);
    const QString zipError = zipDirectory(dirPath, zipPath);
    if (!zipError.isEmpty())
        return fail(zipError);

    // Prefilled mailto: — attachments cannot be passed, so we also reveal
    // the folder containing the ZIP for drag & drop.
    QUrl url(QStringLiteral("mailto:"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("subject"), subject.isEmpty() ? QStringLiteral("DICOM images") : subject);
    query.addQueryItem(QStringLiteral("body"),
        body + QStringLiteral("\n\nImages attached from archive:\n%1\n(created by Radiova)").arg(zipPath));
    url.setQuery(query);
    QDesktopServices::openUrl(url);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dirPath));

    emit finished(zipPath);
    return zipPath;
}
