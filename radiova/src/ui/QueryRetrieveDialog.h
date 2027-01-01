#pragma once

#include "../core/DicomNetworkClient.h"
#include "../net/DicomListener.h"
#include "../net/PacsNodes.h"

#include <QDialog>
#include <QSet>
#include <QVector>

class QShowEvent;
class QCheckBox;
class QComboBox;
class QDateEdit;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QTabBar;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;

class QueryRetrieveDialog : public QDialog
{
    Q_OBJECT

public:
    explicit QueryRetrieveDialog(QWidget *parent = nullptr, DicomListener *listener = nullptr);
    void setPreferredNode(const QString &name);
    void setPatientFilter(const QString &patientName, const QString &patientId);

    void refreshAutoPullPanel();

signals:
    void studiesRetrieved(const QString &outputDirectory);
    void queryPatientRequested();
    void autoQueryStartRequested();
    void autoQueryStopRequested();
    void autoQuerySettingsRequested();

protected:
    void showEvent(QShowEvent *event) override;

private slots:
    void verifyNode();
    void queryStudies();
    void queryPatient();
    void retrieveSelected();
    void clearResults();
    void loadChildren(QTreeWidgetItem *item);
    void refreshNodeList();
    void applyPreferredNode();
    void filterResults(const QString &text);
    void keepOnTopChanged(bool on);
    void searchFieldChanged(int index);

private:
    void buildUi();
    void loadSettings();
    void saveSettings() const;
    void updateDateChoices();
    DicomNode currentNode() const;
    PacsNode savedNode() const;
    PacsNode nodeNamed(const QString &name) const;
    QVector<PacsNode> checkedNodes() const;
    QVector<RetrieveTarget> selectedTargets() const;
    bool retrieve(const RetrieveTarget &target, QString &outputDirectory, QString *errorMessage);
    StudyQueryFilter currentFilter() const;
    void setBusy(bool busy, const QString &activityTitle = QString());
    void showStudies(const QVector<RemoteStudy> &studies);
    QString selectedModalityFilter() const;
    QString selectedDateFilter() const;
    QString searchFieldName() const;
    void refreshLocalStudyIds();
    QSet<QString> m_localStudyIds;
    void applyAutoPullControls();
    void refreshAutoPullColumn();

    DicomListener *m_listener = nullptr;
    QTableWidget *m_nodes = nullptr;
    QString m_preferredNode;
    QSpinBox *m_localScpPortEdit = nullptr;
    QTabBar *m_searchTabs = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    QCheckBox *m_addToQuery = nullptr;
    QString m_patientName;
    QString m_patientId;
    QRadioButton *m_anyDate = nullptr;
    QRadioButton *m_hoursDate = nullptr;
    QRadioButton *m_daysDate = nullptr;
    QRadioButton *m_rangeDate = nullptr;
    QRadioButton *m_monthsDate = nullptr;
    QRadioButton *m_onDate = nullptr;
    QRadioButton *m_intervalDate = nullptr;
    QComboBox *m_hoursCombo = nullptr;
    QComboBox *m_daysCombo = nullptr;
    QComboBox *m_rangeCombo = nullptr;
    QComboBox *m_monthsCombo = nullptr;
    QDateEdit *m_onDateEdit = nullptr;
    QDateEdit *m_intervalFrom = nullptr;
    QDateEdit *m_intervalTo = nullptr;
    QVector<QPushButton *> m_modalityButtons;
    QComboBox *m_retrieveTo = nullptr;
    QCheckBox *m_dontRefresh = nullptr;
    QLineEdit *m_filterResults = nullptr;
    QCheckBox *m_autoRetrieve = nullptr;
    QCheckBox *m_keepOnTop = nullptr;
    QLabel *m_countLabel = nullptr;
    QLabel *m_footerNode = nullptr;
    QWidget *m_autoPullBar = nullptr;
    QLabel *m_autoPullStatus = nullptr;
    QLabel *m_autoPullSettings = nullptr;
    QPushButton *m_autoPullToggle = nullptr;
    QPushButton *m_autoPullSettingsButton = nullptr;
    QTreeWidget *m_results = nullptr;
    QLabel *m_status = nullptr;
    DicomNode m_queriedNode;
    PacsNode m_queriedSaved;
    QPushButton *m_verifyButton = nullptr;
    QPushButton *m_queryButton = nullptr;
    QPushButton *m_queryPatientButton = nullptr;
    QPushButton *m_retrieveButton = nullptr;
    QPushButton *m_clearButton = nullptr;
    QProgressBar *m_progress = nullptr;
    QString m_activityId;
    bool m_busy = false;
    bool m_lastRetrieveUsedListener = false;
};
