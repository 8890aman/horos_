#include "AnonymizeDialog.h"

#include "../net/ActivityCenter.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

AnonymizeDialog::AnonymizeDialog(const QVector<StudyRecord> &records, QWidget *parent)
    : QDialog(parent)
    , m_records(records)
{
    setWindowTitle(QStringLiteral("Anonymize — Radiova"));
    setModal(true);
    setMinimumSize(560, 560);

    int fileCount = 0;
    for (const StudyRecord &record : m_records)
        fileCount += record.filePaths.size();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);

    const StudyRecord &first = m_records.first();
    layout->addWidget(new QLabel(
        QStringLiteral("<b>%1</b><br>%2<br><span style='color:#555555;'>%3 series · %4 files — originals are never modified</span>")
            .arg(first.displayPatient().toHtmlEscaped(), first.displayStudy().toHtmlEscaped())
            .arg(m_records.size())
            .arg(fileCount),
        this));

    // --- Replacement values -------------------------------------------------
    auto *valueBox = new QGroupBox(QStringLiteral("Replacement values"), this);
    auto *form = new QFormLayout(valueBox);
    m_nameEdit = new QLineEdit(QStringLiteral("ANONYMOUS"), valueBox);
    m_idEdit = new QLineEdit(QStringLiteral("ANON"), valueBox);
    m_accessionEdit = new QLineEdit(valueBox);
    m_birthEdit = new QLineEdit(valueBox);
    m_birthEdit->setPlaceholderText(QStringLiteral("empty = removed"));
    m_institutionEdit = new QLineEdit(valueBox);
    m_institutionEdit->setPlaceholderText(QStringLiteral("empty = removed"));
    form->addRow(QStringLiteral("Patient name:"), m_nameEdit);
    form->addRow(QStringLiteral("Patient ID:"), m_idEdit);
    form->addRow(QStringLiteral("Accession #:"), m_accessionEdit);
    form->addRow(QStringLiteral("Birth date:"), m_birthEdit);
    form->addRow(QStringLiteral("Institution:"), m_institutionEdit);
    layout->addWidget(valueBox);

    // --- Options ------------------------------------------------------------
    auto *optionsRow = new QHBoxLayout();
    m_keepDates = new QCheckBox(QStringLiteral("Keep dates && times"), this);
    m_keepUIDs = new QCheckBox(QStringLiteral("Keep original UIDs"), this);
    m_removePrivate = new QCheckBox(QStringLiteral("Remove private tags"), this);
    m_removePrivate->setChecked(true);
    optionsRow->addWidget(m_keepDates);
    optionsRow->addWidget(m_keepUIDs);
    optionsRow->addWidget(m_removePrivate);
    optionsRow->addStretch(1);
    layout->addLayout(optionsRow);

    // --- Preview ------------------------------------------------------------
    layout->addWidget(new QLabel(QStringLiteral("Preview (first file of first series):"), this));
    m_preview = new QTableWidget(0, 3, this);
    m_preview->setHorizontalHeaderLabels(
        { QStringLiteral("Tag"), QStringLiteral("Before"), QStringLiteral("After") });
    m_preview->horizontalHeader()->setStretchLastSection(true);
    m_preview->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_preview->verticalHeader()->setVisible(false);
    m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_preview->setMaximumHeight(190);
    layout->addWidget(m_preview);

    // --- Destination --------------------------------------------------------
    auto *destRow = new QHBoxLayout();
    m_destEdit = new QLineEdit(this);
    m_destEdit->setPlaceholderText(QStringLiteral("Destination folder for anonymized copies"));
    auto *browseButton = new QPushButton(QStringLiteral("Browse…"), this);
    destRow->addWidget(m_destEdit);
    destRow->addWidget(browseButton);
    layout->addLayout(destRow);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, fileCount);
    m_progress->setValue(0);
    layout->addWidget(m_progress);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setStyleSheet(QStringLiteral("color: #555555; font-size: 10px;"));
    layout->addWidget(m_statusLabel);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_runButton = new QPushButton(QStringLiteral("Anonymize && Copy"), this);
    m_runButton->setDefault(true);
    buttons->addButton(m_runButton, QDialogButtonBox::AcceptRole);
    layout->addWidget(buttons);

    connect(browseButton, &QPushButton::clicked, this, &AnonymizeDialog::chooseDestination);
    connect(m_runButton, &QPushButton::clicked, this, &AnonymizeDialog::runAnonymization);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    for (QLineEdit *edit : { m_nameEdit, m_idEdit, m_accessionEdit, m_birthEdit, m_institutionEdit, m_destEdit })
        connect(edit, &QLineEdit::textChanged, this, &AnonymizeDialog::updatePreview);
    for (QCheckBox *box : { m_keepDates, m_keepUIDs, m_removePrivate })
        connect(box, &QCheckBox::toggled, this, &AnonymizeDialog::updatePreview);

    updatePreview();
}

Anonymizer::Options AnonymizeDialog::currentOptions() const
{
    Anonymizer::Options options;
    options.keepDates = m_keepDates->isChecked();
    options.keepUIDs = m_keepUIDs->isChecked();
    options.removePrivateTags = m_removePrivate->isChecked();
    options.patientName = m_nameEdit->text().trimmed();
    options.patientId = m_idEdit->text().trimmed();
    options.accessionNumber = m_accessionEdit->text().trimmed();
    options.patientBirthDate = m_birthEdit->text().trimmed();
    options.institutionName = m_institutionEdit->text().trimmed();
    return options;
}

void AnonymizeDialog::updatePreview()
{
    m_preview->setRowCount(0);
    if (m_records.isEmpty())
        return;
    const QVector<Anonymizer::TagPreview> rows = Anonymizer::previewTags(m_records.first(), currentOptions());
    m_preview->setRowCount(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        m_preview->setItem(i, 0, new QTableWidgetItem(rows[i].tag));
        m_preview->setItem(i, 1, new QTableWidgetItem(rows[i].before));
        m_preview->setItem(i, 2, new QTableWidgetItem(rows[i].after));
    }
    m_runButton->setEnabled(!m_destEdit->text().trimmed().isEmpty());
}

void AnonymizeDialog::chooseDestination()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Destination for anonymized files"), m_destEdit->text());
    if (!dir.isEmpty())
        m_destEdit->setText(dir);
}

void AnonymizeDialog::runAnonymization()
{
    m_destDir = m_destEdit->text().trimmed();
    if (m_destDir.isEmpty())
        return;

    const Anonymizer::Options options = currentOptions();
    Anonymizer anonymizer(this);
    m_runButton->setEnabled(false);
    m_progress->setValue(0);
    m_written = 0;
    int totalFiles = 0;
    for (const StudyRecord &record : m_records)
        totalFiles += record.filePaths.size();
    const QString anonymizeActivity = ActivityCenter::instance().begin(QStringLiteral("Anonymizing..."));
    ActivityCenter::instance().setProgress(anonymizeActivity, 0, totalFiles);

    QStringList problems;
    int fileBase = 0;
    int recordIndex = 0;
    for (const StudyRecord &record : m_records) {
        ++recordIndex;
        const QString subDir = m_records.size() > 1
            ? QStringLiteral("%1/series%2").arg(m_destDir).arg(recordIndex, 2, 10, QLatin1Char('0'))
            : m_destDir;
        const QString error = anonymizer.anonymize(record, options, subDir,
            [this, fileBase, anonymizeActivity](int done, int total, const QString &) {
                m_progress->setValue(fileBase + done);
                m_progress->setMaximum(fileBase + total);
                ActivityCenter::instance().setProgress(anonymizeActivity, fileBase + done, fileBase + total);
                QApplication::processEvents();
            });
        if (!error.isEmpty())
            problems << error;
        fileBase += record.filePaths.size();
    }
    ActivityCenter::instance().end(anonymizeActivity);
    m_written = fileBase - problems.size(); // approximation; successes counted below via progress

    m_statusLabel->setText(QStringLiteral("Done — output in %1").arg(m_destDir));
    if (problems.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Anonymization complete"),
            QStringLiteral("Anonymized copies were written to:\n%1").arg(m_destDir));
        accept();
    } else {
        QMessageBox::warning(this, QStringLiteral("Anonymization finished with warnings"),
            problems.join(QStringLiteral("\n\n")));
        accept();
    }
}
