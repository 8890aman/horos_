#include "MetadataEditDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QStackedWidget>
#include <QVBoxLayout>

MetadataEditDialog::MetadataEditDialog(const QVector<StudyRecord> &relatedSeries, QWidget *parent)
    : QDialog(parent)
    , m_series(relatedSeries)
{
    setWindowTitle(QStringLiteral("Edit DICOM Metadata — Radiova"));
    setModal(true);
    setMinimumWidth(460);

    int seriesCount = 0;
    int fileCount = 0;
    for (const StudyRecord &series : m_series) {
        ++seriesCount;
        fileCount += series.filePaths.size();
        m_files << series.filePaths;
    }
    m_files.removeDuplicates();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(8);

    const StudyRecord &first = m_series.first();
    auto *scopeLabel = new QLabel(
        QStringLiteral("<b>%1</b><br>%2<br><span style='color:#555555;'>%3 series · %4 files</span>")
            .arg(first.displayPatient().toHtmlEscaped(),
                 first.displayStudy().toHtmlEscaped())
            .arg(seriesCount)
            .arg(fileCount),
        this);
    layout->addWidget(scopeLabel);

    auto *form = new QFormLayout();
    form->setSpacing(6);
    m_fieldCombo = new QComboBox(this);
    const DicomTagEditor::Field fields[] = {
        DicomTagEditor::Field::ReferringPhysician,
        DicomTagEditor::Field::PerformingPhysician,
        DicomTagEditor::Field::PhysiciansOfRecord,
        DicomTagEditor::Field::ReadingPhysician,
        DicomTagEditor::Field::OperatorsName,
        DicomTagEditor::Field::InstitutionName,
        DicomTagEditor::Field::AccessionNumber,
        DicomTagEditor::Field::StudyDescription,
        DicomTagEditor::Field::RequestingPhysician
    };
    for (const DicomTagEditor::Field field : fields)
        m_fieldCombo->addItem(DicomTagEditor::tagName(field), static_cast<int>(field));
    form->addRow(QStringLiteral("DICOM field:"), m_fieldCombo);
    layout->addLayout(form);

    auto *modeRow = new QHBoxLayout();
    modeRow->setSpacing(14);
    m_setModeButton = new QRadioButton(QStringLiteral("Set value"), this);
    m_replaceModeButton = new QRadioButton(QStringLiteral("Find && replace"), this);
    m_setModeButton->setChecked(true);
    modeRow->addWidget(m_setModeButton);
    modeRow->addWidget(m_replaceModeButton);
    modeRow->addStretch(1);
    layout->addLayout(modeRow);

    m_modeStack = new QStackedWidget(this);

    auto *setPage = new QWidget(m_modeStack);
    auto *setLayout = new QVBoxLayout(setPage);
    setLayout->setContentsMargins(0, 0, 0, 0);
    setLayout->setSpacing(6);
    m_currentLabel = new QLabel(setPage);
    m_currentLabel->setWordWrap(true);
    setLayout->addWidget(m_currentLabel);
    m_setEdit = new QLineEdit(setPage);
    m_setEdit->setPlaceholderText(QStringLiteral("New value written to every file"));
    setLayout->addWidget(m_setEdit);
    m_modeStack->addWidget(setPage);

    auto *replacePage = new QWidget(m_modeStack);
    auto *replaceGrid = new QGridLayout(replacePage);
    replaceGrid->setContentsMargins(0, 0, 0, 0);
    replaceGrid->setSpacing(6);
    replaceGrid->addWidget(new QLabel(QStringLiteral("Find:"), replacePage), 0, 0);
    m_findEdit = new QLineEdit(replacePage);
    m_findEdit->setPlaceholderText(QStringLiteral("Text to find (case-insensitive)"));
    replaceGrid->addWidget(m_findEdit, 0, 1);
    replaceGrid->addWidget(new QLabel(QStringLiteral("Replace with:"), replacePage), 1, 0);
    m_replaceEdit = new QLineEdit(replacePage);
    m_replaceEdit->setPlaceholderText(QStringLiteral("Replacement text"));
    replaceGrid->addWidget(m_replaceEdit, 1, 1);
    m_modeStack->addWidget(replacePage);
    layout->addWidget(m_modeStack);

    m_hintLabel = new QLabel(this);
    m_hintLabel->setStyleSheet(QStringLiteral("color: #555555; font-size: 10px;"));
    layout->addWidget(m_hintLabel);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_applyButton = new QPushButton(QStringLiteral("Apply to %1 files").arg(m_files.size()), this);
    m_applyButton->setDefault(true);
    buttons->addButton(m_applyButton, QDialogButtonBox::AcceptRole);
    layout->addWidget(buttons);

    connect(m_fieldCombo, &QComboBox::currentIndexChanged, this, &MetadataEditDialog::updateCurrentValues);
    connect(m_setModeButton, &QRadioButton::toggled, this, [this](bool checked) {
        m_modeStack->setCurrentIndex(checked ? 0 : 1);
        updateHint();
    });
    connect(m_setEdit, &QLineEdit::textChanged, this, &MetadataEditDialog::updateHint);
    connect(m_findEdit, &QLineEdit::textChanged, this, &MetadataEditDialog::updateHint);
    connect(m_replaceEdit, &QLineEdit::textChanged, this, &MetadataEditDialog::updateHint);
    connect(m_applyButton, &QPushButton::clicked, this, &MetadataEditDialog::applyChanges);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    updateCurrentValues();
}

DicomTagEditor::Field MetadataEditDialog::selectedField() const
{
    return static_cast<DicomTagEditor::Field>(m_fieldCombo->currentData().toInt());
}

const QString &MetadataEditDialog::currentValueFor(const QString &filePath)
{
    const QString key = QString::number(static_cast<int>(selectedField()));
    if (m_cachedFieldKey != key) {
        m_valueCache.clear();
        m_cachedFieldKey = key;
    }
    auto it = m_valueCache.constFind(filePath);
    if (it == m_valueCache.constEnd())
        it = m_valueCache.insert(filePath, DicomTagEditor::readTag(filePath, selectedField()));
    return it.value();
}

void MetadataEditDialog::updateCurrentValues()
{
    QStringList distinct;
    for (const StudyRecord &series : m_series) {
        if (series.filePaths.isEmpty())
            continue;
        const QString value = currentValueFor(series.filePaths.first());
        if (!distinct.contains(value))
            distinct << value;
    }
    QString text;
    if (distinct.isEmpty() || (distinct.size() == 1 && distinct.first().isEmpty()))
        text = QStringLiteral("Current value: <i>(not set)</i>");
    else
        text = QStringLiteral("Current value: <i>%1</i>").arg(distinct.join(QStringLiteral(" · ")).toHtmlEscaped());
    m_currentLabel->setText(text);
    updateHint();
}

void MetadataEditDialog::updateHint()
{
    const bool setMode = m_setModeButton->isChecked();
    int affected = 0;
    if (setMode) {
        affected = m_files.size();
    } else if (!m_findEdit->text().isEmpty()) {
        for (const QString &path : m_files) {
            if (currentValueFor(path).contains(m_findEdit->text(), Qt::CaseInsensitive))
                ++affected;
        }
    }
    m_hintLabel->setText(setMode
        ? QStringLiteral("Will modify all %1 files in this study").arg(m_files.size())
        : QStringLiteral("Will modify %1 of %2 files").arg(affected).arg(m_files.size()));
    const bool canApply = !m_files.isEmpty() && (setMode || !m_findEdit->text().isEmpty());
    m_applyButton->setEnabled(canApply);
}

void MetadataEditDialog::applyChanges()
{
    const DicomTagEditor::Field field = selectedField();
    const bool setMode = m_setModeButton->isChecked();
    QString description;
    if (setMode) {
        description = QStringLiteral("Set <b>%1</b> to “%2”")
            .arg(DicomTagEditor::tagName(field).toHtmlEscaped(), m_setEdit->text().toHtmlEscaped());
    } else {
        description = QStringLiteral("In <b>%1</b>, replace “%2” with “%3”")
            .arg(DicomTagEditor::tagName(field).toHtmlEscaped(),
                 m_findEdit->text().toHtmlEscaped(),
                 m_replaceEdit->text().toHtmlEscaped());
    }

    const auto choice = QMessageBox::question(this, QStringLiteral("Apply metadata change"),
        QStringLiteral("%1 in %2 files?<br><br>Originals are kept as <i>.radiova-bak</i> backups.")
            .arg(description).arg(m_files.size()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes)
        return;

    m_lastResult = setMode
        ? DicomTagEditor::setTagInFiles(m_files, field, m_setEdit->text())
        : DicomTagEditor::findReplaceInFiles(m_files, field, m_findEdit->text(), m_replaceEdit->text());

    QString summary = QStringLiteral("Modified %1 of %2 files.").arg(m_lastResult.tagsChanged).arg(m_files.size());
    if (m_lastResult.filesFailed > 0)
        summary += QStringLiteral("\n%1 file(s) failed.").arg(m_lastResult.filesFailed);
    summary += QStringLiteral("\nOriginals are preserved as .radiova-bak backups next to each file.");
    if (!m_lastResult.errors.isEmpty())
        summary += QStringLiteral("\n\n%1").arg(m_lastResult.errors.join(QLatin1Char('\n')));
    QMessageBox::information(this, QStringLiteral("Metadata updated"), summary);

    if (m_lastResult.tagsChanged > 0) {
        m_applied = true;
        accept();
    }
}
