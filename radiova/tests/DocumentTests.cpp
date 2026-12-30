#include "TestDicom.h"

#include "core/DicomDocument.h"
#include "core/DicomScanner.h"

#include <dcmtk/dcmsr/dsrdoc.h>

#include <QTemporaryDir>
#include <QtTest>

class DocumentTests : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;

    static void identify(DcmDataset *ds, const char *modality)
    {
        ds->putAndInsertString(DCM_StudyInstanceUID, "1.2.826.0.1.3680043.9.7777.5");
        ds->putAndInsertString(DCM_SeriesInstanceUID, "1.2.826.0.1.3680043.9.7777.5.1");
        ds->putAndInsertString(DCM_SOPInstanceUID, "1.2.826.0.1.3680043.9.7777.5.1.1");
        ds->putAndInsertString(DCM_Modality, modality);
        ds->putAndInsertString(DCM_PatientName, "TEST^REPORT");
        ds->putAndInsertString(DCM_PatientID, "T-5");
    }

    // A report as another system would write it: nested findings, a
    // measurement, an accent, and characters that mean something in HTML.
    QString report()
    {
        DSRDocument document(DSRTypes::DT_EnhancedSR);
        DSRDocumentTree &tree = document.getTree();
        const auto title = [&tree](const char *code, const char *meaning) {
            tree.getCurrentContentItem().setConceptName(DSRCodedEntryValue(code, "DCM", meaning));
        };
        tree.addContentItem(DSRTypes::RT_isRoot, DSRTypes::VT_Container);
        title("18748-4", "Imaging Report");
        tree.addContentItem(DSRTypes::RT_contains, DSRTypes::VT_Container, DSRTypes::AM_belowCurrent);
        title("121070", "Findings");
        tree.addContentItem(DSRTypes::RT_contains, DSRTypes::VT_Text, DSRTypes::AM_belowCurrent);
        title("121071", "Finding");
        tree.getCurrentContentItem().setStringValue("L\xc3\xa9sion <b>5</b> & clear");
        tree.addContentItem(DSRTypes::RT_contains, DSRTypes::VT_Num, DSRTypes::AM_afterCurrent);
        title("121206", "Distance");
        tree.getCurrentContentItem().setNumericValue(DSRNumericMeasurementValue("12.5", DSRCodedEntryValue("mm", "UCUM", "millimeter")));
        document.setSpecificCharacterSetType(DSRTypes::CS_UTF8);
        DcmFileFormat file;
        if (document.write(*file.getDataset()).bad())
            return {};
        identify(file.getDataset(), "SR");
        const QString path = m_dir.filePath(QStringLiteral("report.dcm"));
        return file.saveFile(path.toUtf8().constData(), EXS_LittleEndianExplicit).good() ? path : QString();
    }

private slots:
    void structuredReportIsReadable()
    {
        const QString path = report();
        QVERIFY(!path.isEmpty());
        QVERIFY(DicomDocument::kindOf(path) == DicomDocument::Kind::StructuredReport);
        QString error;
        const QString html = DicomDocument::reportHtml(path, &error);
        QCOMPARE(error, QString());
        for (const QString &part : {QStringLiteral("Imaging Report"), QStringLiteral("Findings"), QStringLiteral("12.5"), QStringLiteral("mm")})
            QVERIFY2(html.contains(part), qPrintable(part));
        QVERIFY(html.contains(QStringLiteral("L\u00e9sion")) || html.contains(QStringLiteral("L&#233;sion")));
        QVERIFY(!html.contains(QStringLiteral("<b>5</b>"))); // text stays text
        QVERIFY(!html.contains(QStringLiteral("href=\"http")));
    }

    void pdfComesOutUnchanged()
    {
        const QByteArray pdf = "%PDF-1.4 made up for a test\n%%EOF ";
        DcmFileFormat file;
        file.getDataset()->putAndInsertString(DCM_SOPClassUID, UID_EncapsulatedPDFStorage);
        identify(file.getDataset(), "DOC");
        file.getDataset()->putAndInsertUint8Array(DCM_EncapsulatedDocument, reinterpret_cast<const Uint8 *>(pdf.constData()), pdf.size());
        const QString path = m_dir.filePath(QStringLiteral("pdf.dcm"));
        QVERIFY(file.saveFile(path.toUtf8().constData(), EXS_LittleEndianExplicit).good());
        QVERIFY(DicomDocument::kindOf(path) == DicomDocument::Kind::Pdf);
        QVERIFY(DicomDocument::pdf(path).startsWith(pdf.trimmed()));
        StudyRecord record;
        QVERIFY(DicomScanner::readMetadata(path, record));
        QCOMPARE(record.rows, 0);
    }

    void reportsAreImportedAndImagesAreNot()
    {
        StudyRecord record;
        QVERIFY(DicomScanner::readMetadata(report(), record));
        QCOMPARE(record.modality, QStringLiteral("SR"));
        QCOMPARE(record.rows, 0);
        TestImage image;
        const QString path = m_dir.filePath(QStringLiteral("image.dcm"));
        QVERIFY(image.write(path));
        QVERIFY(DicomDocument::kindOf(path) == DicomDocument::Kind::None);
        QString error;
        QVERIFY(DicomDocument::pdf(path, &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }
};

QTEST_GUILESS_MAIN(DocumentTests)
#include "DocumentTests.moc"
