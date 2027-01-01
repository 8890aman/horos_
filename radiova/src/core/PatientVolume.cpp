#include "PatientVolume.h"

#include <QStringList>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace
{
double dot(const Vec3 &a, const Vec3 &b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vec3 cross(const Vec3 &a, const Vec3 &b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Vec3 minus(const Vec3 &a, const Vec3 &b)
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

bool normalize(Vec3 &v)
{
    const double length = std::sqrt(dot(v, v));
    if (!(length > 1e-6))
        return false;
    for (double &c : v)
        c /= length;
    return true;
}

// Pixel Spacing is "between rows \ between columns".
bool pixelSpacing(const DicomImageReader &reader, int index, double &dx, double &dy)
{
    const QStringList parts = reader.tagValueAt(index, 0x0028, 0x0030).split(QLatin1Char('\\'));
    if (parts.size() < 2)
        return false;
    bool okRow = false, okCol = false;
    dy = parts[0].trimmed().toDouble(&okRow);
    dx = parts[1].trimmed().toDouble(&okCol);
    return okRow && okCol && dx > 0.0 && dy > 0.0;
}

// Read through the tag cache: framePositionAt() opens the file every time.
bool framePlane(const DicomImageReader &reader, int index, Vec3 &position, Vec3 &row, Vec3 &col)
{
    const QStringList parts = reader.tagValueAt(index, 0x0020, 0x0032).split(QLatin1Char('\\'));
    if (parts.size() < 3)
        return false;
    for (int i = 0; i < 3; ++i) {
        bool ok = false;
        position[i] = parts[i].trimmed().toDouble(&ok);
        if (!ok)
            return false;
    }
    return reader.frameOrientationAt(index, row.data(), col.data()) && normalize(row) && normalize(col)
        && std::abs(dot(row, col)) < 1e-2;
}

template <typename Line>
void forEachRow(int height, Line line)
{
    std::vector<int> rows(static_cast<size_t>(std::max(0, height)));
    std::iota(rows.begin(), rows.end(), 0);
    QtConcurrent::blockingMap(rows, [&line](int &y) { line(y); });
}
}

Vec3 PlaneGrid::pointAt(double x, double y) const
{
    return {origin[0] + du[0] * x + dv[0] * y, origin[1] + du[1] * x + dv[1] * y, origin[2] + du[2] * x + dv[2] * y};
}

PlaneGrid PlaneGrid::ofFrame(const DicomImageReader &reader, int index)
{
    PlaneGrid grid;
    Vec3 row, col;
    double dx = 0.0, dy = 0.0;
    if (!framePlane(reader, index, grid.origin, row, col) || !pixelSpacing(reader, index, dx, dy))
        return {};
    for (int i = 0; i < 3; ++i) {
        grid.du[i] = row[i] * dx;
        grid.dv[i] = col[i] * dy;
    }
    grid.width = reader.imageSize().width();
    grid.height = reader.imageSize().height();
    return grid;
}

PlaneGrid PlaneGrid::ofReformat(const DicomImageReader &reader, const DicomImageReader::VolumeData &volume,
                                int orientation, int index, int rows)
{
    if (!volume.valid() || rows < 1 || (orientation != 1 && orientation != 2))
        return {};
    const int count = reader.frameCount();
    const PlaneGrid top = ofFrame(reader, volume.frameIndexForSlice(volume.depth - 1, count));
    const PlaneGrid bottom = ofFrame(reader, volume.frameIndexForSlice(0, count));
    if (!top.valid() || !bottom.valid())
        return {};
    PlaneGrid grid;
    grid.origin = orientation == 1 ? top.pointAt(0, index) : top.pointAt(index, 0);
    grid.du = orientation == 1 ? top.du : top.dv;
    for (int i = 0; i < 3; ++i)
        grid.dv[i] = (bottom.origin[i] - top.origin[i]) / std::max(1, rows - 1);
    grid.width = orientation == 1 ? volume.width : volume.height;
    grid.height = rows;
    return grid;
}

PatientVolume PatientVolume::fromReader(const DicomImageReader &reader, QString *errorMessage,
                                        const std::function<void(int, int)> &progress)
{
    const auto fail = [errorMessage](const QString &text) {
        if (errorMessage)
            *errorMessage = text;
        return PatientVolume();
    };

    struct Slice { int index; double z; Vec3 position; };
    std::vector<Slice> slices;
    PatientVolume volume;
    const int frameCount = reader.frameCount();
    for (int i = 0; i < frameCount; ++i) {
        if (progress)
            progress(i, std::max(1, frameCount * 2));
        Vec3 position, row, col;
        if (!framePlane(reader, i, position, row, col))
            return fail(QStringLiteral("This series has images without a position in the patient."));
        if (slices.empty()) {
            volume.m_row = row;
            volume.m_col = col;
            volume.m_normal = cross(row, col);
            if (!pixelSpacing(reader, i, volume.m_dx, volume.m_dy))
                return fail(QStringLiteral("This series has no pixel spacing."));
        } else if (dot(row, volume.m_row) < 0.9999 || dot(col, volume.m_col) < 0.9999) {
            return fail(QStringLiteral("The images of this series are not parallel."));
        }
        slices.push_back({i, dot(position, volume.m_normal), position});
    }
    if (slices.size() < 2)
        return fail(QStringLiteral("This series needs at least two images."));

    std::stable_sort(slices.begin(), slices.end(), [](const Slice &a, const Slice &b) { return a.z < b.z; });
    const size_t all = slices.size();
    slices.erase(std::unique(slices.begin(), slices.end(),
                             [](const Slice &a, const Slice &b) { return std::abs(a.z - b.z) < 1e-3; }),
                 slices.end());
    volume.m_repeated = int(all - slices.size());
    if (slices.size() < 2)
        return fail(QStringLiteral("All images of this series are at one position."));

    volume.m_width = reader.imageSize().width();
    volume.m_height = reader.imageSize().height();
    volume.m_origin = slices.front().position;
    volume.m_frameOfReference = reader.tagValueAt(slices.front().index, 0x0020, 0x0052);
    const size_t pixels = size_t(volume.m_width) * volume.m_height;
    volume.m_voxels.resize(pixels * slices.size());
    std::vector<float> values;
    std::vector<double> gaps;
    const int workTotal = std::max(1, frameCount + int(slices.size()));
    for (size_t k = 0; k < slices.size(); ++k) {
        if (progress)
            progress(frameCount + int(k), workTotal);
        if (!reader.frameValues(slices[k].index, values) || values.size() != pixels)
            return fail(QStringLiteral("The images of this series differ in size or cannot be read."));
        float largest = 0.0f;
        for (float v : values)
            largest = std::max(largest, std::abs(v));
        // Whole numbers in range, as in CT, are kept exactly.
        const double scale = largest > 32767.0f ? largest / 32767.0 : (reader.modality() == QLatin1String("CT") || largest <= 0.0f ? 1.0 : largest / 32767.0);
        int16_t *out = volume.m_voxels.data() + k * pixels;
        for (size_t i = 0; i < pixels; ++i)
            out[i] = int16_t(std::lround(std::clamp(values[i] / scale, -32767.0, 32767.0)));
        const Vec3 offset = minus(slices[k].position, volume.m_origin);
        volume.m_scale.push_back(scale);
        volume.m_z.push_back(dot(offset, volume.m_normal));
        volume.m_shiftX.push_back(dot(offset, volume.m_row));
        volume.m_shiftY.push_back(dot(offset, volume.m_col));
        if (k > 0)
            gaps.push_back(volume.m_z[k] - volume.m_z[k - 1]);
    }
    std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
    // Do not invent anatomy across a missing block of slices.
    volume.m_gapLimit = gaps[gaps.size() / 2] * 3.0;
    if (progress)
        progress(workTotal, workTotal);
    return volume;
}

bool PatientVolume::sample(const Vec3 &point, double &value) const
{
    if (!valid())
        return false;
    const Vec3 q = minus(point, m_origin);
    const double n = dot(q, m_normal);
    const int last = depth() - 1;
    // Half a slice beyond the outer centres still belongs to those slices.
    if (n < -(m_z[1] - m_z[0]) / 2.0 || n > m_z[last] + (m_z[last] - m_z[last - 1]) / 2.0)
        return false;
    const int upper = std::clamp(int(std::upper_bound(m_z.begin(), m_z.end(), n) - m_z.begin()), 1, last);
    const int lower = upper - 1;
    const double gap = m_z[upper] - m_z[lower];
    const double t = std::clamp((n - m_z[lower]) / gap, 0.0, 1.0);
    if (gap > m_gapLimit && t > 0.0 && t < 1.0)
        return false;

    const double u = dot(q, m_row);
    const double v = dot(q, m_col);
    double result = 0.0;
    for (int side = 0; side < 2; ++side) {
        const int k = side ? upper : lower;
        const double weight = side ? t : 1.0 - t;
        if (weight <= 0.0)
            continue;
        double x = (u - m_shiftX[k]) / m_dx;
        double y = (v - m_shiftY[k]) / m_dy;
        if (x < -0.5 || y < -0.5 || x > m_width - 0.5 || y > m_height - 0.5)
            return false;
        x = std::clamp(x, 0.0, double(m_width - 1));
        y = std::clamp(y, 0.0, double(m_height - 1));
        const int x0 = std::min(int(x), std::max(0, m_width - 2));
        const int y0 = std::min(int(y), std::max(0, m_height - 2));
        const int x1 = std::min(x0 + 1, m_width - 1);
        const int y1 = std::min(y0 + 1, m_height - 1);
        const double fx = x - x0;
        const double fy = y - y0;
        const int16_t *s = m_voxels.data() + size_t(k) * m_width * m_height;
        const auto at = [&](int px, int py) { return double(s[size_t(py) * m_width + px]); };
        const double top = at(x0, y0) * (1 - fx) + at(x1, y0) * fx;
        const double bottom = at(x0, y1) * (1 - fx) + at(x1, y1) * fx;
        result += weight * m_scale[k] * (top * (1 - fy) + bottom * fy);
    }
    value = result;
    return true;
}

void PatientVolume::bounds(Vec3 &low, Vec3 &high) const
{
    low.fill(std::numeric_limits<double>::max());
    high.fill(std::numeric_limits<double>::lowest());
    for (int k : {0, depth() - 1}) {
        for (int x : {0, m_width - 1}) {
            for (int y : {0, m_height - 1}) {
                const double u = m_shiftX[k] + x * m_dx;
                const double v = m_shiftY[k] + y * m_dy;
                for (int i = 0; i < 3; ++i) {
                    const double c = m_origin[i] + m_row[i] * u + m_col[i] * v + m_normal[i] * m_z[k];
                    low[i] = std::min(low[i], c);
                    high[i] = std::max(high[i], c);
                }
            }
        }
    }
}

double PatientVolume::smallestSpacing() const
{
    double spacing = std::min(m_dx, m_dy);
    for (size_t k = 1; k < m_z.size(); ++k)
        spacing = std::min(spacing, m_z[k] - m_z[k - 1]);
    return std::max(0.1, spacing);
}

void PatientVolume::petWindow(const DicomImageReader &reader, double &center, double &width) const
{
    if (reader.suvBwFactor() > 0.0) {
        width = 6.0 / reader.suvBwFactor();
        center = width / 2.0;
        return;
    }
    if (reader.windowInHeader()) {
        center = reader.defaultWindowCenter();
        width = reader.defaultWindowWidth();
        return;
    }
    std::vector<float> values;
    const size_t pixels = size_t(m_width) * m_height;
    const size_t step = std::max<size_t>(1, m_voxels.size() / 200000);
    for (size_t i = 0; i < m_voxels.size(); i += step) {
        const double value = m_voxels[i] * m_scale[i / pixels];
        if (value > 0.0)
            values.push_back(float(value));
    }
    width = 1.0;
    if (!values.empty()) {
        const auto nth = values.begin() + std::ptrdiff_t(double(values.size() - 1) * 0.995);
        std::nth_element(values.begin(), nth, values.end());
        width = std::max(1e-6, double(*nth));
    }
    center = width / 2.0;
}

QImage PatientVolume::renderGray(const PlaneGrid &grid, double center, double width) const
{
    if (!valid() || !grid.valid())
        return {};
    QImage image(grid.width, grid.height, QImage::Format_Grayscale8);
    uchar *bits = image.bits();
    const qsizetype stride = image.bytesPerLine();
    const double low = center - width / 2.0;
    const double scale = 255.0 / std::max(1e-9, width);
    forEachRow(grid.height, [&](int y) {
        uchar *line = bits + y * stride;
        for (int x = 0; x < grid.width; ++x) {
            double value = 0.0;
            line[x] = sample(grid.pointAt(x, y), value) ? uchar(std::clamp((value - low) * scale, 0.0, 255.0)) : uchar(0);
        }
    });
    return image;
}

QImage PatientVolume::renderOverlay(const PlaneGrid &grid, double center, double width,
                                    DicomImageReader::ClutMode clut) const
{
    if (!valid() || !grid.valid())
        return {};
    QImage ramp(256, 1, QImage::Format_Grayscale8);
    for (int i = 0; i < 256; ++i)
        ramp.scanLine(0)[i] = uchar(i);
    const QImage colours = DicomImageReader::colorize(ramp, clut).convertToFormat(QImage::Format_ARGB32);
    const QRgb *lut = reinterpret_cast<const QRgb *>(colours.constScanLine(0));

    QImage image(grid.width, grid.height, QImage::Format_ARGB32_Premultiplied);
    uchar *bits = image.bits();
    const qsizetype stride = image.bytesPerLine();
    const double low = center - width / 2.0;
    const double scale = 255.0 / std::max(1e-9, width);
    forEachRow(grid.height, [&](int y) {
        QRgb *line = reinterpret_cast<QRgb *>(bits + y * stride);
        for (int x = 0; x < grid.width; ++x) {
            double value = 0.0;
            line[x] = sample(grid.pointAt(x, y), value)
                ? (lut[int(std::clamp((value - low) * scale, 0.0, 255.0))] | 0xff000000u)
                : 0u;
        }
    });
    return image;
}

bool PatientVolume::sameSpace(const QString &frameOfReferenceA, const QString &frameOfReferenceB)
{
    return frameOfReferenceA.isEmpty() || frameOfReferenceB.isEmpty() || frameOfReferenceA == frameOfReferenceB;
}
