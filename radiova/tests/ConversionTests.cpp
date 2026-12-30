#include "TestDicom.h"

#include "core/DicomDocument.h"
#include "core/DicomScanner.h"
#include "core/FileConverter.h"
#include "core/PatientVolume.h"
#include "core/PhaseGroups.h"

#include <zlib.h>

#include <QImage>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <cmath>

namespace
{
// A different value at every point of the patient, in NIfTI's space (right,
// front, up), so any swap, turn or shift changes what is found.
double world(double x, double y, double z) { return 3.0 * x - 2.0 * y + 5.0 * z + 400.0; }

struct Volume
{
    int version = 1;
    bool big = false;
    int type = 4;
    std::array<int, 4> size{9, 7, 5, 1};
    double affine[3][4] = {{2, 0, 0, -8}, {0, 3, 0, -9}, {0, 0, 4, 20}};
    bool qform = false;
    std::array<double, 3> quaternion{0, 0, 0};
    double side = 1.0;
    std::array<double, 3> step{2, 3, 4};
    double slope = 1.0, intercept = 0.0;
    std::function<double(double, double, double, int)> value = [](double x, double y, double z, int) { return world(x, y, z); };

    template <typename T> void put(QByteArray &out, qsizetype at, T number) const
    {
        if (out.size() < at + qsizetype(sizeof(T)))
            out.resize(at + qsizetype(sizeof(T)), '\0');
        big ? qToBigEndian<T>(number, out.data() + at) : qToLittleEndian<T>(number, out.data() + at);
    }
    void real(QByteArray &out, qsizetype one, qsizetype two, double number) const
    {
        version == 1 ? put<float>(out, one, float(number)) : put<double>(out, two, number);
    }

    QByteArray bytes() const
    {
        const bool one = version == 1;
        const int start = one ? 352 : 544;
        QByteArray out(start, '\0');
        put<qint32>(out, 0, one ? 348 : 540);
        out.replace(one ? 344 : 4, 4, QByteArray(one ? "n+1\0" : "n+2\0", 4));
        const int dims = size[3] > 1 ? 4 : 3;
        for (int i = 0; i < 8; ++i) {
            const int number = i == 0 ? dims : i <= 4 ? size[i - 1] : 1;
            one ? put<qint16>(out, 40 + 2 * i, qint16(number)) : put<qint64>(out, 16 + 8 * i, number);
        }
        one ? put<qint16>(out, 70, qint16(type)) : put<qint16>(out, 12, qint16(type));
        real(out, 76, 104, side);
        for (int i = 0; i < 3; ++i)
            real(out, 80 + 4 * i, 112 + 8 * i, step[i]);
        real(out, 92, 136, 0.5);
        one ? put<float>(out, 108, float(start)) : put<qint64>(out, 168, start);
        real(out, 112, 176, slope);
        real(out, 116, 184, intercept);
        one ? put<qint8>(out, 123, 10) : put<qint32>(out, 500, 10); // mm and seconds
        if (qform) {
            one ? put<qint16>(out, 252, 1) : put<qint32>(out, 344, 1);
            for (int i = 0; i < 3; ++i) {
                real(out, 256 + 4 * i, 352 + 8 * i, quaternion[i]);
                real(out, 268 + 4 * i, 376 + 8 * i, affine[i][3]);
            }
        } else {
            one ? put<qint16>(out, 254, 1) : put<qint32>(out, 348, 1);
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c)
                    real(out, 280 + 16 * r + 4 * c, 400 + 32 * r + 8 * c, affine[r][c]);
            }
        }
        qsizetype at = start;
        for (int t = 0; t < size[3]; ++t) {
            for (int k = 0; k < size[2]; ++k) {
                for (int j = 0; j < size[1]; ++j) {
                    for (int i = 0; i < size[0]; ++i) {
                        double p[3];
                        for (int r = 0; r < 3; ++r)
                            p[r] = affine[r][0] * i + affine[r][1] * j + affine[r][2] * k + affine[r][3];
                        const double stored = (value(p[0], p[1], p[2], t) - intercept) / slope;
                        switch (type) {
                        case 4: put<qint16>(out, at, qint16(std::lround(stored))); at += 2; break;
                        case 512: put<quint16>(out, at, quint16(std::lround(stored))); at += 2; break;
                        case 8: put<qint32>(out, at, qint32(std::lround(stored))); at += 4; break;
                        case 16: put<float>(out, at, float(stored)); at += 4; break;
                        case 64: put<double>(out, at, stored); at += 8; break;
                        case 2: put<quint8>(out, at, quint8(std::lround(stored))); at += 1; break;
                        }
                    }
                }
            }
        }
        return out;
    }
};

QByteArray gzip(const QByteArray &data)
{
    z_stream stream{};
    deflateInit2(&stream, 6, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY);
    QByteArray out(qsizetype(deflateBound(&stream, uLong(data.size()))) + 32, '\0');
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.constData()));
    stream.avail_in = uInt(data.size());
    stream.next_out = reinterpret_cast<Bytef *>(out.data());
    stream.avail_out = uInt(out.size());
    deflate(&stream, Z_FINISH);
    out.resize(qsizetype(stream.total_out));
    deflateEnd(&stream);
    return out;
}
} // namespace

class ConversionTests : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;
    int m_count = 0;

    QString write(const QByteArray &data, const QString &name)
    {
        QFile file(m_dir.filePath(name));
        if (file.open(QIODevice::WriteOnly))
            file.write(data);
        return file.fileName();
    }
    static FileConverter::Patient patient(const QString &modality = QStringLiteral("MR"))
    {
        FileConverter::Patient one;
        one.name = QStringLiteral("TEST^Zoë");
        one.id = QStringLiteral("T-9");
        one.modality = modality;
        return one;
    }
    QStringList convert(const QString &path, QString *error = nullptr, const QString &modality = QStringLiteral("MR"))
    {
        return FileConverter::convert(path, patient(modality), 1, m_dir.filePath(QStringLiteral("out%1").arg(++m_count)), error);
    }

private slots:
    void volumeStaysWhereItWas_data()
    {
        QTest::addColumn<Volume>("volume");
        QTest::addColumn<bool>("packed");
        Volume v;
        QTest::newRow("version 1") << v << false;
        QTest::newRow("compressed") << v << true;
        v.big = true;
        QTest::newRow("big endian") << v << false;
        v.version = 2;
        QTest::newRow("version 2 big endian") << v << true;
        v.big = false;
        QTest::newRow("version 2") << v << false;
        for (const auto &[name, type] : {std::pair{"unsigned 16", 512}, {"32 bit", 8}, {"float", 16}, {"double", 64}}) {
            v = Volume();
            v.type = type;
            QTest::newRow(name) << v << false;
        }
        v = Volume();
        v.slope = 0.5;
        v.intercept = -100.0;
        QTest::newRow("scaled") << v << false;
        v = Volume();
        v.affine[0][0] = -2;
        v.affine[0][3] = 8;
        QTest::newRow("stored right to left") << v << false;
        v = Volume();
        v.affine[1][1] = -3;
        v.affine[1][3] = 9;
        v.affine[2][2] = -4;
        v.affine[2][3] = 36;
        QTest::newRow("stored back and down") << v << false;
        v = Volume();
        const double sagittal[3][4] = {{0, 0, 4, -8}, {2, 0, 0, -9}, {0, 3, 0, 20}};
        std::copy(&sagittal[0][0], &sagittal[0][0] + 12, &v.affine[0][0]);
        QTest::newRow("sagittal") << v << false;
        const double coronal[3][4] = {{2, 0, 0, -8}, {0, 0, 4, -9}, {0, 3, 0, 20}};
        std::copy(&coronal[0][0], &coronal[0][0] + 12, &v.affine[0][0]);
        QTest::newRow("coronal") << v << false;
        // Turned 30 degrees about the long axis, given both ways.
        v = Volume();
        const double c = std::cos(M_PI / 6), s = std::sin(M_PI / 6);
        const double turned[3][4] = {{2 * c, -3 * s, 0, -8}, {2 * s, 3 * c, 0, -9}, {0, 0, 4, 20}};
        std::copy(&turned[0][0], &turned[0][0] + 12, &v.affine[0][0]);
        QTest::newRow("oblique") << v << false;
        v.qform = true;
        v.quaternion = {0, 0, std::sin(M_PI / 12)};
        QTest::newRow("oblique quaternion") << v << false;
        v.side = -1.0;
        v.affine[2][2] = -4;
        v.affine[2][3] = 36;
        QTest::newRow("left-handed quaternion") << v << false;
    }

    void volumeStaysWhereItWas()
    {
        QFETCH(Volume, volume);
        QFETCH(bool, packed);
        const QByteArray bytes = volume.bytes();
        QString error;
        const QStringList files = convert(write(packed ? gzip(bytes) : bytes, packed ? QStringLiteral("a.nii.gz") : QStringLiteral("a.nii")), &error);
        QVERIFY2(!files.isEmpty(), qPrintable(error));
        QCOMPARE(files.size(), volume.size[2]);

        const auto records = DicomScanner::scanPaths(files);
        QCOMPARE(records.size(), 1);
        QCOMPARE(records.first().patientName, QStringLiteral("TEST^Zoë"));
        QCOMPARE(records.first().modality, QStringLiteral("MR"));
        DicomImageReader reader;
        QVERIFY(reader.loadSeries(records.first().filePaths));
        double row[3], column[3];
        QVERIFY(reader.frameOrientationAt(0, row, column));
        int checked = 0;
        std::vector<float> values;
        for (int f = 0; f < reader.frameCount(); ++f) {
            const PlaneGrid grid = PlaneGrid::ofFrame(reader, f);
            QVERIFY(grid.valid());
            QVERIFY(reader.frameValues(f, values));
            for (int y = 0; y < grid.height; ++y) {
                for (int x = 0; x < grid.width; ++x) {
                    const Vec3 at = grid.pointAt(x, y);
                    // DICOM points left and back, NIfTI right and front.
                    const double wanted = world(-at[0], -at[1], at[2]);
                    const double found = values[size_t(y) * grid.width + x];
                    QVERIFY2(std::abs(found - wanted) < 0.51, qPrintable(QStringLiteral("%1 instead of %2").arg(found).arg(wanted)));
                    ++checked;
                }
            }
        }
        QCOMPARE(checked, volume.size[0] * volume.size[1] * volume.size[2]);
        // The usual way round: left on the right, back or feet at the bottom.
        QVERIFY(std::max({row[0], row[1]}) > 0.8);
        QVERIFY(column[1] > 0.8 || column[2] < -0.8);
    }

    void smallNumbersKeepTheirDetail()
    {
        Volume v;
        v.type = 16;
        v.value = [](double x, double y, double, int) { return 1e-4 * x + 1e-5 * y; };
        const QStringList files = convert(write(v.bytes(), QStringLiteral("small.nii")));
        QCOMPARE(files.size(), 5);
        DicomImageReader reader;
        QVERIFY(reader.loadSeries(files));
        std::vector<float> values;
        QVERIFY(reader.frameValues(2, values));
        const PlaneGrid grid = PlaneGrid::ofFrame(reader, 2);
        for (const int i : {0, 4, 30, 62}) {
            const Vec3 at = grid.pointAt(i % 9, i / 9);
            QVERIFY(std::abs(values[size_t(i)] - (-1e-4 * at[0] - 1e-5 * at[1])) < 1e-7);
        }
    }

    void fourthDimensionIsTime()
    {
        Volume v;
        v.size[3] = 3;
        v.value = [](double x, double y, double z, int t) { return world(x, y, z) + 1000 * t; };
        const QStringList files = convert(write(v.bytes(), QStringLiteral("time.nii")));
        QCOMPARE(files.size(), 15);
        const auto phases = PhaseGroups::find(DicomScanner::scanPaths(files).first(), {});
        QCOMPARE(phases.size(), 3);
        QCOMPARE(phases[2].files.size(), 5);
        DicomImageReader first, last;
        QVERIFY(first.loadSeries(phases[0].files));
        QVERIFY(last.loadSeries(phases[2].files));
        double a = 0, b = 0;
        QVERIFY(first.pixelValueAt(3, 4, 4, a));
        QVERIFY(last.pixelValueAt(3, 4, 4, b));
        QCOMPARE(b - a, 2000.0);
    }

    void unusableVolumesAreRefused_data()
    {
        QTest::addColumn<QByteArray>("bytes");
        Volume v;
        const QByteArray good = v.bytes();
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("other file") << QByteArray(5000, 'x');
        QTest::newRow("cut off") << good.first(good.size() - 10);
        QTest::newRow("half zipped") << gzip(good).first(120);
        QByteArray bad = good;
        v.put<qint16>(bad, 254, 0);
        QTest::newRow("no sides") << bad;
        bad = good;
        v.put<qint16>(bad, 42, -4);
        QTest::newRow("negative size") << bad;
        bad = good;
        v.put<qint16>(bad, 70, 128);
        QTest::newRow("colour") << bad;
        bad = good;
        v.put<float>(bad, 108, 1e30f);
        QTest::newRow("start outside") << bad;
        v.affine[0][1] = 2.5;
        QTest::newRow("slanted") << v.bytes();
    }

    void unusableVolumesAreRefused()
    {
        QFETCH(QByteArray, bytes);
        QString error;
        QVERIFY(convert(write(bytes, QStringLiteral("bad.nii")), &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(QDir(m_dir.filePath(QStringLiteral("out%1").arg(m_count))).isEmpty());
    }

    void picturesKeepTheirColours()
    {
        QImage image(5, 3, QImage::Format_RGB888); // odd size, padded lines
        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 5; ++x)
                image.setPixel(x, y, qRgb(x * 50, y * 100, 200));
        }
        const QString path = m_dir.filePath(QStringLiteral("p.png"));
        QVERIFY(image.save(path));
        const QStringList files = convert(path);
        QCOMPARE(files.size(), 1);
        DicomImageReader reader;
        QVERIFY(reader.loadSeries(files));
        const QImage shown = reader.frameAt(0, 128, 256);
        QCOMPARE(shown.size(), image.size());
        for (const QPoint at : {QPoint(0, 0), QPoint(4, 0), QPoint(2, 1), QPoint(4, 2)})
            QCOMPARE(shown.pixelColor(at).rgb(), image.pixelColor(at).rgb());
    }

    void clearPicturesGetWhitePaper()
    {
        QImage image(4, 4, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        const QString path = m_dir.filePath(QStringLiteral("clear.png"));
        QVERIFY(image.save(path));
        DicomImageReader reader;
        QVERIFY(reader.loadSeries(convert(path)));
        QCOMPARE(reader.frameAt(0, 128, 256).pixelColor(1, 1), QColor(Qt::white));
    }

    void pdfComesOutAsItWentIn()
    {
        const QByteArray pdf = "%PDF-1.4\nodd length!\n%%EOF";
        const QStringList files = convert(write(pdf, QStringLiteral("letter.pdf")));
        QCOMPARE(files.size(), 1);
        QVERIFY(DicomDocument::kindOf(files.first()) == DicomDocument::Kind::Pdf);
        QVERIFY(DicomDocument::pdf(files.first()).startsWith(pdf));
        QVERIFY(convert(write("not a pdf", QStringLiteral("fake.pdf"))).isEmpty());
        QCOMPARE(DicomScanner::scanPaths(files).size(), 1);
    }

    void filesJoinTheChosenStudy()
    {
        FileConverter::Patient one = patient();
        one.studyInstanceUid = QStringLiteral("1.2.3.4");
        const QString path = write(Volume().bytes(), QStringLiteral("join.nii"));
        const auto a = DicomScanner::scanPaths(FileConverter::convert(path, one, 7, m_dir.filePath(QStringLiteral("j1"))));
        const auto b = DicomScanner::scanPaths(FileConverter::convert(path, one, 8, m_dir.filePath(QStringLiteral("j2"))));
        QCOMPARE(a.first().studyInstanceUid, QStringLiteral("1.2.3.4"));
        QCOMPARE(b.first().studyInstanceUid, a.first().studyInstanceUid);
        QVERIFY(a.first().seriesInstanceUid != b.first().seriesInstanceUid);
        QCOMPARE(b.first().seriesNumber, QStringLiteral("8"));
    }

    void onlyKnownKindsAreConverted()
    {
        QVERIFY(FileConverter::kindOf(QStringLiteral("a/Brain.NII.GZ")) == FileConverter::Kind::Nifti);
        QVERIFY(FileConverter::kindOf(QStringLiteral("a/x.JPG")) == FileConverter::Kind::Picture);
        QVERIFY(FileConverter::kindOf(QStringLiteral("a/x.gz")) == FileConverter::Kind::None);
        QVERIFY(FileConverter::kindOf(QStringLiteral("a/IM0001")) == FileConverter::Kind::None);
        QVERIFY(FileConverter::kindOf(QStringLiteral("a/x.dcm")) == FileConverter::Kind::None);
    }
};

QTEST_MAIN(ConversionTests)
#include "ConversionTests.moc"
