#pragma once

#include "../core/Anonymizer.h"
#include "../core/StudyRecord.h"

#include <QDialog>
#include <QVector>

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTableWidget;

// Dialog to anonymize selected study/series records into a destination
// directory. Shows a before -> after preview of the identifying tags.
class AnonymizeDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AnonymizeDialog(const QVector<StudyRecord> &records, QWidget *parent = nullptr);

    QString outputDirectory() const { return m_destDir; }
    int anonymizedFileCount() const { return m_written; }

private slots:
    void updatePreview();
    void chooseDestination();
    void runAnonymization();

private:
    Anonymizer::Options currentOptions() const;

    QVector<StudyRecord> m_records;
    QString m_destDir;
    int m_written = 0;

    QCheckBox *m_keepDates = nullptr;
    QCheckBox *m_keepUIDs = nullptr;
    QCheckBox *m_removePrivate = nullptr;
    QLineEdit *m_nameEdit = nullptr;
    QLineEdit *m_idEdit = nullptr;
    QLineEdit *m_accessionEdit = nullptr;
    QLineEdit *m_birthEdit = nullptr;
    QLineEdit *m_institutionEdit = nullptr;
    QLineEdit *m_destEdit = nullptr;
    QTableWidget *m_preview = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_runButton = nullptr;
    QLabel *m_statusLabel = nullptr;
};
