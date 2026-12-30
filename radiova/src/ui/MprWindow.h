#pragma once

#include "../core/DicomImageReader.h"
#include "../core/StudyRecord.h"
#include "ViewerOverlay.h"

#include <QMainWindow>
#include <QPointF>
#include <QPolygonF>
#include <QString>
#include <QVector>
#include <QVector3D>
#include <QWidget>

class QAction;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QMenu;
class QSlider;
class QTimer;

class MprSliceView : public QWidget
{
    Q_OBJECT
public:
    enum class Plane { Axial, Coronal, Sagittal };
    // Navigate = normal crosshair/rotate behaviour; Point = clicks report tool
    // positions (3D fiducial); Cpr = clicks accumulate a curved-MPR path;
    // Measure = left-drag draws a persistent mm ruler line.
    enum class Tool { Navigate, Point, Cpr, Wl, Measure, Move, Zoom, Scroll, Rotate };
    explicit MprSliceView(Plane plane, QWidget *parent = nullptr);
    void setContent(const QImage &image, double spacingU, double spacingV, double crossU, double crossV,
                    int slice, int count, double wl, double ww, bool crosshairs,
                    const QPointF &lineDirA, const QPointF &lineDirB, double tiltDegrees = 0.0,
                    double sliceOffsetMm = 0.0);
    void setTool(Tool tool);
    // World-space in-plane axes — used to paint A/P/R/L/S/I edge letters.
    void setPlaneAxes(const QVector3D &u, const QVector3D &v);
    void resetView();        // clears per-pane zoom + pan + display rotation
    void setZoom(double zoom);
    double zoom() const { return m_zoom; }
    // Projected mouse-position marker, in image pixel coordinates.
    void setMouseMarker(bool visible, const QPointF &imagePos);
    void setViewRotation(double degrees);
    void rotateViewBy(double degrees);
    double viewRotation() const { return m_viewRotation; }
    void clearMeasurement(); // removes the stored ruler line
    // imagePos/label: fiducial cross + text in image pixel coordinates.
    void setFiducial(bool visible, const QPointF &imagePos, const QString &label);
    // imagePath: CPR path polyline in image pixel coordinates (rubber line to
    // the hover position is drawn by the view itself while Tool::Cpr is armed).
    void setPathOverlay(const QPolygonF &curvePx, const QPolygonF &nodePx, const QVector<char> &nodeOnPlane);
    void setCprCreating(bool creating);
    void setCornerText(const ViewerCornerText &text);
    void setRawPlane(const double *values, int size);
    void setPatientMapper(const DicomImageReader *reader, const DicomImageReader::VolumeData *volume);
    void setPlaneMillimetres(const QVector3D &origin, const QVector3D &u, const QVector3D &v, double stepU, double stepV);
    Plane plane() const { return m_plane; }
signals:
    void crosshairMoved(double u, double v);
    void planeRotated(double deltaDegrees);
    void sliceDelta(int delta);
    void windowDelta(int dx, int dy);
    void interactionStateChanged(bool active);
    void toolClicked(double u, double v);
    void pathFinished(double u, double v);
    void zoomChanged();
    void mousePositionMoved(double u, double v);
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
private:
    QPointF imagePoint(const QPointF &pos) const;
    QRectF imageRect() const;
    QPointF crosshairScreenPos() const;
    QVector<QPointF> rotationDots() const;
    int crosshairHit(const QPointF &pos) const;
    void zoomAt(const QPointF &pos, double factor);
    QPointF unrotatedPos(const QPointF &pos) const;
    QPointF rotatedPos(const QPointF &pos) const;
    QVector3D screenAxis(const QPointF &screenDir) const;
    // Anatomical letter for a world-space direction (+x=L, +y=P, +z=S assumed).
    static QString edgeLetter(const QVector3D &dir);
    Plane m_plane;
    QImage m_image;
    double m_spacingU = 1.0, m_spacingV = 1.0, m_crossU = 0.0, m_crossV = 0.0, m_wl = 0.0, m_ww = 1.0;
    int m_slice = 0, m_count = 0;
    bool m_crosshairs = true;
    QPointF m_lineDirA{1.0, 0.0};
    QPointF m_lineDirB{0.0, 1.0};
    double m_tiltDegrees = 0.0;
    bool m_leftDragging = false;
    bool m_rotating = false;
    int m_hoverHandle = -1;
    ViewerCornerText m_cornerText;
    const double *m_rawValues = nullptr;
    int m_rawSize = 0;
    const DicomImageReader *m_patientReader = nullptr;
    const DicomImageReader::VolumeData *m_patientVolume = nullptr;
    QVector3D m_planeOriginMm;
    QVector3D m_planeU{1.0f, 0.0f, 0.0f};
    QVector3D m_planeV{0.0f, 1.0f, 0.0f};
    double m_stepU = 1.0;
    double m_stepV = 1.0;
    bool m_planeMmValid = false;
    double m_lastAngle = 0.0;
    QPoint m_lastPos;
    Tool m_tool = Tool::Navigate;
    bool m_fiducialVisible = false;
    QPointF m_fiducialPos;
    QString m_fiducialLabel;
    QPolygonF m_pathPx;
    QPolygonF m_pathNodesPx;
    QVector<char> m_pathNodeOnPlane;
    QPointF m_hoverImagePt;
    bool m_hoverInside = false;
    bool m_cprCreating = true;
    // Per-pane view transform: m_zoom scales the fitted image rect about the
    // pane centre, m_pan is a screen-pixel translation applied on top.
    double m_zoom = 1.0;
    QPointF m_pan{0.0, 0.0};
    bool m_panning = false;
    bool m_zooming = false;
    bool m_scrolling = false;
    bool m_viewRotating = false;
    double m_viewRotation = 0.0;
    double m_scrollAccum = 0.0;
    // In-plane world axes (mm) for the orientation letters on the pane edges.
    QVector3D m_axisU{1.0f, 0.0f, 0.0f}, m_axisV{0.0f, 1.0f, 0.0f};
    double m_sliceOffsetMm = 0.0;
    // Mouse-position projection marker, in image pixel coordinates.
    bool m_mouseMarkerVisible = false;
    QPointF m_mouseMarkerPos;
    // Measure tool state, in image pixel coordinates.
    bool m_measuring = false;
    bool m_measureValid = false;
    QPointF m_measureA, m_measureB;
};

class MprWindow : public QMainWindow
{
    Q_OBJECT
public:
    enum class Mode { Orthogonal, Volume, Curved };
    explicit MprWindow(const StudyRecord &record, QWidget *parent = nullptr, Mode mode = Mode::Orthogonal);
    Mode mode() const { return m_mode; }
    const StudyRecord &record() const { return m_record; }
    void updatePlanes();
    void rotatePlane(MprSliceView::Plane plane, double deltaDegrees);
    void resetMpr();
    void setCrosshairsVisible(bool visible);
    void setViewsPosition(int position);
    void setClutIndex(int index);
    void setSlabMode(int mode, int thickness);
    bool hasCurvedPath() const { return m_cprPath.size() >= 2; }
    bool saveCurvedPath(const QString &file) const;
    bool loadCurvedPath(const QString &file);
private:
    enum class Projection { Off, Mip, MinIp, Mean };
    struct PlaneFrame {
        QVector3D u;
        QVector3D v;
        QVector3D normal;
    };
    struct ResliceResult {
        QVector<double> vals;
        int size = 0;
    };
    // Raw HU resample of one plane (no windowing). Thread-safe: reads m_volume
    // and the plane geometry only, writes nothing.
    ResliceResult reslicePlane(MprSliceView::Plane plane, bool interactive, double fovU, double fovV) const;
    // Window + CLUT a raw resampled plane into a displayable QImage.
    QImage applyWindowClut(const QVector<double> &vals, int w, int h) const;
    int renderSize(bool interactive) const;
    // Rebuild m_planeImage[plane] from the cached raw data (WL/WW fast path).
    void rewindowPlane(MprSliceView::Plane plane);
    PlaneFrame planeBasis(MprSliceView::Plane plane) const;
    QVector3D volumeCenter() const;
    void planeFov(MprSliceView::Plane plane, double &fovU, double &fovV) const;
    QPointF crosshairPixel(MprSliceView::Plane plane, bool interactive, double fovU, double fovV) const;
    // Project a physical-mm point into a pane's image pixel coordinates.
    QPointF imagePixelForMm(MprSliceView::Plane plane, const QVector3D &mm, bool interactive, double fovU, double fovV) const;
    QPointF imagePixelForMm(MprSliceView::Plane plane, const QVector3D &mm) const;
    // Inverse of imagePixelForMm: image pixel -> physical mm on the plane
    // through m_centerMm.
    QVector3D mmForImagePixel(MprSliceView::Plane plane, double u, double v) const;
    QVector<QPointF> crossLineDirections(MprSliceView::Plane plane) const;
    void resetBases();
    void moveCrosshair(MprSliceView::Plane plane, double u, double v);
    void moveAlongNormal(MprSliceView::Plane plane, int steps);
    void setNormalPosition(MprSliceView::Plane plane, int index);
    void clampCenter();
    // Push fiducial + CPR path overlays into the three views.
    void updateOverlays();
    void placeFiducial(MprSliceView::Plane plane, double u, double v);
    void addCprPoint(MprSliceView::Plane plane, double u, double v);
    void stopCprCreation();
    void resumeCprCreation();
    void clearCprPath();
    void refreshCprViews();
    bool cprNodeNear(MprSliceView::Plane plane, double u, double v) const;
    QVector<QVector3D> sampleCprCurve() const;
    QImage buildStraightenedCpr() const;
    QImage buildStretchedCpr() const;
    QImage buildTransverseCpr(double relative) const;
    double sampleVolumeMm(const QVector3D &mm) const;
    QImage compositeImage() const;
    void exportDicom();
    void exportMovie();
    void emailComposite();
    void updateMousePosition(MprSliceView::Plane plane, double u, double v);
    void armTool(MprSliceView::Tool tool);
    void setViewRotation(double degrees);
    void rotateViewBy(double degrees);
    QVector<MprSliceView *> sliceViews() const;

    StudyRecord m_record;
    Mode m_mode = Mode::Orthogonal;
    DicomImageReader m_reader;
    DicomImageReader::VolumeData m_volume;
    MprSliceView *m_axial = nullptr;
    MprSliceView *m_coronal = nullptr;
    MprSliceView *m_sagittal = nullptr;
    QSlider *m_axialSlider = nullptr;
    QSlider *m_coronalSlider = nullptr;
    QSlider *m_sagittalSlider = nullptr;
    QVector3D m_centerMm;
    PlaneFrame m_basis[3];
    double m_angleMPR[3] = {0.0, 0.0, 0.0};
    double m_wl = 40.0, m_ww = 400.0;
    int m_obliqueDegrees = 0;
    int m_defaultSlabSamples = 1;
    int m_lod = 1;
    double m_cprAngle = 0.0;
    bool m_highRes = false;
    bool m_fusionEnabled = false;
    bool m_crosshairs = true;
    bool m_interacting = false;
    int m_clutIndex = 0;
    // 3D tools: fiducial marker (t3Dpoint) and curved-MPR path (tCurvedROI).
    QAction *m_wlAction = nullptr;
    QAction *m_moveAction = nullptr;
    QAction *m_zoomAction = nullptr;
    QAction *m_rotateAction = nullptr;
    QAction *m_scrollAction = nullptr;
    QAction *m_pointAction = nullptr;
    QAction *m_cprAction = nullptr;
    QAction *m_crossAction = nullptr;
    QAction *m_measureAction = nullptr;
    QWidget *m_cprView = nullptr;
    QWidget *m_axialPane = nullptr;
    QWidget *m_coronalPane = nullptr;
    QWidget *m_sagittalPane = nullptr;
    QAction *m_axisAction = nullptr;
    bool m_mousePosition = false;
    bool m_syncZoom = false;
    bool m_shadingEnabled = false;
    double m_shadeAmbient = 0.5, m_shadeDiffuse = 0.6, m_shadeSpecular = 0.6, m_shadeSpecularPower = 2.0;
    QSlider *m_cinePosSlider = nullptr;
    QTimer *m_cineTimer = nullptr;
    int m_cineIndex = 0;
    int m_cineFps = 10;
    bool m_fiducialSet = false;
    QVector3D m_fiducialMm;
    QVector<QVector3D> m_cprPath;
    bool m_cprCreating = true;
    bool m_cprStretched = false;
    MprSliceView::Plane m_cprPlane = MprSliceView::Plane::Axial;
    Projection m_projection = Projection::Mip;
    // Per-pane slab thickness in samples along the plane normal (0/1 = thin).
    int m_slabThickness[3] = {1, 1, 1};
    QComboBox *m_slabModeCombo = nullptr;
    QCheckBox *m_slabActiveCheck = nullptr;
    QSlider *m_slabSlider = nullptr;
    QLineEdit *m_slabEdit = nullptr;
    QSlider *m_paneSlabSliders[3] = {nullptr, nullptr, nullptr};
    QSlider *m_lodSlider = nullptr;
    // Dirty-plane tracking: bit i set => plane i needs a fresh reslice.
    int m_dirtyMask = 0x7;
    QImage m_planeImage[3];
    // Cached raw HU resample per plane for the zero-resample WL/WW path.
    QVector<double> m_rawVals[3];
    int m_rawSize[3] = {0, 0, 0};
    bool m_rawIsInteractive[3] = {false, false, false};
    // Cached FOV per plane (mm), refreshed once per updatePlanes() call.
    double m_fovU[3] = {0.0, 0.0, 0.0};
    double m_fovV[3] = {0.0, 0.0, 0.0};
};
