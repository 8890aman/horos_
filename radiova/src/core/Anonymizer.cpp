#include "Anonymizer.h"

#include <gdcmAnonymizer.h>
#include <gdcmByteValue.h>
#include <gdcmDataElement.h>
#include <gdcmDataSet.h>
#include <gdcmFile.h>
#include <gdcmReader.h>
#include <gdcmTag.h>
#include <gdcmUIDGenerator.h>
#include <gdcmVR.h>
#include <gdcmWriter.h>

#include <QDir>
#include <QFileInfo>
#include <QHash>

namespace
{

// Identifying tags that are always emptied (in addition to the ones the
// caller replaces with custom values).
const gdcm::Tag kClearedTags[] = {
    gdcm::Tag(0x0008, 0x0081), // Institution Address
    gdcm::Tag(0x0008, 0x0090), // Referring Physician's Name
    gdcm::Tag(0x0008, 0x0092), // Referring Physician's Address
    gdcm::Tag(0x0008, 0x0094), // Referring Physician's Telephone Numbers
    gdcm::Tag(0x0008, 0x1048), // Physician(s) of Record
    gdcm::Tag(0x0008, 0x1049), // Physician(s) of Record Identification
    gdcm::Tag(0x0008, 0x1050), // Performing Physicians' Name
    gdcm::Tag(0x0008, 0x1060), // Name of Physician(s) Reading Study
    gdcm::Tag(0x0008, 0x1070), // Operators' Name
    gdcm::Tag(0x0008, 0x1080), // Admitting Diagnoses Description
    gdcm::Tag(0x0032, 0x1032), // Requesting Physician
    gdcm::Tag(0x0032, 0x1060), // Requested Procedure Description
    gdcm::Tag(0x0010, 0x1000), // Other Patient IDs
    gdcm::Tag(0x0010, 0x1001), // Other Patient Names
    gdcm::Tag(0x0010, 0x1040), // Patient's Address
    gdcm::Tag(0x0010, 0x1050), // Insurance Plan Identification
    gdcm::Tag(0x0010, 0x1090), // Medical Record Locator
    gdcm::Tag(0x0010, 0x2154), // Patient's Telephone Numbers
    gdcm::Tag(0x0010, 0x4000), // Patient Comments
};

const gdcm::Tag kDateTags[] = {
    gdcm::Tag(0x0008, 0x0020), // Study Date
    gdcm::Tag(0x0008, 0x0021), // Series Date
    gdcm::Tag(0x0008, 0x0022), // Acquisition Date
    gdcm::Tag(0x0008, 0x0023), // Content Date
    gdcm::Tag(0x0008, 0x002a), // Acquisition DateTime
    gdcm::Tag(0x0008, 0x0030), // Study Time
    gdcm::Tag(0x0008, 0x0031), // Series Time
    gdcm::Tag(0x0008, 0x0032), // Acquisition Time
    gdcm::Tag(0x0008, 0x0033), // Content Time
    gdcm::Tag(0x0008, 0x0201), // Timezone Offset From UTC
};

const gdcm::Tag kUidTags[] = {
    gdcm::Tag(0x0008, 0x0018), // SOP Instance UID
    gdcm::Tag(0x0020, 0x000d), // Study Instance UID
    gdcm::Tag(0x0020, 0x000e), // Series Instance UID
    gdcm::Tag(0x0020, 0x0052), // Frame of Reference UID
    gdcm::Tag(0x0020, 0x0200), // Synchronization Frame of Reference UID
};

QString tagValue(const gdcm::DataSet &ds, const gdcm::Tag &tag)
{
    if (!ds.FindDataElement(tag))
        return {};
    const gdcm::ByteValue *bv = ds.GetDataElement(tag).GetByteValue();
    if (!bv || !bv->GetPointer() || bv->GetLength() == 0)
        return {};
    QByteArray bytes(bv->GetPointer(), static_cast<int>(bv->GetLength()));
    while (bytes.endsWith('\0') || bytes.endsWith(' '))
        bytes.chop(1);
    return QString::fromLatin1(bytes).trimmed();
}

QByteArray latin(const QString &s) { return s.toLatin1(); }

} // namespace

Anonymizer::Anonymizer(QObject *parent)
    : QObject(parent)
{
}

QString Anonymizer::anonymize(const StudyRecord &record, const Options &options, const QString &destDir,
                              const ProgressCallback &progressCb)
{
    QDir dir;
    if (!dir.mkpath(destDir))
        return QStringLiteral("Could not create destination directory %1").arg(destDir);

    const QString name = options.patientName.isEmpty() ? QStringLiteral("ANONYMOUS") : options.patientName;
    const QString id = options.patientId.isEmpty() ? QStringLiteral("ANON") : options.patientId;

    // Consistent UID remapping table shared by every file of this call.
    gdcm::UIDGenerator uidGen;
    QHash<QString, QString> uidMap;
    auto remapUid = [&uidGen, &uidMap](const QString &uid) -> QString {
        QString &mapped = uidMap[uid];
        if (mapped.isEmpty())
            mapped = QString::fromLatin1(uidGen.Generate());
        return mapped;
    };

    QStringList errors;
    int written = 0;
    int done = 0;
    const int total = record.filePaths.size();

    for (const QString &path : record.filePaths) {
        emit progress(done, total, path);
        if (progressCb)
            progressCb(done, total, path);

        gdcm::Reader reader;
        reader.SetFileName(path.toUtf8().constData());
        if (!reader.Read()) {
            errors << QStringLiteral("GDCM could not read %1").arg(path);
            ++done;
            continue;
        }

        gdcm::Anonymizer anon;
        anon.SetFile(reader.GetFile());
        gdcm::File &file = anon.GetFile();
        gdcm::DataSet &ds = file.GetDataSet();

        // Replacement values.
        anon.Replace(gdcm::Tag(0x0010, 0x0010), latin(name).constData());
        anon.Replace(gdcm::Tag(0x0010, 0x0020), latin(id).constData());
        anon.Replace(gdcm::Tag(0x0008, 0x0050), latin(options.accessionNumber).constData());
        anon.Replace(gdcm::Tag(0x0010, 0x0030), latin(options.patientBirthDate).constData());
        anon.Replace(gdcm::Tag(0x0008, 0x0080), latin(options.institutionName).constData());

        // Emptied identifying tags.
        for (const gdcm::Tag &tag : kClearedTags)
            anon.Empty(tag);

        // Dates & times.
        if (!options.keepDates) {
            for (const gdcm::Tag &tag : kDateTags)
                anon.Empty(tag);
        }

        // Consistent UID remapping (dataset level).
        if (!options.keepUIDs) {
            for (const gdcm::Tag &tag : kUidTags) {
                const QString uid = tagValue(ds, tag);
                if (!uid.isEmpty())
                    anon.Replace(tag, latin(remapUid(uid)).constData());
            }
            // File meta Media Storage SOP Instance UID must match (0008,0018).
            const QString sopUid = tagValue(ds, gdcm::Tag(0x0008, 0x0018));
            if (!sopUid.isEmpty()) {
                gdcm::DataElement metaUid(gdcm::Tag(0x0002, 0x0003));
                metaUid.SetVR(gdcm::VR::UI);
                const QByteArray bytes = latin(sopUid);
                metaUid.SetByteValue(bytes.constData(), static_cast<gdcm::VL>(bytes.size()));
                file.GetHeader().Replace(metaUid);
            }
        }

        if (options.removePrivateTags) {
            anon.RemovePrivateTags();
            anon.RemoveGroupLength();
            anon.RemoveRetired();
        }

        const QString destPath = destDir + QLatin1Char('/') + QFileInfo(path).fileName();
        gdcm::Writer writer;
        writer.SetFileName(destPath.toUtf8().constData());
        writer.SetFile(file);
        if (!writer.Write()) {
            errors << QStringLiteral("GDCM could not write %1").arg(destPath);
            ++done;
            continue;
        }
        ++written;
        ++done;
    }

    emit progress(total, total, QString());
    if (progressCb)
        progressCb(total, total, QString());

    if (written == 0) {
        const QString error = QStringLiteral("No file could be anonymized.\n%1").arg(errors.join(QLatin1Char('\n')));
        emit failed(error);
        return error;
    }
    emit finished(written);
    if (errors.isEmpty())
        return {};
    return QStringLiteral("%1 of %2 files anonymized; some failed:\n%3")
        .arg(written).arg(total).arg(errors.join(QLatin1Char('\n')));
}

QVector<Anonymizer::TagPreview> Anonymizer::previewTags(const StudyRecord &record, const Options &options)
{
    QVector<TagPreview> rows;
    if (record.filePaths.isEmpty())
        return rows;

    gdcm::Reader reader;
    reader.SetFileName(record.filePaths.first().toUtf8().constData());
    if (!reader.Read())
        return rows;
    const gdcm::DataSet &ds = reader.GetFile().GetDataSet();

    const QString name = options.patientName.isEmpty() ? QStringLiteral("ANONYMOUS") : options.patientName;
    const QString id = options.patientId.isEmpty() ? QStringLiteral("ANON") : options.patientId;

    auto add = [&rows, &ds](const char *label, const gdcm::Tag &tag, const QString &after) {
        rows << TagPreview{ QString::fromLatin1(label), tagValue(ds, tag), after };
    };

    add("Patient Name (0010,0010)", gdcm::Tag(0x0010, 0x0010), name);
    add("Patient ID (0010,0020)", gdcm::Tag(0x0010, 0x0020), id);
    add("Accession Number (0008,0050)", gdcm::Tag(0x0008, 0x0050), options.accessionNumber);
    add("Patient Birth Date (0010,0030)", gdcm::Tag(0x0010, 0x0030), options.patientBirthDate);
    add("Institution Name (0008,0080)", gdcm::Tag(0x0008, 0x0080), options.institutionName);
    add("Referring Physician (0008,0090)", gdcm::Tag(0x0008, 0x0090), QStringLiteral("(removed)"));
    add("Study Date (0008,0020)", gdcm::Tag(0x0008, 0x0020),
        options.keepDates ? QStringLiteral("(kept)") : QStringLiteral("(removed)"));
    add("Study Instance UID (0020,000d)", gdcm::Tag(0x0020, 0x000d),
        options.keepUIDs ? QStringLiteral("(kept)") : QStringLiteral("(new UID)"));
    add("Series Instance UID (0020,000e)", gdcm::Tag(0x0020, 0x000e),
        options.keepUIDs ? QStringLiteral("(kept)") : QStringLiteral("(new UID)"));
    add("Private tags", gdcm::Tag(0xffff, 0xffff),
        options.removePrivateTags ? QStringLiteral("(removed)") : QStringLiteral("(kept)"));
    return rows;
}
