#pragma once

#include "../core/DicomNetworkClient.h"
#include "../net/DicomListener.h"
#include "../net/PacsNodes.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDateEdit;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;

class QueryRetrieveDialog : public QDialog
{
    Q_OBJECT

public:
    explicit QueryRetrieveDialog(QWidget *parent = nullptr, DicomListener *listener = nullptr);
    void setPreferredNode(const QString &name);
    void setPatientFilter(const QString &patientName, const QString &patientId);

signals:
    void studiesRetrieved(const QString &outputDirectory);

private slots:
    void verifyNode();
    void queryStudies();
    void retrieveSelected();
    void loadChildren(QTreeWidgetItem *item);
    void applySavedNode(int index);
    void saveCurrentNode();
    void removeCurrentNode();
    void refreshNodeList();
    void applyPreferredNode();

private:
    void buildUi();
    void loadSettings();
    void saveSettings() const;
    DicomNode currentNode() const;
    PacsNode savedNode() const;
    QVector<RetrieveTarget> selectedTargets() const;
    bool retrieve(const RetrieveTarget &target, QString &outputDirectory, QString *errorMessage);
    StudyQueryFilter currentFilter() const;

    DicomListener *m_listener = nullptr;
    QComboBox *m_nodeCombo = nullptr;
    QString m_preferredNode;
    QPushButton *m_saveNodeButton = nullptr;
    QPushButton *m_removeNodeButton = nullptr;
    QLineEdit *m_hostEdit = nullptr;
    QSpinBox *m_portEdit = nullptr;
    QSpinBox *m_localScpPortEdit = nullptr;
    QLineEdit *m_callingAeEdit = nullptr;
    QLineEdit *m_calledAeEdit = nullptr;
    QLineEdit *m_patientNameEdit = nullptr;
    QLineEdit *m_patientIdEdit = nullptr;
    QLineEdit *m_accessionEdit = nullptr;
    QComboBox *m_modalityCombo = nullptr;
    QCheckBox *m_dateFilterCheck = nullptr;
    QDateEdit *m_dateEdit = nullptr;
    QTreeWidget *m_results = nullptr;
    DicomNode m_queriedNode; // the node the listed results came from
    PacsNode m_queriedSaved;
    QPushButton *m_verifyButton = nullptr;
    QPushButton *m_queryButton = nullptr;
    QPushButton *m_retrieveButton = nullptr;
};
