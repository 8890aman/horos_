#pragma once

#include <QHash>
#include <QImage>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>
#include <vector>

class DicomImageReader
{
public:
    enum class ClutMode { Grayscale, Inverted, HotMetal, Rainbow, Nih, Fire };
    enum class SlabMode { None, Mip, MinIp, Mean };
    struct DicomTagEntry {
        QString name;
        QString tag;
        QString value;
        QVector<DicomTagEntry> children;
    };
    struct VolumeData {
        int width = 0;
        int height = 0;
        int depth = 0;
        double spacingX = 1.0;
        double spacingY = 1.0;
        double spacingZ = 1.0;
        std::vector<int16_t> voxels;
        // True when slices were reversed so volume +z runs toward the head.
        bool stackReversed = false;
        bool valid() const { return width > 0 && height > 0 && depth > 1 && voxels.size() == static_cast<size_t>(width) * height * depth; }
        int frameIndexForSlice(int slice, int frameCount) const
        {
            if (frameCount <= 0)
                return 0;
            int index = slice < 0 ? 0 : (slice >= frameCount ? frameCount - 1 : slice);
            if (stackReversed)
                index = frameCount - 1 - index;
            return index;
        }
    };

    struct OverlayPlane
    {
        int rows = 0;
        int columns = 0;
        int originRow = 1;   // 1-based, DICOM OverlayOrigin
        int originColumn = 1;
        QByteArray bits;     // bit-packed, LSB first (60xx,3000)
    };

    struct RawImage
    {
        std::vector<char> bytes;
        int width = 0;
        int height = 0;
        int frames = 1;
        int samplesPerPixel = 1;
        int bytesPerSample = 1;
        int planarConfiguration = 0;
        int scalarType = 0;
        bool monochrome1 = false;
        bool color = false;
        double slope = 1.0;
        double intercept = 0.0;
        // VOI LUT (0028,3010): stored pixel -> LUT index -> output sample.
        std::vector<unsigned int> voiLut;
        int voiLutFirstMapped = 0;
        int voiLutBits = 0;
        QVector<OverlayPlane> overlays;
    };

    bool loadSeries(const QStringList &filePaths);
    int frameCount() const;
    // Applies a colour map (or inversion) to a windowed grayscale image.
    static QImage colorize(const QImage &gray, ClutMode clut);
    QImage frameAt(int index, double windowCenter, double windowWidth, ClutMode clut = ClutMode::Grayscale, SlabMode slabMode = SlabMode::None, int slabThickness = 1) const;
    QSize imageSize() const;
    double defaultWindowCenter() const;
    double defaultWindowWidth() const;
    QString errorString() const;
    bool pixelValueAt(int index, int x, int y, double &rescaledValue) const;
    // Every rescaled value of one monochrome frame, row by row.
    bool frameValues(int index, std::vector<float> &values) const;
    // False when the default window is only a guess from the first image.
    bool windowInHeader() const { return m_windowInHeader; }
    // Replaces one frame in memory until the series is loaded again.
    bool setFrameValues(int index, const std::vector<float> &values);
    bool setPixelValueAt(int index, int x, int y, double rescaledValue); // in-memory only, mono frames
    QString filePathAt(int index) const;
    bool framePositionAt(int index, double position[3]) const; // ImagePositionPatient
    bool frameOrientationAt(int index, double rowDir[3], double colDir[3]) const; // (0020,0037)
    int instanceNumberAt(int index) const;       // (0020,0013), index+1 fallback
    double sliceLocationAt(int index) const;     // (0020,1041), NaN when absent
    QString tagValueAt(int index, unsigned short group, unsigned short element) const;
    QString modality() const;
    QString rescaleUnits() const;                // (0054,1001), e.g. "BQML"
    double suvBwFactor() const;                  // weight*1000/decayedDose, 0 when n/a

    // XA-style mask subtraction: subtract rescaled mask frame, offset by its mean.
    void setSubtractionMask(int frameIndex);     // -1 clears
    void setSubtractionShift(int dx, int dy);
    bool subtractionActive() const;
    int subtractionMaskFrame() const;
    void setDisplayOverlays(bool on);
    bool displayOverlays() const;
    void setUseVoiLut(bool on);

    VolumeData buildVolume(double rowSpacing, double columnSpacing, std::function<void(int, int)> progress = {}) const;

    static QVector<DicomTagEntry> readAllDicomTags(const QString &filePath);
    static QImage seriesThumbnail(const QString &seriesKey, const QStringList &filePaths, const QSize &maxSize);

private:
    struct FrameLocation
    {
        QString filePath;
        int frame = 0;
    };

    struct DecodedImage
    {
        QImage image;
        double minimum = 0.0;
        double maximum = 0.0;
        bool valid = false;
    };

    DecodedImage decodeFrame(const QString &filePath, int frameIndex, double windowCenter, double windowWidth) const;
    std::shared_ptr<RawImage> rawImageForPath(const QString &filePath) const;
    void cacheRawImage(const QString &filePath, const std::shared_ptr<RawImage> &raw) const;
    void loadSeriesMetadata(const QString &firstPath);

    QVector<FrameLocation> m_frames;
    QSize m_imageSize;
    double m_defaultCenter = 128.0;
    double m_defaultWidth = 256.0;
    bool m_windowInHeader = false;
    QString m_errorString;
    QString m_modality;
    QString m_rescaleUnits;
    double m_suvBwFactor = 0.0;
    int m_subtractionMask = -1;
    double m_subtractionOffset = 0.0;
    int m_subtractionShiftX = 0;
    int m_subtractionShiftY = 0;
    bool m_displayOverlays = true;
    bool m_useVoiLut = true;
    QHash<QString, std::shared_ptr<RawImage>> m_edited; // changed in memory; never dropped to save space
    mutable QHash<QString, std::shared_ptr<RawImage>> m_sliceCache;
    mutable QList<QString> m_sliceCacheLru;
    mutable QHash<QString, QHash<quint32, QString>> m_tagCache; // file -> (group<<16|element) -> value
};
