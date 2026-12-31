#include "Anonymizer.h"

#include "DicomText.h"

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dctk.h>

#include <gdcmDataSet.h>
#include <gdcmFile.h>
#include <gdcmReader.h>
#include <gdcmTag.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

namespace
{
// Text that says who, where or by whom, besides the names, dates, long texts
// and private tags, which are removed by their kind.
const QSet<quint32> &identifyingTags()
{
    static const QSet<quint32> tags{
        0x00080050, // Accession Number
        0x00080054, // Retrieve AE Title
        0x00080080, 0x00080081, 0x00080082, // Institution
        0x00080092, 0x00080094, 0x00080096, // Referring Physician
        0x00080201, // Timezone
        0x00081010, // Station Name
        0x00081040, 0x00081041, // Department
        0x00081049, 0x00081052, 0x00081062, 0x00081072, // Physicians and operators
        0x00081080, 0x00081084, // Admitting Diagnoses
        0x00081195, // Transaction
        0x00100020, 0x00100021, 0x00100024, // Patient ID
        0x00100026, 0x00100050, 0x00100101, 0x00100102,
        0x00101000, 0x00101002, // Other IDs
        0x00101040, 0x00101050, 0x00101080, 0x00101081, 0x00101090, 0x00101100, // Address, insurance, military, record
        0x00102000, 0x00102110, // Alerts and allergies
        0x00102150, 0x00102152, 0x00102154, 0x00102155, // Residence and telephone
        0x00102160, 0x00102180, 0x001021f0, // Ethnic group, occupation, religion
        0x00102299, // Responsible organisation
        0x00120060, 0x00120031, 0x00120040, 0x00120042, // Trial site and subject
        0x00181000, 0x00181002, 0x00181004, 0x00181005, 0x00181007, 0x00181008, 0x0018700a, // Serial numbers
        0x00200010, // Study ID
        0x00321020, 0x00321021, 0x00321030, 0x00321033, 0x00321060, 0x00321064, // Request
        0x00380010, 0x00380011, 0x00380014, 0x00380060, 0x00380062, 0x00380300, 0x00380400, 0x00380500, // Visit
        0x00400001, 0x00400007, 0x00400009, 0x00400010, 0x00400011, 0x00400012, // Scheduled step
        0x00400241, 0x00400242, 0x00400243, 0x00400253, 0x00400254, 0x00400275, // Performed step
        0x00401001, 0x00401002, 0x00401004, 0x00401005, 0x0040100a, 0x00401101, 0x00401102, 0x00401103, 0x00401104, // Requested procedure
        0x00402008, 0x00402009, 0x00402010, 0x00402016, 0x00402017, 0x00403001, // Order
        0x0040a027, 0x0040a073, 0x0040a078, 0x0040a088, // Verifying people
        0x00700084, 0x00700086, // Presentation creator
        0x00880140, 0x00880904, 0x00880906, 0x00880910, 0x00880912, // Topics
        0x04000100, 0x04000402, 0x04000403, 0x04000404, 0x04000550, 0x04000561, // Signatures and earlier values
    };
    return tags;
}

bool isGraphic(quint16 group)
{
    // Old curves and overlays can hold drawn-in names.
    return (group >= 0x5000 && group <= 0x501e) || (group >= 0x6000 && group <= 0x601e);
}

// Matches the patient's own names and numbers, which people also type into
// descriptions. Initials and other short pieces would match ordinary words.
QRegularExpression patientWords(const QStringList &identity)
{
    static const QRegularExpression separator(QStringLiteral("[^\\p{L}\\p{M}\\p{N}]+"));
    QStringList words;
    for (const QString &text : identity) {
        const QStringList versions = text.split(QRegularExpression(QStringLiteral("[=\\\\]")), Qt::SkipEmptyParts);
        for (const QString &version : versions) {
            const QStringList parts = version.split(separator, Qt::SkipEmptyParts);
            // Chinese, Japanese and Korean names are written without spaces.
            if (!parts.isEmpty() && parts.first().at(0).unicode() >= 0x2e80)
                words << parts.join(QString());
            for (const QString &part : parts) {
                if (part.at(0).unicode() >= 0x2e80 ? part.size() >= 2 : part.size() >= 3)
                    words << (part.at(0).unicode() >= 0x2e80 ? part : QStringLiteral("(?<![\\p{L}\\p{N}])%1(?![\\p{L}\\p{N}])").arg(part));
            }
        }
    }
    if (words.isEmpty())
        return {};
    return QRegularExpression(words.join(QLatin1Char('|')),
                              QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
}

QString withoutPatient(QString text, const QRegularExpression &words)
{
    return words.pattern().isEmpty() ? text : text.remove(words).trimmed();
}

class Cleaner
{
public:
    Cleaner(const Anonymizer::Options &options, const QByteArray &characterSet, const QRegularExpression &patient,
            std::function<QString(const QString &)> uid)
        : m_options(options)
        , m_characterSet(characterSet)
        , m_patient(patient)
        , m_uid(std::move(uid))
    {
    }

    // Every level of the file, not only the first.
    void clean(DcmItem &item) const
    {
        QVector<DcmTagKey> remove;
        for (DcmObject *object = item.nextInContainer(nullptr); object; object = item.nextInContainer(object)) {
            auto *element = static_cast<DcmElement *>(object);
            const DcmTagKey tag = element->getTag();
            if (tag.getGroup() & 1) {
                if (m_options.removePrivateTags)
                    remove << tag;
                continue;
            }
            const quint32 key = (quint32(tag.getGroup()) << 16) | tag.getElement();
            if (isGraphic(tag.getGroup()) || identifyingTags().contains(key)) {
                remove << tag;
                continue;
            }
            if (element->ident() == EVR_SQ) {
                auto *sequence = static_cast<DcmSequenceOfItems *>(element);
                for (unsigned long i = 0; i < sequence->card(); ++i)
                    clean(*sequence->getItem(i));
                continue;
            }
            switch (element->ident()) {
            case EVR_PN:
            case EVR_LT:
            case EVR_ST:
            case EVR_UT:
            case EVR_UR:
            case EVR_UN:
                remove << tag;
                break;
            case EVR_DA:
            case EVR_DT:
            case EVR_TM:
                if (!m_options.keepDates || tag == DCM_PatientBirthDate || tag == DCM_PatientBirthTime)
                    remove << tag;
                break;
            case EVR_UI:
                if (!m_options.keepUIDs)
                    replaceUids(*element);
                break;
            case EVR_LO:
            case EVR_SH:
            case EVR_UC:
                if (!removePatient(*element))
                    remove << tag;
                break;
            default:
                break;
            }
        }
        for (const DcmTagKey &tag : std::as_const(remove))
            item.findAndDeleteElement(tag);
    }

private:
    // False when the text can't be written back without the patient in it.
    bool removePatient(DcmElement &element) const
    {
        OFString bytes;
        if (element.getOFStringArray(bytes).bad() || bytes.empty())
            return true;
        const QString before = DicomText::decode(QByteArray(bytes.c_str(), qsizetype(bytes.length())), m_characterSet);
        const QString after = withoutPatient(before, m_patient);
        if (after == before.trimmed())
            return true;
        QByteArray encoded;
        return DicomText::encode(after, m_characterSet, encoded) && element.putString(encoded.constData()).good();
    }

    void replaceUids(DcmElement &element) const
    {
        OFString text;
        if (element.getOFStringArray(text).bad() || text.empty())
            return;
        QStringList uids = QString::fromLatin1(text.c_str()).split(QLatin1Char('\\'));
        bool changed = false;
        for (QString &uid : uids) {
            // DICOM's own numbers say what kind of object it is, not whose.
            if (uid.isEmpty() || uid.startsWith(QLatin1String("1.2.840.10008.")))
                continue;
            uid = m_uid(uid);
            changed = true;
        }
        if (changed)
            element.putString(uids.join(QLatin1Char('\\')).toLatin1().constData());
    }

    const Anonymizer::Options &m_options;
    QByteArray m_characterSet;
    QRegularExpression m_patient;
    std::function<QString(const QString &)> m_uid;
};
} // namespace

Anonymizer::Anonymizer(QObject *parent)
    : QObject(parent)
{
}

QString Anonymizer::replacementUid(const QString &uid)
{
    QString &mapped = m_uids[uid];
    if (mapped.isEmpty()) {
        char buffer[100];
        mapped = QString::fromLatin1(dcmGenerateUniqueIdentifier(buffer, SITE_INSTANCE_UID_ROOT));
    }
    return mapped;
}

QString Anonymizer::anonymizeFile(const QString &path, const Options &options, const QString &destination)
{
    DcmFileFormat file;
    OFCondition status = file.loadFile(OFFilename(path.toUtf8().constData(), OFTrue));
    if (status.good())
        status = file.loadAllDataIntoMemory();
    if (status.bad())
        return QStringLiteral("Could not read %1").arg(path);
    DcmDataset &dataset = *file.getDataset();
    OFString sopClass;
    dataset.findAndGetOFString(DCM_SOPClassUID, sopClass);
    const QString kind = QString::fromLatin1(sopClass.c_str());
    if (kind.startsWith(QLatin1String("1.2.840.10008.5.1.4.1.1.88.")) || kind.startsWith(QLatin1String("1.2.840.10008.5.1.4.1.1.104.")))
        return QStringLiteral("%1 is a report. Its text can name the patient, so it was left out.").arg(QFileInfo(path).fileName());
    OFString burned;
    dataset.findAndGetOFString(DCM_BurnedInAnnotation, burned);
    if (burned == "YES")
        return QStringLiteral("%1 has writing in the picture itself, which can name the patient, so it was left out.").arg(QFileInfo(path).fileName());

    OFString named;
    dataset.findAndGetOFStringArray(DCM_SpecificCharacterSet, named);
    const QByteArray characterSet(named.c_str());
    QStringList identity;
    for (const DcmTagKey &tag : {DCM_PatientName, DCM_PatientID, DCM_OtherPatientNames, DCM_RETIRED_OtherPatientIDs, DCM_PatientBirthName}) {
        OFString bytes;
        if (dataset.findAndGetOFStringArray(tag, bytes).good())
            identity << DicomText::decode(QByteArray(bytes.c_str(), qsizetype(bytes.length())), characterSet);
    }
    Cleaner(options, characterSet, patientWords(identity), [this](const QString &uid) { return replacementUid(uid); }).clean(dataset);

    const auto text = [&dataset](const DcmTagKey &tag, const QString &value) {
        OFString set;
        dataset.findAndGetOFStringArray(DCM_SpecificCharacterSet, set);
        QByteArray bytes;
        if (!DicomText::encode(value, set.c_str(), bytes)) {
            dataset.convertToUTF8();
            bytes = value.toUtf8();
        }
        dataset.putAndInsertString(tag, bytes.constData());
    };
    if (dataset.tagExistsWithValue(DCM_SpecificCharacterSet) == OFFalse)
        dataset.putAndInsertString(DCM_SpecificCharacterSet, "ISO_IR 192");
    text(DCM_PatientName, options.patientName.isEmpty() ? QStringLiteral("ANONYMOUS") : options.patientName);
    text(DCM_PatientID, options.patientId.isEmpty() ? QStringLiteral("ANON") : options.patientId);
    text(DCM_AccessionNumber, options.accessionNumber);
    text(DCM_PatientBirthDate, options.patientBirthDate);
    if (!options.institutionName.isEmpty())
        text(DCM_InstitutionName, options.institutionName);
    // Viewers expect these to be there, even when empty.
    dataset.insertEmptyElement(DCM_ReferringPhysicianName, OFFalse);
    dataset.insertEmptyElement(DCM_StudyID, OFFalse);
    if (!options.keepDates) {
        dataset.insertEmptyElement(DCM_StudyDate, OFFalse);
        dataset.insertEmptyElement(DCM_StudyTime, OFFalse);
    }
    dataset.putAndInsertString(DCM_PatientIdentityRemoved, "YES");
    dataset.putAndInsertString(DCM_DeidentificationMethod, "Radiova");
    dataset.putAndInsertString(DCM_LongitudinalTemporalInformationModified, options.keepDates ? "UNMODIFIED" : "REMOVED");

    // The file header is written anew; it can name the sending computer.
    file.getMetaInfo()->clear();
    status = file.saveFile(OFFilename(destination.toUtf8().constData(), OFTrue), dataset.getOriginalXfer(), EET_ExplicitLength, EGL_recalcGL,
                           EPD_noChange, 0, 0, EWM_createNewMeta);
    if (status.good())
        return {};
    QFile::remove(destination);
    return QStringLiteral("Could not write %1: %2").arg(destination, QString::fromLatin1(status.text()));
}

QString Anonymizer::anonymize(const StudyRecord &record, const Options &options, const QString &destDir, const ProgressCallback &progressCb)
{
    if (!QDir().mkpath(destDir))
        return QStringLiteral("Could not create destination directory %1").arg(destDir);

    QStringList errors;
    int written = 0;
    const int total = int(record.filePaths.size());
    for (int i = 0; i < total; ++i) {
        const QString &path = record.filePaths[i];
        emit progress(i, total, path);
        if (progressCb)
            progressCb(i, total, path);
        // File names often hold the patient's name, so they are replaced too.
        QString destination;
        int number = i + 1;
        do
            destination = QStringLiteral("%1/IM-%2.dcm").arg(destDir).arg(number++, 5, 10, QLatin1Char('0'));
        while (QFileInfo::exists(destination));
        const QString error = anonymizeFile(path, options, destination);
        if (error.isEmpty())
            ++written;
        else
            errors << error;
    }
    emit progress(total, total, QString());
    if (progressCb)
        progressCb(total, total, QString());

    if (errors.size() > 10)
        errors = errors.mid(0, 10) << QStringLiteral("and %1 more").arg(total - written - 10);
    if (written == 0) {
        const QString error = QStringLiteral("No file could be anonymized.\n%1").arg(errors.join(QLatin1Char('\n')));
        emit failed(error);
        return error;
    }
    emit finished(written);
    if (errors.isEmpty())
        return {};
    return QStringLiteral("%1 of %2 files anonymized:\n%3").arg(written).arg(total).arg(errors.join(QLatin1Char('\n')));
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
    const gdcm::DataSet &dataset = reader.GetFile().GetDataSet();
    const auto add = [&](const char *label, quint16 group, quint16 element, const QString &after) {
        rows << TagPreview{QString::fromLatin1(label), DicomText::value(dataset, gdcm::Tag(group, element)), after};
    };
    const QString removed = QStringLiteral("(removed)");
    const QString date = options.keepDates ? QStringLiteral("(kept)") : removed;
    const QString uid = options.keepUIDs ? QStringLiteral("(kept)") : QStringLiteral("(new UID)");
    // The patient's own name and number are taken out; other people's can't be found.
    const QRegularExpression patient = patientWords({DicomText::value(dataset, gdcm::Tag(0x0010, 0x0010)), DicomText::value(dataset, gdcm::Tag(0x0010, 0x0020))});
    const auto description = [&](quint16 element) {
        const QString text = withoutPatient(DicomText::value(dataset, gdcm::Tag(0x0008, element)), patient);
        return text.isEmpty() ? text : QStringLiteral("%1 (check that it names nobody)").arg(text);
    };
    add("Patient Name (0010,0010)", 0x0010, 0x0010, options.patientName.isEmpty() ? QStringLiteral("ANONYMOUS") : options.patientName);
    add("Patient ID (0010,0020)", 0x0010, 0x0020, options.patientId.isEmpty() ? QStringLiteral("ANON") : options.patientId);
    add("Accession Number (0008,0050)", 0x0008, 0x0050, options.accessionNumber);
    add("Patient Birth Date (0010,0030)", 0x0010, 0x0030, options.patientBirthDate);
    add("Institution Name (0008,0080)", 0x0008, 0x0080, options.institutionName);
    add("Study Description (0008,1030)", 0x0008, 0x1030, description(0x1030));
    add("Series Description (0008,103e)", 0x0008, 0x103e, description(0x103e));
    add("Referring Physician (0008,0090)", 0x0008, 0x0090, removed);
    add("Study Date (0008,0020)", 0x0008, 0x0020, date);
    add("Study Instance UID (0020,000d)", 0x0020, 0x000d, uid);
    add("Series Instance UID (0020,000e)", 0x0020, 0x000e, uid);
    rows << TagPreview{QStringLiteral("Other names, comments and overlays"), QString(), removed};
    rows << TagPreview{QStringLiteral("Private tags"), QString(), options.removePrivateTags ? removed : QStringLiteral("(kept)")};
    return rows;
}
