#include "DicomScanner.h"

#include <gdcmAttribute.h>
#include <gdcmByteValue.h>
#include <gdcmDataElement.h>
#include <gdcmDataSet.h>
#include <gdcmFile.h>
#include <gdcmItem.h>
#include <gdcmReader.h>
#include <gdcmSequenceOfItems.h>
#include <gdcmTag.h>

#include <QCollator>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>

#include <limits>

QString DicomScanner::readTag(const gdcm::DataSet &ds, unsigned short group, unsigned short element)
{
    const gdcm::Tag tag(group, element);
    if (!ds.FindDataElement(tag))
        return {};

    const gdcm::DataElement &dataElement = ds.GetDataElement(tag);
    const gdcm::ByteValue *byteValue = dataElement.GetByteValue();
    if (!byteValue || !byteValue->GetPointer() || byteValue->GetLength() == 0)
        return {};

    QByteArray bytes(byteValue->GetPointer(), static_cast<int>(byteValue->GetLength()));
    while (bytes.endsWith('\0') || bytes.endsWith(' '))
        bytes.chop(1);

    return QString::fromLatin1(bytes).trimmed();
}

bool DicomScanner::readMetadata(const QString &path, StudyRecord &record, QString *instanceNumber)
{
    gdcm::Reader reader;
    reader.SetFileName(path.toUtf8().constData());
    if (!reader.Read())
        return false;

    const gdcm::DataSet &ds = reader.GetFile().GetDataSet();

    record.patientName = readTag(ds, 0x0010, 0x0010);
    record.patientId = readTag(ds, 0x0010, 0x0020);
    record.studyDate = readTag(ds, 0x0008, 0x0020);
    record.modality = readTag(ds, 0x0008, 0x0060);
    record.studyDescription = readTag(ds, 0x0008, 0x1030);
    record.seriesDescription = readTag(ds, 0x0008, 0x103e);
    record.patientAge = readTag(ds, 0x0010, 0x1010);
    record.patientBirthDate = readTag(ds, 0x0010, 0x0030);
    record.accessionNumber = readTag(ds, 0x0008, 0x0050);
    record.studyId = readTag(ds, 0x0020, 0x0010);
    record.referringPhysician = readTag(ds, 0x0008, 0x0090);
    record.performingPhysician = readTag(ds, 0x0008, 0x1050);
    record.institutionName = readTag(ds, 0x0008, 0x0080);
    record.studyInstanceUid = readTag(ds, 0x0020, 0x000d);
    record.seriesInstanceUid = readTag(ds, 0x0020, 0x000e);
    record.studyTime = readTag(ds, 0x0008, 0x0030);
    record.seriesNumber = readTag(ds, 0x0020, 0x0011);
    record.seriesDate = readTag(ds, 0x0008, 0x0021);
    record.seriesTime = readTag(ds, 0x0008, 0x0031);
    gdcm::Attribute<0x0028, 0x0010> rowsAttribute;
    rowsAttribute.SetFromDataSet(ds);
    gdcm::Attribute<0x0028, 0x0011> columnsAttribute;
    columnsAttribute.SetFromDataSet(ds);
    record.rows = static_cast<int>(rowsAttribute.GetValue());
    record.columns = static_cast<int>(columnsAttribute.GetValue());

    const QStringList spacingParts = readTag(ds, 0x0028, 0x0030).split(QLatin1Char('\\'), Qt::SkipEmptyParts);
    if (spacingParts.size() >= 2) {
        bool rowOk = false;
        bool columnOk = false;
        const double rowSpacing = spacingParts.at(0).toDouble(&rowOk);
        const double columnSpacing = spacingParts.at(1).toDouble(&columnOk);
        if (rowOk && rowSpacing > 0.0)
            record.rowSpacing = rowSpacing;
        if (columnOk && columnSpacing > 0.0)
            record.columnSpacing = columnSpacing;
    }

    if (instanceNumber)
        *instanceNumber = readTag(ds, 0x0020, 0x0013);

    const bool hasPixelData = ds.FindDataElement(gdcm::Tag(0x7fe0, 0x0010));
    if (hasPixelData && record.rows > 0 && record.columns > 0)
        return true;
    // Non-image composite objects worth indexing in the browser: RTSTRUCT
    // carries contours, reports and PDFs open in their own window.
    record.rows = record.columns = 0;
    const QString sopClass = readTag(ds, 0x0008, 0x0016);
    if (sopClass.startsWith(QLatin1String("1.2.840.10008.5.1.4.1.1.88.")) || sopClass == QLatin1String("1.2.840.10008.5.1.4.1.1.104.1"))
        return true;
    return record.modality.compare(QStringLiteral("RTSTRUCT"), Qt::CaseInsensitive) == 0;
}

QVector<StudyRecord> DicomScanner::scanPaths(const QStringList &paths, const ProgressCallback &progress)
{
    QStringList files;
    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (info.isFile()) {
            files << info.absoluteFilePath();
        } else if (info.isDir()) {
            QDirIterator it(info.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext())
                files << it.next();
        }
    }

    files.removeDuplicates();
    QCollator collator;
    collator.setNumericMode(true);
    std::sort(files.begin(), files.end(), collator);

    QHash<QString, int> seriesIndex;
    QHash<QString, int> instanceNumbers;
    QVector<StudyRecord> records;
    int scanned = 0;

    for (const QString &file : files) {
        if (progress)
            progress(scanned, files.size(), file);

        StudyRecord metadata;
        QString instanceText;
        if (!DicomScanner::readMetadata(file, metadata, &instanceText)) {
            ++scanned;
            continue;
        }

        QString seriesKey = metadata.seriesInstanceUid;
        if (seriesKey.isEmpty())
            seriesKey = metadata.studyInstanceUid + QLatin1Char('|') + QFileInfo(file).absolutePath();
        if (seriesKey.isEmpty())
            seriesKey = file;

        int index = seriesIndex.value(seriesKey, -1);
        if (index < 0) {
            metadata.seriesKey = seriesKey;
            metadata.filePaths << file;
            records << metadata;
            seriesIndex.insert(seriesKey, records.size() - 1);
        } else {
            records[index].filePaths << file;
            if (records[index].seriesDescription.isEmpty())
                records[index].seriesDescription = metadata.seriesDescription;
            if (records[index].modality.isEmpty())
                records[index].modality = metadata.modality;
        }

        bool numericInstance = false;
        const int instance = instanceText.toInt(&numericInstance);
        instanceNumbers.insert(file, numericInstance ? instance : std::numeric_limits<int>::max());

        ++scanned;
    }

    for (StudyRecord &record : records) {
        std::sort(record.filePaths.begin(), record.filePaths.end(), [&instanceNumbers, &collator](const QString &left, const QString &right) {
            const int leftInstance = instanceNumbers.value(left, std::numeric_limits<int>::max());
            const int rightInstance = instanceNumbers.value(right, std::numeric_limits<int>::max());
            if (leftInstance != rightInstance)
                return leftInstance < rightInstance;
            return collator.compare(left, right) < 0;
        });
    }

    std::sort(records.begin(), records.end(), [](const StudyRecord &a, const StudyRecord &b) {
        const int patientCompare = a.displayPatient().compare(b.displayPatient(), Qt::CaseInsensitive);
        if (patientCompare != 0)
            return patientCompare < 0;
        const int dateCompare = b.studyDate.compare(a.studyDate);
        if (dateCompare != 0)
            return dateCompare < 0;
        return a.displaySeries().compare(b.displaySeries(), Qt::CaseInsensitive) < 0;
    });

    if (progress)
        progress(files.size(), files.size(), QString());

    return records;
}

namespace
{

gdcm::SmartPointer<gdcm::SequenceOfItems> sequenceAt(const gdcm::DataSet &ds, unsigned short group, unsigned short element)
{
    const gdcm::Tag tag(group, element);
    if (!ds.FindDataElement(tag))
        return {};
    return ds.GetDataElement(tag).GetValueAsSQ();
}

} // namespace

QVector<DicomScanner::RtContour> DicomScanner::extractRtContours(const QString &path)
{
    QVector<RtContour> contours;

    gdcm::Reader reader;
    reader.SetFileName(path.toUtf8().constData());
    if (!reader.Read())
        return contours;

    const gdcm::DataSet &ds = reader.GetFile().GetDataSet();

    // ROI number -> ROI name, from StructureSetROISequence (3006,0020)
    QHash<int, QString> roiNames;
    if (gdcm::SmartPointer<gdcm::SequenceOfItems> roiSequence = sequenceAt(ds, 0x3006, 0x0020)) {
        for (unsigned int i = 0; i < roiSequence->GetNumberOfItems(); ++i) {
            const gdcm::DataSet &item = roiSequence->GetItem(i + 1).GetNestedDataSet();
            const int number = readTag(item, 0x3006, 0x0022).toInt(); // ROINumber
            roiNames.insert(number, readTag(item, 0x3006, 0x0026));   // ROIName
        }
    }

    gdcm::SmartPointer<gdcm::SequenceOfItems> roiContours = sequenceAt(ds, 0x3006, 0x0039);
    if (!roiContours)
        return contours;

    for (unsigned int i = 0; i < roiContours->GetNumberOfItems(); ++i) {
        const gdcm::DataSet &roiItem = roiContours->GetItem(i + 1).GetNestedDataSet();
        const int roiNumber = readTag(roiItem, 0x3006, 0x0084).toInt(); // ReferencedROINumber
        const QString roiName = roiNames.value(roiNumber);

        gdcm::SmartPointer<gdcm::SequenceOfItems> contourSequence = sequenceAt(roiItem, 0x3006, 0x0040);
        if (!contourSequence)
            continue;

        for (unsigned int j = 0; j < contourSequence->GetNumberOfItems(); ++j) {
            const gdcm::DataSet &contourItem = contourSequence->GetItem(j + 1).GetNestedDataSet();
            const QStringList values = readTag(contourItem, 0x3006, 0x0050) // ContourData
                .split(QLatin1Char('\\'), Qt::SkipEmptyParts);
            if (values.size() < 6)
                continue;

            RtContour contour;
            contour.roiName = roiName;
            contour.roiNumber = roiNumber;
            contour.geometricType = readTag(contourItem, 0x3006, 0x0042); // ContourGeometricType
            contour.points.reserve(values.size());
            for (const QString &value : values)
                contour.points << value.toDouble();
            contours << contour;
        }
    }

    return contours;
}
