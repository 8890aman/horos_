#pragma once

#include "../core/DicomImageReader.h"
#include "../core/StudyRecord.h"
#include "ViewerOverlay.h"

#include <QMainWindow>
#include <QVector>
#include <QVector3D>

#include <vtkActor.h>
#include <vtkCellArray.h>
#include <vtkColorTransferFunction.h>
#include <vtkImageData.h>
#include <vtkPiecewiseFunction.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkRenderer.h>
#include <vtkSmartPointer.h>
#include <vtkSmartVolumeMapper.h>
#include <vtkVolume.h>
#include <vtkVolumeProperty.h>

class QAction;
class QSlider;
class QTimer;
class QVTKOpenGLStereoWidget;
class MprSliceView;

// 3D Endoscopy: the same GPU raycast pipeline as VolumeRenderWindow, but the
// camera lives inside the volume and flies along a waypoint path (Horos
// Endoscopy). Path = N auto waypoints along the current view direction
// clipped to the volume bounds; "Fly" interpolates pos+focal on a timer.
class EndoscopyWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit EndoscopyWindow(const StudyRecord &record, QWidget *parent = nullptr);
protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;
private:
    DicomImageReader::VolumeData makeRenderVolume() const;
    void updateTransferFunctions();
    // Build the fly path: 8 waypoints on the view-direction line through the
    // volume centre, clipped to the image bounds, shown as a cyan polyline.
    void buildPath();
    // Point at arc length s along m_path (wraps around the end).
    QVector3D pathPoint(double s) const;
    void setInside(bool on);   // snap the camera inside the volume
    void setFly(bool on);
    void flyStep();
    void setFastRender(bool fast);
    bool clampCameraInside();
    void syncOverlayGeometry();
    void refreshCornerOverlay();
    void updateMprViews(bool fast);
    void syncMprFromCamera(bool fast);

    StudyRecord m_record;
    DicomImageReader m_reader;
    DicomImageReader::VolumeData m_volume;
    DicomImageReader::VolumeData m_renderVolume;
    QWidget *m_glContainer = nullptr;
    QVTKOpenGLStereoWidget *m_vtkWidget = nullptr;
    QTimer *m_dprRestoreTimer = nullptr;
    QTimer *m_mprFinalTimer = nullptr;
    QTimer *m_cameraInsideTimer = nullptr;
    vtkSmartPointer<vtkRenderer> m_renderer;
    ViewerVtkCorners m_corners;
    vtkSmartPointer<vtkSmartVolumeMapper> m_mapper;
    vtkSmartPointer<vtkVolumeProperty> m_property;
    vtkSmartPointer<vtkColorTransferFunction> m_color;
    vtkSmartPointer<vtkPiecewiseFunction> m_opacity;
    vtkSmartPointer<vtkVolume> m_actor;
    vtkSmartPointer<vtkImageData> m_imageData;
    // Cyan fly-path overlay (world-space polyline).
    vtkSmartPointer<vtkActor> m_pathActor;
    vtkSmartPointer<vtkPolyData> m_pathData;
    vtkSmartPointer<vtkPoints> m_pathPoints;
    vtkSmartPointer<vtkCellArray> m_pathLines;
    QVector<QVector3D> m_path;
    double m_pathLen = 0.0;
    double m_flyS = 0.0;
    QTimer *m_flyTimer = nullptr;
    QAction *m_flyAction = nullptr;
    QAction *m_insideAction = nullptr;
    QSlider *m_speedSlider = nullptr;
    bool m_flying = false;
    MprSliceView *m_axialView = nullptr;
    MprSliceView *m_coronalView = nullptr;
    MprSliceView *m_sagittalView = nullptr;
    QVector3D m_mprCenterMm;
    double m_mprWl = 0.0;
    double m_vrWl = -300.0;
    double m_vrWw = 700.0;
    double m_mprWw = 1.0;
    int m_mprOutSize = 384;
    int m_flyTick = 0;
};
