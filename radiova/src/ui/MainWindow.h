#pragma once

#include "../core/DatabaseStore.h"
#include "../core/DicomImageReader.h"
#include "../core/StudyRecord.h"

#include <QDateTime>
#include <QHash>
#include <QMainWindow>
#include <QSet>
#include <QVector>

class AutoQuery;
class DicomListener;
class ImageViewport;
class QAction;
class QCheckBox;
class QCloseEvent;
class QComboBox;
class QEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QDragEnterEvent;
class QDropEvent;
class QLocalServer;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QSystemTrayIcon;
class QSlider;
class QSplitter;
class QTimer;
class TransferLogDialog;
class QueryRetrieveDialog;
class QTreeWidget;
class QTreeWidgetItem;

class ViewerWindow;
class WebServer;
class QToolBar;
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    void importPaths(const QStringList &paths);
    void showDatabaseWindow();
    void quitRadiova();
    // Another launch asks this running copy to come back to the front.
    bool listenForOtherLaunches();

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;

private slots:
    void importFiles();
    void importFolder();
    void openSelectedSeries();
    void openViewerCommand(const QString &command);
    void applyWebServerSettings();
    void openSelectedMpr();
    void openSelectedMprMode(int mode);
    void openSelectedVolumeRendering();
    void editSelectedMetadata();
    void showQueryRetrieve();
    void showQueryRetrieveForPatient();
    void showQueryRetrieveForNode(const QString &nodeName);
    void ensureQueryRetrieveDialog();
    void refreshActivity();
    void showAbout();
    void updateSeriesPreview();
    void showPreviewFrame(int index);
    void filterTable(const QString &text);

    // Albums and smart sources
    void addAlbum();
    void addSmartAlbum();
    void renameSelectedAlbum();
    void deleteSelectedAlbum();
    void showAlbumsContextMenu(const QPoint &pos);
    void albumActivated(QListWidgetItem *item);
    void smartFilterActivated(QListWidgetItem *item);
    void sourceTreeActivated(QTreeWidgetItem *item, int column);
    void studyItemActivated(QTreeWidgetItem *item, int column);

    // Study table actions
    void showTableContextMenu(const QPoint &pos);
    void mergeSelectedStudies();
    void unifyPatientIdentity();
    void setSelectedStudiesLocked(bool locked);
    void deleteSelectedStudies();
    void editSelectedComment();
    void rebuildSelectedThumbnails();
    void compressSelectedStudies(bool compress);
    void revealSelectedInFileManager();
    void createRoisFromRtstruct();
    void addSelectedToAlbum(int albumId);
    void removeSelectedFromActiveAlbum();

    // File menu
    void switchDatabaseRoot();
    void rebuildDatabase();
    void exportDisplayedList();
    void exportSelectedRecords();
    void exportMovieSelected();
    void showSelectedMetadata();
    void openKeyImagesAndRois();
    void playSelectedCine();
    void anonymizeSelected();
    void burnSelectedToMedia();
    void printSelected();
    void emailSelectedImages();
    void createReport();
    void applyDatabaseFilters();
    void chooseCustomTimeInterval();
    void showPreferences();
    void populateRecentStudiesMenu();

    // Network menu
    void sendSelectedToPacs();
    void showTransferLog();
    void configureAutoQuery();
    void ensureAutoQuery();
    void startSavedAutoQuery();
    void configureListener();
    void configureRoutingRules();

    // 3D / window menus
    void openSelectedSurfaceRendering();
    void openSelectedEndoscopy();
    void closeAllViewers();

public slots:
    void tileViewerWindows();
    void tileViewerGrid(int rows, int columns);

private:
    void buildUi();
    void buildMenusAndToolbar();
    void scanAndPopulate(const QStringList &paths, bool routeNewFiles = true);
    // scanAndPopulate for the Import commands, which may open the viewer.
    void importByUser(const QStringList &paths);
    // Converts files that are not DICOM and returns what is left to scan.
    QStringList convertForeignFiles(const QStringList &paths);
    void populateTable();
    void showPlannedFeature(const QString &name);
    StudyRecord *selectedRecord();

    void refreshAlbumsList();
    void clearSourceFilter();
    void updateLocalDatabaseSource();
    bool recordMatchesSourceFilter(const StudyRecord &record) const;
    void openStudyViewer(const StudyRecord &requested, bool wholeStudy = false);
    ViewerWindow *createViewerWindow(const StudyRecord &record, const QVector<StudyRecord> &relatedSeries);
    void markRecordsOpened(const QVector<int> &indexes);
    QVector<StudyRecord> selectedRecords() const;  // every series of each selected study
    QStringList filePathsOf(const QVector<StudyRecord> &records) const;
    void startDicomListener();
    void refreshPacsSources();
    void abortIncomingTransfers();
    void refreshAutoQuery();
    void retrievePacsOnDemand();
    // Indexes into m_records: one row = one study = a group of series.
    QVector<int> selectedStudyIndexes() const;              // first series index of each selected study
    QVector<int> seriesIndexesForStudyKey(const QString &studyKey) const;
    QStringList seriesKeysForStudyIndexes(const QVector<int> &studyIndexes) const;
    QTreeWidgetItem *studyItemOf(QTreeWidgetItem *item) const;
    QString studyKeyOf(const QTreeWidgetItem *item) const;
    void selectStudyItem(QTreeWidgetItem *item);

    DatabaseStore m_database;
    WebServer *m_webServer = nullptr;
    QToolBar *m_databaseToolbar = nullptr;
    QVector<StudyRecord> m_records;
    DicomImageReader m_previewReader;
    QString m_previewSeriesKey;
    QTreeWidget *m_sourcesTree = nullptr;
    QTreeWidgetItem *m_localDatabaseItem = nullptr;
    QTreeWidgetItem *m_pacsNodesItem = nullptr;
    QTreeWidget *m_studyTable = nullptr;
    QListWidget *m_thumbnailStrip = nullptr;
    QListWidget *m_albumsList = nullptr;
    QListWidget *m_smartList = nullptr;
    ImageViewport *m_previewViewport = nullptr;
    QSlider *m_previewSlider = nullptr;
    QLabel *m_databaseStatus = nullptr;
    QLineEdit *m_searchField = nullptr;
    QComboBox *m_searchScope = nullptr;
    QLabel *m_searchCaption = nullptr;
    QCheckBox *m_soundexCheck = nullptr;
    QPushButton *m_searchResultsButton = nullptr;
    QComboBox *m_timeIntervalCombo = nullptr;
    QComboBox *m_modalityFilterCombo = nullptr;
    QWidget *m_sourcesPanel = nullptr;
    QSplitter *m_drawerSplit = nullptr;
    QSplitter *m_albumsSplit = nullptr;
    bool m_drawerUserSized = false;
    void fitAlbumsDrawer();
    void fitDatabaseThumbnails();
    bool m_fittingThumbnails = false;
    QCheckBox *m_previewPlay = nullptr;
    QTimer *m_previewTimer = nullptr;
    QMenu *m_recentStudiesMenu = nullptr;
    QAction *m_copyOnImportAction = nullptr;
    int m_timeIntervalTag = 0;
    QDateTime m_customIntervalStart;
    QDateTime m_customIntervalEnd;

    // Source filter state (album view or smart rule) applied on top of the text filter.
    bool m_useKeyFilter = false;
    bool m_useSmartFilter = false;
    int m_activeAlbumId = -1;
    bool m_activeAlbumIsManual = false;
    QString m_activeSourceName;
    QSet<QString> m_albumSeriesFilter;
    QHash<QString, int> m_thumbnailVersions; // bump to bypass DicomImageReader's static thumbnail cache
    QString m_smartKind;       // justAdded | justOpened | today | lastHours | withinDays | todayModality
    int m_smartValue = 0;      // hours (lastHours) or days (withinDays)
    QString m_smartModality;   // todayModality

    DicomListener *m_listener = nullptr;
    AutoQuery *m_autoQuery = nullptr;
    TransferLogDialog *m_transferLog = nullptr;
    QueryRetrieveDialog *m_queryDialog = nullptr;
    QListWidget *m_activityList = nullptr;
    QLabel *m_activityHeader = nullptr;
    QTimer *m_activityClock = nullptr;
    QString m_receiveActivity;
    QString m_autoPullActivity;
    int m_receiveCount = 0;
    bool m_scanRunning = false;
    bool m_pendingScanRoute = false;
    QStringList m_pendingScanPaths;
    bool m_autoQueryWired = false;
    bool m_quitting = false;
    QSystemTrayIcon *m_tray = nullptr;
    QLocalServer *m_launchServer = nullptr;
    void setupBackgroundStay();
};
