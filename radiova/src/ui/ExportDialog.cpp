#include "ExportDialog.h"

#include "../net/ActivityCenter.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

ExportDialog::ExportDialog(const QVector<StudyRecord> &records, QWidget *parent)
    : QDialog(parent)
    , m_records(records)
{
    setWindowTitle(QStringLiteral("Export — Radiova"));
    setModal(true);
    setMinimumWidth(560);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);

    // --- Records ------------------------------------------------------------
    layout->addWidget(new QLabel(QStringLiteral("Series to export:"), this));
    m_recordList = new QListWidget(this);
    for (const StudyRecord &record : m_records) {
        auto *item = new QListWidgetItem(
            QStringLiteral("%1 — %2 — %3 (%4 images)")
                .arg(record.displayPatient(), record.displayDate(),
                     record.displaySeries())
                .arg(record.imageCount()),
            m_recordList);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
    }
    m_recordList->setMaximumHeight(140);
    layout->addWidget(m_recordList);

    // --- Format -------------------------------------------------------------
    auto *formatRow = new QHBoxLayout();
    formatRow->addWidget(new QLabel(QStringLiteral("Format:"), this));
    m_formatCombo = new QComboBox(this);
    m_formatCombo->addItem(QStringLiteral("JPEG images"), static_cast<int>(Format::JpegImages));
    m_formatCombo->addItem(QStringLiteral("TIFF images"), static_cast<int>(Format::TiffImages));
    m_formatCombo->addItem(QStringLiteral("PNG images"), static_cast<int>(Format::PngImages));
    m_formatCombo->addItem(QStringLiteral("DICOM files (copy)"), static_cast<int>(Format::DicomCopy));
    m_formatCombo->addItem(QStringLiteral("DICOM files (anonymized)"), static_cast<int>(Format::DicomAnonymized));
    m_formatCombo->addItem(QStringLiteral("Movie (MJPEG AVI)"), static_cast<int>(Format::MovieAvi));
    m_formatCombo->addItem(QStringLiteral("CSV index of selection"), static_cast<int>(Format::CsvList));
    formatRow->addWidget(m_formatCombo, 1);
    formatRow->addWidget(new QLabel(QStringLiteral("FPS:"), this));
    m_fpsSpin = new QSpinBox(this);
    m_fpsSpin->setRange(1, 60);
    m_fpsSpin->setValue(10);
    formatRow->addWidget(m_fpsSpin);
    layout->addLayout(formatRow);

    // --- Anonymization options ----------------------------------------------
    m_anonBox = new QGroupBox(QStringLiteral("Anonymization"), this);
    auto *anonForm = new QFormLayout(m_anonBox);
    auto *boxRow = new QHBoxLayout();
    m_keepDates = new QCheckBox(QStringLiteral("Keep dates"), m_anonBox);
    m_keepUIDs = new QCheckBox(QStringLiteral("Keep UIDs"), m_anonBox);
    m_removePrivate = new QCheckBox(QStringLiteral("Remove private tags"), m_anonBox);
    m_removePrivate->setChecked(true);
    boxRow->addWidget(m_keepDates);
    boxRow->addWidget(m_keepUIDs);
    boxRow->addWidget(m_removePrivate);
    boxRow->addStretch(1);
    anonForm->addRow(boxRow);
    m_nameEdit = new QLineEdit(QStringLiteral("ANONYMOUS"), m_anonBox);
    m_idEdit = new QLineEdit(QStringLiteral("ANON"), m_anonBox);
    anonForm->addRow(QStringLiteral("Patient name:"), m_nameEdit);
    anonForm->addRow(QStringLiteral("Patient ID:"), m_idEdit);
    layout->addWidget(m_anonBox);

    // --- Destination --------------------------------------------------------
    auto *destRow = new QHBoxLayout();
    m_destEdit = new QLineEdit(this);
    m_destEdit->setPlaceholderText(QStringLiteral("Destination"));
    auto *browseButton = new QPushButton(QStringLiteral("Browse…"), this);
    destRow->addWidget(m_destEdit);
    destRow->addWidget(browseButton);
    layout->addLayout(destRow);

    m_progress = new QProgressBar(this);
    m_progress->setValue(0);
    layout->addWidget(m_progress);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setStyleSheet(QStringLiteral("color: #555555; font-size: 10px;"));
    layout->addWidget(m_statusLabel);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_runButton = new QPushButton(QStringLiteral("Export"), this);
    m_runButton->setDefault(true);
    buttons->addButton(m_runButton, QDialogButtonBox::AcceptRole);
    layout->addWidget(buttons);

    connect(browseButton, &QPushButton::clicked, this, &ExportDialog::chooseDestination);
    connect(m_formatCombo, &QComboBox::currentIndexChanged, this, &ExportDialog::updateUiForFormat);
    connect(m_destEdit, &QLineEdit::textChanged, this, &ExportDialog::updateUiForFormat);
    connect(m_runButton, &QPushButton::clicked, this, &ExportDialog::runExport);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    updateUiForFormat();
}

ExportDialog::Format ExportDialog::currentFormat() const
{
    return static_cast<Format>(m_formatCombo->currentData().toInt());
}

Anonymizer::Options ExportDialog::anonymizeOptions() const
{
    Anonymizer::Options options;
    options.keepDates = m_keepDates->isChecked();
    options.keepUIDs = m_keepUIDs->isChecked();
    options.removePrivateTags = m_removePrivate->isChecked();
    options.patientName = m_nameEdit->text().trimmed();
    options.patientId = m_idEdit->text().trimmed();
    return options;
}

QString ExportDialog::suggestedFileName() const
{
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss"));
    switch (currentFormat()) {
    case Format::MovieAvi: return QStringLiteral("radiova-%1.avi").arg(stamp);
    case Format::CsvList:  return QStringLiteral("radiova-index-%1.csv").arg(stamp);
    default:               return QStringLiteral("radiova-export-%1").arg(stamp);
    }
}

void ExportDialog::updateUiForFormat()
{
    const Format format = currentFormat();
    const bool fileTarget = (format == Format::MovieAvi || format == Format::CsvList);
    m_anonBox->setVisible(format == Format::DicomAnonymized);
    m_fpsSpin->setVisible(format == Format::MovieAvi);
    m_recordList->setEnabled(format != Format::CsvList);
    m_runButton->setEnabled(!m_destEdit->text().trimmed().isEmpty());
    adjustSize();
}

void ExportDialog::chooseDestination()
{
    const Format format = currentFormat();
    if (format == Format::MovieAvi || format == Format::CsvList) {
        const QString filter = format == Format::MovieAvi
            ? QStringLiteral("AVI movies (*.avi)") : QStringLiteral("CSV files (*.csv)");
        const QString path = QFileDialog::getSaveFileName(
            this, QStringLiteral("Export destination"), suggestedFileName(), filter);
        if (!path.isEmpty())
            m_destEdit->setText(path);
    } else {
        const QString dir = QFileDialog::getExistingDirectory(
            this, QStringLiteral("Export destination folder"), m_destEdit->text());
        if (!dir.isEmpty())
            m_destEdit->setText(dir);
    }
}

void ExportDialog::exportRecord(const StudyRecord &record, int index, QStringList &problems)
{
    const QString dest = m_destEdit->text().trimmed();
    BatchExporter exporter(this);

    switch (currentFormat()) {
    case Format::JpegImages:
    case Format::TiffImages:
    case Format::PngImages: {
        const BatchExporter::ImageFormat f =
            currentFormat() == Format::JpegImages ? BatchExporter::ImageFormat::Jpeg
            : currentFormat() == Format::TiffImages ? BatchExporter::ImageFormat::Tiff
            : BatchExporter::ImageFormat::Png;
        const QString sub = m_records.size() > 1
            ? QStringLiteral("%1/series%2").arg(dest).arg(index, 2, 10, QLatin1Char('0'))
            : dest;
        const QString error = exporter.exportImages(record, f, sub,
            [this](int done, int total, const QString &) {
                m_progress->setMaximum(total);
                m_progress->setValue(done);
                QApplication::processEvents();
            });
        if (!error.isEmpty())
            problems << error;
        break;
    }
    case Format::DicomCopy:
    case Format::DicomAnonymized: {
        const QString sub = m_records.size() > 1
            ? QStringLiteral("%1/series%2").arg(dest).arg(index, 2, 10, QLatin1Char('0'))
            : dest;
        const QString error = exporter.exportDicomFiles(
            record, sub, currentFormat() == Format::DicomAnonymized, anonymizeOptions(),
            [this](int done, int total, const QString &) {
                m_progress->setMaximum(total);
                m_progress->setValue(done);
                QApplication::processEvents();
            });
        if (!error.isEmpty())
            problems << error;
        break;
    }
    case Format::MovieAvi: {
        // Single output file: only the first selected series is rendered.
        const QString error = exporter.exportMovie(record, dest, m_fpsSpin->value(),
            [this](int done, int total, const QString &) {
                m_progress->setMaximum(total);
                m_progress->setValue(done);
                QApplication::processEvents();
            });
        if (!error.isEmpty())
            problems << error;
        break;
    }
    case Format::CsvList:
        break; // handled in runExport()
    }
}

void ExportDialog::runExport()
{
    const QString dest = m_destEdit->text().trimmed();
    if (dest.isEmpty())
        return;

    QVector<StudyRecord> selected;
    for (int i = 0; i < m_recordList->count(); ++i) {
        if (m_recordList->item(i)->checkState() == Qt::Checked)
            selected << m_records.at(i);
    }
    if (selected.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Export"),
            QStringLiteral("No series selected."));
        return;
    }

    m_runButton->setEnabled(false);
    m_progress->setValue(0);
    const QString exportActivity = ActivityCenter::instance().begin(QStringLiteral("Exporting..."));
    ActivityCenter::instance().setProgress(exportActivity, 0, selected.size());
    QStringList problems;

    if (currentFormat() == Format::CsvList) {
        const QString error = BatchExporter::exportCsv(selected, dest);
        if (!error.isEmpty())
            problems << error;
        m_progress->setMaximum(1);
        m_progress->setValue(1);
    } else if (currentFormat() == Format::MovieAvi) {
        exportRecord(selected.first(), 1, problems);
    } else {
        int index = 0;
        for (const StudyRecord &record : selected) {
            exportRecord(record, ++index, problems);
            ActivityCenter::instance().setProgress(exportActivity, index, selected.size());
        }
    }
    ActivityCenter::instance().end(exportActivity);

    m_runButton->setEnabled(true);
    m_statusLabel->setText(QStringLiteral("Done — %1").arg(dest));
    if (problems.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Export complete"),
            QStringLiteral("Exported to:\n%1").arg(dest));
        accept();
    } else {
        QMessageBox::warning(this, QStringLiteral("Export finished with warnings"),
            problems.join(QStringLiteral("\n\n")));
    }
}
