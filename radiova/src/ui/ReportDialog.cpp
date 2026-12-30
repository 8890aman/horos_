#include "ReportDialog.h"

#include <gdcmByteValue.h>
#include <gdcmDataElement.h>
#include <gdcmDataSet.h>
#include <gdcmFile.h>
#include <gdcmReader.h>
#include <gdcmTag.h>
#include <gdcmUIDGenerator.h>
#include <gdcmVR.h>
#include <gdcmWriter.h>

#include <algorithm>
#include <QStandardPaths>
#include <QSaveFile>
#include <QJsonObject>
#include <QJsonDocument>
#include <QInputDialog>
#include <QHBoxLayout>
#include <QComboBox>
#include <QBuffer>
#include <QDate>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPdfWriter>
#include <QPlainTextEdit>
#include <QPrinter>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextDocument>
#include <QVBoxLayout>

namespace
{

// Writes a string element into a dataset; vr decides the padding character.
void setElement(gdcm::DataSet &ds, unsigned short group, unsigned short element,
                gdcm::VR::VRType vr, const QByteArray &value)
{
    gdcm::DataElement de(gdcm::Tag(group, element));
    de.SetVR(vr);
    QByteArray padded = value;
    const char pad = (vr == gdcm::VR::UI || vr == gdcm::VR::OB) ? '\0' : ' ';
    if (padded.size() % 2 != 0)
        padded.append(pad);
    de.SetByteValue(padded.constData(), static_cast<gdcm::VL>(padded.size()));
    ds.Replace(de);
}

QString readTag(const gdcm::DataSet &ds, unsigned short group, unsigned short element)
{
    const gdcm::Tag tag(group, element);
    if (!ds.FindDataElement(tag))
        return {};
    const gdcm::ByteValue *bv = ds.GetDataElement(tag).GetByteValue();
    if (!bv || !bv->GetPointer() || bv->GetLength() == 0)
        return {};
    QByteArray bytes(bv->GetPointer(), static_cast<int>(bv->GetLength()));
    while (bytes.endsWith('\0') || bytes.endsWith(' '))
        bytes.chop(1);
    return QString::fromLatin1(bytes).trimmed();
}

QByteArray latin(const QString &s) { return s.toLatin1(); }

QString templatesPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("report-templates.json"));
}

QJsonObject readTemplates()
{
    QFile file(templatesPath());
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

bool writeTemplates(const QJsonObject &templates)
{
    QDir().mkpath(QFileInfo(templatesPath()).absolutePath());
    QSaveFile file(templatesPath());
    return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(templates).toJson()) > 0 && file.commit();
}

} // namespace

ReportDialog::ReportDialog(const StudyRecord &record, QWidget *parent)
    : QDialog(parent)
    , m_record(record)
{
    setWindowTitle(QStringLiteral("Report — Radiova"));
    setModal(true);
    setMinimumSize(600, 640);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);

    // --- Auto-filled patient/study header -----------------------------------
    layout->addWidget(new QLabel(
        QStringLiteral("<b>%1</b> (ID %2, born %3)<br>%4 — %5 · %6<br>"
                       "<span style='color:#555555;'>Acc: %7 · Ref: %8</span>")
            .arg(record.displayPatient().toHtmlEscaped(),
                 record.patientId.toHtmlEscaped(),
                 record.displayBirthDate().toHtmlEscaped(),
                 record.displayStudy().toHtmlEscaped(),
                 record.displayDate().toHtmlEscaped(),
                 record.modality.toHtmlEscaped(),
                 record.accessionNumber.toHtmlEscaped(),
                 record.referringPhysician.toHtmlEscaped()),
        this));

    auto *templateRow = new QHBoxLayout;
    m_templateCombo = new QComboBox(this);
    auto *saveTemplateButton = new QPushButton(QStringLiteral("Save as template..."), this);
    auto *deleteTemplateButton = new QPushButton(QStringLiteral("Delete template"), this);
    templateRow->addWidget(m_templateCombo, 1);
    templateRow->addWidget(saveTemplateButton);
    templateRow->addWidget(deleteTemplateButton);
    connect(m_templateCombo, &QComboBox::activated, this, &ReportDialog::applyTemplate);
    connect(saveTemplateButton, &QPushButton::clicked, this, &ReportDialog::saveTemplate);
    connect(deleteTemplateButton, &QPushButton::clicked, this, &ReportDialog::deleteTemplate);

    auto *titleForm = new QFormLayout();
    titleForm->addRow(QStringLiteral("Template:"), templateRow);
    m_titleEdit = new QLineEdit(QStringLiteral("Radiology Report"), this);
    m_physicianEdit = new QLineEdit(this);
    m_physicianEdit->setPlaceholderText(QStringLiteral("Reporting physician"));
    titleForm->addRow(QStringLiteral("Title:"), m_titleEdit);
    titleForm->addRow(QStringLiteral("Physician:"), m_physicianEdit);
    layout->addLayout(titleForm);

    // --- Report sections -----------------------------------------------------
    auto makeSection = [this, layout](const QString &label, QPlainTextEdit **edit, const QString &preset) {
        layout->addWidget(new QLabel(label, this));
        *edit = new QPlainTextEdit(this);
        (*edit)->setPlaceholderText(label);
        (*edit)->setMaximumHeight(90);
        if (!preset.isEmpty())
            (*edit)->setPlainText(preset);
        layout->addWidget(*edit);
    };
    makeSection(QStringLiteral("Exam:"), &m_examEdit,
        QStringLiteral("%1 %2 — %3").arg(record.modality, record.displayStudy(), record.displayDate()));
    makeSection(QStringLiteral("Technique:"), &m_techniqueEdit, {});
    makeSection(QStringLiteral("Findings:"), &m_findingsEdit, {});
    makeSection(QStringLiteral("Impression:"), &m_impressionEdit, {});

    m_statusLabel = new QLabel(this);
    m_statusLabel->setStyleSheet(QStringLiteral("color: #555555; font-size: 10px;"));
    layout->addWidget(m_statusLabel);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    auto *htmlButton = new QPushButton(QStringLiteral("Save HTML"), this);
    auto *pdfButton = new QPushButton(QStringLiteral("Export PDF"), this);
    auto *dicomButton = new QPushButton(QStringLiteral("Convert to DICOM PDF"), this);
    buttons->addButton(htmlButton, QDialogButtonBox::ActionRole);
    buttons->addButton(pdfButton, QDialogButtonBox::ActionRole);
    buttons->addButton(dicomButton, QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);

    connect(htmlButton, &QPushButton::clicked, this, &ReportDialog::saveHtml);
    connect(pdfButton, &QPushButton::clicked, this, &ReportDialog::exportPdf);
    connect(dicomButton, &QPushButton::clicked, this, &ReportDialog::convertToDicomPdf);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    reloadTemplates();
}

void ReportDialog::reloadTemplates(const QString &select)
{
    m_templateCombo->clear();
    m_templateCombo->addItem(QStringLiteral("None"));
    m_templateCombo->addItems(readTemplates().keys());
    m_templateCombo->setCurrentIndex(std::max(0, m_templateCombo->findText(select)));
}

void ReportDialog::applyTemplate(int index)
{
    if (index <= 0)
        return;
    const bool written = !m_techniqueEdit->toPlainText().trimmed().isEmpty() || !m_findingsEdit->toPlainText().trimmed().isEmpty()
        || !m_impressionEdit->toPlainText().trimmed().isEmpty();
    if (written && QMessageBox::question(this, windowTitle(), QStringLiteral("Replace the text already in this report?")) != QMessageBox::Yes) {
        m_templateCombo->setCurrentIndex(0);
        return;
    }
    const QJsonObject one = readTemplates().value(m_templateCombo->itemText(index)).toObject();
    m_titleEdit->setText(one.value(QStringLiteral("title")).toString());
    m_techniqueEdit->setPlainText(one.value(QStringLiteral("technique")).toString());
    m_findingsEdit->setPlainText(one.value(QStringLiteral("findings")).toString());
    m_impressionEdit->setPlainText(one.value(QStringLiteral("impression")).toString());
}

// The exam line names the patient's study, so it is never part of a template.
void ReportDialog::saveTemplate()
{
    const QString current = m_templateCombo->currentIndex() > 0 ? m_templateCombo->currentText() : QString();
    const QString name = QInputDialog::getText(this, QStringLiteral("Save template"),
                                               QStringLiteral("Template name (remove any patient details from the text first):"),
                                               QLineEdit::Normal, current).trimmed();
    if (name.isEmpty())
        return;
    QJsonObject all = readTemplates();
    all.insert(name, QJsonObject{{QStringLiteral("title"), m_titleEdit->text()},
                                 {QStringLiteral("technique"), m_techniqueEdit->toPlainText()},
                                 {QStringLiteral("findings"), m_findingsEdit->toPlainText()},
                                 {QStringLiteral("impression"), m_impressionEdit->toPlainText()}});
    if (!writeTemplates(all))
        QMessageBox::warning(this, windowTitle(), QStringLiteral("The template could not be saved."));
    reloadTemplates(name);
}

void ReportDialog::deleteTemplate()
{
    if (m_templateCombo->currentIndex() <= 0)
        return;
    const QString name = m_templateCombo->currentText();
    if (QMessageBox::question(this, windowTitle(), QStringLiteral("Delete the template \"%1\"?").arg(name)) != QMessageBox::Yes)
        return;
    QJsonObject all = readTemplates();
    all.remove(name);
    writeTemplates(all);
    reloadTemplates();
}

QString ReportDialog::defaultDirectory() const
{
    if (!m_record.filePaths.isEmpty())
        return QFileInfo(m_record.filePaths.first()).absolutePath();
    return QDir::homePath();
}

QString ReportDialog::reportBaseName() const
{
    QString name = m_record.displayPatient();
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9]+")), QStringLiteral("_"));
    if (name.isEmpty())
        name = QStringLiteral("report");
    return QStringLiteral("%1_report_%2")
        .arg(name, QDate::currentDate().toString(QStringLiteral("yyyyMMdd")));
}

QString ReportDialog::reportHtml() const
{
    auto section = [](const QString &title, const QString &body) {
        return QStringLiteral("<h3>%1</h3><p>%2</p>")
            .arg(title.toHtmlEscaped(), body.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
    };
    return QStringLiteral(
        "<html><head><meta charset='utf-8'><title>%1</title></head><body>"
        "<h2>%1</h2>"
        "<table border='0'>"
        "<tr><td><b>Patient:</b></td><td>%2 (ID %3, born %4)</td></tr>"
        "<tr><td><b>Study:</b></td><td>%5 — %6 · %7</td></tr>"
        "<tr><td><b>Accession:</b></td><td>%8</td></tr>"
        "<tr><td><b>Referring:</b></td><td>%9</td></tr>"
        "</table><hr>"
        "%10%11%12%13"
        "<hr><p><i>%14 — generated by Radiova on %15</i></p>"
        "</body></html>")
        .arg(m_titleEdit->text().toHtmlEscaped())
        .arg(m_record.displayPatient().toHtmlEscaped(),
             m_record.patientId.toHtmlEscaped(),
             m_record.displayBirthDate().toHtmlEscaped(),
             m_record.displayStudy().toHtmlEscaped(),
             m_record.displayDate().toHtmlEscaped(),
             m_record.modality.toHtmlEscaped(),
             m_record.accessionNumber.toHtmlEscaped(),
             m_record.referringPhysician.toHtmlEscaped())
        .arg(section(QStringLiteral("Exam"), m_examEdit->toPlainText()),
             section(QStringLiteral("Technique"), m_techniqueEdit->toPlainText()),
             section(QStringLiteral("Findings"), m_findingsEdit->toPlainText()),
             section(QStringLiteral("Impression"), m_impressionEdit->toPlainText()))
        .arg(m_physicianEdit->text().toHtmlEscaped(),
             QDateTime::currentDateTime().toString(Qt::ISODate));
}

QByteArray ReportDialog::renderPdfBytes() const
{
    QTextDocument doc;
    doc.setHtml(reportHtml());
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);

    // QPdfWriter renders straight into the buffer — no temp file needed.
    QPdfWriter writer(&buffer);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setPageMargins(QMarginsF(20, 20, 20, 20));
    doc.print(&writer);
    return bytes;
}

void ReportDialog::saveHtml()
{
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save report as HTML"),
        defaultDirectory() + QLatin1Char('/') + reportBaseName() + QStringLiteral(".html"),
        QStringLiteral("HTML files (*.html)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, QStringLiteral("Save failed"),
            QStringLiteral("Could not write %1").arg(path));
        return;
    }
    file.write(reportHtml().toUtf8());
    file.close();
    m_lastSavedPath = path;
    m_statusLabel->setText(QStringLiteral("Saved %1").arg(path));
}

void ReportDialog::exportPdf()
{
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export report as PDF"),
        defaultDirectory() + QLatin1Char('/') + reportBaseName() + QStringLiteral(".pdf"),
        QStringLiteral("PDF files (*.pdf)"));
    if (path.isEmpty())
        return;

    QTextDocument doc;
    doc.setHtml(reportHtml());
    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(path);
    doc.print(&printer);

    m_lastSavedPath = path;
    m_statusLabel->setText(QStringLiteral("Saved %1").arg(path));
}

QString ReportDialog::writeDicomPdf(const QByteArray &pdf, const QString &destPath) const
{
    // Build a minimal Encapsulated PDF Storage (1.2.840.10008.5.1.4.1.1.104.1)
    // dataset, copying patient/study context from the study's first file.
    gdcm::Reader reader;
    const gdcm::DataSet *src = nullptr;
    if (!m_record.filePaths.isEmpty()) {
        reader.SetFileName(m_record.filePaths.first().toUtf8().constData());
        if (reader.Read())
            src = &reader.GetFile().GetDataSet();
    }
    auto copyTag = [src](unsigned short g, unsigned short e, const QString &fallback) -> QByteArray {
        const QString v = src ? readTag(*src, g, e) : QString();
        return latin(v.isEmpty() ? fallback : v);
    };

    gdcm::UIDGenerator uidGen;
    const QByteArray sopUid = uidGen.Generate();
    const QByteArray seriesUid = uidGen.Generate();
    const QByteArray now = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddhhmmss")).toLatin1();

    gdcm::File file;
    gdcm::DataSet &ds = file.GetDataSet();
    setElement(ds, 0x0008, 0x0005, gdcm::VR::CS, "ISO_IR 100");                 // Specific Character Set
    setElement(ds, 0x0008, 0x0016, gdcm::VR::UI, "1.2.840.10008.5.1.4.1.1.104.1"); // SOP Class UID
    setElement(ds, 0x0008, 0x0018, gdcm::VR::UI, sopUid);                      // SOP Instance UID
    setElement(ds, 0x0008, 0x0020, gdcm::VR::DA, copyTag(0x0008, 0x0020, latin(m_record.studyDate)));
    setElement(ds, 0x0008, 0x0023, gdcm::VR::DA, now.left(8));                 // Content Date
    setElement(ds, 0x0008, 0x0030, gdcm::VR::TM, copyTag(0x0008, 0x0030, {}));
    setElement(ds, 0x0008, 0x0033, gdcm::VR::TM, now.mid(8));                  // Content Time
    setElement(ds, 0x0008, 0x0050, gdcm::VR::SH, copyTag(0x0008, 0x0050, latin(m_record.accessionNumber)));
    setElement(ds, 0x0008, 0x0060, gdcm::VR::CS, "DOC");                       // Modality
    setElement(ds, 0x0008, 0x0064, gdcm::VR::CS, "WSD");                       // Conversion Type
    setElement(ds, 0x0008, 0x0070, gdcm::VR::LO, "RADIOVA");                   // Manufacturer
    setElement(ds, 0x0008, 0x0090, gdcm::VR::PN, copyTag(0x0008, 0x0090, latin(m_record.referringPhysician)));
    setElement(ds, 0x0008, 0x1030, gdcm::VR::LO, copyTag(0x0008, 0x1030, latin(m_record.studyDescription)));
    setElement(ds, 0x0008, 0x103e, gdcm::VR::LO, latin(m_titleEdit->text()));
    setElement(ds, 0x0010, 0x0010, gdcm::VR::PN, copyTag(0x0010, 0x0010, latin(m_record.patientName)));
    setElement(ds, 0x0010, 0x0020, gdcm::VR::LO, copyTag(0x0010, 0x0020, latin(m_record.patientId)));
    setElement(ds, 0x0010, 0x0030, gdcm::VR::DA, copyTag(0x0010, 0x0030, latin(m_record.patientBirthDate)));
    setElement(ds, 0x0010, 0x0040, gdcm::VR::CS, copyTag(0x0010, 0x0040, {}));
    setElement(ds, 0x0020, 0x000d, gdcm::VR::UI, copyTag(0x0020, 0x000d, latin(m_record.studyInstanceUid)));
    setElement(ds, 0x0020, 0x000e, gdcm::VR::UI, seriesUid);                   // new Series for reports
    setElement(ds, 0x0020, 0x0010, gdcm::VR::SH, copyTag(0x0020, 0x0010, latin(m_record.studyId)));
    setElement(ds, 0x0020, 0x0011, gdcm::VR::IS, "990");                       // Series Number
    setElement(ds, 0x0020, 0x0013, gdcm::VR::IS, "1");                         // Instance Number
    setElement(ds, 0x0028, 0x0301, gdcm::VR::CS, "YES");                       // Burned In Annotation
    setElement(ds, 0x0042, 0x0010, gdcm::VR::ST, latin(m_titleEdit->text()));  // Document Title
    setElement(ds, 0x0042, 0x0012, gdcm::VR::LO, "application/pdf");           // MIME type

    // Encapsulated Document (0042,0011) — OB bulk data.
    gdcm::DataElement doc(gdcm::Tag(0x0042, 0x0011));
    doc.SetVR(gdcm::VR::OB);
    QByteArray padded = pdf;
    if (padded.size() % 2 != 0)
        padded.append('\0');
    doc.SetByteValue(padded.constData(), static_cast<gdcm::VL>(padded.size()));
    ds.Replace(doc);

    // File meta information.
    gdcm::DataSet &meta = file.GetHeader();
    setElement(meta, 0x0002, 0x0002, gdcm::VR::UI, "1.2.840.10008.5.1.4.1.1.104.1");
    setElement(meta, 0x0002, 0x0003, gdcm::VR::UI, sopUid);
    setElement(meta, 0x0002, 0x0010, gdcm::VR::UI, "1.2.840.10008.1.2.1");      // Explicit VR LE
    setElement(meta, 0x0002, 0x0012, gdcm::VR::UI, "1.2.826.0.1.3680043.9.7433.1.1");
    setElement(meta, 0x0002, 0x0013, gdcm::VR::SH, "RADIOVA_010");
    file.GetHeader().SetDataSetTransferSyntax(gdcm::TransferSyntax::ExplicitVRLittleEndian);

    gdcm::Writer writer;
    writer.SetFileName(destPath.toUtf8().constData());
    writer.SetFile(file);
    if (!writer.Write())
        return QStringLiteral("GDCM could not write %1").arg(destPath);
    return {};
}

void ReportDialog::convertToDicomPdf()
{
    const QByteArray pdf = renderPdfBytes();
    if (pdf.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("PDF"), QStringLiteral("Could not render PDF bytes."));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save encapsulated DICOM PDF"),
        defaultDirectory() + QLatin1Char('/') + reportBaseName() + QStringLiteral(".dcm"),
        QStringLiteral("DICOM files (*.dcm)"));
    if (path.isEmpty())
        return;

    const QString error = writeDicomPdf(pdf, path);
    if (!error.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("DICOM PDF failed"), error);
        return;
    }
    m_lastSavedPath = path;
    m_statusLabel->setText(QStringLiteral("Saved %1").arg(path));
    QMessageBox::information(this, QStringLiteral("DICOM PDF"),
        QStringLiteral("Encapsulated PDF written to:\n%1").arg(path));
}
