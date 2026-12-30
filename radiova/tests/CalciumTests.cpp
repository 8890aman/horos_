#include "TestDicom.h"

#include "core/CalciumScore.h"

#include <QTemporaryDir>
#include <QtTest>

namespace
{
constexpr int kSize = 60;

// Soft tissue with whatever is painted into it; pixels of 0.5 mm.
struct Heart
{
    DicomImageReader::VolumeData data;
    explicit Heart(double sliceSpacing = 3.0, int depth = 6)
    {
        data.width = data.height = kSize;
        data.depth = depth;
        data.spacingX = data.spacingY = 0.5;
        data.spacingZ = sliceSpacing;
        data.voxels.assign(size_t(kSize) * kSize * depth, 40);
    }
    Heart &box(int z, int x, int y, int w, int h, int hu)
    {
        for (int j = y; j < y + h; ++j) {
            for (int i = x; i < x + w; ++i)
                data.voxels[size_t(z) * kSize * kSize + size_t(j) * kSize + i] = int16_t(hu);
        }
        return *this;
    }
};
} // namespace

class CalciumTests : public QObject
{
    Q_OBJECT

private slots:
    void densityFactors_data()
    {
        QTest::addColumn<int>("hu");
        QTest::addColumn<int>("factor");
        for (const auto &[hu, factor] : {std::pair{129, 0}, {130, 1}, {199, 1}, {200, 2}, {299, 2}, {300, 3}, {399, 3}, {400, 4}, {1500, 4}})
            QTest::addRow("%d HU", hu) << hu << factor;
    }
    void densityFactors()
    {
        QFETCH(int, hu);
        QFETCH(int, factor);
        QCOMPARE(CalciumScore::densityFactor(hu), factor);
    }

    void nothingCountsByItself()
    {
        Heart heart;
        heart.box(2, 0, 0, 20, 20, 900).box(2, 40, 40, 4, 4, 350);
        const CalciumScore score(heart.data);
        QCOMPARE(score.totals().agatston, 0.0);
        QCOMPARE(score.totals().plaques, 0);
    }

    void knownPlaque()
    {
        // 4 x 4 pixels of 0.25 mm2 are 4 mm2; 350 HU counts three times.
        Heart heart;
        heart.box(2, 40, 40, 4, 4, 350);
        CalciumScore score(heart.data);
        QVERIFY(score.toggle(2, 41, 42, CalciumScore::LeftAnterior));
        QCOMPARE(score.totals().agatston, 12.0);
        QCOMPARE(score.totals().volume, 12.0);
        QCOMPARE(score.totals(CalciumScore::LeftAnterior).plaques, 1);
        QCOMPARE(score.totals(CalciumScore::Right).agatston, 0.0);
        // Again removes it.
        QVERIFY(score.toggle(2, 43, 43, CalciumScore::Right));
        QCOMPARE(score.totals().plaques, 0);
    }

    void eachSliceHasItsOwnFactor()
    {
        Heart heart;
        heart.box(2, 40, 40, 4, 4, 450).box(3, 41, 41, 4, 2, 150);
        CalciumScore score(heart.data);
        QVERIFY(score.toggle(3, 42, 42, CalciumScore::Right));
        QCOMPARE(score.plaques().first().regions.size(), 2);
        QCOMPARE(score.totals().agatston, 4.0 * 4 + 2.0 * 1);
        QCOMPARE(score.totals().volume, 18.0);
        // One plaque, whichever slice was clicked.
        QVERIFY(score.toggle(2, 40, 40, CalciumScore::Right));
        QCOMPARE(score.totals().plaques, 0);
    }

    void thinSlicesGiveTheSameScore()
    {
        Heart thick, thin(1.5, 12);
        thick.box(2, 40, 40, 4, 4, 350);
        thin.box(4, 40, 40, 4, 4, 350).box(5, 40, 40, 4, 4, 350);
        CalciumScore a(thick.data), b(thin.data);
        QVERIFY(a.toggle(2, 40, 40, 0) && b.toggle(4, 40, 40, 0));
        QCOMPARE(a.totals().agatston, b.totals().agatston);
        QCOMPARE(a.totals().volume, b.totals().volume);
    }

    void cornersJoinAndGapsDoNot()
    {
        Heart heart;
        heart.box(2, 10, 10, 3, 3, 250).box(2, 13, 13, 3, 3, 250).box(2, 17, 13, 3, 3, 250);
        CalciumScore score(heart.data);
        QVERIFY(score.toggle(2, 10, 10, 0));
        QCOMPARE(score.plaques().first().regions.first().pixels.size(), 18);
    }

    void boneIsRefused()
    {
        Heart heart;
        for (int z = 0; z < 6; ++z)
            heart.box(z, 0, 0, 60, 30, 700);
        CalciumScore score(heart.data);
        QString note;
        QVERIFY(!score.toggle(2, 10, 10, 0, &note));
        QVERIFY(note.contains(QStringLiteral("bone")));
        QCOMPARE(score.totals().agatston, 0.0);
    }

    void plaqueTouchingBoneElsewhereCountsOnlyHere()
    {
        Heart heart;
        heart.box(2, 40, 40, 4, 4, 350).box(3, 0, 20, 60, 40, 700);
        CalciumScore score(heart.data);
        QString note;
        QVERIFY(score.toggle(2, 41, 41, 0, &note));
        QVERIFY(note.contains(QStringLiteral("only this slice")));
        QCOMPARE(score.totals().agatston, 12.0);
    }

    void noiseIsRefused()
    {
        Heart heart;
        heart.box(2, 40, 40, 3, 1, 350);
        CalciumScore score(heart.data);
        QString note;
        QVERIFY(!score.toggle(2, 41, 40, 0, &note));
        QVERIFY(!note.isEmpty());
        QVERIFY(!score.toggle(2, 5, 5, 0, &note));
        QVERIFY(!score.toggle(-1, 5, 5, 0) && !score.toggle(2, 60, 5, 0) && !score.toggle(6, 5, 5, 0));
    }

    void nothingCountsTwice()
    {
        // Two plaques that only a third slice joins, which is itself too
        // large to follow from one of them.
        Heart heart;
        heart.box(2, 10, 40, 4, 4, 350).box(2, 40, 40, 4, 4, 350).box(3, 10, 40, 34, 4, 350);
        CalciumScore score(heart.data);
        QVERIFY(score.toggle(2, 10, 40, 0));
        const double once = score.totals().agatston;
        QCOMPARE(once, (4.0 + 4.0 + 34.0) * 3.0);
        QVERIFY(score.toggle(2, 41, 41, 1)); // belongs to it: removes
        QCOMPARE(score.totals().agatston, 0.0);
    }

    void unsuitedScansSaySo()
    {
        QTemporaryDir folder;
        TestImage image;
        QStringList files;
        for (int i = 0; i < 2; ++i) {
            image.instance = i + 1;
            image.position[2] = i * 5.0;
            image.extra = {{QStringLiteral("0018,0060"), QStringLiteral("100")}, {QStringLiteral("0018,0010"), QStringLiteral("Omnipaque")}};
            files << folder.filePath(QString::number(i));
            QVERIFY(image.write(files.last()));
        }
        DicomImageReader reader;
        QVERIFY(reader.loadSeries(files));
        const QStringList warnings = CalciumScore::warnings(reader, 5.0);
        QCOMPARE(warnings.size(), 3);
        QVERIFY(warnings[0].contains(QStringLiteral("100 kV")));
        QVERIFY(warnings[1].contains(QStringLiteral("contrast")));
    }

    void categories()
    {
        QCOMPARE(CalciumScore::category(0.0), QStringLiteral("0"));
        QVERIFY(CalciumScore::category(10.0).contains(QStringLiteral("minimal")));
        QVERIFY(CalciumScore::category(100.0).contains(QStringLiteral("mild")));
        QVERIFY(CalciumScore::category(400.0).contains(QStringLiteral("moderate")));
        QVERIFY(CalciumScore::category(400.1).contains(QStringLiteral("severe")));
    }
};

QTEST_GUILESS_MAIN(CalciumTests)
#include "CalciumTests.moc"
