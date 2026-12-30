#pragma once

#include "StudyRecord.h"

#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

// "Burn to CD" support, pragmatic implementation: builds a DICOM media
// folder (STD-GEN-CD style) inside a destination directory — the study
// files are copied under 8.3-style uppercase names and a DICOMDIR index
// file is generated via gdcm::DICOMDIRGenerator. The resulting folder can
// be burned to CD/DVD/USB with any OS burning tool.
class MediaBurner : public QObject
{
    Q_OBJECT

public:
    using ProgressCallback = std::function<void(int done, int total, const QString &path)>;

    explicit MediaBurner(QObject *parent = nullptr);

    // Copies every file of the given records into destDir using
    // PAxxxx/STxxxx/SExxxx/IMxxxxxx names and writes a DICOMDIR at the root.
    // Returns an empty string on success, else an error description.
    QString buildMediaFolder(const QVector<StudyRecord> &records, const QString &destDir,
                             const ProgressCallback &progress = {});

signals:
    void progress(int done, int total, const QString &path);
    void finished(const QString &path);
    void failed(const QString &error);
};
