#pragma once

#include <QString>
#include <QStringList>

// In-place DICOM metadata write-back engine.
// Writes corrected values into existing files and keeps a one-time
// '<file>.radiova-bak' backup of the original alongside each file.
class DicomTagEditor
{
public:
    // Editable fields exposed to the UI.
    enum class Field {
        ReferringPhysician,   // (0008,0090) Referring Physician's Name
        PerformingPhysician,  // (0008,1050) Performing Physicians' Name
        PhysiciansOfRecord,   // (0008,1048) Physician(s) of Record
        ReadingPhysician,     // (0008,1060) Name of Physician(s) Reading Study
        OperatorsName,        // (0008,1070) Operators' Name
        InstitutionName,      // (0008,0080) Institution Name
        AccessionNumber,      // (0008,0050) Accession Number
        StudyDescription,     // (0008,1030) Study Description
        RequestingPhysician   // (0032,1032) Requesting Physician
    };

    struct TagEditResult
    {
        int filesOk = 0;       // files that were read + written successfully
        int filesFailed = 0;   // files that could not be read/backed-up/written
        int tagsChanged = 0;   // files actually modified
        QStringList errors;
    };

    // Write newValue into field's DICOM tag for every file in filePaths (in place).
    static TagEditResult setTagInFiles(const QStringList &filePaths, Field field, const QString &newValue);

    // Find & replace: scans each file's existing tag value for find (case-insensitive,
    // whole-string or substring) and writes the replaced value back.
    // Only writes files that changed.
    static TagEditResult findReplaceInFiles(const QStringList &filePaths, Field field, const QString &find, const QString &replace);

    // Read the current value of field's tag from a single file (empty if absent/unreadable).
    static QString readTag(const QString &filePath, Field field);

    // Human-readable label for UI lists.
    static QString tagName(Field field);

private:
    static bool backupFile(const QString &path);
    static bool writeTagValue(const QString &path, Field field, const QString &value, QString *error);
};
