#include "BatchExporter.h"

#include "DicomImageReader.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>

namespace
{

QString safeName(const QString &text, const QString &fallback)
{
    QString name = text;
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9]+")), QStringLiteral("_"));
    while (name.startsWith(QLatin1Char('_')))
        name.remove(0, 1);
    while (name.endsWith(QLatin1Char('_')))
        name.chop(1);
    if (name.isEmpty())
        name = fallback;
    return name.left(48);
}

// Minimal RIFF AVI writer carrying baseline JPEG frames ("MJPG").
// Layout: RIFF 'AVI ' > LIST 'hdrl' (avih + LIST 'strl' (strh + strf))
//       + LIST 'movi' ('00dc' chunks) + 'idx1' index.
class MjpegAviWriter
{
public:
    ~MjpegAviWriter() { if (m_open) finish(); }

    bool open(const QString &path, int width, int height, int fps)
    {
        m_width = width;
        m_height = height;
        m_fps = qMax(1, fps);
        m_file.setFileName(path);
        if (!m_file.open(QIODevice::WriteOnly))
            return false;
        m_open = true;

        fourcc("RIFF"); u32(0); fourcc("AVI ");

        // --- LIST hdrl ---
        fourcc("LIST"); u32(192); fourcc("hdrl");
        fourcc("avih"); u32(56);
        u32(1000000 / m_fps);         // dwMicroSecPerFrame
        u32(0);                       // dwMaxBytesPerSec (patched on finish)
        u32(0);                       // dwPaddingGranularity
        u32(0x10);                    // dwFlags = AVIF_HASINDEX
        u32(0);                       // dwTotalFrames (patched on finish)
        u32(0);                       // dwInitialFrames
        u32(1);                       // dwStreams
        u32(0);                       // dwSuggestedBufferSize (patched on finish)
        u32(static_cast<quint32>(m_width));
        u32(static_cast<quint32>(m_height));
        for (int i = 0; i < 4; ++i)
            u32(0);                   // dwReserved

        // --- LIST strl ---
        fourcc("LIST"); u32(116); fourcc("strl");
        fourcc("strh"); u32(56);
        fourcc("vids"); fourcc("MJPG");
        u32(0);                       // dwFlags
        u32(0);                       // wPriority + wLanguage
        u32(0);                       // dwInitialFrames
        u32(1);                       // dwScale
        u32(static_cast<quint32>(m_fps)); // dwRate
        u32(0);                       // dwStart
        u32(0);                       // dwLength (patched on finish)
        u32(0);                       // dwSuggestedBufferSize (patched)
        u32(0xFFFFFFFF);              // dwQuality
        u32(0);                       // dwSampleSize
        // rcFrame (left, top, right, bottom)
        u16(0); u16(0);
        u16(static_cast<quint16>(m_width));
        u16(static_cast<quint16>(m_height));
        fourcc("strf"); u32(40);      // BITMAPINFOHEADER
        u32(40);                      // biSize
        u32(static_cast<quint32>(m_width));
        u32(static_cast<quint32>(m_height));
        u16(1);                       // biPlanes
        u16(24);                      // biBitCount
        fourcc("MJPG");               // biCompression
        u32(0);                       // biSizeImage (patched)
        u32(0); u32(0);               // biXPelsPerMeter / biYPelsPerMeter
        u32(0); u32(0);               // biClrUsed / biClrImportant

        // --- LIST movi ---
        fourcc("LIST"); m_moviSizePos = m_file.pos(); u32(0); fourcc("movi");
        m_moviDataStart = m_file.pos();
        return true;
    }

    bool addFrame(const QByteArray &jpeg)
    {
        const qint64 chunkPos = m_file.pos();
        fourcc("00dc"); u32(static_cast<quint32>(jpeg.size()));
        m_file.write(jpeg);
        if (jpeg.size() % 2 != 0)
            m_file.write("\0", 1);

        m_index << Index{ 0x10 /* keyframe */,
                          static_cast<quint32>(chunkPos - m_moviDataStart),
                          static_cast<quint32>(jpeg.size()) };
        m_maxFrame = qMax(m_maxFrame, static_cast<quint32>(jpeg.size()));
        m_totalBytes += jpeg.size();
        return m_file.error() == QFile::NoError;
    }

    bool finish()
    {
        if (!m_open)
            return false;
        m_open = false;

        const qint64 moviEnd = m_file.pos();
        fourcc("idx1"); u32(static_cast<quint32>(16 * m_index.size()));
        for (const Index &entry : m_index) {
            fourcc("00dc");
            u32(entry.flags);
            u32(entry.offset);
            u32(entry.size);
        }

        const qint64 fileEnd = m_file.pos();
        const quint32 frames = static_cast<quint32>(m_index.size());
        const quint32 maxBytesPerSec = frames > 0
            ? static_cast<quint32>(m_totalBytes / frames) * static_cast<quint32>(m_fps)
            : 0;

        // Known header offsets (see layout written in open()):
        //   32 avih payload: dwMicroSecPerFrame 32, dwMaxBytesPerSec 36,
        //     dwPaddingGranularity 40, dwFlags 44, dwTotalFrames 48,
        //     dwInitialFrames 52, dwStreams 56, dwSuggestedBufferSize 60
        //  108 strh payload: dwLength at +32 = 140, dwSuggestedBufferSize +36 = 144
        //  172 strf payload: biSizeImage at +20 = 192
        m_file.seek(m_moviSizePos);                 // movi LIST size ('movi' + chunks)
        u32(static_cast<quint32>(moviEnd - m_moviSizePos - 4));
        m_file.seek(36); u32(maxBytesPerSec);       // avih dwMaxBytesPerSec
        m_file.seek(48); u32(frames);               // avih dwTotalFrames
        m_file.seek(60); u32(m_maxFrame);           // avih dwSuggestedBufferSize
        m_file.seek(140); u32(frames);              // strh dwLength
        m_file.seek(144); u32(m_maxFrame);          // strh dwSuggestedBufferSize
        m_file.seek(192); u32(m_maxFrame);          // strf biSizeImage
        m_file.seek(4);  u32(static_cast<quint32>(fileEnd - 8)); // RIFF size
        m_file.flush();
        m_file.close();
        return m_file.error() == QFile::NoError;
    }

private:
    struct Index { quint32 flags; quint32 offset; quint32 size; };

    void u32(quint32 v) { char b[4]; b[0]=char(v); b[1]=char(v>>8); b[2]=char(v>>16); b[3]=char(v>>24); m_file.write(b, 4); }
    void u16(quint16 v) { char b[2]; b[0]=char(v); b[1]=char(v>>8); m_file.write(b, 2); }
    void fourcc(const char *cc) { m_file.write(cc, 4); }

    QFile m_file;
    bool m_open = false;
    int m_width = 0;
    int m_height = 0;
    int m_fps = 10;
    qint64 m_moviSizePos = 0;
    qint64 m_moviDataStart = 0;
    quint32 m_maxFrame = 0;
    quint64 m_totalBytes = 0;
    QVector<Index> m_index;
};

} // namespace

BatchExporter::BatchExporter(QObject *parent)
    : QObject(parent)
{
}

QString BatchExporter::extensionFor(ImageFormat format)
{
    switch (format) {
    case ImageFormat::Jpeg: return QStringLiteral("jpg");
    case ImageFormat::Tiff: return QStringLiteral("tiff");
    case ImageFormat::Png:  return QStringLiteral("png");
    }
    return QStringLiteral("png");
}

QString BatchExporter::exportImages(const StudyRecord &record, ImageFormat format, const QString &destDir,
                                    const ProgressCallback &progressCb)
{
    if (!QDir().mkpath(destDir))
        return QStringLiteral("Could not create destination directory %1").arg(destDir);

    DicomImageReader reader;
    if (!reader.loadSeries(record.filePaths) || reader.frameCount() <= 0)
        return QStringLiteral("Could not load series for export: %1").arg(reader.errorString());

    const QString base = safeName(record.displayPatient(), QStringLiteral("patient"))
        + QLatin1Char('_') + safeName(record.displaySeries(), QStringLiteral("series"));
    const QString ext = extensionFor(format);
    const char *qtFormat = (format == ImageFormat::Jpeg) ? "JPG" : (format == ImageFormat::Tiff) ? "TIFF" : "PNG";

    const int total = reader.frameCount();
    int written = 0;
    for (int i = 0; i < total; ++i) {
        emit progress(i, total, record.filePaths.value(i));
        if (progressCb)
            progressCb(i, total, record.filePaths.value(i));

        const QImage frame = reader.frameAt(i, reader.defaultWindowCenter(), reader.defaultWindowWidth());
        if (frame.isNull())
            continue;
        const QString path = QStringLiteral("%1/%2_%3.%4")
            .arg(destDir, base)
            .arg(i + 1, 4, 10, QLatin1Char('0'))
            .arg(ext);
        if (!frame.save(path, qtFormat, format == ImageFormat::Jpeg ? 92 : -1))
            return QStringLiteral("Could not write %1").arg(path);
        ++written;
    }

    emit progress(total, total, QString());
    if (progressCb)
        progressCb(total, total, QString());
    if (written == 0) {
        const QString error = QStringLiteral("No frames could be rendered for this series.");
        emit failed(error);
        return error;
    }
    emit finished(destDir);
    return {};
}

QString BatchExporter::exportDicomFiles(const StudyRecord &record, const QString &destDir,
                                        bool anonymize, const Anonymizer::Options &options,
                                        const ProgressCallback &progressCb)
{
    if (!QDir().mkpath(destDir))
        return QStringLiteral("Could not create destination directory %1").arg(destDir);

    if (anonymize) {
        return m_anonymizer.anonymize(record, options, destDir, progressCb);
    }

    const int total = record.filePaths.size();
    int copied = 0;
    QSet<QString> used;
    for (int i = 0; i < total; ++i) {
        const QString &src = record.filePaths.at(i);
        emit progress(i, total, src);
        if (progressCb)
            progressCb(i, total, src);

        // Files from different folders can share a name; keep every one.
        const QFileInfo info(src);
        QString destPath = destDir + QLatin1Char('/') + info.fileName();
        for (int copy = 2; used.contains(destPath.toLower()); ++copy)
            destPath = QStringLiteral("%1/%2-%3%4").arg(destDir, info.completeBaseName()).arg(copy)
                           .arg(info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix());
        used.insert(destPath.toLower());
        if (QFileInfo(destPath) == info) { // exporting onto itself
            ++copied;
            continue;
        }
        QFile::remove(destPath); // overwrite is expected for a pure export copy
        if (QFile::copy(src, destPath))
            ++copied;
    }

    emit progress(total, total, QString());
    if (progressCb)
        progressCb(total, total, QString());
    if (copied == 0) {
        const QString error = QStringLiteral("No DICOM file could be copied to %1").arg(destDir);
        emit failed(error);
        return error;
    }
    emit finished(destDir);
    if (copied == total)
        return {};
    return QStringLiteral("%1 of %2 files copied; some failed.").arg(copied).arg(total);
}

QString BatchExporter::exportMovie(const StudyRecord &record, const QString &destPath, int fps,
                                   const ProgressCallback &progressCb)
{
    DicomImageReader reader;
    if (!reader.loadSeries(record.filePaths) || reader.frameCount() <= 0)
        return QStringLiteral("Could not load series for movie export: %1").arg(reader.errorString());

    // MJPEG wants even dimensions.
    QSize size = reader.imageSize();
    size.setWidth(size.width() & ~1);
    size.setHeight(size.height() & ~1);
    if (size.width() < 2 || size.height() < 2)
        return QStringLiteral("Series image size too small for movie export.");

    MjpegAviWriter avi;
    if (!avi.open(destPath, size.width(), size.height(), fps))
        return QStringLiteral("Could not create movie file %1").arg(destPath);

    const int total = reader.frameCount();
    for (int i = 0; i < total; ++i) {
        emit progress(i, total, record.filePaths.value(i));
        if (progressCb)
            progressCb(i, total, record.filePaths.value(i));

        QImage frame = reader.frameAt(i, reader.defaultWindowCenter(), reader.defaultWindowWidth());
        if (frame.isNull())
            continue;
        frame = frame.convertToFormat(QImage::Format_RGB888).scaled(size);
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::WriteOnly);
        frame.save(&buffer, "JPG", 90);
        if (!avi.addFrame(jpeg))
            return QStringLiteral("Write error in %1").arg(destPath);
    }
    if (!avi.finish())
        return QStringLiteral("Could not finalize %1").arg(destPath);

    emit progress(total, total, QString());
    if (progressCb)
        progressCb(total, total, QString());
    emit finished(destPath);
    return {};
}

QString BatchExporter::exportCsv(const QVector<StudyRecord> &records, const QString &destPath)
{
    QFile file(destPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return QStringLiteral("Could not create CSV file %1").arg(destPath);

    QTextStream out(&file);
    out << "PatientName,PatientID,BirthDate,StudyDate,Modality,StudyDescription,"
           "SeriesDescription,AccessionNumber,Institution,StudyInstanceUID,"
           "SeriesInstanceUID,Images\n";

    auto cell = [](const QString &value) -> QString {
        QString v = value;
        v.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        return QStringLiteral("\"%1\"").arg(v);
    };

    for (const StudyRecord &r : records) {
        out << cell(r.displayPatient()) << ',' << cell(r.patientId) << ','
            << cell(r.displayBirthDate()) << ',' << cell(r.displayDate()) << ','
            << cell(r.modality) << ',' << cell(r.studyDescription) << ','
            << cell(r.seriesDescription) << ',' << cell(r.accessionNumber) << ','
            << cell(r.institutionName) << ',' << cell(r.studyInstanceUid) << ','
            << cell(r.seriesInstanceUid) << ',' << r.imageCount() << '\n';
    }
    file.close();
    if (file.error() != QFile::NoError)
        return QStringLiteral("Write error in %1").arg(destPath);
    return {};
}
