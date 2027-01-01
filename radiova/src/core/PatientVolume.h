#pragma once

#include "DicomImageReader.h"

#include <QImage>
#include <QString>

#include <array>
#include <functional>
#include <cstdint>
#include <vector>

using Vec3 = std::array<double, 3>;

// A flat grid of points in DICOM patient coordinates (LPS, mm).
struct PlaneGrid
{
    Vec3 origin{};  // centre of pixel (0, 0)
    Vec3 du{};      // step to the next column
    Vec3 dv{};      // step to the next row
    int width = 0;
    int height = 0;

    bool valid() const { return width > 0 && height > 0; }
    Vec3 pointAt(double x, double y) const;

    // The grid of one frame's own pixels. Invalid when the file has no
    // position, orientation or pixel spacing.
    static PlaneGrid ofFrame(const DicomImageReader &reader, int index);
    // The grid of a coronal (1) or sagittal (2) picture cut from `volume`,
    // drawn head up with `rows` lines.
    static PlaneGrid ofReformat(const DicomImageReader &reader, const DicomImageReader::VolumeData &volume,
                                int orientation, int index, int rows);
};

// A stack of parallel slices placed in patient coordinates, so that two
// series can be compared at the same anatomical point whatever their matrix,
// spacing, coverage or slice order.
class PatientVolume
{
public:
    static PatientVolume fromReader(const DicomImageReader &reader, QString *errorMessage = nullptr,
                                    const std::function<void(int, int)> &progress = {});

    bool valid() const { return m_width > 0 && m_height > 0 && m_z.size() >= 2; }
    int width() const { return m_width; }
    int height() const { return m_height; }
    int depth() const { return int(m_z.size()); }
    const QString &frameOfReference() const { return m_frameOfReference; }
    // Frames left out because another frame is at the same position, as in
    // dynamic or gated series.
    int repeatedFrames() const { return m_repeated; }

    // Trilinear value at a patient point; false outside the scanned volume.
    bool sample(const Vec3 &point, double &value) const;

    // Smallest and largest patient coordinates of the voxel centres.
    void bounds(Vec3 &low, Vec3 &high) const;
    double smallestSpacing() const;
    // Window that shows uptake: SUV 0 to 6 when the factor is known,
    // otherwise the scanner's window, or zero up to the 99.5th percentile.
    void petWindow(const DicomImageReader &reader, double &center, double &width) const;

    QImage renderGray(const PlaneGrid &grid, double center, double width) const;
    // Coloured, and fully transparent wherever this volume has no data.
    QImage renderOverlay(const PlaneGrid &grid, double center, double width,
                         DicomImageReader::ClutMode clut = DicomImageReader::ClutMode::HotMetal) const;

    // False only when both series name a frame of reference and they differ.
    static bool sameSpace(const QString &frameOfReferenceA, const QString &frameOfReferenceB);

private:
    int m_width = 0;
    int m_height = 0;
    double m_dx = 1.0; // mm between columns
    double m_dy = 1.0; // mm between rows
    Vec3 m_origin{};   // first voxel of the lowest slice
    Vec3 m_row{};
    Vec3 m_col{};
    Vec3 m_normal{};
    std::vector<double> m_z;        // mm along the normal, ascending
    std::vector<double> m_shiftX;   // in-plane start of each slice (gantry tilt)
    std::vector<double> m_shiftY;
    std::vector<double> m_scale;    // per slice, so large values are not clipped
    std::vector<int16_t> m_voxels;
    double m_gapLimit = 0.0;
    QString m_frameOfReference;
    int m_repeated = 0;
};
