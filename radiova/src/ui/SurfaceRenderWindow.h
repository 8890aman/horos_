#pragma once

#include "../core/DicomImageReader.h"
#include "../core/StudyRecord.h"
#include "ViewerOverlay.h"

#include <QMainWindow>

#include <vtkActor.h>
#include <vtkDecimatePro.h>
#include <vtkFlyingEdges3D.h>
#include <vtkImageData.h>
#include <vtkOrientationMarkerWidget.h>
#include <vtkPolyDataMapper.h>
#include <vtkPolyDataNormals.h>
#include <vtkRenderer.h>
#include <vtkSmartPointer.h>
#include <vtkSmoothPolyDataFilter.h>

class QComboBox;
class QSlider;
class QTimer;
class QVTKOpenGLStereoWidget;
class ViewerWindow;

// 3D Surface Rendering: vtkFlyingEdges3D isosurface of the volume at a HU
// threshold (tSR style). Same QVTKOpenGLStereoWidget + DPR-switch pattern as
// VolumeRenderWindow.
class SurfaceRenderWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit SurfaceRenderWindow(const StudyRecord &record, QWidget *parent = nullptr);
    ~SurfaceRenderWindow() override;
protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;
private:
    DicomImageReader::VolumeData makeRenderVolume() const;
    void rebuildSurface();
    void exportStl();
    void setFastRender(bool fast);
    void syncOverlayGeometry();
    void refreshCornerOverlay();
    void resetCamera();

    StudyRecord m_record;
    DicomImageReader m_reader;
    DicomImageReader::VolumeData m_volume;
    DicomImageReader::VolumeData m_renderVolume;
    QWidget *m_glContainer = nullptr;
    QVTKOpenGLStereoWidget *m_vtkWidget = nullptr;
    QTimer *m_dprRestoreTimer = nullptr;
    vtkSmartPointer<vtkRenderer> m_renderer;
    ViewerVtkCorners m_corners;
    vtkSmartPointer<vtkImageData> m_imageData;
    vtkSmartPointer<vtkFlyingEdges3D> m_contour;
    vtkSmartPointer<vtkDecimatePro> m_decimate;
    vtkSmartPointer<vtkSmoothPolyDataFilter> m_smooth;
    vtkSmartPointer<vtkPolyDataNormals> m_normals;
    vtkSmartPointer<vtkPolyDataMapper> m_mapper;
    vtkSmartPointer<vtkActor> m_actor;
    vtkSmartPointer<vtkFlyingEdges3D> m_contour2;
    vtkSmartPointer<vtkDecimatePro> m_decimate2;
    vtkSmartPointer<vtkSmoothPolyDataFilter> m_smooth2;
    vtkSmartPointer<vtkPolyDataNormals> m_normals2;
    vtkSmartPointer<vtkPolyDataMapper> m_mapper2;
    vtkSmartPointer<vtkActor> m_actor2;
    vtkSmartPointer<vtkOrientationMarkerWidget> m_orientationWidget;
    QComboBox *m_presetCombo = nullptr;
    QSlider *m_isoSlider = nullptr;
    double m_isoValue = 300.0;
    double m_isoValue2 = 40.0;
    bool m_secondContour = false;
    bool m_orientationCubeVisible = true;
    int m_smoothIterations = 15;
    int m_surfaceOpacity = 100;
    double m_decimateReduction = 0.5;
    double m_surfaceRed = 1.0;
    double m_surfaceGreen = 1.0;
    double m_surfaceBlue = 1.0;
};
