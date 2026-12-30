#pragma once

#include <QString>
#include <QStringList>

// Turns files that are not DICOM into new DICOM files of a stated patient:
// NIfTI volumes, pictures and PDF documents.
class FileConverter
{
public:
    enum class Kind { None, Nifti, Picture, Pdf };

    // What the files themselves cannot say.
    struct Patient
    {
        QString name;
        QString id;
        QString birthDate; // yyyyMMdd
        QString sex;
        QString studyInstanceUid; // empty: a new study
        QString studyDescription;
        QString studyDate; // yyyyMMdd
        QString studyTime;
        QString accessionNumber;
        QString modality; // of a NIfTI volume: CT, MR, PT or OT
    };

    static Kind kindOf(const QString &path);
    static QString newUid();
    // Writes the DICOM files into `folder` and returns them. Empty on
    // failure, with nothing left behind.
    static QStringList convert(const QString &path, const Patient &patient, int seriesNumber,
                               const QString &folder, QString *errorMessage = nullptr);
};
