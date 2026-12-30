#pragma once

#include "../core/DicomImageReader.h"
#include "../core/StudyRecord.h"
#include "ViewerOverlay.h"

#include <QMainWindow>
#include <QJsonObject>
#include <QPair>
#include <QPointF>
#include <QPolygonF>
#include <QSize>
#include <QVector>

#include <vtkBoxRepresentation.h>
#include <vtkBoxWidget2.h>
#include <vtkColorTransferFunction.h>
#include <vtkImageData.h>
#include <vtkPiecewiseFunction.h>
#include <vtkOrientationMarkerWidget.h>
#include <vtkPlanes.h>
#include <vtkRenderer.h>
#include <vtkSmartPointer.h>
#include <vtkSmartVolumeMapper.h>
#include <vtkVolume.h>
#include <vtkVolumeProperty.h>

#include <array>

class QAction;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QMenu;
class QSlider;
class QTimer;
class QVTKOpenGLStereoWidget;
class Viewport3DTools;

class VolumeRenderWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit VolumeRenderWindow(const StudyRecord &record, QWidget *parent = nullptr);
    ~VolumeRenderWindow() override;
    void setPresetIndex(int index);
    // 3D Viewer menu: the scissor editing saved for this series.
    bool saveScissorEditing();
    bool loadScissorEditing();
    // 3D Viewer menu: named presets of the current rendering state.
    void savePreset();
    enum class Stereo { Off, RedCyan, RedBlue, SideBySide };
    void setStereo(Stereo mode);
    void savePresetAs(const QString &name);
    void selectPreset();
protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;
    bool event(QEvent *event) override;
private:
    void updateTransferFunctions();
    void setOrientation(int orientation);
    void applyHorosCamera(bool frameVolume = true);
    void rebuildRenderVolume();
    DicomImageReader::VolumeData makeRenderVolume(int quality) const;
    void applyQualitySettings();
    void resetCrop();
    void undoCut();
    bool takeUndoKey(QEvent *event);
    void restoreVolume();
    // One scissor lasso or bone click, kept so it can be re-applied.
    struct SculptStep
    {
        bool bone = false;
        bool inside = true;
        double seed[3] = {0.0, 0.0, 0.0};
        QPolygonF lasso;
        QSize view;
        std::array<double, 16> projection{};
    };
    static constexpr int kBoneSeedHu = 200;
    static constexpr int kBoneGrowHu = 150;
    static constexpr int kBuiltInPresets = 11;

    void performScissorCut(const QPolygonF &polygon, bool inside);
    void showCutMenu(const QPoint &globalPos);
    void removeBoneAt(const QPointF &position);
    void addSculpt(const SculptStep &step);
    // Runs of removed voxels (start, length). Their values are in m_originalVoxels.
    using Edits = QVector<QPair<size_t, quint32>>;
    Edits applySculpt(const SculptStep &step);
    void setDragging(bool dragging);
    void syncOverlayGeometry();
    void refreshCornerOverlay();
    void setMouseTool(int tool);
    void windowLevelDrag(double dx, double dy);
    void setWindow(double level, double width);
    void chooseWindow(int item);
    QJsonObject presetState() const;
    void applyPresetState(const QJsonObject &state);
    void refreshPresetList();
    // tCamera3D: fly-through along the current view direction.
    void setFlyThrough(bool on);
    void flyStep();
    static void boxInteraction(vtkObject *caller, unsigned long event, void *clientData, void *callData);
    static void interactionStateChanged(vtkObject *caller, unsigned long event, void *clientData, void *callData);

    StudyRecord m_record;
    DicomImageReader m_reader;
    DicomImageReader::VolumeData m_volume;
    DicomImageReader::VolumeData m_renderVolume;
    std::vector<int16_t> m_originalVoxels;
    QVector<Edits> m_undoStack;
    QWidget *m_glContainer = nullptr;
    QVTKOpenGLStereoWidget *m_vtkWidget = nullptr;
    QComboBox *m_presetCombo = nullptr;
    QComboBox *m_projectionCombo = nullptr;
    vtkSmartPointer<vtkRenderer> m_renderer;
    ViewerVtkCorners m_corners;
    vtkSmartPointer<vtkSmartVolumeMapper> m_mapper;
    vtkSmartPointer<vtkVolumeProperty> m_property;
    vtkSmartPointer<vtkColorTransferFunction> m_color;
    vtkSmartPointer<vtkPiecewiseFunction> m_opacity;
    vtkSmartPointer<vtkVolume> m_actor;
    vtkSmartPointer<vtkOrientationMarkerWidget> m_orientationWidget;
    bool m_orientationCubeVisible = true;
    vtkSmartPointer<vtkImageData> m_imageData;
    vtkSmartPointer<vtkBoxWidget2> m_boxWidget;
    vtkSmartPointer<vtkBoxRepresentation> m_boxRep;
    vtkSmartPointer<vtkPlanes> m_clipPlanes;
    int m_presetIndex = 0;
    int m_clutIndex = 1;
    bool m_linearOpacity = false;
    bool m_shadingEnabled = true;
    QLabel *m_shadeValues = nullptr;
    int m_shift = 0;
    int m_ww = 0;
    int m_qualityIndex = 2;
    Viewport3DTools *m_tools = nullptr;
    QComboBox *m_wlPopup = nullptr;
    QComboBox *m_clutPopup = nullptr;
    QComboBox *m_opacityPopup = nullptr;
    double m_baseWL = 0.0;
    double m_baseWW = 1.0;
    bool m_clutChosen = false;
    bool m_opacityChosen = false;
    bool m_userShading = false;
    std::array<double, 4> m_shading{};
    int m_shadows = 0;
    QCheckBox *m_shadeBox = nullptr;
    QSlider *m_shadowSlider = nullptr;
    QButtonGroup *m_toolGroup = nullptr;
    QVector<SculptStep> m_sculpt;
    bool m_interacting = false;
    // Fly-through state: timer + saved orbit camera restored on stop.
    QTimer *m_flyTimer = nullptr;
    QAction *m_flyAction = nullptr;
    QSlider *m_flySpeed = nullptr;
    bool m_flying = false;
    bool m_flyEntered = false;
    double m_flySavedPos[3] = {0.0, 0.0, 0.0};
    double m_flySavedFocal[3] = {0.0, 0.0, 0.0};
    double m_flySavedUp[3] = {0.0, 1.0, 0.0};
    bool m_cameraFramed = false;
};
