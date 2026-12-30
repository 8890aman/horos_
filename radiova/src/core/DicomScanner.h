#pragma once

#include "StudyRecord.h"

#include <QVector>
#include <functional>

namespace gdcm
{
class DataSet;
}

class DicomScanner
{
public:
    using ProgressCallback = std::function<void(int scanned, int total, const QString &path)>;

    // One closed-planar contour extracted from an RTSTRUCT file.
    // points holds flattened patient-space triplets (x0,y0,z0,x1,y1,z1,...).
    struct RtContour
    {
        QString roiName;
        int roiNumber = -1;
        QString geometricType;
        QVector<double> points;
    };

    static QVector<StudyRecord> scanPaths(const QStringList &paths, const ProgressCallback &progress = {});
    static bool readMetadata(const QString &path, StudyRecord &record, QString *instanceNumber = nullptr);

    // Parse an RTSTRUCT file: StructureSetROISequence (3006,0020) for ROI names,
    // ROIContourSequence (3006,0039) -> ContourSequence (3006,0040) -> ContourData (3006,0050).
    static QVector<RtContour> extractRtContours(const QString &path);

private:
    static QString readTag(const class gdcm::DataSet &ds, unsigned short group, unsigned short element);
};
