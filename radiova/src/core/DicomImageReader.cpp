#include "DicomImageReader.h"

#include <gdcmByteValue.h>
#include <gdcmDataElement.h>
#include <gdcmDataSet.h>
#include <gdcmDictEntry.h>
#include <gdcmDicts.h>
#include <gdcmFile.h>
#include <gdcmFileMetaInformation.h>
#include <gdcmGlobal.h>
#include <gdcmImage.h>
#include <gdcmImageReader.h>
#include <gdcmItem.h>
#include <gdcmPixelFormat.h>
#include <gdcmReader.h>
#include <gdcmSequenceOfFragments.h>
#include <gdcmSequenceOfItems.h>
#include <gdcmStringFilter.h>
#include <gdcmTag.h>
#include <gdcmVR.h>

#include <QColor>
#include <QDebug>
#include <QThread>
#include <QtConcurrentMap>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace
{

thread_local bool tUseVoiLut = true;

constexpr int sliceCacheCapacity = 64;

QString readTag(const gdcm::DataSet &ds, unsigned short group, unsigned short element)
{
    const gdcm::Tag tag(group, element);
    if (!ds.FindDataElement(tag))
        return {};

    const gdcm::DataElement &dataElement = ds.GetDataElement(tag);
    const gdcm::ByteValue *byteValue = dataElement.GetByteValue();
    if (!byteValue || !byteValue->GetPointer() || byteValue->GetLength() == 0)
        return {};

    QByteArray bytes(byteValue->GetPointer(), static_cast<int>(byteValue->GetLength()));
    while (bytes.endsWith('\0') || bytes.endsWith(' '))
        bytes.chop(1);
    return QString::fromLatin1(bytes).trimmed();
}

double firstNumericValue(const QString &value, double fallback)
{
    const QStringList parts = value.split(QLatin1Char('\\'), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return fallback;
    bool ok = false;
    const double number = parts.first().trimmed().toDouble(&ok);
    return ok ? number : fallback;
}

// Reads up to maxCount little-endian integers of 1/2/4 bytes from a binary tag.
QVector<qint64> binaryInts(const gdcm::DataSet &ds, unsigned short group, unsigned short element, int maxCount)
{
    QVector<qint64> out;
    const gdcm::Tag tag(group, element);
    if (!ds.FindDataElement(tag))
        return out;
    const gdcm::ByteValue *bv = ds.GetDataElement(tag).GetByteValue();
    if (!bv || !bv->GetPointer() || bv->GetLength() < 2)
        return out;
    const int width = bv->GetLength() >= 4 * maxCount && maxCount > 0 ? 4 : 2;
    const int count = std::min<int>(maxCount, bv->GetLength() / width);
    for (int i = 0; i < count; ++i) {
        if (width == 4) {
            quint32 v = 0;
            std::memcpy(&v, bv->GetPointer() + i * 4, 4);
            out << static_cast<qint64>(v);
        } else {
            quint16 v = 0;
            std::memcpy(&v, bv->GetPointer() + i * 2, 2);
            out << static_cast<qint64>(v);
        }
    }
    return out;
}

void parseVoiLut(const gdcm::DataSet &ds, DicomImageReader::RawImage &raw)
{
    const gdcm::Tag seqTag(0x0028, 0x3010);
    if (!ds.FindDataElement(seqTag))
        return;
    const gdcm::SequenceOfItems *seq = ds.GetDataElement(seqTag).GetValueAsSQ();
    if (!seq || seq->GetNumberOfItems() < 1)
        return;
    const gdcm::DataSet &item = seq->GetItem(1).GetNestedDataSet();

    const QVector<qint64> descriptor = binaryInts(item, 0x0028, 0x1101, 3); // grayscale descriptors
    if (descriptor.size() < 3)
        return;
    const qint64 entryCount = descriptor[0] == 0 ? 65536 : descriptor[0];
    raw.voiLutFirstMapped = static_cast<int>(descriptor[1]);
    raw.voiLutBits = static_cast<int>(descriptor[2]);

    const gdcm::Tag dataTag(0x0028, 0x3006);
    if (!item.FindDataElement(dataTag))
        return;
    const gdcm::ByteValue *bv = item.GetDataElement(dataTag).GetByteValue();
    if (!bv || !bv->GetPointer() || bv->GetLength() == 0)
        return;
    const int length = static_cast<int>(bv->GetLength());
    const int count = static_cast<int>(std::min<qint64>(entryCount, length));
    raw.voiLut.resize(count);
    if (length >= count * 2) {
        for (int i = 0; i < count; ++i) {
            quint16 v = 0;
            std::memcpy(&v, bv->GetPointer() + i * 2, 2);
            raw.voiLut[i] = v;
        }
    } else {
        for (int i = 0; i < count; ++i)
            raw.voiLut[i] = static_cast<unsigned char>(bv->GetPointer()[i]);
    }
}

void parseOverlayPlanes(const gdcm::DataSet &ds, DicomImageReader::RawImage &raw)
{
    for (unsigned short group = 0x6000; group <= 0x601e; group += 2) {
        const gdcm::Tag dataTag(group, 0x3000);
        if (!ds.FindDataElement(dataTag))
            continue;
        const gdcm::ByteValue *bv = ds.GetDataElement(dataTag).GetByteValue();
        if (!bv || !bv->GetPointer() || bv->GetLength() == 0)
            continue;
        DicomImageReader::OverlayPlane plane;
        const QVector<qint64> dims = binaryInts(ds, group, 0x0010, 1);
        const QVector<qint64> cols = binaryInts(ds, group, 0x0011, 1);
        const QVector<qint64> origin = binaryInts(ds, group, 0x0050, 2);
        plane.rows = dims.isEmpty() ? raw.height : static_cast<int>(dims[0]);
        plane.columns = cols.isEmpty() ? raw.width : static_cast<int>(cols[0]);
        if (origin.size() >= 2) {
            plane.originRow = static_cast<int>(static_cast<qint16>(origin[0]));
            plane.originColumn = static_cast<int>(static_cast<qint16>(origin[1]));
        }
        if (plane.rows <= 0 || plane.columns <= 0 || plane.rows * plane.columns > 16 * 1024 * 1024)
            continue;
        plane.bits = QByteArray(bv->GetPointer(), static_cast<int>(bv->GetLength()));
        raw.overlays << plane;
    }
}

double parseDicomTime(const QString &text)
{
    if (text.size() < 6)
        return std::numeric_limits<double>::quiet_NaN();
    bool ok = true;
    const double h = text.mid(0, 2).toDouble(&ok); if (!ok) return std::numeric_limits<double>::quiet_NaN();
    const double m = text.mid(2, 2).toDouble(&ok); if (!ok) return std::numeric_limits<double>::quiet_NaN();
    const double s = text.mid(4).toDouble(&ok);    if (!ok) return std::numeric_limits<double>::quiet_NaN();
    return h * 3600.0 + m * 60.0 + s;
}

size_t scalarStorageBytes(int type)
{
    switch (static_cast<gdcm::PixelFormat::ScalarType>(type)) {
    case gdcm::PixelFormat::UINT8:
    case gdcm::PixelFormat::INT8:
    case gdcm::PixelFormat::SINGLEBIT:
        return 1;
    case gdcm::PixelFormat::UINT12:
    case gdcm::PixelFormat::INT12:
    case gdcm::PixelFormat::UINT16:
    case gdcm::PixelFormat::INT16:
    case gdcm::PixelFormat::FLOAT16:
        return 2;
    case gdcm::PixelFormat::UINT32:
    case gdcm::PixelFormat::INT32:
    case gdcm::PixelFormat::FLOAT32:
        return 4;
    case gdcm::PixelFormat::UINT64:
    case gdcm::PixelFormat::INT64:
    case gdcm::PixelFormat::FLOAT64:
        return 8;
    default:
        return 2;
    }
}

bool readRawImageWithWindow(const QString &filePath, DicomImageReader::RawImage &raw,
                            double &windowCenter, double &windowWidth, QString &error)
{
    gdcm::ImageReader reader;
    reader.SetFileName(filePath.toUtf8().constData());
    if (!reader.Read()) {
        error = QStringLiteral("GDCM could not read image data from %1").arg(filePath);
        return false;
    }

    const gdcm::DataSet &ds = reader.GetFile().GetDataSet();
    windowCenter = std::numeric_limits<double>::quiet_NaN();
    windowWidth = std::numeric_limits<double>::quiet_NaN();
    const QString centerText = readTag(ds, 0x0028, 0x1050);
    const QString widthText = readTag(ds, 0x0028, 0x1051);
    if (!centerText.isEmpty())
        windowCenter = firstNumericValue(centerText, windowCenter);
    if (!widthText.isEmpty())
        windowWidth = firstNumericValue(widthText, windowWidth);

    const gdcm::Image &image = reader.GetImage();
    raw.width = static_cast<int>(image.GetColumns());
    raw.height = static_cast<int>(image.GetRows());
    raw.frames = image.GetNumberOfDimensions() >= 3 ? static_cast<int>(image.GetDimension(2)) : 1;
    raw.samplesPerPixel = static_cast<int>(image.GetPixelFormat().GetSamplesPerPixel());
    raw.scalarType = static_cast<int>(image.GetPixelFormat().GetScalarType());
    raw.bytesPerSample = static_cast<int>(scalarStorageBytes(raw.scalarType));
    raw.planarConfiguration = static_cast<int>(image.GetPlanarConfiguration());
    raw.monochrome1 = image.GetPhotometricInterpretation() == gdcm::PhotometricInterpretation::MONOCHROME1;
    raw.color = raw.samplesPerPixel >= 3 || image.GetPhotometricInterpretation() == gdcm::PhotometricInterpretation::RGB;
    raw.slope = image.GetSlope() == 0.0 ? 1.0 : image.GetSlope();
    raw.intercept = image.GetIntercept();

    if (raw.width <= 0 || raw.height <= 0) {
        error = QStringLiteral("DICOM image has invalid dimensions in %1").arg(filePath);
        return false;
    }

    const unsigned long length = image.GetBufferLength();
    if (length == 0 || length > static_cast<unsigned long>(std::numeric_limits<int>::max())) {
        error = QStringLiteral("DICOM image buffer is empty or too large in %1").arg(filePath);
        return false;
    }

    raw.bytes.resize(static_cast<size_t>(length));
    if (!image.GetBuffer(raw.bytes.data())) {
        error = QStringLiteral("GDCM could not decode pixel data in %1").arg(filePath);
        return false;
    }

    parseVoiLut(ds, raw);
    parseOverlayPlanes(ds, raw);
    return true;
}

template<typename T>
T readSample(const char *base)
{
    T value{};
    std::memcpy(&value, base, sizeof(T));
    return value;
}

template<typename T>
void minMaxGray(const DicomImageReader::RawImage &raw, int frameIndex, double &minimum, double &maximum)
{
    const size_t pixelsPerFrame = static_cast<size_t>(raw.width) * static_cast<size_t>(raw.height);
    const size_t frameSize = pixelsPerFrame * static_cast<size_t>(raw.samplesPerPixel) * sizeof(T);
    const size_t offset = static_cast<size_t>(frameIndex) * frameSize;
    if (offset + frameSize > raw.bytes.size()) {
        minimum = 0.0;
        maximum = 0.0;
        return;
    }

    minimum = std::numeric_limits<double>::max();
    maximum = std::numeric_limits<double>::lowest();
    const char *base = raw.bytes.data() + offset;
    for (size_t i = 0; i < pixelsPerFrame; ++i) {
        const double value = static_cast<double>(readSample<T>(base + i * sizeof(T))) * raw.slope + raw.intercept;
        minimum = std::min(minimum, value);
        maximum = std::max(maximum, value);
    }
}

void minMaxFrame(const DicomImageReader::RawImage &raw, int frameIndex, double &minimum, double &maximum)
{
    if (raw.color) {
        minimum = 0.0;
        maximum = 255.0;
        return;
    }

    switch (static_cast<gdcm::PixelFormat::ScalarType>(raw.scalarType)) {
    case gdcm::PixelFormat::UINT8:
        minMaxGray<uint8_t>(raw, frameIndex, minimum, maximum);
        break;
    case gdcm::PixelFormat::INT8:
        minMaxGray<int8_t>(raw, frameIndex, minimum, maximum);
        break;
    case gdcm::PixelFormat::INT16:
        minMaxGray<int16_t>(raw, frameIndex, minimum, maximum);
        break;
    case gdcm::PixelFormat::UINT32:
        minMaxGray<uint32_t>(raw, frameIndex, minimum, maximum);
        break;
    case gdcm::PixelFormat::INT32:
        minMaxGray<int32_t>(raw, frameIndex, minimum, maximum);
        break;
    case gdcm::PixelFormat::FLOAT32:
        minMaxGray<float>(raw, frameIndex, minimum, maximum);
        break;
    case gdcm::PixelFormat::UINT16:
    default:
        minMaxGray<uint16_t>(raw, frameIndex, minimum, maximum);
        break;
    }
}

template<typename T>
QImage renderGray(const DicomImageReader::RawImage &raw, int frameIndex, double windowCenter, double windowWidth)
{
    QImage output(raw.width, raw.height, QImage::Format_Grayscale8);
    if (output.isNull())
        return {};

    const size_t pixelsPerFrame = static_cast<size_t>(raw.width) * static_cast<size_t>(raw.height);
    const size_t frameSize = pixelsPerFrame * static_cast<size_t>(raw.samplesPerPixel) * sizeof(T);
    const size_t offset = static_cast<size_t>(frameIndex) * frameSize;
    if (offset + frameSize > raw.bytes.size())
        return {};

    if (windowWidth <= 0.0 || !std::isfinite(windowWidth))
        windowWidth = 1.0;
    const double low = windowCenter - windowWidth / 2.0;
    const double invWidth = 255.0 / windowWidth;
    const double scale = raw.slope * invWidth;
    const double bias = (raw.intercept - low) * invWidth;
    const char *base = raw.bytes.data() + offset;

    // VOI LUT (0028,3010) takes precedence over linear windowing (DICOM C.11.2.1.2).
    const bool hasVoiLut = tUseVoiLut && !raw.voiLut.empty();
    const double lutScale = hasVoiLut
        ? 255.0 / std::max(1.0, (raw.voiLutBits > 0 && raw.voiLutBits <= 16)
                                    ? static_cast<double>((1u << raw.voiLutBits) - 1u)
                                    : static_cast<double>(raw.voiLut.size() - 1))
        : 1.0;

    for (int y = 0; y < raw.height; ++y) {
        uchar *line = output.scanLine(y);
        for (int x = 0; x < raw.width; ++x) {
            const size_t pixel = static_cast<size_t>(y) * raw.width + x;
            const double value = static_cast<double>(readSample<T>(base + pixel * sizeof(T)));
            uchar gray;
            if (hasVoiLut) {
                const long lutIndex = std::clamp(std::lround(value) - static_cast<long>(raw.voiLutFirstMapped),
                                                 0L, static_cast<long>(raw.voiLut.size()) - 1);
                gray = static_cast<uchar>(std::clamp(raw.voiLut[lutIndex] * lutScale, 0.0, 255.0) + 0.5);
            } else {
                gray = static_cast<uchar>(std::clamp(value * scale + bias, 0.0, 255.0) + 0.5);
            }
            if (raw.monochrome1)
                gray = static_cast<uchar>(255 - gray);
            line[x] = gray;
        }
    }

    return output;
}

// Renders `raw` minus `mask` (rescaled values) + offset — XA-style DSA.
template<typename T>
QImage renderGraySub(const DicomImageReader::RawImage &raw, int frameIndex,
                     const DicomImageReader::RawImage &mask, int maskFrame,
                     double offset, double windowCenter, double windowWidth,
                     int shiftX = 0, int shiftY = 0)
{
    if (mask.width != raw.width || mask.height != raw.height || mask.scalarType != raw.scalarType)
        return {};
    QImage output(raw.width, raw.height, QImage::Format_Grayscale8);
    if (output.isNull())
        return {};

    const size_t pixelsPerFrame = static_cast<size_t>(raw.width) * static_cast<size_t>(raw.height);
    const size_t frameSize = pixelsPerFrame * static_cast<size_t>(raw.samplesPerPixel) * sizeof(T);
    const size_t maskFrameSize = pixelsPerFrame * static_cast<size_t>(mask.samplesPerPixel) * sizeof(T);
    const size_t offsetBytes = static_cast<size_t>(frameIndex) * frameSize;
    const size_t maskOffset = static_cast<size_t>(maskFrame) * maskFrameSize;
    if (offsetBytes + frameSize > raw.bytes.size() || maskOffset + maskFrameSize > mask.bytes.size())
        return {};

    if (windowWidth <= 0.0 || !std::isfinite(windowWidth))
        windowWidth = 1.0;
    const double low = windowCenter - windowWidth / 2.0;
    const double invWidth = 255.0 / windowWidth;
    const char *base = raw.bytes.data() + offsetBytes;
    const char *maskBase = mask.bytes.data() + maskOffset;
    const double maskScale = mask.slope;
    const double maskBias = mask.intercept;

    for (int y = 0; y < raw.height; ++y) {
        uchar *line = output.scanLine(y);
        for (int x = 0; x < raw.width; ++x) {
            const size_t pixel = static_cast<size_t>(y) * raw.width + x;
            const int maskX = std::clamp(x - shiftX, 0, raw.width - 1);
            const int maskY = std::clamp(y - shiftY, 0, raw.height - 1);
            const size_t maskPixel = static_cast<size_t>(maskY) * raw.width + maskX;
            const double value = static_cast<double>(readSample<T>(base + pixel * sizeof(T))) * raw.slope + raw.intercept;
            const double maskValue = static_cast<double>(readSample<T>(maskBase + maskPixel * static_cast<size_t>(mask.samplesPerPixel) * sizeof(T)))
                                     * maskScale + maskBias;
            const uchar gray = static_cast<uchar>(std::clamp((value - maskValue + offset - low) * invWidth, 0.0, 255.0) + 0.5);
            line[x] = gray;
        }
    }
    return output;
}

QImage renderSubtractedFrame(const DicomImageReader::RawImage &raw, int frameIndex,
                             const DicomImageReader::RawImage &mask, int maskFrame,
                             double offset, double windowCenter, double windowWidth,
                             int shiftX, int shiftY)
{
    switch (static_cast<gdcm::PixelFormat::ScalarType>(raw.scalarType)) {
    case gdcm::PixelFormat::UINT8:  return renderGraySub<uint8_t>(raw, frameIndex, mask, maskFrame, offset, windowCenter, windowWidth, shiftX, shiftY);
    case gdcm::PixelFormat::INT8:   return renderGraySub<int8_t>(raw, frameIndex, mask, maskFrame, offset, windowCenter, windowWidth, shiftX, shiftY);
    case gdcm::PixelFormat::INT16:  return renderGraySub<int16_t>(raw, frameIndex, mask, maskFrame, offset, windowCenter, windowWidth, shiftX, shiftY);
    case gdcm::PixelFormat::UINT32: return renderGraySub<uint32_t>(raw, frameIndex, mask, maskFrame, offset, windowCenter, windowWidth, shiftX, shiftY);
    case gdcm::PixelFormat::INT32:  return renderGraySub<int32_t>(raw, frameIndex, mask, maskFrame, offset, windowCenter, windowWidth, shiftX, shiftY);
    case gdcm::PixelFormat::FLOAT32:return renderGraySub<float>(raw, frameIndex, mask, maskFrame, offset, windowCenter, windowWidth, shiftX, shiftY);
    case gdcm::PixelFormat::UINT16:
    default:                        return renderGraySub<uint16_t>(raw, frameIndex, mask, maskFrame, offset, windowCenter, windowWidth, shiftX, shiftY);
    }
}

template<typename T>
double meanRescaled(const DicomImageReader::RawImage &raw, int frameIndex)
{
    const size_t pixelsPerFrame = static_cast<size_t>(raw.width) * static_cast<size_t>(raw.height);
    const size_t frameSize = pixelsPerFrame * static_cast<size_t>(raw.samplesPerPixel) * sizeof(T);
    const size_t offset = static_cast<size_t>(frameIndex) * frameSize;
    if (offset + frameSize > raw.bytes.size() || pixelsPerFrame == 0)
        return 0.0;
    const char *base = raw.bytes.data() + offset;
    double sum = 0.0;
    for (size_t i = 0; i < pixelsPerFrame; ++i)
        sum += static_cast<double>(readSample<T>(base + i * sizeof(T))) * raw.slope + raw.intercept;
    return sum / static_cast<double>(pixelsPerFrame);
}

double frameMean(const DicomImageReader::RawImage &raw, int frameIndex)
{
    switch (static_cast<gdcm::PixelFormat::ScalarType>(raw.scalarType)) {
    case gdcm::PixelFormat::UINT8:  return meanRescaled<uint8_t>(raw, frameIndex);
    case gdcm::PixelFormat::INT8:   return meanRescaled<int8_t>(raw, frameIndex);
    case gdcm::PixelFormat::INT16:  return meanRescaled<int16_t>(raw, frameIndex);
    case gdcm::PixelFormat::UINT32: return meanRescaled<uint32_t>(raw, frameIndex);
    case gdcm::PixelFormat::INT32:  return meanRescaled<int32_t>(raw, frameIndex);
    case gdcm::PixelFormat::FLOAT32:return meanRescaled<float>(raw, frameIndex);
    case gdcm::PixelFormat::UINT16:
    default:                        return meanRescaled<uint16_t>(raw, frameIndex);
    }
}

void compositeOverlays(QImage &image, const QVector<DicomImageReader::OverlayPlane> &overlays)
{
    if (overlays.isEmpty() || image.isNull())
        return;
    if (image.format() != QImage::Format_ARGB32)
        image = image.convertToFormat(QImage::Format_ARGB32);
    const QRgb color = qRgb(255, 156, 40);
    for (const DicomImageReader::OverlayPlane &plane : overlays) {
        const int srcTop = std::max(0, 1 - plane.originRow);
        const int srcLeft = std::max(0, 1 - plane.originColumn);
        const int rows = std::min(plane.rows, image.height() - (plane.originRow - 1));
        const int columns = std::min(plane.columns, image.width() - (plane.originColumn - 1));
        for (int r = srcTop; r < rows; ++r) {
            for (int c = srcLeft; c < columns; ++c) {
                const int bitIndex = r * plane.columns + c;
                const int byteIndex = bitIndex >> 3;
                if (byteIndex >= plane.bits.size())
                    continue;
                if (!(static_cast<unsigned char>(plane.bits.at(byteIndex)) & (1u << (bitIndex & 7))))
                    continue;
                const int y = plane.originRow - 1 + r;
                const int x = plane.originColumn - 1 + c;
                if (x >= 0 && y >= 0 && x < image.width() && y < image.height())
                    image.setPixel(x, y, color);
            }
        }
    }
}

QImage renderColor(const DicomImageReader::RawImage &raw, int frameIndex)
{
    QImage output(raw.width, raw.height, QImage::Format_RGB888);
    if (output.isNull())
        return {};

    const size_t pixelsPerFrame = static_cast<size_t>(raw.width) * static_cast<size_t>(raw.height);
    const size_t samples = static_cast<size_t>(raw.samplesPerPixel);
    const size_t sampleBytes = static_cast<size_t>(raw.bytesPerSample);
    const size_t frameSize = pixelsPerFrame * samples * sampleBytes;
    const size_t offset = static_cast<size_t>(frameIndex) * frameSize;
    if (offset + frameSize > raw.bytes.size())
        return {};

    const char *base = raw.bytes.data() + offset;
    const double scale = sampleBytes == 1 ? 1.0 : 255.0 / 65535.0;

    for (int y = 0; y < raw.height; ++y) {
        uchar *line = output.scanLine(y);
        for (int x = 0; x < raw.width; ++x) {
            const size_t pixel = static_cast<size_t>(y) * raw.width + x;
            double channel[3] = {0.0, 0.0, 0.0};
            for (size_t c = 0; c < 3; ++c) {
                size_t sampleIndex = 0;
                if (raw.planarConfiguration == 1)
                    sampleIndex = c * pixelsPerFrame + pixel;
                else
                    sampleIndex = pixel * samples + c;

                const char *sample = base + sampleIndex * sampleBytes;
                if (sampleBytes == 1)
                    channel[c] = static_cast<unsigned char>(*sample);
                else if (static_cast<gdcm::PixelFormat::ScalarType>(raw.scalarType) == gdcm::PixelFormat::INT16)
                    channel[c] = std::clamp(readSample<int16_t>(sample) * scale, 0.0, 255.0);
                else
                    channel[c] = std::clamp(readSample<uint16_t>(sample) * scale, 0.0, 255.0);
            }
            line[x * 3 + 0] = static_cast<uchar>(std::clamp(channel[0], 0.0, 255.0));
            line[x * 3 + 1] = static_cast<uchar>(std::clamp(channel[1], 0.0, 255.0));
            line[x * 3 + 2] = static_cast<uchar>(std::clamp(channel[2], 0.0, 255.0));
        }
    }

    return output;
}

QImage renderFrame(const DicomImageReader::RawImage &raw, int frameIndex, double windowCenter, double windowWidth)
{
    if (raw.color)
        return renderColor(raw, frameIndex);

    switch (static_cast<gdcm::PixelFormat::ScalarType>(raw.scalarType)) {
    case gdcm::PixelFormat::UINT8:
        return renderGray<uint8_t>(raw, frameIndex, windowCenter, windowWidth);
    case gdcm::PixelFormat::INT8:
        return renderGray<int8_t>(raw, frameIndex, windowCenter, windowWidth);
    case gdcm::PixelFormat::INT16:
        return renderGray<int16_t>(raw, frameIndex, windowCenter, windowWidth);
    case gdcm::PixelFormat::UINT32:
        return renderGray<uint32_t>(raw, frameIndex, windowCenter, windowWidth);
    case gdcm::PixelFormat::INT32:
        return renderGray<int32_t>(raw, frameIndex, windowCenter, windowWidth);
    case gdcm::PixelFormat::FLOAT32:
        return renderGray<float>(raw, frameIndex, windowCenter, windowWidth);
    case gdcm::PixelFormat::UINT16:
    default:
        return renderGray<uint16_t>(raw, frameIndex, windowCenter, windowWidth);
    }
}


template<typename T>
bool sampleValueAt(const DicomImageReader::RawImage &raw, int frameIndex, int x, int y, double &value)
{
    if (x < 0 || y < 0 || x >= raw.width || y >= raw.height)
        return false;
    const size_t pixelsPerFrame = static_cast<size_t>(raw.width) * static_cast<size_t>(raw.height);
    const size_t frameSize = pixelsPerFrame * static_cast<size_t>(raw.samplesPerPixel) * sizeof(T);
    const size_t pixel = static_cast<size_t>(y) * raw.width + x;
    const size_t offset = static_cast<size_t>(frameIndex) * frameSize + pixel * sizeof(T);
    if (offset + sizeof(T) > raw.bytes.size())
        return false;
    value = static_cast<double>(readSample<T>(raw.bytes.data() + offset)) * raw.slope + raw.intercept;
    return true;
}

bool rescaledValueAt(const DicomImageReader::RawImage &raw, int frameIndex, int x, int y, double &value)
{
    if (raw.color)
        return false;
    switch (static_cast<gdcm::PixelFormat::ScalarType>(raw.scalarType)) {
    case gdcm::PixelFormat::UINT8: return sampleValueAt<uint8_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::INT8: return sampleValueAt<int8_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::INT16: return sampleValueAt<int16_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::UINT32: return sampleValueAt<uint32_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::INT32: return sampleValueAt<int32_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::FLOAT32: return sampleValueAt<float>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::UINT16:
    default: return sampleValueAt<uint16_t>(raw, frameIndex, x, y, value);
    }
}

template<typename T>
bool writeSampleAt(DicomImageReader::RawImage &raw, int frameIndex, int x, int y, double rescaledValue)
{
    if (x < 0 || y < 0 || x >= raw.width || y >= raw.height)
        return false;
    const size_t pixelsPerFrame = static_cast<size_t>(raw.width) * static_cast<size_t>(raw.height);
    const size_t frameSize = pixelsPerFrame * static_cast<size_t>(raw.samplesPerPixel) * sizeof(T);
    const size_t pixel = static_cast<size_t>(y) * raw.width + x;
    const size_t offset = static_cast<size_t>(frameIndex) * frameSize + pixel * sizeof(T);
    if (offset + sizeof(T) > raw.bytes.size())
        return false;
    const double stored = raw.slope != 0.0 ? (rescaledValue - raw.intercept) / raw.slope : rescaledValue;
    T out;
    if constexpr (std::is_floating_point_v<T>)
        out = static_cast<T>(stored);
    else
        out = static_cast<T>(std::clamp(std::llround(stored),
                                        static_cast<long long>(std::numeric_limits<T>::lowest()),
                                        static_cast<long long>(std::numeric_limits<T>::max())));
    std::memcpy(raw.bytes.data() + offset, &out, sizeof(T));
    return true;
}

bool writeRescaledValueAt(DicomImageReader::RawImage &raw, int frameIndex, int x, int y, double value)
{
    if (raw.color)
        return false;
    switch (static_cast<gdcm::PixelFormat::ScalarType>(raw.scalarType)) {
    case gdcm::PixelFormat::UINT8: return writeSampleAt<uint8_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::INT8: return writeSampleAt<int8_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::INT16: return writeSampleAt<int16_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::UINT32: return writeSampleAt<uint32_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::INT32: return writeSampleAt<int32_t>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::FLOAT32: return writeSampleAt<float>(raw, frameIndex, x, y, value);
    case gdcm::PixelFormat::UINT16:
    default: return writeSampleAt<uint16_t>(raw, frameIndex, x, y, value);
    }
}

template<typename T>
bool appendSliceVoxels(const DicomImageReader::RawImage &raw, int frameIndex, int16_t *destination)
{
    const size_t count = static_cast<size_t>(raw.width) * raw.height;
    const size_t frameSize = count * static_cast<size_t>(raw.samplesPerPixel) * sizeof(T);
    const size_t offset = static_cast<size_t>(frameIndex) * frameSize;
    if (offset + frameSize > raw.bytes.size())
        return false;
    const char *base = raw.bytes.data() + offset;
    for (size_t i = 0; i < count; ++i) {
        const double value = static_cast<double>(readSample<T>(base + i * sizeof(T))) * raw.slope + raw.intercept;
        destination[i] = static_cast<int16_t>(std::clamp(std::lround(value), -32768L, 32767L));
    }
    return true;
}

bool appendVolumeSlice(const DicomImageReader::RawImage &raw, int frameIndex, int16_t *destination)
{
    switch (static_cast<gdcm::PixelFormat::ScalarType>(raw.scalarType)) {
    case gdcm::PixelFormat::UINT8: return appendSliceVoxels<uint8_t>(raw, frameIndex, destination);
    case gdcm::PixelFormat::INT8: return appendSliceVoxels<int8_t>(raw, frameIndex, destination);
    case gdcm::PixelFormat::INT16: return appendSliceVoxels<int16_t>(raw, frameIndex, destination);
    case gdcm::PixelFormat::UINT32: return appendSliceVoxels<uint32_t>(raw, frameIndex, destination);
    case gdcm::PixelFormat::INT32: return appendSliceVoxels<int32_t>(raw, frameIndex, destination);
    case gdcm::PixelFormat::FLOAT32: return appendSliceVoxels<float>(raw, frameIndex, destination);
    case gdcm::PixelFormat::UINT16:
    default: return appendSliceVoxels<uint16_t>(raw, frameIndex, destination);
    }
}

bool imagePositionAndThickness(const QString &filePath, double position[3], double &thickness)
{
    gdcm::Reader reader;
    reader.SetFileName(filePath.toUtf8().constData());
    if (!reader.Read())
        return false;
    const gdcm::DataSet &ds = reader.GetFile().GetDataSet();
    const QStringList parts = readTag(ds, 0x0020, 0x0032).split(QLatin1Char('\\'), Qt::SkipEmptyParts);
    thickness = firstNumericValue(readTag(ds, 0x0018, 0x0050), 0.0);
    if (parts.size() < 3)
        return false;
    bool ok = true;
    for (int i = 0; i < 3; ++i) {
        bool componentOk = false;
        position[i] = parts[i].toDouble(&componentOk);
        ok = ok && componentOk;
    }
    return ok;
}

using SlabInputs = QVector<std::pair<std::shared_ptr<DicomImageReader::RawImage>, int>>;

template<typename T>
QImage renderSlabGray(const SlabInputs &slices, int width, int height, DicomImageReader::SlabMode mode,
                      double windowCenter, double windowWidth)
{
    const size_t count = static_cast<size_t>(width) * height;
    std::vector<double> acc(count, mode == DicomImageReader::SlabMode::MinIp ? std::numeric_limits<double>::max()
                                                                            : std::numeric_limits<double>::lowest());
    if (mode == DicomImageReader::SlabMode::Mean)
        std::fill(acc.begin(), acc.end(), 0.0);

    int sliceCount = 0;
    for (const auto &entry : slices) {
        const auto &raw = entry.first;
        if (!raw || raw->width != width || raw->height != height)
            continue;
        const size_t frameSize = count * static_cast<size_t>(raw->samplesPerPixel) * sizeof(T);
        const size_t offset = static_cast<size_t>(entry.second) * frameSize;
        if (offset + frameSize > raw->bytes.size())
            continue;
        const char *base = raw->bytes.data() + offset;
        for (size_t i = 0; i < count; ++i) {
            const double value = static_cast<double>(readSample<T>(base + i * sizeof(T))) * raw->slope + raw->intercept;
            if (mode == DicomImageReader::SlabMode::Mip)
                acc[i] = std::max(acc[i], value);
            else if (mode == DicomImageReader::SlabMode::MinIp)
                acc[i] = std::min(acc[i], value);
            else
                acc[i] += value;
        }
        ++sliceCount;
    }
    if (sliceCount <= 0)
        return {};

    if (windowWidth <= 0.0 || !std::isfinite(windowWidth))
        windowWidth = 1.0;
    const double low = windowCenter - windowWidth / 2.0;
    const double invWidth = 255.0 / windowWidth;
    QImage output(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        uchar *line = output.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const size_t i = static_cast<size_t>(y) * width + x;
            double value = acc[i];
            if (mode == DicomImageReader::SlabMode::Mean)
                value /= sliceCount;
            line[x] = static_cast<uchar>(std::clamp((value - low) * invWidth, 0.0, 255.0) + 0.5);
        }
    }
    return output;
}

QImage renderSlab(const SlabInputs &slices, const DicomImageReader::RawImage &center, DicomImageReader::SlabMode mode,
                  double windowCenter, double windowWidth)
{
    switch (static_cast<gdcm::PixelFormat::ScalarType>(center.scalarType)) {
    case gdcm::PixelFormat::UINT8: return renderSlabGray<uint8_t>(slices, center.width, center.height, mode, windowCenter, windowWidth);
    case gdcm::PixelFormat::INT8: return renderSlabGray<int8_t>(slices, center.width, center.height, mode, windowCenter, windowWidth);
    case gdcm::PixelFormat::INT16: return renderSlabGray<int16_t>(slices, center.width, center.height, mode, windowCenter, windowWidth);
    case gdcm::PixelFormat::UINT32: return renderSlabGray<uint32_t>(slices, center.width, center.height, mode, windowCenter, windowWidth);
    case gdcm::PixelFormat::INT32: return renderSlabGray<int32_t>(slices, center.width, center.height, mode, windowCenter, windowWidth);
    case gdcm::PixelFormat::FLOAT32: return renderSlabGray<float>(slices, center.width, center.height, mode, windowCenter, windowWidth);
    case gdcm::PixelFormat::UINT16:
    default: return renderSlabGray<uint16_t>(slices, center.width, center.height, mode, windowCenter, windowWidth);
    }
}

QVector<QColor> makeHotMetalLut()
{
    QVector<QColor> lut(256);
    for (int i = 0; i < 256; ++i) {
        const int r = std::min(255, i * 2);
        const int g = std::clamp((i - 80) * 3, 0, 255);
        const int b = std::clamp((i - 170) * 3, 0, 255);
        lut[i] = QColor(r, g, b);
    }
    return lut;
}

QVector<QColor> makeRainbowLut()
{
    QVector<QColor> lut(256);
    for (int i = 0; i < 256; ++i)
        lut[i] = QColor::fromHsv(static_cast<int>((1.0 - i / 255.0) * 270.0) % 360, 255, 255);
    return lut;
}

QVector<QColor> makeNihLut()
{
    QVector<QColor> lut(256);
    for (int i = 0; i < 256; ++i)
        lut[i] = QColor(i / 3, std::min(255, i + 35), std::min(255, i * 2));
    return lut;
}

QVector<QColor> makeFireLut()
{
    QVector<QColor> lut(256);
    for (int i = 0; i < 256; ++i)
        lut[i] = QColor(std::min(255, i * 2), std::min(255, i), std::max(0, i - 170));
    return lut;
}

const QVector<QColor> &lutForMode(DicomImageReader::ClutMode mode)
{
    static const QVector<QColor> hot = makeHotMetalLut();
    static const QVector<QColor> rainbow = makeRainbowLut();
    static const QVector<QColor> nih = makeNihLut();
    static const QVector<QColor> fire = makeFireLut();
    switch (mode) {
    case DicomImageReader::ClutMode::HotMetal: return hot;
    case DicomImageReader::ClutMode::Rainbow: return rainbow;
    case DicomImageReader::ClutMode::Nih: return nih;
    case DicomImageReader::ClutMode::Fire: return fire;
    default: return hot;
    }
}

QImage applyClut(QImage image, DicomImageReader::ClutMode mode)
{
    if (image.isNull() || mode == DicomImageReader::ClutMode::Grayscale)
        return image;
    if (image.format() != QImage::Format_Grayscale8)
        image = image.convertToFormat(QImage::Format_Grayscale8);

    if (mode == DicomImageReader::ClutMode::Inverted) {
        for (int y = 0; y < image.height(); ++y) {
            uchar *line = image.scanLine(y);
            for (int x = 0; x < image.width(); ++x)
                line[x] = static_cast<uchar>(255 - line[x]);
        }
        return image;
    }

    const QVector<QColor> &lut = lutForMode(mode);
    QImage output(image.width(), image.height(), QImage::Format_RGB888);
    for (int y = 0; y < image.height(); ++y) {
        const uchar *source = image.constScanLine(y);
        uchar *target = output.scanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            const QColor &color = lut[source[x]];
            target[x * 3 + 0] = static_cast<uchar>(color.red());
            target[x * 3 + 1] = static_cast<uchar>(color.green());
            target[x * 3 + 2] = static_cast<uchar>(color.blue());
        }
    }
    return output;
}

} // namespace

bool DicomImageReader::loadSeries(const QStringList &filePaths)
{
    m_frames.clear();
    m_errorString.clear();
    m_imageSize = QSize();
    m_modality.clear();
    m_rescaleUnits.clear();
    m_suvBwFactor = 0.0;
    m_edited.clear();
    m_sliceCache.clear();
    m_sliceCacheLru.clear();
    m_tagCache.clear();
    m_subtractionMask = -1;
    m_subtractionOffset = 0.0;

    int firstReadableIndex = -1;
    QString firstPath;
    std::shared_ptr<RawImage> firstRaw;
    double taggedCenter = std::numeric_limits<double>::quiet_NaN();
    double taggedWidth = std::numeric_limits<double>::quiet_NaN();

    for (int i = 0; i < filePaths.size(); ++i) {
        auto raw = std::make_shared<RawImage>();
        QString error;
        double center = std::numeric_limits<double>::quiet_NaN();
        double width = std::numeric_limits<double>::quiet_NaN();
        if (!readRawImageWithWindow(filePaths.at(i), *raw, center, width, error)) {
            qWarning().noquote() << error;
            continue;
        }
        firstReadableIndex = i;
        firstPath = filePaths.at(i);
        firstRaw = raw;
        taggedCenter = center;
        taggedWidth = width;
        break;
    }

    if (!firstRaw) {
        m_errorString = QStringLiteral("No decodable DICOM image frames were found.");
        return false;
    }

    cacheRawImage(firstPath, firstRaw);
    m_imageSize = QSize(firstRaw->width, firstRaw->height);
    const int firstFrames = std::max(1, firstRaw->frames);

    m_windowInHeader = std::isfinite(taggedCenter) && std::isfinite(taggedWidth) && taggedWidth > 0.0;
    if (m_windowInHeader) {
        m_defaultCenter = taggedCenter;
        m_defaultWidth = taggedWidth;
    } else {
        double minimum = 0.0;
        double maximum = 0.0;
        minMaxFrame(*firstRaw, 0, minimum, maximum);
        if (maximum > minimum) {
            m_defaultCenter = (maximum + minimum) / 2.0;
            m_defaultWidth = std::max(1.0, maximum - minimum);
        }
    }

    for (int i = firstReadableIndex; i < filePaths.size(); ++i) {
        const int frames = i == firstReadableIndex ? firstFrames : 1;
        for (int frame = 0; frame < frames; ++frame)
            m_frames.push_back({filePaths.at(i), frame});
    }

    if (m_frames.isEmpty()) {
        m_errorString = QStringLiteral("No decodable DICOM image frames were found.");
        return false;
    }

    loadSeriesMetadata(firstPath);
    return true;
}

QImage DicomImageReader::colorize(const QImage &gray, ClutMode clut)
{
    return applyClut(gray, clut);
}

int DicomImageReader::frameCount() const
{
    return static_cast<int>(m_frames.size());
}

QImage DicomImageReader::frameAt(int index, double windowCenter, double windowWidth, ClutMode clut, SlabMode slabMode, int slabThickness) const
{
    if (index < 0 || index >= m_frames.size())
        return {};

    tUseVoiLut = m_useVoiLut;
    const std::shared_ptr<RawImage> centerRaw = rawImageForPath(m_frames[index].filePath);
    if (!centerRaw)
        return {};

    QImage image;
    if (m_subtractionMask >= 0 && m_subtractionMask < m_frames.size() && !centerRaw->color) {
        const std::shared_ptr<RawImage> maskRaw = rawImageForPath(m_frames[m_subtractionMask].filePath);
        if (maskRaw)
            image = renderSubtractedFrame(*centerRaw, m_frames[index].frame, *maskRaw,
                                          m_frames[m_subtractionMask].frame, m_subtractionOffset,
                                          windowCenter, windowWidth, m_subtractionShiftX, m_subtractionShiftY);
    }
    if (image.isNull() && slabMode != SlabMode::None && slabThickness > 1 && !centerRaw->color) {
        const int first = std::max(0, index - slabThickness / 2);
        const int last = std::min(frameCount() - 1, index + slabThickness / 2);
        SlabInputs slices;
        for (int slice = first; slice <= last; ++slice) {
            const std::shared_ptr<RawImage> raw = rawImageForPath(m_frames[slice].filePath);
            if (raw && raw->width == centerRaw->width && raw->height == centerRaw->height)
                slices << std::make_pair(raw, m_frames[slice].frame);
        }
        image = renderSlab(slices, *centerRaw, slabMode, windowCenter, windowWidth);
    }
    if (image.isNull())
        image = renderFrame(*centerRaw, m_frames[index].frame, windowCenter, windowWidth);
    if (m_displayOverlays && !image.isNull() && !centerRaw->overlays.isEmpty())
        compositeOverlays(image, centerRaw->overlays);
    return applyClut(image, clut);
}

bool DicomImageReader::pixelValueAt(int index, int x, int y, double &rescaledValue) const
{
    if (index < 0 || index >= m_frames.size())
        return false;
    const std::shared_ptr<RawImage> raw = rawImageForPath(m_frames[index].filePath);
    return raw && rescaledValueAt(*raw, m_frames[index].frame, x, y, rescaledValue);
}

bool DicomImageReader::frameValues(int index, std::vector<float> &values) const
{
    if (index < 0 || index >= m_frames.size())
        return false;
    const std::shared_ptr<RawImage> raw = rawImageForPath(m_frames[index].filePath);
    if (!raw || raw->color)
        return false;
    values.resize(size_t(raw->width) * raw->height);
    size_t at = 0;
    for (int y = 0; y < raw->height; ++y) {
        for (int x = 0; x < raw->width; ++x) {
            double value = 0.0;
            if (!rescaledValueAt(*raw, m_frames[index].frame, x, y, value))
                return false;
            values[at++] = float(value);
        }
    }
    return true;
}

bool DicomImageReader::setFrameValues(int index, const std::vector<float> &values)
{
    if (index < 0 || index >= m_frames.size())
        return false;
    const QString &path = m_frames[index].filePath;
    const std::shared_ptr<RawImage> raw = rawImageForPath(path);
    if (!raw || raw->color || values.size() != size_t(raw->width) * raw->height)
        return false;
    // Kept as floats, so results outside the file's own range survive.
    auto changed = std::make_shared<RawImage>(*raw);
    const size_t pixels = values.size();
    if (changed->scalarType != int(gdcm::PixelFormat::FLOAT32) || changed->slope != 1.0 || changed->intercept != 0.0) {
        std::vector<float> all(pixels * size_t(std::max(1, raw->frames)));
        for (size_t i = 0; i < all.size(); ++i) {
            double value = 0.0;
            rescaledValueAt(*raw, int(i / pixels), int(i % pixels % raw->width), int(i % pixels / raw->width), value);
            all[i] = float(value);
        }
        changed->bytes.resize(all.size() * sizeof(float));
        std::memcpy(changed->bytes.data(), all.data(), changed->bytes.size());
        changed->scalarType = int(gdcm::PixelFormat::FLOAT32);
        changed->bytesPerSample = int(sizeof(float));
        changed->slope = 1.0;
        changed->intercept = 0.0;
        changed->voiLut.clear();
    }
    std::memcpy(changed->bytes.data() + size_t(m_frames[index].frame) * pixels * sizeof(float), values.data(), pixels * sizeof(float));
    m_edited.insert(path, changed);
    return true;
}

bool DicomImageReader::setPixelValueAt(int index, int x, int y, double rescaledValue)
{
    if (index < 0 || index >= m_frames.size())
        return false;
    const std::shared_ptr<RawImage> raw = rawImageForPath(m_frames[index].filePath);
    if (!raw || !writeRescaledValueAt(*raw, m_frames[index].frame, x, y, rescaledValue))
        return false;
    m_edited.insert(m_frames[index].filePath, raw);
    return true;
}

DicomImageReader::VolumeData DicomImageReader::buildVolume(double rowSpacing, double columnSpacing, std::function<void(int, int)> progress) const
{
    VolumeData volume;
    if (m_frames.size() < 2)
        return volume;

    const std::shared_ptr<RawImage> first = rawImageForPath(m_frames.first().filePath);
    if (!first || first->color)
        return volume;
    volume.width = first->width;
    volume.height = first->height;
    volume.depth = frameCount();
    volume.spacingX = columnSpacing > 0.0 ? columnSpacing : 1.0;
    volume.spacingY = rowSpacing > 0.0 ? rowSpacing : 1.0;

    double p0[3] = {0.0, 0.0, 0.0};
    double p1[3] = {0.0, 0.0, 0.0};
    double thickness0 = 0.0;
    double thickness1 = 0.0;
    const bool have0 = imagePositionAndThickness(m_frames.first().filePath, p0, thickness0);
    const bool have1 = imagePositionAndThickness(m_frames[1].filePath, p1, thickness1);
    if (have0 && have1) {
        volume.spacingZ = std::sqrt((p1[0]-p0[0])*(p1[0]-p0[0]) + (p1[1]-p0[1])*(p1[1]-p0[1]) + (p1[2]-p0[2])*(p1[2]-p0[2]));
    }
    if (!(volume.spacingZ > 0.0))
        volume.spacingZ = thickness0 > 0.0 ? thickness0 : thickness1;
    if (!(volume.spacingZ > 0.0))
        volume.spacingZ = 1.0;

    volume.voxels.resize(static_cast<size_t>(volume.width) * volume.height * volume.depth);
    const size_t slicePixels = static_cast<size_t>(volume.width) * volume.height;
    // Decoding is most of the load time, so slices are read on all cores.
    // Workers never touch the slice cache; only this thread does.
    struct Slice {
        int z;
        std::shared_ptr<RawImage> raw;
        bool decoded = false;
        bool written = false;
    };
    const int batch = std::max(1, QThread::idealThreadCount()) * 2;
    int written = 0;
    for (int start = 0; start < frameCount(); start += batch) {
        const int end = std::min(start + batch, frameCount());
        QList<Slice> slices;
        for (int z = start; z < end; ++z)
            slices.push_back({z, m_edited.value(m_frames[z].filePath, m_sliceCache.value(m_frames[z].filePath))});
        QtConcurrent::blockingMap(slices, [&](Slice &slice) {
            const FrameLocation &frame = m_frames.at(slice.z);
            if (!slice.raw) {
                auto raw = std::make_shared<RawImage>();
                QString error;
                double center = 0.0;
                double width = 0.0;
                if (!readRawImageWithWindow(frame.filePath, *raw, center, width, error)) {
                    qWarning().noquote() << error;
                    return;
                }
                slice.raw = raw;
                slice.decoded = true;
            }
            const RawImage &raw = *slice.raw;
            slice.written = !raw.color && raw.width == volume.width && raw.height == volume.height
                && appendVolumeSlice(raw, frame.frame, volume.voxels.data() + static_cast<size_t>(slice.z) * slicePixels);
        });
        for (const Slice &slice : slices) {
            if (slice.decoded)
                cacheRawImage(m_frames.at(slice.z).filePath, slice.raw);
            written += slice.written;
        }
        if (progress)
            progress(end, frameCount());
    }
    if (written < 2) {
        volume.voxels.clear();
        volume.width = volume.height = volume.depth = 0;
        return volume;
    }

    // File order is often head-to-feet. Volume +z must run inferior to superior
    // so the 3D, MPR, and endoscopy views keep the head at the top.
    double pLast[3] = {0.0, 0.0, 0.0};
    double thicknessLast = 0.0;
    if (have0 && frameCount() > 1
        && imagePositionAndThickness(m_frames.last().filePath, pLast, thicknessLast)) {
        const double dx = pLast[0] - p0[0];
        const double dy = pLast[1] - p0[1];
        const double dz = pLast[2] - p0[2];
        if (std::abs(dz) >= std::abs(dx) && std::abs(dz) >= std::abs(dy) && dz < 0.0)
            volume.stackReversed = true;
    }
    if (volume.stackReversed) {
        for (int z = 0; z < volume.depth / 2; ++z) {
            int16_t *a = volume.voxels.data() + static_cast<size_t>(z) * slicePixels;
            int16_t *b = volume.voxels.data() + static_cast<size_t>(volume.depth - 1 - z) * slicePixels;
            std::swap_ranges(a, a + slicePixels, b);
        }
    }
    return volume;
}

QString DicomImageReader::filePathAt(int index) const
{
    return index >= 0 && index < m_frames.size() ? m_frames[index].filePath : QString();
}

bool DicomImageReader::framePositionAt(int index, double position[3]) const
{
    if (index < 0 || index >= m_frames.size() || !position)
        return false;
    double thickness = 0.0;
    return imagePositionAndThickness(m_frames[index].filePath, position, thickness);
}

QString DicomImageReader::tagValueAt(int index, unsigned short group, unsigned short element) const
{
    if (index < 0 || index >= m_frames.size())
        return {};
    const QString &path = m_frames[index].filePath;
    auto cached = m_tagCache.constFind(path);
    if (cached == m_tagCache.constEnd()) {
        QHash<quint32, QString> tags;
        gdcm::Reader reader;
        reader.SetFileName(path.toUtf8().constData());
        if (reader.Read()) {
            const gdcm::FileMetaInformation &meta = reader.GetFile().GetHeader();
            for (const gdcm::DataElement &element : meta.GetDES()) {
                const gdcm::ByteValue *bv = element.GetByteValue();
                if (!bv || !bv->GetPointer() || bv->GetLength() == 0 || bv->GetLength() > 256)
                    continue;
                QByteArray bytes(bv->GetPointer(), static_cast<int>(bv->GetLength()));
                while (bytes.endsWith('\0') || bytes.endsWith(' '))
                    bytes.chop(1);
                const QString value = QString::fromLatin1(bytes).trimmed();
                if (!value.isEmpty()) {
                    const gdcm::Tag &tag = element.GetTag();
                    tags.insert((static_cast<quint32>(tag.GetGroup()) << 16) | tag.GetElement(), value);
                }
            }
            const gdcm::DataSet &ds = reader.GetFile().GetDataSet();
            for (const gdcm::DataElement &element : ds.GetDES()) {
                const gdcm::ByteValue *bv = element.GetByteValue();
                if (!bv || !bv->GetPointer() || bv->GetLength() == 0 || bv->GetLength() > 256)
                    continue;
                QByteArray bytes(bv->GetPointer(), static_cast<int>(bv->GetLength()));
                while (bytes.endsWith('\0') || bytes.endsWith(' '))
                    bytes.chop(1);
                const QString value = QString::fromLatin1(bytes).trimmed();
                bool printable = !value.isEmpty();
                for (const QChar ch : value) {
                    if (ch.unicode() < 32 && ch != QLatin1Char('\t')) {
                        printable = false;
                        break;
                    }
                }
                if (printable) {
                    const gdcm::Tag &tag = element.GetTag();
                    tags.insert((static_cast<quint32>(tag.GetGroup()) << 16) | tag.GetElement(), value);
                }
            }
        }
        cached = m_tagCache.insert(path, tags);
    }
    return cached->value((static_cast<quint32>(group) << 16) | element);
}

bool DicomImageReader::frameOrientationAt(int index, double rowDir[3], double colDir[3]) const
{
    const QString value = tagValueAt(index, 0x0020, 0x0037);
    const QStringList parts = value.split(QLatin1Char('\\'), Qt::SkipEmptyParts);
    if (parts.size() < 6)
        return false;
    for (int i = 0; i < 3; ++i) {
        bool okRow = false, okCol = false;
        rowDir[i] = parts[i].toDouble(&okRow);
        colDir[i] = parts[i + 3].toDouble(&okCol);
        if (!okRow || !okCol)
            return false;
    }
    return true;
}

int DicomImageReader::instanceNumberAt(int index) const
{
    bool ok = false;
    const int number = tagValueAt(index, 0x0020, 0x0013).toInt(&ok);
    return ok ? number : index + 1;
}

double DicomImageReader::sliceLocationAt(int index) const
{
    bool ok = false;
    const double location = tagValueAt(index, 0x0020, 0x1041).toDouble(&ok);
    return ok ? location : std::numeric_limits<double>::quiet_NaN();
}

QString DicomImageReader::modality() const
{
    return m_modality;
}

QString DicomImageReader::rescaleUnits() const
{
    return m_rescaleUnits;
}

double DicomImageReader::suvBwFactor() const
{
    return m_suvBwFactor;
}

void DicomImageReader::setSubtractionMask(int frameIndex)
{
    m_subtractionMask = -1;
    m_subtractionOffset = 0.0;
    if (frameIndex < 0 || frameIndex >= m_frames.size())
        return;
    const std::shared_ptr<RawImage> raw = rawImageForPath(m_frames[frameIndex].filePath);
    if (!raw || raw->color)
        return;
    m_subtractionMask = frameIndex;
    m_subtractionOffset = frameMean(*raw, m_frames[frameIndex].frame);
}

bool DicomImageReader::subtractionActive() const
{
    return m_subtractionMask >= 0;
}

int DicomImageReader::subtractionMaskFrame() const
{
    return m_subtractionMask;
}

void DicomImageReader::setSubtractionShift(int dx, int dy)
{
    m_subtractionShiftX = dx;
    m_subtractionShiftY = dy;
}

void DicomImageReader::setDisplayOverlays(bool on)
{
    m_displayOverlays = on;
}

bool DicomImageReader::displayOverlays() const
{
    return m_displayOverlays;
}

void DicomImageReader::setUseVoiLut(bool on)
{
    m_useVoiLut = on;
    tUseVoiLut = on;
}

void DicomImageReader::loadSeriesMetadata(const QString &firstPath)
{
    gdcm::Reader reader;
    reader.SetFileName(firstPath.toUtf8().constData());
    if (!reader.Read())
        return;
    const gdcm::DataSet &ds = reader.GetFile().GetDataSet();
    m_modality = readTag(ds, 0x0008, 0x0060);
    m_rescaleUnits = readTag(ds, 0x0054, 0x1001);

    if (!m_modality.startsWith(QStringLiteral("PT"), Qt::CaseInsensitive))
        return;
    const QString units = readTag(ds, 0x0054, 0x1001).trimmed().toUpper();
    if (units == QLatin1String("GML")) { // already SUV by body weight
        m_suvBwFactor = 1.0;
        return;
    }
    if (units != QLatin1String("BQML"))
        return;
    const double weightKg = firstNumericValue(readTag(ds, 0x0010, 0x1030), 0.0);
    if (!(weightKg > 0.0))
        return;

    // Radiopharmaceutical Information Sequence (0054,0016), item 1.
    double doseBq = 0.0, halfLife = 0.0, doseTime = std::numeric_limits<double>::quiet_NaN();
    const gdcm::Tag seqTag(0x0054, 0x0016);
    if (ds.FindDataElement(seqTag)) {
        if (const gdcm::SequenceOfItems *seq = ds.GetDataElement(seqTag).GetValueAsSQ()) {
            if (seq->GetNumberOfItems() >= 1) {
                const gdcm::DataSet &item = seq->GetItem(1).GetNestedDataSet();
                doseBq = firstNumericValue(readTag(item, 0x0018, 0x1074), 0.0);
                halfLife = firstNumericValue(readTag(item, 0x0018, 0x1075), 0.0);
                doseTime = parseDicomTime(readTag(item, 0x0018, 0x1072));
                if (!std::isfinite(doseTime))
                    doseTime = parseDicomTime(readTag(item, 0x0018, 0x1078).trimmed().mid(8));
            }
        }
    }
    if (!(doseBq > 0.0))
        return;

    // The pixels are corrected to one moment, and the dose must be brought to
    // the same one: the injection (ADMIN) or the start of the series (START).
    // The time of a single slice is up to half an hour later in a whole-body
    // scan. Without a known moment there is no SUV.
    const QString decay = readTag(ds, 0x0054, 0x1102).trimmed().toUpper();
    double correctedDose = doseBq;
    if (decay != QLatin1String("ADMIN")) {
        const double seriesTime = parseDicomTime(readTag(ds, 0x0008, 0x0031));
        const double acquisitionTime = parseDicomTime(readTag(ds, 0x0008, 0x0032));
        // A series time after the acquisition is from later processing.
        const double start = std::isfinite(seriesTime) && !(seriesTime > acquisitionTime) ? seriesTime : acquisitionTime;
        if (decay != QLatin1String("START") || !(halfLife > 0.0) || !std::isfinite(doseTime) || !std::isfinite(start))
            return;
        double elapsed = start - doseTime;
        if (elapsed < 0.0)
            elapsed += 24.0 * 3600.0; // scan past midnight
        correctedDose = doseBq * std::pow(2.0, -elapsed / halfLife);
    }
    if (correctedDose > 0.0)
        m_suvBwFactor = weightKg * 1000.0 / correctedDose;
}

namespace
{

QString dicomTagText(const gdcm::Tag &tag)
{
    return QStringLiteral("%1,%2")
        .arg(tag.GetGroup(), 4, 16, QLatin1Char('0'))
        .arg(tag.GetElement(), 4, 16, QLatin1Char('0'));
}

QString dicomFieldName(const gdcm::Tag &tag, const char *owner = nullptr)
{
    const gdcm::DictEntry &entry = gdcm::Global::GetInstance().GetDicts().GetDictEntry(tag, owner);
    const QString name = QString::fromUtf8(entry.GetName()).trimmed();
    if (!name.isEmpty() && name.compare(QLatin1String("Unknown"), Qt::CaseInsensitive) != 0)
        return name;
    if (tag.IsPrivate())
        return QStringLiteral("Private Tag");
    return QStringLiteral("Unknown");
}

QString decodedDicomText(const QByteArray &bytes)
{
    QByteArray trimmed = bytes;
    while (trimmed.endsWith('\0') || trimmed.endsWith(' '))
        trimmed.chop(1);
    const QString utf8 = QString::fromUtf8(trimmed);
    if (!utf8.contains(QChar::ReplacementCharacter))
        return utf8.trimmed();
    return QString::fromLatin1(trimmed).trimmed();
}

QString dicomElementValue(const gdcm::StringFilter &filter, const gdcm::DataElement &element)
{
    const gdcm::Tag &tag = element.GetTag();
    const gdcm::ByteValue *byteValue = element.GetByteValue();
    const uint32_t length = byteValue ? static_cast<uint32_t>(byteValue->GetLength()) : 0;
    if (const gdcm::SequenceOfFragments *fragments = element.GetSequenceOfFragments()) {
        const size_t count = fragments->GetNumberOfFragments();
        return count == 1 ? QStringLiteral("1 fragment") : QStringLiteral("%1 fragments").arg(count);
    }
    if (tag == gdcm::Tag(0x7fe0, 0x0010) || tag == gdcm::Tag(0x7fe0, 0x0008) || tag == gdcm::Tag(0x7fe0, 0x0009))
        return length > 0 ? QStringLiteral("%1 bytes").arg(length) : QString();

    const gdcm::VR vr = element.GetVR();
    const bool binaryVr = vr == gdcm::VR::OB || vr == gdcm::VR::OW || vr == gdcm::VR::OF
        || vr == gdcm::VR::OD || vr == gdcm::VR::OL || vr == gdcm::VR::OV || vr == gdcm::VR::UN;
    if (binaryVr && length > 64)
        return QStringLiteral("%1 bytes").arg(length);

    QString value = QString::fromStdString(filter.ToString(element)).trimmed();
    if (value.isEmpty() && byteValue && byteValue->GetPointer() && length > 0 && length <= 256 && !binaryVr)
        value = decodedDicomText(QByteArray(byteValue->GetPointer(), static_cast<int>(length)));
    if (value.isEmpty() && length > 0)
        return QStringLiteral("%1 bytes").arg(length);
    return value;
}

void appendDicomTags(const gdcm::DataSet &dataset, const gdcm::StringFilter &filter, QVector<DicomImageReader::DicomTagEntry> &entries)
{
    for (const gdcm::DataElement &element : dataset.GetDES()) {
        DicomImageReader::DicomTagEntry entry;
        QByteArray ownerBytes;
        const char *owner = nullptr;
        if (element.GetTag().IsPrivate()) {
            ownerBytes = QByteArray::fromStdString(dataset.GetPrivateCreator(element.GetTag()));
            if (!ownerBytes.isEmpty())
                owner = ownerBytes.constData();
        }
        entry.name = dicomFieldName(element.GetTag(), owner);
        entry.tag = dicomTagText(element.GetTag());

        gdcm::SmartPointer<gdcm::SequenceOfItems> sequence = element.GetValueAsSQ();
        if (sequence) {
            const size_t count = sequence->GetNumberOfItems();
            entry.value = count == 1 ? QStringLiteral("1 Item") : QStringLiteral("%1 Items").arg(count);
            for (size_t i = 1; i <= count; ++i) {
                DicomImageReader::DicomTagEntry item;
                item.name = QStringLiteral("Item #%1").arg(i);
                item.tag = QStringLiteral("fffe,e000");
                appendDicomTags(sequence->GetItem(i).GetNestedDataSet(), filter, item.children);
                entry.children << item;
            }
        } else {
            entry.value = dicomElementValue(filter, element);
        }
        entries << entry;
    }
}

}

QVector<DicomImageReader::DicomTagEntry> DicomImageReader::readAllDicomTags(const QString &filePath)
{
    QVector<DicomTagEntry> entries;
    gdcm::Reader reader;
    reader.SetFileName(filePath.toUtf8().constData());
    if (!reader.Read())
        return entries;

    gdcm::StringFilter filter;
    filter.SetFile(reader.GetFile());
    appendDicomTags(reader.GetFile().GetHeader(), filter, entries);
    appendDicomTags(reader.GetFile().GetDataSet(), filter, entries);
    return entries;
}

QSize DicomImageReader::imageSize() const
{
    return m_imageSize;
}

double DicomImageReader::defaultWindowCenter() const
{
    return m_defaultCenter;
}

double DicomImageReader::defaultWindowWidth() const
{
    return m_defaultWidth;
}

QString DicomImageReader::errorString() const
{
    return m_errorString;
}

QImage DicomImageReader::seriesThumbnail(const QString &seriesKey, const QStringList &filePaths, const QSize &maxSize)
{
    static QHash<QString, QImage> thumbnailCache;
    const QString cacheKey = seriesKey.isEmpty()
        ? QString()
        : seriesKey + QLatin1Char('|') + QString::number(maxSize.width()) + QLatin1Char('x') + QString::number(maxSize.height());
    if (!cacheKey.isEmpty() && thumbnailCache.contains(cacheKey))
        return thumbnailCache.value(cacheKey);

    if (filePaths.isEmpty())
        return {};

    const QString filePath = filePaths.at(filePaths.size() / 2);
    RawImage raw;
    QString error;
    double taggedCenter = std::numeric_limits<double>::quiet_NaN();
    double taggedWidth = std::numeric_limits<double>::quiet_NaN();
    if (!readRawImageWithWindow(filePath, raw, taggedCenter, taggedWidth, error))
        return {};

    double windowCenter = taggedCenter;
    double windowWidth = taggedWidth;
    if (!std::isfinite(windowCenter) || !std::isfinite(windowWidth) || windowWidth <= 0.0) {
        double minimum = 0.0;
        double maximum = 0.0;
        minMaxFrame(raw, 0, minimum, maximum);
        if (maximum > minimum) {
            windowCenter = (maximum + minimum) / 2.0;
            windowWidth = std::max(1.0, maximum - minimum);
        } else {
            windowCenter = 128.0;
            windowWidth = 256.0;
        }
    }

    QImage image = renderFrame(raw, 0, windowCenter, windowWidth);
    if (!image.isNull() && maxSize.isValid())
        image = image.scaled(maxSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (!cacheKey.isEmpty() && !image.isNull())
        thumbnailCache.insert(cacheKey, image);
    return image;
}

DicomImageReader::DecodedImage DicomImageReader::decodeFrame(const QString &filePath, int frameIndex, double windowCenter, double windowWidth) const
{
    DecodedImage decoded;
    const std::shared_ptr<RawImage> raw = rawImageForPath(filePath);
    if (!raw)
        return decoded;

    decoded.image = renderFrame(*raw, frameIndex, windowCenter, windowWidth);
    decoded.valid = !decoded.image.isNull();
    return decoded;
}

std::shared_ptr<DicomImageReader::RawImage> DicomImageReader::rawImageForPath(const QString &filePath) const
{
    const auto edited = m_edited.constFind(filePath);
    if (edited != m_edited.constEnd())
        return edited.value();
    const auto cached = m_sliceCache.constFind(filePath);
    if (cached != m_sliceCache.constEnd()) {
        m_sliceCacheLru.removeOne(filePath);
        m_sliceCacheLru.append(filePath);
        return cached.value();
    }

    auto raw = std::make_shared<RawImage>();
    QString error;
    double windowCenter = std::numeric_limits<double>::quiet_NaN();
    double windowWidth = std::numeric_limits<double>::quiet_NaN();
    if (!readRawImageWithWindow(filePath, *raw, windowCenter, windowWidth, error)) {
        qWarning().noquote() << error;
        return {};
    }

    cacheRawImage(filePath, raw);
    return raw;
}

void DicomImageReader::cacheRawImage(const QString &filePath, const std::shared_ptr<RawImage> &raw) const
{
    if (m_sliceCache.contains(filePath)) {
        m_sliceCache.insert(filePath, raw);
        m_sliceCacheLru.removeOne(filePath);
        m_sliceCacheLru.append(filePath);
        return;
    }

    m_sliceCache.insert(filePath, raw);
    m_sliceCacheLru.append(filePath);
    while (m_sliceCache.size() > sliceCacheCapacity && !m_sliceCacheLru.isEmpty()) {
        const QString oldest = m_sliceCacheLru.takeFirst();
        if (oldest != filePath)
            m_sliceCache.remove(oldest);
    }
}
