#pragma once

#include "DicomImageReader.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <array>

// Agatston scoring of plaques that a person has pointed at. Nothing counts by
// itself: bone, valves and contrast are above 130 HU too, and only the reader
// can tell them from a coronary plaque.
class CalciumScore
{
public:
    static constexpr int kThreshold = 130;          // HU
    static constexpr double kMinimumArea = 1.0;     // mm2 in one slice
    // Larger than this is bone or contrast.
    static constexpr double kLargestArea = 200.0;    // mm2 in one slice
    static constexpr double kLargestPlaque = 3000.0; // mm3

    enum Artery { LeftMain, LeftAnterior, Circumflex, Right, ArteryCount };
    static QString arteryName(int artery);

    // The part of a plaque in one slice.
    struct Region
    {
        int slice = 0;
        QVector<int> pixels; // y * width + x
        double area = 0.0;   // mm2
        int maximum = 0;     // HU
    };
    struct Plaque
    {
        int artery = LeftMain;
        QVector<Region> regions;
    };
    struct Totals
    {
        int plaques = 0;
        double agatston = 0.0;
        double volume = 0.0; // mm3
    };

    explicit CalciumScore(DicomImageReader::VolumeData volume = {}) : m_volume(std::move(volume)) {}
    const DicomImageReader::VolumeData &volume() const { return m_volume; }

    // The plaque at a pixel, followed through the neighbouring slices. When
    // it touches a large bright structure only this slice is taken. Empty
    // when there is nothing to score there; `note` says why.
    Plaque plaqueAt(int slice, int x, int y, QString *note = nullptr) const;

    // Adds the plaque, or removes the one already at that place.
    bool toggle(int slice, int x, int y, int artery, QString *note = nullptr);
    void clear() { m_plaques.clear(); }
    const QVector<Plaque> &plaques() const { return m_plaques; }

    // 1 to 4 by the brightest pixel.
    static int densityFactor(int maximum);
    double agatston(const Plaque &plaque) const;
    double volumeOf(const Plaque &plaque) const;
    Totals totals(int artery = -1) const; // -1: all
    static QString category(double agatston);

    // What makes this series unsuited to a standard score.
    static QStringList warnings(const DicomImageReader &reader, double sliceSpacing);

private:
    Region regionAt(int slice, int seed) const;
    int valueAt(int slice, int pixel) const
    {
        return m_volume.voxels[size_t(slice) * m_volume.width * m_volume.height + size_t(pixel)];
    }

    DicomImageReader::VolumeData m_volume;
    QVector<Plaque> m_plaques;
};
