#pragma once

#include "../core/DicomTagEditor.h"
#include "../core/StudyRecord.h"

#include <QDialog>
#include <QHash>
#include <QVector>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QStackedWidget;

// Horos-style dialog to correct DICOM metadata across a whole study:
// either set a field to a fixed value or find & replace inside it.
class MetadataEditDialog : public QDialog
{
    Q_OBJECT

public:
    explicit MetadataEditDialog(const QVector<StudyRecord> &relatedSeries, QWidget *parent = nullptr);

    bool changesApplied() const { return m_applied; }
    DicomTagEditor::TagEditResult lastResult() const { return m_lastResult; }

private slots:
    void updateCurrentValues();
    void updateHint();
    void applyChanges();

private:
    DicomTagEditor::Field selectedField() const;
    const QString &currentValueFor(const QString &filePath);

    QVector<StudyRecord> m_series;
    QStringList m_files;
    QHash<QString, QString> m_valueCache;
    QString m_cachedFieldKey;

    QComboBox *m_fieldCombo = nullptr;
    QRadioButton *m_setModeButton = nullptr;
    QRadioButton *m_replaceModeButton = nullptr;
    QStackedWidget *m_modeStack = nullptr;
    QLineEdit *m_setEdit = nullptr;
    QLineEdit *m_findEdit = nullptr;
    QLineEdit *m_replaceEdit = nullptr;
    QLabel *m_currentLabel = nullptr;
    QLabel *m_hintLabel = nullptr;
    QPushButton *m_applyButton = nullptr;

    bool m_applied = false;
    DicomTagEditor::TagEditResult m_lastResult;
};
