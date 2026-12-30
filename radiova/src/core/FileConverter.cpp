#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dctk.h>

#include "FileConverter.h"

#include <zlib.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace
{
using Vec = std::array<double, 3>;

double dot(const Vec &a, const Vec &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

QByteArray unzip(const QByteArray &packed, QString *error)
{
    z_stream stream{};
    if (inflateInit2(&stream, 15 + 32) != Z_OK)
        return {};
    QByteArray out;
    constexpr qsizetype kLimit = qsizetype(8) << 30;
    std::vector<char> block(4 << 20);
    qsizetype used = 0;
    int state = Z_OK;
    while (state == Z_OK && out.size() < kLimit) {
        if (stream.avail_in == 0) {
            const qsizetype more = std::min<qsizetype>(packed.size() - used, 1 << 30);
            stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(packed.constData() + used));
            stream.avail_in = uInt(more);
            used += more;
        }
        stream.next_out = reinterpret_cast<Bytef *>(block.data());
        stream.avail_out = uInt(block.size());
        state = inflate(&stream, Z_NO_FLUSH);
        out.append(block.data(), qsizetype(block.size() - stream.avail_out));
        if (state == Z_BUF_ERROR)
            break;
    }
    inflateEnd(&stream);
    if (state != Z_STREAM_END) {
        *error = QStringLiteral("The compressed file is damaged or cut off.");
        return {};
    }
    return out;
}

bool isGzip(const QByteArray &data) { return data.size() > 2 && uchar(data[0]) == 0x1f && uchar(data[1]) == 0x8b; }

// Reads the fixed fields of a NIfTI-1 or NIfTI-2 header in either byte order.
class Header
{
public:
    explicit Header(const QByteArray &data) : m_data(data)
    {
        if (data.size() < 348)
            return;
        for (const bool big : {false, true}) {
            m_big = big;
            const qint32 size = number<qint32>(0);
            if (size == 348 && (magic(344) == "n+1" || magic(344) == "ni1"))
                version = 1;
            else if (size == 540 && data.size() >= 540 && (magic(4) == "n+2" || magic(4) == "ni2"))
                version = 2;
            if (version)
                return;
        }
    }

    template <typename T> T number(qsizetype at) const
    {
        if (at < 0 || at + qsizetype(sizeof(T)) > m_data.size())
            return T{};
        return m_big ? qFromBigEndian<T>(m_data.constData() + at) : qFromLittleEndian<T>(m_data.constData() + at);
    }
    double real(qsizetype one, qsizetype two) const { return version == 1 ? double(number<float>(one)) : number<double>(two); }
    bool separate() const { return magic(version == 1 ? 344 : 4).startsWith("ni"); }

    int version = 0;
    bool bigEndian() const { return m_big; }

private:
    QByteArray magic(qsizetype at) const { return QByteArray(m_data.constData() + at, 3); }
    const QByteArray &m_data;
    bool m_big = false;
};

QString text(double value) { return QString::number(value, 'g', 10); }

class Writer
{
public:
    Writer(const FileConverter::Patient &patient, int seriesNumber, const QString &folder, const QString &description)
        : m_patient(patient), m_folder(folder), m_description(description.left(64)), m_number(seriesNumber)
    {
        if (m_patient.studyInstanceUid.isEmpty())
            m_patient.studyInstanceUid = FileConverter::newUid();
    }

    void put(DcmDataset *ds, const DcmTagKey &tag, const QString &value) const
    {
        ds->putAndInsertString(tag, value.toUtf8().constData());
    }

    void identify(DcmDataset *ds, const char *sopClass, const QString &modality, int instance) const
    {
        const QDateTime now = QDateTime::currentDateTime();
        put(ds, DCM_SpecificCharacterSet, QStringLiteral("ISO_IR 192"));
        put(ds, DCM_SOPClassUID, QString::fromLatin1(sopClass));
        put(ds, DCM_SOPInstanceUID, FileConverter::newUid());
        put(ds, DCM_StudyInstanceUID, m_patient.studyInstanceUid);
        put(ds, DCM_SeriesInstanceUID, m_series);
        put(ds, DCM_PatientName, m_patient.name);
        put(ds, DCM_PatientID, m_patient.id);
        put(ds, DCM_PatientBirthDate, m_patient.birthDate);
        put(ds, DCM_PatientSex, m_patient.sex);
        put(ds, DCM_StudyDate, m_patient.studyDate.isEmpty() ? now.toString(QStringLiteral("yyyyMMdd")) : m_patient.studyDate);
        put(ds, DCM_StudyTime, m_patient.studyTime.isEmpty() ? now.toString(QStringLiteral("HHmmss")) : m_patient.studyTime);
        put(ds, DCM_StudyDescription, m_patient.studyDescription);
        put(ds, DCM_AccessionNumber, m_patient.accessionNumber);
        put(ds, DCM_StudyID, QString());
        put(ds, DCM_ReferringPhysicianName, QString());
        put(ds, DCM_Modality, modality);
        put(ds, DCM_SeriesDescription, m_description);
        put(ds, DCM_SeriesNumber, QString::number(m_number));
        put(ds, DCM_InstanceNumber, QString::number(instance));
        put(ds, DCM_Manufacturer, QStringLiteral("Radiova"));
        put(ds, DCM_ConversionType, QStringLiteral("WSD"));
        put(ds, DCM_ContentDate, now.toString(QStringLiteral("yyyyMMdd")));
        put(ds, DCM_ContentTime, now.toString(QStringLiteral("HHmmss")));
    }

    static void pixels(DcmDataset *ds, int width, int height, int bits, int samples)
    {
        ds->putAndInsertUint16(DCM_SamplesPerPixel, Uint16(samples));
        ds->putAndInsertUint16(DCM_Rows, Uint16(height));
        ds->putAndInsertUint16(DCM_Columns, Uint16(width));
        ds->putAndInsertUint16(DCM_BitsAllocated, Uint16(bits));
        ds->putAndInsertUint16(DCM_BitsStored, Uint16(bits));
        ds->putAndInsertUint16(DCM_HighBit, Uint16(bits - 1));
    }

    bool save(DcmFileFormat &file, int instance)
    {
        const QString path = QDir(m_folder).filePath(QStringLiteral("%1.dcm").arg(instance, 6, 10, QLatin1Char('0')));
#ifdef _WIN32
        const OFFilename name(reinterpret_cast<const wchar_t *>(path.utf16()));
#else
        const OFFilename name(path.toUtf8().constData());
#endif
        if (file.saveFile(name, EXS_LittleEndianExplicit).bad())
            return false;
        files << path;
        return true;
    }

    QStringList files;

private:
    FileConverter::Patient m_patient;
    QString m_folder;
    QString m_description;
    QString m_series = FileConverter::newUid();
    int m_number;
};

// Values as stored, before the file's own scale.
class Values
{
public:
    Values(const char *data, int type, bool big) : m_data(data), m_type(type), m_big(big) {}
    double at(qint64 i) const
    {
        switch (m_type) {
        case 2: return get<quint8>(i);
        case 256: return get<qint8>(i);
        case 4: return get<qint16>(i);
        case 512: return get<quint16>(i);
        case 8: return get<qint32>(i);
        case 768: return get<quint32>(i);
        case 16: return get<float>(i);
        case 64: return get<double>(i);
        case 1024: return double(get<qint64>(i));
        case 1280: return double(get<quint64>(i));
        default: return 0.0;
        }
    }

private:
    template <typename T> T get(qint64 i) const
    {
        const char *at = m_data + i * qint64(sizeof(T));
        return m_big ? qFromBigEndian<T>(at) : qFromLittleEndian<T>(at);
    }
    const char *m_data;
    int m_type;
    bool m_big;
};

QStringList nifti(const QString &path, const FileConverter::Patient &patient, Writer &writer, QString *error)
{
    const auto fail = [error](const QString &reason) {
        *error = reason;
        return QStringList();
    };
    const auto read = [error](const QString &name) {
        QFile file(name);
        if (!file.open(QIODevice::ReadOnly)) {
            *error = QStringLiteral("%1: %2").arg(QFileInfo(name).fileName(), file.errorString());
            return QByteArray();
        }
        QByteArray data = file.readAll();
        return isGzip(data) ? unzip(data, error) : data;
    };
    const QByteArray data = read(path);
    if (data.isEmpty())
        return {};
    const Header header(data);
    if (!header.version)
        return fail(QStringLiteral("This is not a NIfTI file."));
    const bool one = header.version == 1;

    std::array<qint64, 8> dim{};
    for (int i = 0; i < 8; ++i)
        dim[i] = one ? header.number<qint16>(40 + 2 * i) : header.number<qint64>(16 + 8 * i);
    if (dim[0] < 2 || dim[0] > 7)
        return fail(QStringLiteral("The file does not give a valid size."));
    for (int i = 1; i < 8; ++i) {
        if (i > dim[0])
            dim[i] = 1;
        if (dim[i] < 1 || dim[i] > 65535)
            return fail(QStringLiteral("The file does not give a valid size."));
    }
    if (dim[5] * dim[6] * dim[7] != 1)
        return fail(QStringLiteral("Files with more than four dimensions are not supported."));
    const int width = int(dim[1]), height = int(dim[2]);
    const qint64 slices = dim[3], times = dim[4];
    if (slices * times > 100000)
        return fail(QStringLiteral("The file has too many images."));

    const int type = one ? header.number<qint16>(70) : header.number<qint16>(12);
    int bytes = 0;
    switch (type) {
    case 2: case 256: bytes = 1; break;
    case 4: case 512: bytes = 2; break;
    case 8: case 16: case 768: bytes = 4; break;
    case 64: case 1024: case 1280: bytes = 8; break;
    default: return fail(QStringLiteral("Files with this kind of value (type %1) are not supported.").arg(type));
    }

    QByteArray pair;
    if (header.separate()) {
        QString name = path;
        const qsizetype dotAt = name.lastIndexOf(QLatin1String(".hdr"), -1, Qt::CaseInsensitive);
        if (dotAt < 0)
            return fail(QStringLiteral("Open the .hdr file of this pair."));
        name.replace(dotAt, 4, QStringLiteral(".img"));
        if (!QFileInfo::exists(name) && QFileInfo::exists(name + QStringLiteral(".gz")))
            name += QStringLiteral(".gz");
        pair = read(name);
        if (pair.isEmpty())
            return {};
    }
    const QByteArray &body = header.separate() ? pair : data;
    const double offset = one ? double(header.number<float>(108)) : double(header.number<qint64>(168));
    const qint64 frame = qint64(width) * height;
    const qint64 values = frame * slices * times;
    if (!(offset >= 0.0) || offset > double(body.size()) || (body.size() - qint64(offset)) / bytes < values)
        return fail(QStringLiteral("The file is cut off: it holds fewer values than it says."));
    const qint64 start = qint64(offset);

    // NIfTI maps voxels to a space that points right, front and up.
    std::array<Vec, 4> axis{}; // steps along i, j and k, and the first voxel
    std::array<double, 4> pixdim{};
    for (int i = 0; i < 4; ++i)
        pixdim[i] = header.real(76 + 4 * i, 104 + 8 * i);
    const double timeStep = header.real(76 + 16, 104 + 32);
    const int units = one ? header.number<qint8>(123) : header.number<qint32>(500);
    const int qform = one ? header.number<qint16>(252) : header.number<qint32>(344);
    const int sform = one ? header.number<qint16>(254) : header.number<qint32>(348);
    if (sform > 0) {
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 4; ++column)
                axis[column][row] = header.real(280 + 16 * row + 4 * column, 400 + 32 * row + 8 * column);
        }
    } else if (qform > 0) {
        const double b = header.real(256, 352), c = header.real(260, 360), d = header.real(264, 368);
        const double a = std::sqrt(std::max(0.0, 1.0 - b * b - c * c - d * d));
        const double side = pixdim[0] < 0.0 ? -1.0 : 1.0;
        const double r[3][3] = {{a * a + b * b - c * c - d * d, 2 * (b * c - a * d), 2 * (b * d + a * c)},
                                {2 * (b * c + a * d), a * a + c * c - b * b - d * d, 2 * (c * d - a * b)},
                                {2 * (b * d - a * c), 2 * (c * d + a * b), a * a + d * d - b * b - c * c}};
        for (int row = 0; row < 3; ++row) {
            axis[0][row] = r[row][0] * pixdim[1];
            axis[1][row] = r[row][1] * pixdim[2];
            axis[2][row] = r[row][2] * pixdim[3] * side;
            axis[3][row] = header.real(268 + 4 * row, 376 + 8 * row);
        }
    } else {
        return fail(QStringLiteral("The file does not say how the patient lies in it, so left and right cannot be told apart."));
    }
    const double millimetres = (units & 7) == 1 ? 1000.0 : (units & 7) == 3 ? 0.001 : 1.0;
    for (Vec &column : axis) {
        for (double &value : column)
            value *= millimetres;
        column[0] = -column[0]; // DICOM points left and back instead
        column[1] = -column[1];
    }
    std::array<double, 3> spacing{};
    for (int i = 0; i < 3; ++i) {
        spacing[i] = std::sqrt(dot(axis[i], axis[i]));
        if (i == 2 && slices == 1 && !(spacing[i] > 0.0))
            spacing[i] = 1.0;
        if (!std::isfinite(spacing[i]) || !(spacing[i] > 0.0))
            return fail(QStringLiteral("The file does not give a valid distance between its points."));
    }
    if (std::abs(dot(axis[0], axis[1])) > 1e-3 * spacing[0] * spacing[1])
        return fail(QStringLiteral("The images in this file are slanted, which DICOM cannot describe."));

    // Turn rows and columns so that pictures appear the usual way round:
    // left of the patient on the right, back or feet at the bottom.
    std::array<bool, 2> turned{};
    for (int i = 0; i < 2; ++i) {
        int main = 0;
        for (int k = 1; k < 3; ++k) {
            if (std::abs(axis[i][k]) > std::abs(axis[i][main]))
                main = k;
        }
        const bool wanted = main == 2 ? axis[i][main] < 0.0 : axis[i][main] > 0.0;
        if (!wanted) {
            turned[i] = true;
            const double last = i == 0 ? width - 1 : height - 1;
            for (int k = 0; k < 3; ++k) {
                axis[3][k] += axis[i][k] * last;
                axis[i][k] = -axis[i][k];
            }
        }
    }

    // Whole numbers that fit are kept exactly; anything else is spread over
    // the 65536 steps that a DICOM pixel has.
    const Values stored(body.constData() + start, type, header.bigEndian());
    double low = 0.0, high = 0.0;
    bool any = false, whole = true;
    for (qint64 i = 0; i < values; ++i) {
        const double value = stored.at(i);
        if (!std::isfinite(value)) {
            whole = false;
            continue;
        }
        low = any ? std::min(low, value) : value;
        high = any ? std::max(high, value) : value;
        any = true;
        whole = whole && value == std::floor(value);
    }
    if (!any)
        return fail(QStringLiteral("The file holds no values."));
    double slope = header.real(112, 176), intercept = header.real(116, 184);
    if (!std::isfinite(slope) || !std::isfinite(intercept) || slope == 0.0) {
        slope = 1.0;
        intercept = 0.0;
    }
    double step = 1.0, base = 0.0;
    if (!whole || low < -32768.0 || high > 32767.0) {
        step = high > low ? (high - low) / 65535.0 : 1.0;
        base = low + 32768.0 * step;
    }

    const bool ct = patient.modality == QLatin1String("CT");
    const char *sopClass = ct ? UID_CTImageStorage : UID_SecondaryCaptureImageStorage;
    const QString frameOfReference = FileConverter::newUid();
    const Vec across{axis[0][0] / spacing[0], axis[0][1] / spacing[0], axis[0][2] / spacing[0]};
    const Vec down{axis[1][0] / spacing[1], axis[1][1] / spacing[1], axis[1][2] / spacing[1]};
    const Vec normal{across[1] * down[2] - across[2] * down[1], across[2] * down[0] - across[0] * down[2], across[0] * down[1] - across[1] * down[0]};
    const double distance = slices > 1 ? std::abs(dot(axis[2], normal)) : spacing[2];
    if (!(distance > 0.0))
        return fail(QStringLiteral("The slices in this file lie on top of each other."));
    const auto joined = [](std::initializer_list<double> numbers) {
        QStringList list;
        for (double number : numbers)
            list << text(number);
        return list.join(QLatin1Char('\\'));
    };
    const int timeUnits = units & 56;
    const double toMilliseconds = timeUnits == 16 ? 1.0 : timeUnits == 24 ? 0.001 : 1000.0;

    std::vector<Uint16> pixels(static_cast<size_t>(frame));
    for (qint64 t = 0; t < times; ++t) {
        for (qint64 k = 0; k < slices; ++k) {
            for (int y = 0; y < height; ++y) {
                const qint64 row = turned[1] ? height - 1 - y : y;
                for (int x = 0; x < width; ++x) {
                    const qint64 column = turned[0] ? width - 1 - x : x;
                    double value = stored.at(((t * slices + k) * height + row) * width + column);
                    if (!std::isfinite(value))
                        value = low;
                    pixels[size_t(y) * width + x] = Uint16(Sint16(std::clamp(std::round((value - base) / step), -32768.0, 32767.0)));
                }
            }
            const int instance = int(t * slices + k) + 1;
            DcmFileFormat file;
            DcmDataset *ds = file.getDataset();
            writer.identify(ds, sopClass, patient.modality.isEmpty() ? QStringLiteral("OT") : patient.modality, instance);
            writer.put(ds, DCM_ImageType, QStringLiteral("DERIVED\\SECONDARY"));
            writer.put(ds, DCM_FrameOfReferenceUID, frameOfReference);
            writer.put(ds, DCM_PixelSpacing, joined({spacing[1], spacing[0]}));
            writer.put(ds, DCM_SliceThickness, text(distance));
            writer.put(ds, DCM_ImageOrientationPatient, joined({across[0], across[1], across[2], down[0], down[1], down[2]}));
            writer.put(ds, DCM_ImagePositionPatient, joined({axis[3][0] + k * axis[2][0], axis[3][1] + k * axis[2][1], axis[3][2] + k * axis[2][2]}));
            writer.put(ds, DCM_PhotometricInterpretation, QStringLiteral("MONOCHROME2"));
            writer.put(ds, DCM_RescaleSlope, text(slope * step));
            writer.put(ds, DCM_RescaleIntercept, text(intercept + slope * base));
            writer.put(ds, DCM_RescaleType, ct ? QStringLiteral("HU") : QStringLiteral("US"));
            if (times > 1) {
                writer.put(ds, DCM_TemporalPositionIdentifier, QString::number(t + 1));
                writer.put(ds, DCM_NumberOfTemporalPositions, QString::number(times));
                if (timeUnits <= 24 && timeStep > 0.0)
                    writer.put(ds, DCM_TriggerTime, text(t * timeStep * toMilliseconds));
            }
            Writer::pixels(ds, width, height, 16, 1);
            ds->putAndInsertUint16(DCM_PixelRepresentation, 1);
            ds->putAndInsertUint16Array(DCM_PixelData, pixels.data(), static_cast<unsigned long>(pixels.size()));
            if (!writer.save(file, instance))
                return fail(QStringLiteral("The DICOM files could not be written."));
        }
    }
    return writer.files;
}

QStringList picture(const QString &path, Writer &writer, QString *error)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    reader.setDecideFormatFromContent(true);
    int instance = 0;
    while (instance < 10000) {
        const QImage source = reader.read();
        if (source.isNull())
            break;
        if (source.width() > 65535 || source.height() > 65535) {
            *error = QStringLiteral("The picture is too large.");
            return {};
        }
        // Clear parts become white, as on paper.
        QImage image(source.size(), QImage::Format_RGB888);
        image.fill(Qt::white);
        const bool gray = source.isGrayscale() && !source.hasAlphaChannel();
        if (source.hasAlphaChannel()) {
            const QImage top = source.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < top.height(); ++y) {
                const QRgb *from = reinterpret_cast<const QRgb *>(top.constScanLine(y));
                uchar *to = image.scanLine(y);
                for (int x = 0; x < top.width(); ++x) {
                    const int a = qAlpha(from[x]);
                    *to++ = uchar((qRed(from[x]) * a + 255 * (255 - a)) / 255);
                    *to++ = uchar((qGreen(from[x]) * a + 255 * (255 - a)) / 255);
                    *to++ = uchar((qBlue(from[x]) * a + 255 * (255 - a)) / 255);
                }
            }
        } else {
            image = source.convertToFormat(gray ? QImage::Format_Grayscale8 : QImage::Format_RGB888);
        }
        const int samples = gray ? 1 : 3;
        QByteArray bytes;
        const qsizetype line = qsizetype(image.width()) * samples;
        bytes.reserve(line * image.height() + 1);
        for (int y = 0; y < image.height(); ++y)
            bytes.append(reinterpret_cast<const char *>(image.constScanLine(y)), line);
        if (bytes.size() % 2)
            bytes.append('\0');
        DcmFileFormat file;
        DcmDataset *ds = file.getDataset();
        writer.identify(ds, UID_SecondaryCaptureImageStorage, QStringLiteral("OT"), ++instance);
        writer.put(ds, DCM_PhotometricInterpretation, gray ? QStringLiteral("MONOCHROME2") : QStringLiteral("RGB"));
        Writer::pixels(ds, image.width(), image.height(), 8, samples);
        if (!gray)
            ds->putAndInsertUint16(DCM_PlanarConfiguration, 0);
        ds->putAndInsertUint16(DCM_PixelRepresentation, 0);
        ds->putAndInsertUint8Array(DCM_PixelData, reinterpret_cast<const Uint8 *>(bytes.constData()), static_cast<unsigned long>(bytes.size()));
        if (!writer.save(file, instance)) {
            *error = QStringLiteral("The DICOM files could not be written.");
            return {};
        }
        if (!reader.supportsAnimation() && !reader.jumpToNextImage())
            break;
    }
    if (!instance)
        *error = reader.errorString();
    return writer.files;
}

QStringList pdf(const QString &path, Writer &writer, QString *error)
{
    QFile source(path);
    QByteArray bytes;
    if (source.open(QIODevice::ReadOnly))
        bytes = source.readAll();
    if (!bytes.startsWith("%PDF-")) {
        *error = QStringLiteral("This is not a readable PDF.");
        return {};
    }
    const qsizetype length = bytes.size();
    if (length % 2)
        bytes.append('\0');
    DcmFileFormat file;
    DcmDataset *ds = file.getDataset();
    writer.identify(ds, UID_EncapsulatedPDFStorage, QStringLiteral("DOC"), 1);
    writer.put(ds, DCM_BurnedInAnnotation, QStringLiteral("YES"));
    writer.put(ds, DCM_DocumentTitle, QFileInfo(path).completeBaseName());
    writer.put(ds, DCM_MIMETypeOfEncapsulatedDocument, QStringLiteral("application/pdf"));
    ds->putAndInsertUint8Array(DCM_EncapsulatedDocument, reinterpret_cast<const Uint8 *>(bytes.constData()), static_cast<unsigned long>(bytes.size()));
    ds->putAndInsertUint32(DCM_EncapsulatedDocumentLength, Uint32(length));
    if (!writer.save(file, 1))
        *error = QStringLiteral("The DICOM file could not be written.");
    return writer.files;
}
} // namespace

FileConverter::Kind FileConverter::kindOf(const QString &path)
{
    const QString name = QFileInfo(path).fileName().toLower();
    if (name.endsWith(QLatin1String(".nii")) || name.endsWith(QLatin1String(".nii.gz")) || name.endsWith(QLatin1String(".hdr"))
        || name.endsWith(QLatin1String(".hdr.gz")))
        return Kind::Nifti;
    if (name.endsWith(QLatin1String(".pdf")))
        return Kind::Pdf;
    for (const char *end : {".jpg", ".jpeg", ".png", ".gif", ".bmp", ".tif", ".tiff", ".webp"}) {
        if (name.endsWith(QLatin1String(end)))
            return Kind::Picture;
    }
    return Kind::None;
}

QString FileConverter::newUid()
{
    char uid[100];
    return QString::fromLatin1(dcmGenerateUniqueIdentifier(uid, SITE_INSTANCE_UID_ROOT));
}

QStringList FileConverter::convert(const QString &path, const Patient &patient, int seriesNumber,
                                   const QString &folder, QString *errorMessage)
{
    QString error;
    QStringList files;
    if (!QDir().mkpath(folder)) {
        error = QStringLiteral("The folder %1 cannot be used.").arg(folder);
    } else {
        Writer writer(patient, seriesNumber, folder, QFileInfo(path).completeBaseName());
        switch (kindOf(path)) {
        case Kind::Nifti: files = nifti(path, patient, writer, &error); break;
        case Kind::Picture: files = picture(path, writer, &error); break;
        case Kind::Pdf: files = pdf(path, writer, &error); break;
        case Kind::None: error = QStringLiteral("Radiova cannot convert this kind of file."); break;
        }
        if (!error.isEmpty() || files.isEmpty()) {
            for (const QString &file : std::as_const(writer.files))
                QFile::remove(file);
            files.clear();
            if (error.isEmpty())
                error = QStringLiteral("The file could not be read.");
        }
    }
    if (errorMessage)
        *errorMessage = error;
    return files;
}
