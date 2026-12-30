#pragma once

#include "../core/StudyRecord.h"

#include <QDialog>
#include <QString>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;

// Horos-style report editor. Auto-fills a patient/study header and offers
// Exam / Technique / Findings / Impression sections. The report can be
// saved as an HTML file, exported to PDF via QTextDocument/QPrinter, or
// converted into an Encapsulated PDF DICOM object stored next to the study.
class ReportDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ReportDialog(const StudyRecord &record, QWidget *parent = nullptr);

    QString reportHtml() const;
    QString lastSavedPath() const { return m_lastSavedPath; }

private slots:
    void saveHtml();
    void exportPdf();
    void convertToDicomPdf();

private:
    void reloadTemplates(const QString &select = {});
    void applyTemplate(int index);
    void saveTemplate();
    void deleteTemplate();
    QString defaultDirectory() const;   // folder of the study's first file
    QString reportBaseName() const;
    QByteArray renderPdfBytes() const;
    QString writeDicomPdf(const QByteArray &pdf, const QString &destPath) const;

    StudyRecord m_record;
    QString m_lastSavedPath;

    QComboBox *m_templateCombo = nullptr;
    QLineEdit *m_titleEdit = nullptr;
    QLineEdit *m_physicianEdit = nullptr;
    QPlainTextEdit *m_examEdit = nullptr;
    QPlainTextEdit *m_techniqueEdit = nullptr;
    QPlainTextEdit *m_findingsEdit = nullptr;
    QPlainTextEdit *m_impressionEdit = nullptr;
    QLabel *m_statusLabel = nullptr;
};
