#include "TestDicom.h"

#include "core/Anonymizer.h"
#include "core/BatchExporter.h"
#include "core/DatabaseStore.h"
#include "core/DicomImageReader.h"
#include "core/DicomScanner.h"
#include "core/DicomTagEditor.h"
#include "core/DicomText.h"
#include "core/RoiStore.h"

#include <dcmtk/dcmdata/dcspchrs.h>
#include <dcmtk/dcmdata/dctk.h>

#include <QImageReader>
#include <QTemporaryDir>
#include <QtTest>

// The database, privacy, metadata and export, on made-up files.
class StoreTests : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;

    // The same edit a hospital system would make: names inside a sequence.
    static void nest(const QString &path)
    {
        DcmFileFormat file;
        QVERIFY(file.loadFile(path.toUtf8().constData()).good());
        DcmItem *item = nullptr;
        QVERIFY(file.getDataset()->findOrCreateSequenceItem(DCM_RequestAttributesSequence, item, -2).good());
        item->putAndInsertString(DCM_PatientName, "SECRETNESTED");
        item->putAndInsertString(DCM_RequestedProcedureDescription, "SECRETREQUEST");
        QVERIFY(file.getDataset()->findOrCreateSequenceItem(DCM_ReferencedImageSequence, item, -2).good());
        item->putAndInsertString(DCM_ReferencedSOPClassUID, UID_CTImageStorage);
        item->putAndInsertString(DCM_ReferencedSOPInstanceUID, "1.2.826.0.1.3680043.9.7777.99.1");
        DcmItem *deeper = nullptr;
        QVERIFY(item->findOrCreateSequenceItem(DCM_PurposeOfReferenceCodeSequence, deeper, -2).good());
        deeper->putAndInsertString(DCM_OperatorsName, "SECRETDEEP");
        file.getDataset()->putAndInsertString(DcmTag(0x0009, 0x0010, EVR_LO), "ACME");
        file.getDataset()->putAndInsertString(DcmTag(0x0009, 0x1001, EVR_LO), "SECRETPRIVATE");
        QVERIFY(file.saveFile(path.toUtf8().constData(), EXS_LittleEndianExplicit).good());
    }

    // Two series of one study; a private tag and free text name the patient.
    QVector<StudyRecord> study(const QString &folder)
    {
        const QString path = m_dir.filePath(folder);
        QDir().mkpath(path);
        for (int s = 1; s <= 2; ++s) {
            for (int i = 1; i <= 3; ++i) {
                TestImage image;
                image.patient = QStringLiteral("SECRETNAME^ANNA");
                image.patientId = QStringLiteral("SECRETID77");
                image.series += QString::number(s);
                image.seriesNumber = s;
                image.instance = i;
                image.position[2] = i * 2.0;
                image.value = [i](double x, double, double) { return x * 10 + i; };
                image.extra = {{QStringLiteral("0010,0030"), QStringLiteral("19510203")},
                               {QStringLiteral("0010,1040"), QStringLiteral("SECRETSTREET 5")},
                               {QStringLiteral("0010,2154"), QStringLiteral("SECRETPHONE")},
                               {QStringLiteral("0008,0050"), QStringLiteral("SECRETACC")},
                               {QStringLiteral("0008,0080"), QStringLiteral("SECRETCLINIC")},
                               {QStringLiteral("0008,0081"), QStringLiteral("SECRETCITY")},
                               {QStringLiteral("0008,0090"), QStringLiteral("SECRETDOCTOR")},
                               {QStringLiteral("0008,1050"), QStringLiteral("SECRETPERFORMER")},
                               {QStringLiteral("0008,1070"), QStringLiteral("SECRETOPERATOR")},
                               {QStringLiteral("0010,4000"), QStringLiteral("SECRETCOMMENT")},
                               {QStringLiteral("0020,4000"), QStringLiteral("SECRETNOTE")}};
                image.write(path + QStringLiteral("/%1-%2.dcm").arg(s).arg(i));
            }
        }
        return DicomScanner::scanPaths({path});
    }
    static QByteArray contents(const QString &folder)
    {
        QByteArray all;
        QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QFile file(it.next());
            if (file.open(QIODevice::ReadOnly))
                all += file.readAll();
        }
        return all;
    }

private slots:
    void scannerGroupsAndOrders()
    {
        const auto records = study(QStringLiteral("scan"));
        QCOMPARE(records.size(), 2);
        QCOMPARE(records[0].studyInstanceUid, records[1].studyInstanceUid);
        QCOMPARE(records[0].imageCount(), 3);
        QVERIFY(records[0].filePaths[0].endsWith(QStringLiteral("1.dcm")));
        QVERIFY(records[0].filePaths[2].endsWith(QStringLiteral("3.dcm")));
        QFile junk(m_dir.filePath(QStringLiteral("scan/notes.txt")));
        QVERIFY(junk.open(QIODevice::WriteOnly));
        junk.write("not an image");
        junk.close();
        QCOMPARE(DicomScanner::scanPaths({m_dir.filePath(QStringLiteral("scan"))}).size(), 2);
    }

    void anonymousFilesNameNobody()
    {
        const auto records = study(QStringLiteral("private"));
        for (const StudyRecord &record : records)
            for (const QString &file : record.filePaths)
                nest(file);
        QVERIFY(contents(m_dir.filePath(QStringLiteral("private"))).contains("SECRETSTREET"));
        const QString out = m_dir.filePath(QStringLiteral("anonymous"));
        Anonymizer anonymizer;
        QString first;
        for (const StudyRecord &record : records) {
            const QString error = anonymizer.anonymize(record, {}, out + QLatin1Char('/') + record.seriesNumber);
            QVERIFY2(error.isEmpty(), qPrintable(error));
        }
        const QByteArray bytes = contents(out);
        QVERIFY(!bytes.isEmpty());
        for (const char *word : {"SECRETNAME", "SECRETID", "SECRETSTREET", "SECRETPHONE", "SECRETACC", "SECRETCLINIC", "SECRETCITY", "SECRETDOCTOR",
                                 "SECRETPERFORMER", "SECRETOPERATOR", "SECRETCOMMENT", "SECRETNOTE", "SECRETNESTED", "SECRETREQUEST", "SECRETDEEP", "SECRETPRIVATE", "19510203", "20260101", "1.2.826.0.1.3680043.9.7777"})
            QVERIFY2(!bytes.contains(word), word);
        // The pictures are the same, and each series still belongs together.
        const auto after = DicomScanner::scanPaths({out});
        QCOMPARE(after.size(), 2);
        QCOMPARE(after[0].imageCount(), 3);
        QCOMPARE(after[0].studyInstanceUid, after[1].studyInstanceUid);
        QVERIFY(after[0].seriesInstanceUid != after[1].seriesInstanceUid);
        QCOMPARE(after[0].patientName, QStringLiteral("ANONYMOUS"));
        DicomImageReader before, now;
        QVERIFY(before.loadSeries(records[0].filePaths) && now.loadSeries(after[0].filePaths));
        std::vector<float> a, b;
        QVERIFY(before.frameValues(1, a) && now.frameValues(1, b));
        QVERIFY(a == b);
    }

    void anonymiserLeavesOutWhatItCannotClean()
    {
        auto records = study(QStringLiteral("burned"));
        DcmFileFormat file;
        const QByteArray path = records[0].filePaths[1].toUtf8();
        QVERIFY(file.loadFile(path.constData()).good());
        file.getDataset()->putAndInsertString(DCM_BurnedInAnnotation, "YES");
        QVERIFY(file.saveFile(path.constData()).good());
        const QString out = m_dir.filePath(QStringLiteral("burned-out"));
        const QString message = Anonymizer().anonymize(records[0], {}, out);
        QVERIFY2(message.startsWith(QStringLiteral("2 of 3")), qPrintable(message));
        QCOMPARE(QDir(out).entryList(QDir::Files).size(), 2);
    }

    void namesInsideTheFileGoToo()
    {
        const QString folder = m_dir.filePath(QStringLiteral("deep"));
        QDir().mkpath(folder);
        const QString path = folder + QStringLiteral("/SECRETFILENAME.dcm");
        TestImage().write(path);
        DcmFileFormat file;
        QVERIFY(file.loadFile(path.toUtf8().constData()).good());
        DcmDataset *ds = file.getDataset();
        DcmItem *item = nullptr;
        QVERIFY(ds->findOrCreateSequenceItem(DCM_RequestAttributesSequence, item, -2).good());
        item->putAndInsertString(DCM_RequestedProcedureID, "SECRETREQUEST");
        item->putAndInsertString(DCM_ScheduledPerformingPhysicianName, "SECRETNESTED");
        DcmItem *deeper = nullptr;
        QVERIFY(ds->findOrCreateSequenceItem(DCM_SourceImageSequence, item, -2).good());
        QVERIFY(item->findOrCreateSequenceItem(DCM_PurposeOfReferenceCodeSequence, deeper, -2).good());
        deeper->putAndInsertString(DCM_ReferencedSOPClassUID, UID_CTImageStorage);
        deeper->putAndInsertString(DCM_ReferencedSOPInstanceUID, "1.2.3.777.1");
        deeper->putAndInsertString(DcmTag(0x0009, 0x0010, EVR_LO), "ACME");
        deeper->putAndInsertString(DcmTag(0x0009, 0x1001, EVR_LO), "SECRETPRIVATE");
        ds->putAndInsertString(DCM_StationName, "SECRETSTATION");
        ds->putAndInsertString(DCM_ImageComments, "SECRETIMAGE");
        file.getMetaInfo()->putAndInsertString(DCM_SourceApplicationEntityTitle, "SECRETAE");
        QVERIFY(file.saveFile(path.toUtf8().constData(), EXS_LittleEndianExplicit).good());

        const auto records = DicomScanner::scanPaths({folder});
        const QString out = m_dir.filePath(QStringLiteral("deep-out"));
        QCOMPARE(Anonymizer().anonymize(records[0], {}, out), QString());
        QVERIFY(!contents(out).contains("SECRET"));
        QVERIFY(!contents(out).contains("1.2.3.777.1"));
        const QStringList names = QDir(out).entryList(QDir::Files);
        QCOMPARE(names, QStringList{QStringLiteral("IM-00001.dcm")});
        DcmFileFormat after;
        QVERIFY(after.loadFile((out + QLatin1Char('/') + names[0]).toUtf8().constData()).good());
        OFString value;
        // The kind of object must survive, or nothing can open the file.
        QVERIFY(after.getDataset()->findAndGetOFString(DCM_ReferencedSOPClassUID, value, 0, OFTrue).good());
        QCOMPARE(value.c_str(), UID_CTImageStorage);
        after.getDataset()->findAndGetOFString(DCM_PatientIdentityRemoved, value);
        QCOMPARE(value.c_str(), "YES");
    }

    void descriptionsLoseThePatientsName_data()
    {
        QTest::addColumn<QByteArray>("name");
        QTest::addColumn<QByteArray>("before");
        QTest::addColumn<QString>("after");
        QTest::newRow("name") << QByteArray("Miller^Ann") << QByteArray("Chest MILLER, ann 5mm") << QStringLiteral("Chest ,  5mm");
        QTest::newRow("part of a word") << QByteArray("Ches^Lun") << QByteArray("Chest Lung") << QStringLiteral("Chest Lung");
        QTest::newRow("initials") << QByteArray("Li^T") << QByteArray("T2 Li axial T") << QStringLiteral("T2 Li axial T");
        QTest::newRow("number") << QByteArray("X") << QByteArray("P4^ID77001^Gated") << QStringLiteral("P4^^Gated");
        QTest::newRow("accents") << QByteArray("M\xc3\xbcller^Zo\xc3\xab") << QByteArray("Sch\xc3\xa4" "del m\xc3\x9cller") << QStringLiteral("Schädel");
        QTest::newRow("no spaces") << QStringLiteral("王^小东").toUtf8() << QStringLiteral("王小东胸部").toUtf8() << QStringLiteral("胸部");
    }
    void descriptionsLoseThePatientsName()
    {
        QFETCH(QByteArray, name);
        QFETCH(QByteArray, before);
        QFETCH(QString, after);
        const QString folder = m_dir.filePath(QStringLiteral("described-") + QString::fromLatin1(QTest::currentDataTag()));
        QDir().mkpath(folder);
        const QString path = folder + QStringLiteral("/a.dcm");
        TestImage().write(path);
        DcmFileFormat file;
        QVERIFY(file.loadFile(path.toUtf8().constData()).good());
        file.getDataset()->putAndInsertString(DCM_SpecificCharacterSet, "ISO_IR 192");
        file.getDataset()->putAndInsertString(DCM_PatientName, name.constData());
        file.getDataset()->putAndInsertString(DCM_PatientID, "ID77001");
        file.getDataset()->putAndInsertString(DCM_SeriesDescription, before.constData());
        QVERIFY(file.saveFile(path.toUtf8().constData(), EXS_LittleEndianExplicit).good());
        const QString out = folder + QStringLiteral("/out");
        QCOMPARE(Anonymizer().anonymize(DicomScanner::scanPaths({path})[0], {}, out), QString());
        QCOMPARE(DicomScanner::scanPaths({out})[0].seriesDescription, after);
    }

    void lettersOfEveryCountry_data()
    {
        QTest::addColumn<QByteArray>("set");
        QTest::addColumn<QByteArray>("bytes");
        QTest::addColumn<QString>("name");
        // The Japanese, Korean and Chinese names are the examples in the DICOM standard.
        QTest::newRow("unnamed utf-8") << QByteArray() << QByteArray("Zo\xc3\xab") << QStringLiteral("Zoë");
        QTest::newRow("unnamed latin") << QByteArray() << QByteArray("Zo\xeb") << QStringLiteral("Zoë");
        QTest::newRow("latin 1") << QByteArray("ISO_IR 100") << QByteArray("M\xfc" "ller") << QStringLiteral("Müller");
        QTest::newRow("latin 2") << QByteArray("ISO_IR 101") << QByteArray("\xa3" "ucja") << QStringLiteral("Łucja");
        QTest::newRow("russian") << QByteArray("ISO_IR 144") << QByteArray("\xbb\xee\xda") << QStringLiteral("Люк");
        QTest::newRow("greek") << QByteArray("ISO_IR 126") << QByteArray("\xc4\xe9\xef") << QStringLiteral("Διο");
        QTest::newRow("unicode") << QByteArray("ISO_IR 192") << QStringLiteral("चेना राम").toUtf8() << QStringLiteral("चेना राम");
        QTest::newRow("chinese") << QByteArray("GB18030") << QByteArray("Wang^XiaoDong=\xcd\xf5^\xd0\xa1\xb6\xab") << QStringLiteral("Wang^XiaoDong=王^小东");
        QTest::newRow("japanese") << QByteArray("\\ISO 2022 IR 87") << QByteArray("Yamada^Tarou=\x1b$B;3ED\x1b(B^\x1b$BB@O:\x1b(B")
                                  << QStringLiteral("Yamada^Tarou=山田^太郎");
        QTest::newRow("korean") << QByteArray("\\ISO 2022 IR 149") << QByteArray("Hong^Gildong=\x1b$)C\xfb\xf3^\x1b$)C\xd1\xce\xd4\xd7")
                                << QStringLiteral("Hong^Gildong=洪^吉洞");
    }
    void lettersOfEveryCountry()
    {
        QFETCH(QByteArray, set);
        QFETCH(QByteArray, bytes);
        QFETCH(QString, name);
        const QString path = m_dir.filePath(QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral(".dcm"));
        TestImage().write(path);
        DcmFileFormat file;
        QVERIFY(file.loadFile(path.toUtf8().constData()).good());
        if (!set.isEmpty())
            file.getDataset()->putAndInsertString(DCM_SpecificCharacterSet, set.constData());
        file.getDataset()->putAndInsertString(DCM_PatientName, bytes.constData());
        QVERIFY(file.saveFile(path.toUtf8().constData(), EXS_LittleEndianExplicit).good());
        QCOMPARE(DicomScanner::scanPaths({path})[0].patientName, name);
        DicomImageReader reader;
        QVERIFY(reader.loadSeries({path}));
        QCOMPARE(reader.tagValueAt(0, 0x0010, 0x0010), name);
        // Writing the same letters elsewhere leaves both readable. A file that
        // switches between sets cannot be written to, and must stay as it was.
        if (set.startsWith('\\')) {
            QCOMPARE(DicomTagEditor::setTagInFiles({path}, DicomTagEditor::Field::StudyDescription, name).filesFailed, 1);
            QCOMPARE(DicomScanner::scanPaths({path})[0].patientName, name);
            return;
        }
        QCOMPARE(DicomTagEditor::setTagInFiles({path}, DicomTagEditor::Field::StudyDescription, name).errors, QStringList());
        QCOMPARE(DicomTagEditor::readTag(path, DicomTagEditor::Field::StudyDescription), name);
        QCOMPARE(DicomScanner::scanPaths({path})[0].patientName, name);
    }

    void lettersThatDoNotFitAreRefused()
    {
        const QString path = m_dir.filePath(QStringLiteral("narrow.dcm"));
        TestImage image;
        image.extra = {{QStringLiteral("0008,0005"), QStringLiteral("ISO_IR 100")}, {QStringLiteral("0008,1030"), QStringLiteral("Chest")}};
        image.write(path);
        QCOMPARE(DicomTagEditor::setTagInFiles({path}, DicomTagEditor::Field::StudyDescription, QStringLiteral("王")).filesFailed, 1);
        QCOMPARE(DicomTagEditor::readTag(path, DicomTagEditor::Field::StudyDescription), QStringLiteral("Chest"));
    }

    void metadataCanBeChanged()
    {
        const auto records = study(QStringLiteral("edit"));
        const QStringList files = records[0].filePaths;
        const auto result = DicomTagEditor::setTagInFiles(files, DicomTagEditor::Field::ReferringPhysician, QStringLiteral("NEW^DOCTOR"));
        QCOMPARE(result.filesOk, 3);
        QCOMPARE(result.filesFailed, 0);
        for (const QString &file : files)
            QCOMPARE(DicomTagEditor::readTag(file, DicomTagEditor::Field::ReferringPhysician), QStringLiteral("NEW^DOCTOR"));
        // The other series and the pixels are untouched.
        QCOMPARE(DicomTagEditor::readTag(records[1].filePaths[0], DicomTagEditor::Field::ReferringPhysician), QStringLiteral("SECRETDOCTOR"));
        DicomImageReader reader;
        QVERIFY(reader.loadSeries(files));
        double value = 0.0;
        QVERIFY(reader.pixelValueAt(0, 5, 5, value));
        QCOMPARE(value, 51.0);
        const auto replaced = DicomTagEditor::findReplaceInFiles(files, DicomTagEditor::Field::ReferringPhysician, QStringLiteral("DOCTOR"), QStringLiteral("NURSE"));
        QCOMPARE(replaced.filesFailed, 0);
        QCOMPARE(DicomTagEditor::readTag(files[2], DicomTagEditor::Field::ReferringPhysician), QStringLiteral("NEW^NURSE"));
    }

    void databaseRemembers()
    {
        auto records = study(QStringLiteral("db"));
        const QString path = m_dir.filePath(QStringLiteral("test.sqlite"));
        int album = -1;
        {
            DatabaseStore store(QStringLiteral("one"));
            QVERIFY(store.openAt(path));
            QVERIFY(store.saveSeries(records));
            album = store.createAlbum(QStringLiteral("Teaching"));
            QVERIFY(album >= 0);
            QVERIFY(store.addToAlbum(album, {records[0].seriesKey}));
            QVERIFY(store.setSeriesComments(records[0].seriesKey, QStringLiteral("it's \"fine\"; DROP TABLE series")));
            QVERIFY(store.setSeriesLocked({records[1].seriesKey}, true));
        }
        DatabaseStore store(QStringLiteral("two"));
        QVERIFY(store.openAt(path));
        const auto loaded = store.loadSeries();
        QCOMPARE(loaded.size(), 2);
        for (const StudyRecord &record : loaded) {
            const bool first = record.seriesKey == records[0].seriesKey;
            QCOMPARE(record.filePaths, first ? records[0].filePaths : records[1].filePaths);
            QCOMPARE(record.locked, !first);
            QCOMPARE(record.comments, first ? QStringLiteral("it's \"fine\"; DROP TABLE series") : QString());
        }
        QCOMPARE(store.albumSeriesKeys(album), QStringList{records[0].seriesKey});
        QVERIFY(store.removeSeries({records[0].seriesKey}));
        QCOMPARE(store.loadSeries().size(), 1);
        QVERIFY(store.albumSeriesKeys(album).isEmpty());
        QVERIFY(QFileInfo::exists(records[0].filePaths[0]));
    }

    void roisComeBack()
    {
        RoiStore::RoiEntry roi;
        roi.type = QStringLiteral("polygon");
        roi.points = {{1.25, 2.5}, {30, 4}, {7, 80.125}};
        roi.text = QStringLiteral("Lésion 1");
        roi.slice = 12;
        roi.groupId = 3;
        roi.closed = true;
        const QString path = m_dir.filePath(QStringLiteral("rois.json"));
        QVERIFY(RoiStore::save(path, {roi}, {{QPointF(1, 2), QPointF(3, 4), 5}}));
        QVector<RoiStore::RoiEntry> rois;
        QVector<RoiStore::Measurement> lines;
        QVERIFY(RoiStore::load(path, rois, lines));
        QCOMPARE(rois.size(), 1);
        QCOMPARE(rois[0].points, roi.points);
        QCOMPARE(rois[0].text, roi.text);
        QCOMPARE(rois[0].slice, 12);
        QVERIFY(rois[0].closed);
        QCOMPARE(lines.size(), 1);
        QCOMPARE(lines[0].end, QPointF(3, 4));
        QFile broken(path);
        QVERIFY(broken.open(QIODevice::WriteOnly));
        broken.write("{\"rois\": [");
        broken.close();
        QVERIFY(!RoiStore::load(path, rois, lines));
    }

    void exportsEveryPicture()
    {
        const auto records = study(QStringLiteral("export"));
        const QString out = m_dir.filePath(QStringLiteral("pictures"));
        BatchExporter exporter;
        QCOMPARE(exporter.exportImages(records[0], BatchExporter::ImageFormat::Png, out), QString());
        const QStringList pictures = QDir(out).entryList(QDir::Files, QDir::Name);
        QCOMPARE(pictures.size(), 3);
        QCOMPARE(QImage(QDir(out).filePath(pictures[0])).size(), QSize(16, 16));
        const QString movie = m_dir.filePath(QStringLiteral("movie.avi"));
        QCOMPARE(exporter.exportMovie(records[0], movie), QString());
        QFile file(movie);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(bytes.startsWith("RIFF") && bytes.mid(8, 4) == "AVI ");
        const QString copies = m_dir.filePath(QStringLiteral("copies"));
        QCOMPARE(exporter.exportDicomFiles(records[0], copies), QString());
        QCOMPARE(contents(copies).size(), 3 * QFileInfo(records[0].filePaths[0]).size());
        // Same file name in two folders: both are kept.
        StudyRecord twins = records[0];
        twins.filePaths = {records[0].filePaths[0], m_dir.filePath(QStringLiteral("export/other/1-1.dcm"))};
        QVERIFY(QDir().mkpath(m_dir.filePath(QStringLiteral("export/other"))) && QFile::copy(records[0].filePaths[1], twins.filePaths[1]));
        QCOMPARE(exporter.exportDicomFiles(twins, m_dir.filePath(QStringLiteral("twins"))), QString());
        QCOMPARE(QDir(m_dir.filePath(QStringLiteral("twins"))).entryList(QDir::Files).size(), 2);
    }
};

QTEST_MAIN(StoreTests)
#include "StoreTests.moc"
