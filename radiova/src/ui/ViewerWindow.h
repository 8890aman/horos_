#pragma once

#include "../core/DicomImageReader.h"
#include "../core/PatientVolume.h"
#include "../core/StudyRecord.h"
#include "ImageViewport.h"

#include <QCloseEvent>
#include <QMainWindow>
#include <QPointer>
#include <QSet>
#include <QShowEvent>
#include <QTimer>
#include <QVector>

class QAction;
class QActionGroup;
class QKeyEvent;
class QComboBox;
class QRadioButton;
class QDockWidget;
class QGridLayout;
class QLabel;
class QListWidget;
class QProgressBar;
class QMenu;
class QPushButton;
class NavigatorWidget;
class QSlider;
class QStackedWidget;
class QToolButton;
class QTableWidget;
class QToolBar;
class QToolButton;
class ScreenCaptureSession;
class ViewerViewport;
class VolumeRenderWindow;

class ViewerWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit ViewerWindow(const StudyRecord &record, QWidget *parent = nullptr);
    ViewerWindow(const StudyRecord &record, const QVector<StudyRecord> &relatedSeries, QWidget *parent = nullptr);
    ~ViewerWindow() override;

    const StudyRecord &record() const;
    const QVector<StudyRecord> &relatedSeries() const;
    bool loadRecord(const StudyRecord &record);
    bool loadRecord(const StudyRecord &record, const QVector<StudyRecord> &relatedSeries);
    static const QVector<ViewerWindow *> &displayedViewers();
    void setTiling(int rows, int columns);
    void showDetached(int logicalSlice, double windowCenter, double windowWidth, int orientation = 0);
    void setAnnotationLevel(int level); // 0=Full 1=Basic 2=GraphicsOnly 3=None
    void playCine();
    void exportMovie();
    void applySyncedSlice(int logicalIndex);
    void openMpr(int mode);
    void openVolumeRendering(int presetIndex = -1);
    VolumeRenderWindow *openVolumeRenderingWindow() const; // null when none is open
    void saveCurvedPathFile();
    void loadCurvedPathFile();
    void openSurfaceRendering();
    void openEndoscopy();
    void runCommand(const QString &command);

protected:
    void showEvent(QShowEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void switchToRecord(const StudyRecord &record);
    void seriesDeltaRequested(int delta);
    void patientDeltaRequested(int delta);
    void compareRequested(const StudyRecord &other);

private slots:
    void showFrame(int index);
    void adjustWindowLevel(int dx, int dy);
    void stepSlice(int delta);
    void toggleCine(bool enabled);
    void exportCurrentFrame();
    void resetView();
    void showDicomTags();
    void activateSeries(int index);
    void navigateSeries(int delta);
    void openShutterPanel();
    void openCustomFilterDialog();
    void openSubtractionDialog();
    void propagateSettings();
    void setSliceSyncEnabled(bool enabled);
    void setPropagateEnabled(bool enabled);
    int nearestLogicalSlice(double location, int fallback) const;
    double syncLocationAt(int logicalIndex) const;
    void propagateLive();
    void applyPaneView(ViewerViewport *pane, const ViewerViewport *source);
    void applySortMode(int mode);
    void revertSeries();
    void runPlugin(const QString &path);
    void openRoiManager();
    void armGrowRegion(bool threeD);
    void runGrowRegion(const QPointF &imagePos);
    void applyToolMode(ImageViewport::ToolMode mode);
    void broadcastSliceSync();
    void showPaneContextMenu(const QPoint &globalPos, const QPoint &viewPos);
    void toggleFusion();
    void showReconstructionWindow(QWidget *window);
    void closeReconstructionWindow();
    void discardReconstructions();
    void restoreViewerChrome();

private:
    void buildUi();
    void buildActions();
    void populateSeriesPanel();
    void showDatabaseDrawer();
    bool loadCurrentSeries();
    void rebuildTiling();
    void detachPane(int pane);
    void togglePaneExpand(int pane);
    void syncTilingButtons();
    QIcon tilingIcon(int rows, int columns) const;
    void setActivePane(int pane);
    void setPaneFrame(int pane, int logicalIndex);
    void setStackBase(int base);
    void syncOtherPanes(int source, int delta);
    void paneStepSlice(int pane, int delta);
    void toggleFullScreen();
    void refreshPane(int pane);
    void refreshAllPanes();
    void updateOverlay();
    void updateWindowTitle();
    void updateFusionFrame();
    void updateFusionForPane(int pane);
    void adjustFusionWindowLevel(int dx, int dy);
    bool loadFusionSeries(int seriesIndex);
    void clearFusion();
    void showFusionProgress(int done, int total);
    void hideFusionProgress();
    void releaseFusionDropdown();
    PlaneGrid paneGrid(int pane) const;
    int paneCount() const;
    int paneSegmentStart(int pane) const;
    int paneSegmentSize(int pane) const;
    int physicalIndex(int logicalIndex) const;
    int logicalIndexForPhysical(int physical) const;
    double sliceSpacingMm() const;
    void syncRoisFrom(ViewerViewport *source);
    void distributeRoisFromDisk();
    void resetFrameOrder();
    QImage postProcessFrame(const QImage &image) const;
    void updateMetadataPanel();
    void applyHangingProtocol();
    void setOrientationPreset(int quarterTurns, bool flipH, bool flipV);
    void setViewerOrientation(int orientation);
    void setPaneOrientation(int pane, int orientation);
    int paneOrientation(int pane) const;
    int frameCountForOrientation(int orientation) const;
    int frameCountForPane(int pane) const;
    bool panesShareOrientation() const;
    void applyPaneOrientationGeometry(int pane);
    int displayFrameCount() const;
    bool ensureOrientationVolume();
    QImage orientedFrame(int orientation, int index) const;
    bool orientedPixel(int orientation, int index, int x, int y, double &value) const;
    void setImageRotation(double degrees);
    void flipImage(bool horizontal);
    void fillRotationMenu(QMenu *menu);
    void updateCrossReferences();
    void showThreeDPosition();
    void showRoiHistogram();
    void showRoiVolumeWindow();
    void showThickSlabPanel();
    void showFlyThruEditor();
    void openFourDViewer();
    void openCalciumScoring();
    void openPetCtOrthogonal();
    void calibrateResolution();
    void flipSeriesOrder();
    void applyColorConvert(int mode);
    void findKeyImage(int direction);
    void saveWorkspaceSr();
    void loadWorkspaceSr();
    void setDisplayCobb(bool on);
    void customizeViewerToolbar();
    void shiftSubtraction(int dx, int dy);
    void syncDisplayCombos();
    void receivePropagatedSettings(const ViewerWindow &source);
    ViewerViewport *activeViewport() const;
    static void appendTilingActions(QMenu *menu, QActionGroup *group, ViewerWindow *viewer);

    StudyRecord m_record;
    QVector<StudyRecord> m_relatedSeries;
    QString m_studyUid; // the study that was opened; others are comparisons
    int m_currentSeriesIndex = 0;
    DicomImageReader m_reader;
    ViewerViewport *m_viewport = nullptr;      // active pane
    QVector<ViewerViewport *> m_panes;
    QVector<int> m_paneFrames;                 // logical (sorted) index per pane
    QVector<double> m_paneSyncPos;             // sub-frame position while synced across planes
    QVector<int> m_paneOrientations;           // 0 axial, 1 coronal, 2 sagittal per pane
    int m_activePane = 0;
    int m_tileRows = 1;
    int m_tileColumns = 1;
    bool m_tilingChosenByUser = false;
    bool m_windowPlaced = false;
    bool m_keepFloating = false;
    bool m_paneExpanded = false;
    int m_savedTileRows = 1;
    int m_savedTileColumns = 1;
    int m_savedActivePane = 0;
    QVector<int> m_savedPaneFrames;
    QVector<int> m_savedPaneOrientations;
    QGridLayout *m_tileLayout = nullptr;
    QListWidget *m_seriesList = nullptr;
    QLabel *m_studyTitleLabel = nullptr;
    QLabel *m_studyMetaLabel = nullptr;
    QLabel *m_sidebarThumb = nullptr;
    QLabel *m_sidebarBadge = nullptr;
    QToolButton *m_sidebarEye = nullptr;
    QPushButton *m_drawerDatabase = nullptr;
    ScreenCaptureSession *m_screenCapture = nullptr;
    QToolButton *m_screenCaptureButton = nullptr;
    QVector<QToolButton *> m_tilingButtons;
    QSlider *m_sliceSlider = nullptr;
    QTimer m_cineTimer;
    QAction *m_cineAction = nullptr;
    QAction *m_keyImageAction = nullptr;
    QSet<int> m_keyFrames;                     // physical frame indices
    bool m_keyImagesOnly = false;
    DicomImageReader::ClutMode m_clutMode = DicomImageReader::ClutMode::Grayscale;
    DicomImageReader::SlabMode m_slabMode = DicomImageReader::SlabMode::None;
    int m_slabThickness = 1;
    bool m_loopCine = true;
    int m_cineFramesPerSecond = 12;
    double m_windowCenter = 128.0;
    double m_windowWidth = 256.0;
    int m_currentFrame = 0;                    // logical index of active pane
    QComboBox *m_fusionCombo = nullptr;
    QWidget *m_fusionProgress = nullptr;
    QProgressBar *m_fusionProgressBar = nullptr;
    QLabel *m_fusionProgressLabel = nullptr;
    bool m_fusionLoading = false;
    QComboBox *m_opacityCombo = nullptr;
    QSlider *m_fusionOpacitySlider = nullptr;
    QString m_changedBy;                       // plug-in whose result is on screen
    PatientVolume m_fusionVolume;              // placed in patient coordinates
    double m_fusionSuvFactor = 0.0;
    bool m_fusionUnregistered = false;
    int m_fusionSeriesIndex = -1;
    double m_fusionWindowCenter = 128.0;
    double m_fusionWindowWidth = 256.0;
    double m_fusionOpacity = 0.5;
    QVector<int> m_frameOrder;                 // logical -> physical frame index
    int m_annotationLevel = 0;
    ImageViewport::ToolMode m_toolMode = ImageViewport::ToolMode::WindowLevel;
    bool m_suvEnabled = false;

    struct ShutterMask
    {
        bool circleEnabled = false;
        QPointF circleCenter;                  // image pixels
        double circleRadius = 0.0;
        bool rectEnabled = false;
        QRectF rect;                           // image pixels
        bool active() const { return circleEnabled || rectEnabled; }
    } m_shutter;

    QVector<double> m_filterKernel;            // 9 taps, empty = off
    double m_filterDivisor = 1.0;
    double m_filterBias = 0.0;
    QActionGroup *m_filterGroup = nullptr;

    QComboBox *m_wlwwCombo = nullptr;
    QComboBox *m_clutCombo = nullptr;
    QComboBox *m_slabCombo = nullptr;
    QComboBox *m_annotationCombo = nullptr;
    QToolButton *m_seriesPopup = nullptr;
    QToolButton *m_roiToolButton = nullptr;
    QRadioButton *m_leftToolRadio = nullptr;
    QRadioButton *m_rightToolRadio = nullptr;
    QRadioButton *m_annotationRadios[4] = {};
    QToolButton *m_mouseToolButtons[6] = {};
    ImageViewport::ToolMode m_mouseToolModes[6] = {};
    ImageViewport::ToolMode m_rightToolMode = ImageViewport::ToolMode::Zoom;
    bool m_editRightTool = false;
    QList<QActionGroup *> m_tilingGroups;

    QDockWidget *m_navigatorDock = nullptr;
    NavigatorWidget *m_navigator = nullptr;
    QTimer m_navigatorTimer;
    QDockWidget *m_metadataDock = nullptr;
    QTableWidget *m_metadataTable = nullptr;

    QString m_roiPath;                    // .radiova-rois.json sidecar for the loaded series
    bool m_syncingRois = false;
    double m_growLower = 100.0;           // HU below seed
    double m_growUpper = 100.0;           // HU above seed
    bool m_grow3D = false;
    QAction *m_growAction = nullptr;
    QAction *m_syncAction = nullptr;
    QAction *m_propagateAction = nullptr;
    QAction *m_playAction = nullptr;
    bool m_syncEnabled = false;
    int m_syncMode = 0; // 0 off, 1 slice id absolute, 2 relative, 3 position, 4 ratio
    bool m_syncSameStudy = true;
    bool m_propagateWl = true;
    bool m_useVoiLut = true;
    bool m_displayOverlays = true;
    bool m_crossLines = true;
    int m_colorConvert = 0;
    int m_subShiftX = 0;
    int m_subShiftY = 0;
    bool m_roiNameOnly = false;
    bool m_roiInfoIfSelected = false;
    bool m_displayCobb = true;
    QAction *m_cobbAction = nullptr;
    QAction *m_cobbDisplayAction = nullptr;
    int m_roiThickness = 2;
    int m_roiFontSize = 11;
    QString m_defaultRoiName = QStringLiteral("ROI");
    QPointer<QWidget> m_threeDPanel;
    QPointer<QWidget> m_histogramWindow;
    QPointer<QWidget> m_roiVolumeWindow;
    QPointer<QWidget> m_thickSlabPanel;
    QPointer<QWidget> m_flyThruDialog;
    bool m_applyingSync = false;
    bool m_applyingPropagate = false;
    bool m_readyToPropagate = false;
    QVector<QPointer<QWidget>> m_reconstructions;
    QStackedWidget *m_viewStack = nullptr;
    QWidget *m_viewerPage = nullptr;
    QToolBar *m_viewerToolbar = nullptr;
    int m_viewerOrientation = 0; // 0 axial, 1 coronal, 2 sagittal
    DicomImageReader::VolumeData m_orientationVolume;
    QToolButton *m_orientButtons[3] = {};

    static QVector<ViewerWindow *> s_instances;
    static bool s_syncEnabled;
    static bool s_propagateEnabled;
};
