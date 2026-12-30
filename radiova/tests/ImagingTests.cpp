#include "TestDicom.h"

#include "core/DicomScanner.h"
#include "core/PatientVolume.h"
#include "core/PhaseGroups.h"

#include <QTemporaryDir>
#include <QtTest>

#include <cmath>

namespace
{
// A hot ball in the patient, away from the centre of either scan.
const Vec3 kSpot{22.0, -14.0, 118.0};

double ball(double x, double y, double z)
{
    return std::hypot(x - kSpot[0], y - kSpot[1], z - kSpot[2]) < 7.0 ? 90000.0 : 0.0;
}

QStringList writeStack(const QString &folder, TestImage image, int slices, double z0, double dz, const QString &name)
{
    QStringList files;
    for (int i = 0; i < slices; ++i) {
        image.instance = i + 1;
        image.position[2] = z0 + i * dz;
        files << folder + QStringLiteral("/%1-%2.dcm").arg(name).arg(i, 3, 10, QLatin1Char('0'));
        if (!image.write(files.last()))
            return {};
    }
    return files;
}

TestImage ctImage()
{
    TestImage ct;
    ct.columns = ct.rows = 100;
    ct.dx = ct.dy = 1.0;
    ct.position = {-50, -50, 0};
    return ct;
}

TestImage petImage()
{
    TestImage pet;
    pet.sopClass = QStringLiteral(UID_PositronEmissionTomographyImageStorage);
    pet.modality = QStringLiteral("PT");
    pet.series += QStringLiteral("2");
    // Wider than the CT, coarser and not square: stretching would misplace it.
    pet.columns = 60;
    pet.rows = 44;
    pet.dx = pet.dy = 4.0;
    pet.position = {-120, -90, 0};
    pet.slope = 3.0;
    pet.value = ball;
    return pet;
}

StudyRecord record(const QStringList &files, const TestImage &image)
{
    StudyRecord r;
    r.studyInstanceUid = image.study;
    r.seriesInstanceUid = r.seriesKey = image.series;
    r.modality = image.modality;
    r.seriesDescription = image.description;
    r.filePaths = files;
    return r;
}
}

class ImagingTests : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;

    // Centre of the coloured pixels, in patient coordinates.
    static bool hotCentre(const QImage &overlay, const PlaneGrid &grid, Vec3 &centre)
    {
        double sx = 0, sy = 0, n = 0;
        for (int y = 0; y < overlay.height(); ++y) {
            for (int x = 0; x < overlay.width(); ++x) {
                if (qRed(overlay.pixel(x, y)) > 128) {
                    sx += x;
                    sy += y;
                    n += 1;
                }
            }
        }
        if (n < 1)
            return false;
        centre = grid.pointAt(sx / n, sy / n);
        return true;
    }

private slots:
    void fusionPutsTheSpotWhereItIs()
    {
        DicomImageReader ct, pet;
        // The two scans start at different heights and run in opposite order.
        QVERIFY(ct.loadSeries(writeStack(m_dir.path(), ctImage(), 60, 60, 2.0, QStringLiteral("ct"))));
        QVERIFY(pet.loadSeries(writeStack(m_dir.path(), petImage(), 60, 200, -3.0, QStringLiteral("pt"))));
        const PatientVolume volume = PatientVolume::fromReader(pet);
        QVERIFY(volume.valid());

        const PlaneGrid axial = PlaneGrid::ofFrame(ct, 29); // z = 118
        Vec3 centre;
        QVERIFY(hotCentre(volume.renderOverlay(axial, 45000, 90000), axial, centre));
        for (int i = 0; i < 3; ++i)
            QVERIFY2(std::abs(centre[i] - kSpot[i]) < 1.5, qPrintable(QStringLiteral("axis %1: %2").arg(i).arg(centre[i])));
        // 40 mm lower there is nothing.
        QVERIFY(!hotCentre(volume.renderOverlay(PlaneGrid::ofFrame(ct, 9), 45000, 90000), axial, centre));

        const auto stack = ct.buildVolume(1.0, 1.0);
        const int rows = 119;
        const PlaneGrid coronal = PlaneGrid::ofReformat(ct, stack, 1, 36, rows);  // y = -14
        QVERIFY(hotCentre(volume.renderOverlay(coronal, 45000, 90000), coronal, centre));
        QVERIFY(std::abs(centre[0] - kSpot[0]) < 1.5 && std::abs(centre[2] - kSpot[2]) < 2.0);
        const PlaneGrid sagittal = PlaneGrid::ofReformat(ct, stack, 2, 72, rows); // x = 22
        QVERIFY(hotCentre(volume.renderOverlay(sagittal, 45000, 90000), sagittal, centre));
        QVERIFY(std::abs(centre[1] - kSpot[1]) < 1.5 && std::abs(centre[2] - kSpot[2]) < 2.0);
        // Head up in both.
        QVERIFY(coronal.pointAt(0, 0)[2] > coronal.pointAt(0, rows - 1)[2]);
    }

    void valuesAboveSixteenBitsSurvive()
    {
        DicomImageReader pet;
        QVERIFY(pet.loadSeries(writeStack(m_dir.path(), petImage(), 60, 60, 3.0, QStringLiteral("hot"))));
        const PatientVolume volume = PatientVolume::fromReader(pet);
        double value = 0.0;
        QVERIFY(volume.sample({24.0, -14.0, 117.0}, value));
        QVERIFY2(std::abs(value - 90000.0) < 10.0, qPrintable(QString::number(value)));
    }

    void outsideTheScanIsEmpty()
    {
        DicomImageReader pet;
        QVERIFY(pet.loadSeries(writeStack(m_dir.path(), petImage(), 10, 100, 3.0, QStringLiteral("short"))));
        const PatientVolume volume = PatientVolume::fromReader(pet);
        double value = 0.0;
        QVERIFY(volume.sample({0, 0, 128.0}, value));  // within half a slice
        QVERIFY(!volume.sample({0, 0, 129.0}, value)); // above it
        QVERIFY(!volume.sample({200, 0, 110.0}, value));
        const PlaneGrid above{{0, 0, 300}, {1, 0, 0}, {0, 1, 0}, 4, 4};
        QCOMPARE(qAlpha(volume.renderOverlay(above, 1, 2).pixel(1, 1)), 0);
    }

    void missingSlicesAreNotInvented()
    {
        QStringList files = writeStack(m_dir.path(), petImage(), 30, 0, 3.0, QStringLiteral("gap"));
        files.erase(files.begin() + 10, files.begin() + 20);
        DicomImageReader pet;
        QVERIFY(pet.loadSeries(files));
        const PatientVolume volume = PatientVolume::fromReader(pet);
        double value = 0.0;
        QVERIFY(volume.sample({0, 0, 12.0}, value));
        QVERIFY(!volume.sample({0, 0, 45.0}, value));
    }

    void suvUsesTheMomentThePixelsAreCorrectedTo_data()
    {
        QTest::addColumn<QString>("units");
        QTest::addColumn<QString>("decay");
        QTest::addColumn<QString>("weight");
        QTest::addColumn<QString>("injected");
        QTest::addColumn<QString>("series");
        QTest::addColumn<double>("factor"); // 0: no SUV may be shown
        // 70 kg and 400 MBq, half-life 6600 s; the slice is taken at 10:30.
        const double atInjection = 70000.0 / 4e8;
        const auto after = [=](double seconds) { return atInjection * std::pow(2.0, seconds / 6600.0); };
        QTest::newRow("series start") << "BQML" << "START" << "70" << "090000" << "100000" << after(3600);
        QTest::newRow("processed later") << "BQML" << "START" << "70" << "090000" << "150000" << after(5400);
        QTest::newRow("past midnight") << "BQML" << "START" << "70" << "230000" << "001000" << after(4200);
        QTest::newRow("to injection") << "BQML" << "ADMIN" << "70" << "090000" << "100000" << atInjection;
        QTest::newRow("already SUV") << "GML" << "START" << "" << "" << "100000" << 1.0;
        QTest::newRow("no weight") << "BQML" << "START" << "" << "090000" << "100000" << 0.0;
        QTest::newRow("no injection time") << "BQML" << "START" << "70" << "" << "100000" << 0.0;
        QTest::newRow("not corrected") << "BQML" << "NONE" << "70" << "090000" << "100000" << 0.0;
        QTest::newRow("counts") << "CNTS" << "START" << "70" << "090000" << "100000" << 0.0;
    }

    void suvUsesTheMomentThePixelsAreCorrectedTo()
    {
        QFETCH(QString, units);
        QFETCH(QString, decay);
        QFETCH(QString, weight);
        QFETCH(QString, injected);
        QFETCH(QString, series);
        QFETCH(double, factor);
        QTemporaryDir folder;
        TestImage pet = petImage();
        pet.extra = {{QStringLiteral("0054,1001"), units}, {QStringLiteral("0054,1102"), decay},
                     {QStringLiteral("0010,1030"), weight}, {QStringLiteral("0008,0031"), series},
                     {QStringLiteral("0008,0032"), QStringLiteral("103000")},
                     {QStringLiteral("0028,1050"), QStringLiteral("5000")}, {QStringLiteral("0028,1051"), QStringLiteral("8000")}};
        const QStringList files = writeStack(folder.path(), pet, 3, 0, 4, QStringLiteral("pt"));
        for (const QString &path : files) {
            DcmFileFormat file;
            QVERIFY(file.loadFile(path.toLocal8Bit().constData()).good());
            file.loadAllDataIntoMemory();
            DcmItem *item = nullptr;
            file.getDataset()->findOrCreateSequenceItem(DCM_RadiopharmaceuticalInformationSequence, item, 0);
            item->putAndInsertString(DCM_RadionuclideTotalDose, "400000000");
            item->putAndInsertString(DCM_RadionuclideHalfLife, "6600");
            item->putAndInsertString(DCM_RadiopharmaceuticalStartTime, injected.toLatin1().constData());
            QVERIFY(file.saveFile(path.toLocal8Bit().constData(), EXS_LittleEndianExplicit).good());
        }
        DicomImageReader reader;
        QVERIFY(reader.loadSeries(files));
        QVERIFY2(std::abs(reader.suvBwFactor() - factor) <= factor * 1e-6, qPrintable(QString::number(reader.suvBwFactor(), 'g', 10)));
        double center = 0.0, width = 0.0;
        PatientVolume::fromReader(reader).petWindow(reader, center, width);
        QCOMPARE(width, factor > 0.0 ? 6.0 / reader.suvBwFactor() : 8000.0);
        QCOMPARE(center, factor > 0.0 ? width / 2.0 : 5000.0);
    }

    void framesOfReferenceAreCompared()
    {
        QVERIFY(PatientVolume::sameSpace(QStringLiteral("1.2"), QStringLiteral("1.2")));
        QVERIFY(PatientVolume::sameSpace(QString(), QStringLiteral("1.2")));
        QVERIFY(!PatientVolume::sameSpace(QStringLiteral("1.2"), QStringLiteral("1.3")));
    }

    void phasesInsideOneSeries()
    {
        // Written slice by slice, with the phases shuffled in time.
        TestImage image;
        QStringList files;
        int instance = 0;
        for (int slice = 0; slice < 4; ++slice) {
            for (int phase : {2, 0, 1}) {
                image.instance = ++instance;
                image.position[2] = slice * 5.0;
                image.extra = {{QStringLiteral("0018,1060"), QString::number(phase * 100)}};
                files << m_dir.filePath(QStringLiteral("cine-%1.dcm").arg(instance));
                QVERIFY(image.write(files.last()));
            }
        }
        const auto phases = PhaseGroups::find(record(files, image), {});
        QCOMPARE(phases.size(), 3);
        QCOMPARE(phases[1].label, QStringLiteral("100 ms"));
        QCOMPARE(phases[0].files.size(), 4);
        QCOMPARE(phases[0].files.first(), m_dir.filePath(QStringLiteral("cine-2.dcm")));
        QCOMPARE(phases[2].files.last(), m_dir.filePath(QStringLiteral("cine-10.dcm")));
    }

    void echoesAreNotTime()
    {
        TestImage image;
        image.modality = QStringLiteral("MR");
        QStringList files;
        for (int i = 0; i < 8; ++i) {
            image.instance = i + 1;
            image.position[2] = (i / 2) * 5.0;
            image.extra = {{QStringLiteral("0018,0081"), i % 2 ? QStringLiteral("90") : QStringLiteral("20")},
                           {QStringLiteral("0008,0032"), QStringLiteral("1000%1").arg(i, 2, 10, QLatin1Char('0'))}};
            files << m_dir.filePath(QStringLiteral("echo-%1.dcm").arg(i));
            QVERIFY(image.write(files.last()));
        }
        QString reason;
        QVERIFY(PhaseGroups::find(record(files, image), {}, &reason).isEmpty());
        QVERIFY(reason.contains(QStringLiteral("echo")));
    }

    void onlyMatchingSeriesArePhases()
    {
        QVector<StudyRecord> all;
        const auto add = [&](const QString &name, const QString &time, double z0, const QString &kernel, int slices = 5) {
            TestImage image;
            image.series += QStringLiteral("4%1").arg(all.size());
            image.description = name;
            image.extra = {{QStringLiteral("0008,0032"), time}, {QStringLiteral("0018,1210"), kernel}};
            all << record(writeStack(m_dir.path(), image, slices, z0, 2.0, QStringLiteral("p%1").arg(all.size())), image);
        };
        add(QStringLiteral("Heart 40%"), QStringLiteral("100020"), 0, QStringLiteral("B30"));
        add(QStringLiteral("Heart 0%"), QStringLiteral("100000"), 0, QStringLiteral("B30"));
        add(QStringLiteral("Heart 80%"), QStringLiteral("100040"), 0, QStringLiteral("B30"));
        add(QStringLiteral("Heart 40%"), QStringLiteral("100020"), 0, QStringLiteral("B70")); // another reconstruction
        add(QStringLiteral("Heart 10%"), QStringLiteral("100010"), 50, QStringLiteral("B30")); // other slices
        add(QStringLiteral("Scout"), QStringLiteral("095900"), 0, QStringLiteral("B30"));
        const auto phases = PhaseGroups::find(all.first(), all);
        QCOMPARE(phases.size(), 3);
        QCOMPARE(phases[0].files, all[1].filePaths);
        QCOMPARE(phases[1].files, all[0].filePaths);
        QCOMPARE(phases[2].files, all[2].filePaths);
        QVERIFY(phases[2].label.contains(QStringLiteral("+40.0 s")));

        QString reason;
        QVERIFY(PhaseGroups::find(all.last(), all, &reason).isEmpty());
        QVERIFY(!reason.isEmpty());
    }

    // A real GE breathing scan: ten series with the same time in every tag.
    void phasesNamedInTheDescription_data()
    {
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<QStringList>("labels");
        QTest::newRow("gated") << QStringList{"P4^S123^I0, Gated, 50.0%", "P4^S123^I0, Gated, 0.0%", "P4^S123^I0, Gated, 10.0%"} << QStringList{"0 %", "10 %", "50 %"};
        QTest::newRow("heart") << QStringList{"Cardiac 75% RR", "Cardiac 40% RR"} << QStringList{"40 %", "75 %"};
        QTest::newRow("reconstruction") << QStringList{"4D Chest ASIR 20%", "4D Chest ASIR 50%"} << QStringList();
        QTest::newRow("no word for time") << QStringList{"Chest 20%", "Chest 50%"} << QStringList();
        QTest::newRow("another scan") << QStringList{"S1, Gated, 0%", "S2, Gated, 10%"} << QStringList();
        QTest::newRow("same phase twice") << QStringList{"Gated 10%", "Gated 10%"} << QStringList();
    }
    void phasesNamedInTheDescription()
    {
        QFETCH(QStringList, names);
        QFETCH(QStringList, labels);
        QTemporaryDir dir;
        QStringList files;
        for (int s = 0; s < names.size(); ++s) {
            for (int i = 0; i < 3; ++i) {
                TestImage image;
                image.series += QString::number(s);
                image.seriesNumber = s + 1;
                image.instance = i + 1;
                image.position[2] = i * 3.0;
                image.extra = {{QStringLiteral("0008,103e"), names[s]}, {QStringLiteral("0008,0032"), QStringLiteral("133847")}};
                files << dir.filePath(QStringLiteral("%1-%2.dcm").arg(s).arg(i));
                image.write(files.last());
            }
        }
        const auto all = DicomScanner::scanPaths(files);
        QCOMPARE(all.size(), names.size());
        QStringList found;
        for (const TimePhase &phase : PhaseGroups::find(all.first(), all)) {
            found << phase.label;
            QCOMPARE(phase.files.size(), 3);
        }
        QCOMPARE(found, labels);
    }
};

QTEST_GUILESS_MAIN(ImagingTests)
#include "ImagingTests.moc"
