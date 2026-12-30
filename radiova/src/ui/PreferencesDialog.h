#pragma once

#include "../net/DicomListener.h"
#include "../net/PacsNodes.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QListWidget;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QEvent;
class QShowEvent;
class DatabaseStore;

class PreferencesDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PreferencesDialog(DicomListener *listener, DatabaseStore *database, QWidget *parent = nullptr);

    bool listenerSettingsChanged() const { return m_listenerChanged; }
    void showPane(const QString &name);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void buildUi();
    void loadFromSettings();
    bool applySettings();
    QWidget *makePage(const QString &title, QWidget *body);
    QWidget *buildListenerPage();
    QWidget *buildLocationsPage();
    QWidget *buildPrintPage();
    QWidget *buildAutoroutingPage();
    QWidget *buildPacsOnDemandPage();
    void fillNodesTable();
    bool applyNodesFromTable();
    int nodeRowForWidget(QWidget *widget) const;
    PacsNode nodeFromRow(int row) const;
    void setNodeRow(int row, const PacsNode &node);
    void editWadoSettings(int row);
    void editTlsSettings(int row);
    void verifySelectedNode();

    DicomListener *m_listener = nullptr;
    DatabaseStore *m_database = nullptr;
    QListWidget *m_panes = nullptr;
    QStackedWidget *m_stack = nullptr;

    QCheckBox *m_listenerActivate = nullptr;
    QLineEdit *m_listenerAe = nullptr;
    QSpinBox *m_listenerPort = nullptr;
    QLineEdit *m_listenerAddresses = nullptr;
    QLineEdit *m_listenerHostName = nullptr;
    QComboBox *m_listenerSyntax = nullptr;
    QCheckBox *m_listenerUseHostAe = nullptr;
    QSpinBox *m_listenerTimeout = nullptr;
    QSpinBox *m_listenerConnectTimeout = nullptr;
    QCheckBox *m_listenerStoreSrcAe = nullptr;
    QCheckBox *m_listenerStoreDstAe = nullptr;
    QComboBox *m_listenerUnreadable = nullptr;
    QSpinBox *m_listenerIncomingInterval = nullptr;
    QComboBox *m_listenerIncomingMode = nullptr;
    QCheckBox *m_listenerReplaceExisting = nullptr;
    QCheckBox *m_listenerTls = nullptr;
    QSpinBox *m_tlsPort = nullptr;
    QLineEdit *m_tlsAe = nullptr;
    QVariantMap m_listenerTlsOptions; // "listener/tls..." keys edited in TLS Settings
    QCheckBox *m_listenerLogs = nullptr;
    QComboBox *m_listenerLogKeep = nullptr;
    QCheckBox *m_listenerBonjour = nullptr;
    QCheckBox *m_listenerCGet = nullptr;
    QCheckBox *m_listenerCFind = nullptr;
    QCheckBox *m_listenerShare = nullptr;
    QCheckBox *m_listenerSearchPod = nullptr;
    QCheckBox *m_listenerAnyAe = nullptr;
    QLineEdit *m_listenerInbox = nullptr;

    QTableWidget *m_nodesTable = nullptr;
    QCheckBox *m_searchBonjour = nullptr;
    QCheckBox *m_imageLevelRetrieve = nullptr;
    QCheckBox *m_restartAutoQuery = nullptr;
    QCheckBox *m_cfindComments = nullptr;
    QCheckBox *m_syncNodes = nullptr;
    QLineEdit *m_syncUrl = nullptr;
    QComboBox *m_stringEncoding = nullptr;
    QTableWidget *m_dbServersTable = nullptr;
    QCheckBox *m_syncDatabases = nullptr;
    QLineEdit *m_syncDatabasesUrl = nullptr;
    QCheckBox *m_noBonjourDatabases = nullptr;
    QTableWidget *m_localPathsTable = nullptr;

    QTableWidget *m_printTable = nullptr;
    QComboBox *m_printFormat = nullptr;
    QComboBox *m_printOrientation = nullptr;
    QComboBox *m_printFilmSize = nullptr;
    QComboBox *m_printDestination = nullptr;
    QComboBox *m_printPriority = nullptr;
    QComboBox *m_printMedium = nullptr;
    QSpinBox *m_printCopies = nullptr;

    QCheckBox *m_routingActivate = nullptr;
    QTableWidget *m_routingTable = nullptr;
    QCheckBox *m_routingShowErrors = nullptr;

    QTableWidget *m_podTable = nullptr;

    QCheckBox *m_copyOnImport = nullptr;
    QLineEdit *m_databaseRoot = nullptr;
    QComboBox *m_annotationLevel = nullptr;
    QCheckBox *m_loopCine = nullptr;
    QSpinBox *m_cineRate = nullptr;
    QComboBox *m_defaultClut = nullptr;
    QComboBox *m_defaultWlPreset = nullptr;
    QComboBox *m_language = nullptr;
    QCheckBox *m_openViewerOnImport = nullptr;
    QCheckBox *m_compressOnBurn = nullptr;
    QSpinBox *m_annotationFont = nullptr;
    QCheckBox *m_showCrossLines = nullptr;
    QSpinBox *m_petOpacity = nullptr;
    QComboBox *m_hangingProtocol = nullptr;
    QMap<QString, QComboBox *> m_hangingByModality;
    QComboBox *m_default3d = nullptr;
    QCheckBox *m_webEnabled = nullptr;
    QCheckBox *m_webNetwork = nullptr;
    QSpinBox *m_webPort = nullptr;
    bool m_listenerChanged = false;
};
