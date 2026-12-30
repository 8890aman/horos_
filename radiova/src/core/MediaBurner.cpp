#include "MediaBurner.h"
#include <QSettings>
#include <QTemporaryDir>
#include "core/DicomTranscode.h"

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dcddirif.h>

#include <gdcmDICOMDIRGenerator.h>
#include <gdcmFile.h>
#include <gdcmImageChangeTransferSyntax.h>
#include <gdcmImageReader.h>
#include <gdcmPixmapWriter.h>
#include <gdcmPixmap.h>
#include <gdcmReader.h>
#include <gdcmTransferSyntax.h>
#include <gdcmWriter.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>

namespace
{

// Writes a DICOM file to destPath as Explicit VR Little Endian when possible
// (required by the STD-GEN-CD application profile). Compressed inputs are
// decompressed through ImageChangeTransferSyntax; anything that cannot be
// converted is copied raw and reported via warnings.
bool writeCdFile(const QString &srcPath, const QString &destPath, QStringList &warnings)
{
    gdcm::Reader reader;
    reader.SetFileName(srcPath.toUtf8().constData());
    if (!reader.Read()) {
        warnings << QStringLiteral("Not a DICOM file, skipped: %1").arg(srcPath);
        return false;
    }
    const gdcm::TransferSyntax ts = reader.GetFile().GetHeader().GetDataSetTransferSyntax();

    if (ts.IsExplicit() && !ts.IsEncapsulated()) {
        // Already Explicit VR LE/BE — just write it back (header keeps the ts;
        // BigEndian is technically allowed but rare; leave as-is).
        gdcm::Writer writer;
        writer.SetFileName(destPath.toUtf8().constData());
        writer.SetFile(reader.GetFile());
        if (writer.Write())
            return true;
        warnings << QStringLiteral("Write failed: %1").arg(destPath);
        return false;
    }

    if (ts == gdcm::TransferSyntax::ImplicitVRLittleEndian) {
        // Relabeling is safe: pixel data is uncompressed, elements are decoded.
        reader.GetFile().GetHeader().SetDataSetTransferSyntax(
            gdcm::TransferSyntax::ExplicitVRLittleEndian);
        gdcm::Writer writer;
        writer.SetFileName(destPath.toUtf8().constData());
        writer.SetFile(reader.GetFile());
        if (writer.Write())
            return true;
        warnings << QStringLiteral("Write failed: %1").arg(destPath);
        return false;
    }

    // Compressed (encapsulated) pixel data — decompress via the image filter.
    gdcm::ImageReader imageReader;
    imageReader.SetFileName(srcPath.toUtf8().constData());
    if (!imageReader.Read()) {
        warnings << QStringLiteral("Compressed image unreadable, skipped: %1").arg(srcPath);
        return false;
    }
    gdcm::ImageChangeTransferSyntax change;
    change.SetInput(imageReader.GetImage());
    change.SetTransferSyntax(gdcm::TransferSyntax::ExplicitVRLittleEndian);
    if (!change.Change()) {
        warnings << QStringLiteral("Decompression failed, skipped: %1").arg(srcPath);
        return false;
    }
    gdcm::PixmapWriter writer;
    writer.SetFileName(destPath.toUtf8().constData());
    writer.SetFile(imageReader.GetFile());
    writer.SetImage(static_cast<const gdcm::Pixmap &>(change.GetOutput()));
    if (writer.Write())
        return true;
    warnings << QStringLiteral("Write failed: %1").arg(destPath);
    return false;
}

QString writeIndex(const QString &destDir, const gdcm::Directory::FilenamesType &filenames)
{
    gdcm::DICOMDIRGenerator gen;
    gen.SetFilenames(filenames);
    gen.SetRootDirectory(destDir.toUtf8().constData());
    gen.SetDescriptor("RADIOVA");
    if (!gen.Generate())
        return QStringLiteral("DICOMDIR generation failed in %1").arg(destDir);
    const QString path = destDir + QStringLiteral("/DICOMDIR");
    gdcm::Writer writer;
    writer.SetFileName(path.toUtf8().constData());
    writer.SetFile(gen.GetFile());
    return writer.Write() ? QString() : QStringLiteral("Could not write %1").arg(path);
}

// GDCM only indexes uncompressed media; DCMTK has the profile for JPEG media.
QString writeCompressedIndex(const QString &destDir, const QStringList &relativeNames, QStringList &warnings)
{
    const QString path = destDir + QStringLiteral("/DICOMDIR");
    DicomDirInterface index;
    index.enableInventMode(OFTrue);
    OFCondition status = index.createNewDicomDir(DicomDirInterface::AP_GeneralPurposeDVDJPEG,
                                                 OFFilename(path.toUtf8().constData()), "RADIOVA");
    if (status.bad())
        return QStringLiteral("Could not create %1: %2").arg(path, QString::fromLatin1(status.text()));
    for (const QString &name : relativeNames) {
        status = index.addDicomFile(OFFilename(name.toUtf8().constData()),
                                    OFFilename(destDir.toUtf8().constData()));
        if (status.bad())
            warnings << QStringLiteral("Not listed in DICOMDIR: %1 (%2)").arg(name, QString::fromLatin1(status.text()));
    }
    status = index.writeDicomDir();
    return status.good() ? QString()
                         : QStringLiteral("Could not write %1: %2").arg(path, QString::fromLatin1(status.text()));
}

} // namespace

MediaBurner::MediaBurner(QObject *parent)
    : QObject(parent)
{
}

QString MediaBurner::buildMediaFolder(const QVector<StudyRecord> &records, const QString &destDir,
                                      const ProgressCallback &progressCb)
{
    if (records.isEmpty())
        return QStringLiteral("No study selected for media export.");
    if (!QDir().mkpath(destDir))
        return QStringLiteral("Could not create destination directory %1").arg(destDir);

    // Group series records into PATIENT / STUDY / SERIES / IMAGE hierarchy.
    QHash<QString, int> patientIndex;   // patientId+name -> index
    QHash<QString, int> studyIndex;     // studyInstanceUid -> index
    QHash<QString, int> seriesIndex;    // seriesInstanceUid -> index
    struct Dest { QString relPath; QString srcPath; };
    QVector<Dest> files;

    int totalFiles = 0;
    for (const StudyRecord &record : records) {
        const QString patientKey = record.patientId + QLatin1Char('|') + record.patientName;
        if (!patientIndex.contains(patientKey))
            patientIndex.insert(patientKey, patientIndex.size());
        const QString studyKey = record.studyInstanceUid.isEmpty()
            ? patientKey : record.studyInstanceUid;
        if (!studyIndex.contains(studyKey))
            studyIndex.insert(studyKey, studyIndex.size());
        const QString seriesKey = record.seriesInstanceUid.isEmpty()
            ? studyKey + QLatin1Char('|') + record.seriesKey : record.seriesInstanceUid;
        if (!seriesIndex.contains(seriesKey))
            seriesIndex.insert(seriesKey, seriesIndex.size());

        const QString dir = QStringLiteral("PA%1/ST%2/SE%3")
            .arg(patientIndex.value(patientKey), 3, 10, QLatin1Char('0'))
            .arg(studyIndex.value(studyKey), 3, 10, QLatin1Char('0'))
            .arg(seriesIndex.value(seriesKey), 3, 10, QLatin1Char('0'));

        int imageNo = 0;
        for (const QString &path : record.filePaths) {
            const QString rel = dir + QStringLiteral("/IM%1").arg(++imageNo, 6, 10, QLatin1Char('0'));
            files << Dest{ rel, path };
            ++totalFiles;
        }
    }

    QStringList warnings;
    gdcm::Directory::FilenamesType filenames;
    int done = 0;
    QStringList relativeNames;
    const bool compress = QSettings().value(QStringLiteral("cd/compressOnBurn"), false).toBool();
    QTemporaryDir scratch;
    for (const Dest &dest : files) {
        emit progress(done, totalFiles, dest.srcPath);
        if (progressCb)
            progressCb(done, totalFiles, dest.srcPath);

        const QString absPath = destDir + QLatin1Char('/') + dest.relPath;
        QDir().mkpath(QFileInfo(absPath).absolutePath());
        if (writeCdFile(dest.srcPath, absPath, warnings)) {
            if (compress) {
                const QString smaller = DicomTranscode::compressedCopy(absPath, scratch.path());
                if (!smaller.isEmpty() && QFile::remove(absPath))
                    QFile::rename(smaller, absPath);
            }
            filenames.push_back(absPath.toUtf8().constData());
            relativeNames << dest.relPath;
        }
        ++done;
    }

    if (filenames.empty()) {
        const QString error = QStringLiteral("No DICOM file could be staged for the media folder.\n%1")
            .arg(warnings.join(QLatin1Char('\n')));
        emit failed(error);
        return error;
    }

    // DICOMDIR index at the root of the media folder.
    const QString indexError = compress ? writeCompressedIndex(destDir, relativeNames, warnings)
                                        : writeIndex(destDir, filenames);
    if (!indexError.isEmpty()) {
        emit failed(indexError);
        return indexError;
    }

    emit progress(totalFiles, totalFiles, QString());
    if (progressCb)
        progressCb(totalFiles, totalFiles, QString());
    emit finished(destDir);
    if (warnings.isEmpty())
        return {};
    return QStringLiteral("Media folder created with %1 warning(s):\n%2")
        .arg(warnings.size()).arg(warnings.join(QLatin1Char('\n')));
}
