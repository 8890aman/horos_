#pragma once

#include "Anonymizer.h"
#include "StudyRecord.h"

#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

// Batch export of study/series records to image files, DICOM copies,
// MJPEG-AVI movies and CSV listings.
class BatchExporter : public QObject
{
    Q_OBJECT

public:
    enum class ImageFormat { Jpeg, Tiff, Png };

    using ProgressCallback = std::function<void(int done, int total, const QString &path)>;

    explicit BatchExporter(QObject *parent = nullptr);

    // Renders every frame of the series and writes patient_series_0001.<ext>
    // files into destDir. Returns an empty string on success, else an error.
    QString exportImages(const StudyRecord &record, ImageFormat format, const QString &destDir,
                         const ProgressCallback &progress = {});

    // Copies the record's DICOM files into destDir, keeping their names.
    // With anonymize=true the copies are anonymized via Anonymizer instead.
    QString exportDicomFiles(const StudyRecord &record, const QString &destDir,
                             bool anonymize = false, const Anonymizer::Options &options = Anonymizer::Options(),
                             const ProgressCallback &progress = {});

    // Writes every frame as a JPEG-encoded frame of an MJPEG AVI file.
    QString exportMovie(const StudyRecord &record, const QString &destPath, int fps = 10,
                        const ProgressCallback &progress = {});

    // One CSV row per record: patient/study/series metadata + image count.
    static QString exportCsv(const QVector<StudyRecord> &records, const QString &destPath);

    static QString extensionFor(ImageFormat format);

private:
    Anonymizer m_anonymizer; // one for all series, so that a study stays one study

signals:
    void progress(int done, int total, const QString &path);
    void finished(const QString &path);
    void failed(const QString &error);
};
