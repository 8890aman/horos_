#include "DicomTagEditor.h"

#include "DicomText.h"

#include <gdcmDataSet.h>
#include <gdcmFile.h>
#include <gdcmReader.h>
#include <gdcmTag.h>
#include <gdcmWriter.h>

#include <QFile>
#include <QFileInfo>

namespace
{

gdcm::Tag tagForField(DicomTagEditor::Field field)
{
    switch (field) {
    case DicomTagEditor::Field::ReferringPhysician:  return gdcm::Tag(0x0008, 0x0090);
    case DicomTagEditor::Field::PerformingPhysician: return gdcm::Tag(0x0008, 0x1050);
    case DicomTagEditor::Field::PhysiciansOfRecord:  return gdcm::Tag(0x0008, 0x1048);
    case DicomTagEditor::Field::ReadingPhysician:    return gdcm::Tag(0x0008, 0x1060);
    case DicomTagEditor::Field::OperatorsName:       return gdcm::Tag(0x0008, 0x1070);
    case DicomTagEditor::Field::InstitutionName:     return gdcm::Tag(0x0008, 0x0080);
    case DicomTagEditor::Field::AccessionNumber:     return gdcm::Tag(0x0008, 0x0050);
    case DicomTagEditor::Field::StudyDescription:    return gdcm::Tag(0x0008, 0x1030);
    case DicomTagEditor::Field::RequestingPhysician: return gdcm::Tag(0x0032, 0x1032);
    }
    return gdcm::Tag(0xffff, 0xffff);
}

QString currentTagValue(const gdcm::DataSet &ds, DicomTagEditor::Field field)
{
    return DicomText::value(ds, tagForField(field));
}

} // namespace

QString DicomTagEditor::tagName(Field field)
{
    switch (field) {
    case Field::ReferringPhysician:  return QStringLiteral("Referring Physician's Name (0008,0090)");
    case Field::PerformingPhysician: return QStringLiteral("Performing Physicians' Name (0008,1050)");
    case Field::PhysiciansOfRecord:  return QStringLiteral("Physician(s) of Record (0008,1048)");
    case Field::ReadingPhysician:    return QStringLiteral("Physician(s) Reading Study (0008,1060)");
    case Field::OperatorsName:       return QStringLiteral("Operators' Name (0008,1070)");
    case Field::InstitutionName:     return QStringLiteral("Institution Name (0008,0080)");
    case Field::AccessionNumber:     return QStringLiteral("Accession Number (0008,0050)");
    case Field::StudyDescription:    return QStringLiteral("Study Description (0008,1030)");
    case Field::RequestingPhysician: return QStringLiteral("Requesting Physician (0032,1032)");
    }
    return {};
}

QString DicomTagEditor::readTag(const QString &filePath, Field field)
{
    gdcm::Reader reader;
    reader.SetFileName(filePath.toUtf8().constData());
    if (!reader.Read())
        return {};
    return currentTagValue(reader.GetFile().GetDataSet(), field);
}

bool DicomTagEditor::backupFile(const QString &path)
{
    const QString backupPath = path + QStringLiteral(".radiova-bak");
    if (QFileInfo::exists(backupPath))
        return true; // keep the original backup untouched on re-edits
    return QFile::copy(path, backupPath);
}

bool DicomTagEditor::writeTagValue(const QString &path, Field field, const QString &value, QString *error)
{
    gdcm::Reader reader;
    reader.SetFileName(path.toUtf8().constData());
    if (!reader.Read()) {
        if (error) *error = QStringLiteral("GDCM could not read %1").arg(path);
        return false;
    }

    gdcm::File &file = reader.GetFile();
    gdcm::DataSet &ds = file.GetDataSet();
    if (!DicomText::put(ds, tagForField(field), value)) {
        if (error) *error = QStringLiteral("%1 cannot hold these letters: it uses the character set %2").arg(path, QString::fromLatin1(DicomText::characterSet(ds)));
        return false;
    }

    gdcm::Writer writer;
    writer.SetFileName(path.toUtf8().constData());
    writer.SetFile(file);
    if (!writer.Write()) {
        if (error) *error = QStringLiteral("GDCM could not write %1").arg(path);
        return false;
    }
    return true;
}

DicomTagEditor::TagEditResult DicomTagEditor::setTagInFiles(const QStringList &filePaths, Field field, const QString &newValue)
{
    TagEditResult result;
    for (const QString &path : filePaths) {
        if (!backupFile(path)) {
            ++result.filesFailed;
            result.errors << QStringLiteral("Could not create backup for %1 — file left unchanged").arg(path);
            continue;
        }
        QString error;
        if (!writeTagValue(path, field, newValue, &error)) {
            ++result.filesFailed;
            result.errors << error;
            continue;
        }
        ++result.filesOk;
        ++result.tagsChanged;
    }
    return result;
}

DicomTagEditor::TagEditResult DicomTagEditor::findReplaceInFiles(const QStringList &filePaths, Field field, const QString &find, const QString &replace)
{
    TagEditResult result;
    if (find.isEmpty())
        return result;

    for (const QString &path : filePaths) {
        gdcm::Reader reader;
        reader.SetFileName(path.toUtf8().constData());
        if (!reader.Read()) {
            ++result.filesFailed;
            result.errors << QStringLiteral("GDCM could not read %1").arg(path);
            continue;
        }

        const QString current = currentTagValue(reader.GetFile().GetDataSet(), field);
        if (!current.contains(find, Qt::CaseInsensitive))
            continue; // nothing to do in this file

        const QString replaced = QString(current).replace(find, replace, Qt::CaseInsensitive);
        if (replaced == current)
            continue;

        if (!backupFile(path)) {
            ++result.filesFailed;
            result.errors << QStringLiteral("Could not create backup for %1 — file left unchanged").arg(path);
            continue;
        }

        QString error;
        if (!writeTagValue(path, field, replaced, &error)) {
            ++result.filesFailed;
            result.errors << error;
            continue;
        }
        ++result.filesOk;
        ++result.tagsChanged;
    }
    return result;
}
