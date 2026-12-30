#pragma once

#include "../core/Anonymizer.h"
#include "../core/BatchExporter.h"
#include "../core/StudyRecord.h"

#include <QDialog>
#include <QVector>

class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QCheckBox;

// Batch export dialog covering all export formats:
// images (JPEG/TIFF/PNG), DICOM copies (optionally anonymized),
// MJPEG-AVI movie and a CSV index of the selected records.
class ExportDialog : public QDialog
{
    Q_OBJECT

public:
    enum class Format {
        JpegImages,
        TiffImages,
        PngImages,
        DicomCopy,
        DicomAnonymized,
        MovieAvi,
        CsvList
    };

    explicit ExportDialog(const QVector<StudyRecord> &records, QWidget *parent = nullptr);

private slots:
    void chooseDestination();
    void updateUiForFormat();
    void runExport();

private:
    Format currentFormat() const;
    Anonymizer::Options anonymizeOptions() const;
    QString suggestedFileName() const;
    void exportRecord(const StudyRecord &record, int index, QStringList &problems);

    QVector<StudyRecord> m_records;

    QListWidget *m_recordList = nullptr;
    QComboBox *m_formatCombo = nullptr;
    QLineEdit *m_destEdit = nullptr;
    QSpinBox *m_fpsSpin = nullptr;
    QGroupBox *m_anonBox = nullptr;
    QCheckBox *m_keepDates = nullptr;
    QCheckBox *m_keepUIDs = nullptr;
    QCheckBox *m_removePrivate = nullptr;
    QLineEdit *m_nameEdit = nullptr;
    QLineEdit *m_idEdit = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_statusLabel = nullptr;
    QPushButton *m_runButton = nullptr;
};
