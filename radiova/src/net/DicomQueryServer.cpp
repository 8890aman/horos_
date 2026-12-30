#include "DicomQueryServer.h"

#include "../core/DatabaseStore.h"

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dctk.h>


#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QThread>

namespace
{

QString text(DcmItem &item, const DcmTagKey &tag)
{
    OFString value;
    if (item.findAndGetOFStringArray(tag, value).bad())
        return {};
    OFString charset;
    item.findAndGetOFString(DCM_SpecificCharacterSet, charset);
    const QString decoded = charset == "ISO_IR 192" ? QString::fromUtf8(value.c_str()) : QString::fromLatin1(value.c_str());
    return decoded.trimmed();
}

// DICOM key matching: empty matches all, "a\b" is a list, * and ? are
// wildcards, and "from-to" is a range for dates and times.
bool matches(const QString &key, const QString &value, bool range = false)
{
    if (key.isEmpty() || key == QStringLiteral("*"))
        return true;
    if (range && key.contains(QLatin1Char('-'))) {
        const QString from = key.section(QLatin1Char('-'), 0, 0);
        const QString to = key.section(QLatin1Char('-'), 1);
        if (value.isEmpty())
            return false;
        return (from.isEmpty() || value >= from) && (to.isEmpty() || value.left(to.size()) <= to);
    }
    for (const QString &one : key.split(QLatin1Char('\\'), Qt::SkipEmptyParts)) {
        QString pattern = QRegularExpression::escape(one);
        pattern.replace(QStringLiteral("\\*"), QStringLiteral(".*"));
        pattern.replace(QStringLiteral("\\?"), QStringLiteral("."));
        const QRegularExpression expression(QRegularExpression::anchoredPattern(pattern),
                                            QRegularExpression::CaseInsensitiveOption);
        if (expression.match(value).hasMatch())
            return true;
    }
    return false;
}

struct Instance
{
    QString file;
    QString sopClass;
    QString sopInstance;
    QString number;
};

Instance readInstance(const QString &file)
{
    Instance instance{file, {}, {}, {}};
    DcmFileFormat format;
    if (format.loadFileUntilTag(OFFilename(file.toUtf8().constData()), EXS_Unknown, EGL_noChange,
                                DCM_MaxReadLength, ERM_autoDetect, DCM_PixelData).good()) {
        instance.sopClass = text(*format.getDataset(), DCM_SOPClassUID);
        instance.sopInstance = text(*format.getDataset(), DCM_SOPInstanceUID);
        instance.number = text(*format.getDataset(), DCM_InstanceNumber);
    }
    return instance;
}

QString studyKey(const StudyRecord &record)
{
    return record.studyInstanceUid.isEmpty() ? record.seriesKey : record.studyInstanceUid;
}

QString patientKey(const StudyRecord &record)
{
    return record.patientId + QLatin1Char('|') + record.patientName;
}

// Values shared by every series that falls under one response.
QMap<DcmTagKey, QString> attributes(const QVector<const StudyRecord *> &group, const QString &level)
{
    const StudyRecord &first = *group.first();
    QSet<QString> studies;
    QStringList modalities;
    int instances = 0;
    for (const StudyRecord *record : group) {
        studies.insert(studyKey(*record));
        if (!record->modality.isEmpty() && !modalities.contains(record->modality))
            modalities << record->modality;
        instances += record->imageCount();
    }
    QMap<DcmTagKey, QString> values{
        {DCM_PatientName, first.patientName},
        {DCM_PatientID, first.patientId},
        {DCM_PatientBirthDate, first.patientBirthDate},
        {DCM_PatientSex, QString()},
    };
    if (level == QStringLiteral("PATIENT")) {
        values.insert(DCM_NumberOfPatientRelatedStudies, QString::number(studies.size()));
        values.insert(DCM_NumberOfPatientRelatedSeries, QString::number(group.size()));
        values.insert(DCM_NumberOfPatientRelatedInstances, QString::number(instances));
        return values;
    }
    values.insert(DCM_StudyInstanceUID, first.studyInstanceUid);
    values.insert(DCM_StudyDate, first.studyDate);
    values.insert(DCM_StudyTime, first.studyTime);
    values.insert(DCM_StudyID, first.studyId);
    values.insert(DCM_StudyDescription, first.studyDescription);
    values.insert(DCM_AccessionNumber, first.accessionNumber);
    values.insert(DCM_ReferringPhysicianName, first.referringPhysician);
    values.insert(DCM_InstitutionName, first.institutionName);
    values.insert(DCM_ModalitiesInStudy, modalities.join(QLatin1Char('\\')));
    if (level == QStringLiteral("STUDY")) {
        values.insert(DCM_NumberOfStudyRelatedSeries, QString::number(group.size()));
        values.insert(DCM_NumberOfStudyRelatedInstances, QString::number(instances));
        return values;
    }
    values.insert(DCM_SeriesInstanceUID, first.seriesInstanceUid);
    values.insert(DCM_SeriesNumber, first.seriesNumber);
    values.insert(DCM_SeriesDescription, first.seriesDescription);
    values.insert(DCM_SeriesDate, first.seriesDate);
    values.insert(DCM_SeriesTime, first.seriesTime);
    values.insert(DCM_Modality, first.modality);
    values.insert(DCM_PerformingPhysicianName, first.performingPhysician);
    values.insert(DCM_NumberOfSeriesRelatedInstances, QString::number(instances));
    return values;
}

// True when every non-empty key the query carries agrees with the values.
bool accepts(DcmDataset &query, const QMap<DcmTagKey, QString> &values)
{
    for (unsigned long i = 0; i < query.card(); ++i) {
        const DcmTagKey tag = query.getElement(i)->getTag();
        const auto value = values.constFind(tag);
        if (value == values.constEnd())
            continue;
        const QString key = text(query, tag);
        const bool range = tag == DCM_StudyDate || tag == DCM_StudyTime || tag == DCM_SeriesDate
            || tag == DCM_SeriesTime || tag == DCM_PatientBirthDate;
        if (tag == DCM_ModalitiesInStudy) {
            const QStringList list = value->split(QLatin1Char('\\'));
            if (!key.isEmpty() && std::none_of(list.begin(), list.end(), [&](const QString &m) { return matches(key, m); }))
                return false;
        } else if (tag == DCM_PatientSex) {
            continue; // not kept in the database
        } else if (!matches(key, *value, range)) {
            return false;
        }
    }
    return true;
}

std::unique_ptr<DcmDataset> response(DcmDataset &query, const QMap<DcmTagKey, QString> &values,
                                     const QString &level, const QString &aeTitle)
{
    auto reply = std::make_unique<DcmDataset>();
    bool ascii = true;
    const auto put = [&](const DcmTagKey &tag, const QString &value) {
        for (const QChar c : value)
            ascii = ascii && c.unicode() < 128;
        reply->putAndInsertString(tag, value.toUtf8().constData());
    };
    for (unsigned long i = 0; i < query.card(); ++i) {
        const DcmTagKey tag = query.getElement(i)->getTag();
        if (tag == DCM_SpecificCharacterSet || tag == DCM_QueryRetrieveLevel)
            continue;
        const auto value = values.constFind(tag);
        if (value != values.constEnd())
            put(tag, *value);
        else
            reply->insertEmptyElement(tag);
    }
    for (const DcmTagKey &unique : {DCM_PatientID, DCM_StudyInstanceUID, DCM_SeriesInstanceUID, DCM_SOPInstanceUID}) {
        if (values.contains(unique))
            put(unique, values.value(unique));
    }
    put(DCM_QueryRetrieveLevel, level);
    put(DCM_RetrieveAETitle, aeTitle);
    if (!ascii)
        reply->putAndInsertString(DCM_SpecificCharacterSet, "ISO_IR 192");
    return reply;
}

} // namespace

DicomQueryServer::DicomQueryServer(const QString &databasePath, const QString &aeTitle)
    : m_aeTitle(aeTitle)
{
    // The listener ports and the web server ask at the same time.
    DatabaseStore database(QStringLiteral("radiova-query-server-%1").arg(quintptr(QThread::currentThreadId())));
    if (database.openAt(databasePath))
        m_records = database.loadSeries();
}

std::vector<std::unique_ptr<DcmDataset>> DicomQueryServer::find(DcmDataset &query) const
{
    const QString level = text(query, DCM_QueryRetrieveLevel).toUpper();
    QMap<QString, QVector<const StudyRecord *>> groups;
    for (const StudyRecord &record : m_records) {
        if (level == QStringLiteral("PATIENT"))
            groups[patientKey(record)] << &record;
        else if (level == QStringLiteral("STUDY"))
            groups[studyKey(record)] << &record;
        else if (level == QStringLiteral("SERIES") || level == QStringLiteral("IMAGE"))
            groups[record.seriesKey] << &record;
    }

    std::vector<std::unique_ptr<DcmDataset>> replies;
    for (const QVector<const StudyRecord *> &group : std::as_const(groups)) {
        QMap<DcmTagKey, QString> values = attributes(group, level);
        if (!accepts(query, values))
            continue;
        if (level != QStringLiteral("IMAGE")) {
            replies.push_back(response(query, values, level, m_aeTitle));
            continue;
        }
        for (const StudyRecord *record : group) {
            for (const QString &file : record->filePaths) {
                const Instance instance = readInstance(file);
                values.insert(DCM_SOPInstanceUID, instance.sopInstance);
                values.insert(DCM_SOPClassUID, instance.sopClass);
                values.insert(DCM_InstanceNumber, instance.number);
                if (accepts(query, values))
                    replies.push_back(response(query, values, level, m_aeTitle));
            }
        }
    }
    return replies;
}

QStringList DicomQueryServer::files(DcmDataset &query) const
{
    const QString level = text(query, DCM_QueryRetrieveLevel).toUpper();
    const QString patient = text(query, DCM_PatientID);
    const QString study = text(query, DCM_StudyInstanceUID);
    const QString series = text(query, DCM_SeriesInstanceUID);
    const QString instance = text(query, DCM_SOPInstanceUID);
    const QString &unique = level == QStringLiteral("PATIENT") ? patient
        : level == QStringLiteral("STUDY") ? study
        : level == QStringLiteral("SERIES") ? series
        : level == QStringLiteral("IMAGE") ? instance : QString();
    if (unique.isEmpty() || unique.contains(QLatin1Char('*')) || unique.contains(QLatin1Char('?')))
        return {};

    QStringList result;
    for (const StudyRecord &record : m_records) {
        if (!matches(patient, record.patientId) || !matches(study, record.studyInstanceUid)
            || !matches(series, record.seriesInstanceUid))
            continue;
        for (const QString &file : record.filePaths) {
            if (level != QStringLiteral("IMAGE") || matches(instance, readInstance(file).sopInstance))
                result << file;
        }
    }
    return result;
}
