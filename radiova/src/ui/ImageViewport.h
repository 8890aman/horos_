#pragma once

#include "../core/RoiStore.h"

#include <QColor>
#include <QImage>
#include <QPair>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QStringList>
#include <QTransform>
#include <QVector>
#include <QWidget>

#include <functional>

class QContextMenuEvent;
class QEnterEvent;
class QLineEdit;
class QPainter;
class QToolButton;

class ImageViewport : public QWidget
{
    Q_OBJECT

public:
    enum class ToolMode {
        WindowLevel,
        Pan,
        Zoom,
        Measure,
        Angle,
        Rectangle,
        Oval,
        Text,
        Arrow,
        Polygon,
        Brush,
        Rotate,
        Point,
        OpenPolygon,
        DynamicAngle,
        PerpendicularAxis,
        Select,
        Repulsor,
        TTGT,
        FusionWl,
        LayerRoi,
        GrowRegion,
        Scroll,
        Cobb,
        Loupe
    };

    void setRightToolMode(ToolMode mode);

    enum class AnnotationLevel { Full, Basic, GraphicsOnly, None };
    enum class PropagateMode { AllSlices, Forward, Backward };
    enum class MorphOp { Erode, Dilate, Open, Close };

    explicit ImageViewport(QWidget *parent = nullptr);

    void setImage(const QImage &image);
    void setFusionImage(const QImage &image, double opacity);
    void setOverlayLines(const QStringList &lines);
    struct CornerOverlay {
        bool enabled = false;
        bool showPatientName = true;
        QString imageSize;
        QString windowLevel;
        QString patientName;
        QString patientDetail;
        QString studyDescription;
        QString seriesDescription;
        QString seriesId;
        QString imagePosition;
        QString compression;
        QString thickness;
        QString plane;
        bool studyToday = false;
        QStringList lowerRight;
    };
    void setCornerOverlay(const CornerOverlay &overlay);
    void setDetachOverlayVisible(bool visible);
    void setPatientGeometry(bool valid, const double origin[3], const double rowDirection[3], const double columnDirection[3]);
    void setToolMode(ToolMode mode);
    void setAnnotationLevel(AnnotationLevel level);
    void resetView();
    void zoomIn();
    void zoomOut();
    void rotateClockwise();
    void setRotationDegrees(double degrees);
    void flipHorizontal();
    void flipVertical();
    double userZoom() const { return m_userZoom; }
    double rotationDegrees() const { return m_rotationDegrees; }
    QPointF panOffset() const { return m_panOffset; }
    bool flippedHorizontally() const { return m_flipH; }
    bool flippedVertically() const { return m_flipV; }
    void setViewTransform(double zoom, double rotationDegrees, const QPointF &pan, bool flipH, bool flipV);
    void clearMeasurements();
    void undoLastRoi();
    void setCurrentSlice(int slice);
    void setPixelSpacing(double rowSpacing, double columnSpacing);
    void setEdgeLetters(const QString &right, const QString &down) { m_rightLetter = right; m_downLetter = down; update(); }
    void setCrossReferenceLines(const QVector<QPair<QPointF, QPointF>> &lines);
    void setRoiDisplay(bool nameOnly, bool infoIfSelected, bool cobbAngle);
    void addLengthMeasurement(const QPointF &start, const QPointF &end);
    int lengthMeasurementCount() const;
    QString lengthMeasurementCaption(int index) const;
    void setRoiStroke(int thickness, int fontSize);
    void clearAllAnnotations();
    int deleteAnnotationsNamed(const QString &name);
    void selectAllAnnotations(bool selected);
    bool flipSelectedRoi(bool horizontal);
    void setSelectedLocked(bool locked);
    void setSelectedSelectable(bool selectable);
    void setAllSelectable(bool selectable);
    void adjustSelectedThickness(int delta);
    QString selectedRoiInfo() const;
    bool convertSelectedBrushPolygon();
    int deleteGeneratedRois();
    void setPixelValueProvider(std::function<bool(int, int, double &)> provider);
    void setVolumeProvider(std::function<bool(int, int, int, double &)> provider); // (slice, x, y, value)
    void setPixelWriter(std::function<bool(int, int, int, double)> writer);       // (slice, x, y, value)
    void setSliceCount(int count);
    void setSliceSpacing(double spacing); // mm between adjacent slices, for ROI volume
    int sliceCount() const;
    int annotationCount() const;
    int selectedAnnotationIndex() const;

    struct OverlayHit
    {
        bool found = false;
        bool measurement = false;
        int index = -1;
    };
    OverlayHit overlayAt(const QPoint &viewPos) const;
    QString overlayMenuTitle(const OverlayHit &hit) const;
    void selectOverlay(const OverlayHit &hit);
    bool removeOverlay(const OverlayHit &hit);
    void setContextMenuBlocked(bool blocked);

    // ROI Manager support
    int annotationSlice(int index) const;
    QString annotationName(int index) const;
    QString annotationTypeNameAt(int index) const;
    int annotationGroupId(int index) const;
    void selectAnnotation(int index);              // selects and jumps to its slice
    bool removeAnnotation(int index);
    void renameAnnotation(int index, const QString &name);
    QImage currentImage() const;

    // ROI persistence (radiova-rois JSON sidecar, see core/RoiStore.h).
    bool saveAnnotations(const QString &filePath);
    bool loadAnnotations(const QString &filePath);   // replaces current ROIs
    bool hasSavedAnnotations(const QString &filePath) const;
    bool exportRois(const QString &filePath);
    bool importRois(const QString &filePath);        // merges into current ROIs

    // Serialized access for cross-pane merge/sync in tiled viewers.
    QVector<RoiStore::RoiEntry> roiEntries() const;
    QVector<RoiStore::Measurement> measurementEntries() const;
    void replaceAnnotations(const QVector<RoiStore::RoiEntry> &rois,
                            const QVector<RoiStore::Measurement> &measurements);

    int propagateRoi(int annotationIndex, PropagateMode mode);      // returns copies created
    int generateMissingRois(int annotationIndex);                   // returns slices filled
    QString roiVolumeText(int annotationIndex) const;
    void groupSelected(const QVector<int> &annotationIndices);
    void ungroup(int annotationIndex);
    int mergeSelected(const QVector<int> &annotationIndices);       // union → Polygon, or -1
    QVector<int> roiHistogram(int annotationIndex, double *minValue = nullptr, double *maxValue = nullptr) const;
    int startGrowRegion(const QPointF &seed, double lowerBound, double upperBound); // HU rel. to seed
    int growRegion3D(const QPointF &seed, double lowerBound, double upperBound);    // needs setVolumeProvider
    bool morphRoi(int annotationIndex, MorphOp op, int radiusPx);
    bool setPixelsInside(int annotationIndex, double hu);           // needs setPixelWriter

signals:
    void sliceDelta(int delta);
    void annotationsChanged();
    void growSeedClicked(const QPointF &imagePos);
    void windowLevelDelta(int dx, int dy);
    void fusionWindowDelta(int dx, int dy);
    void activated();
    void contextMenuRequested(const QPoint &globalPos, const QPoint &viewPos);
    void orientationMenuRequested(const QPoint &globalPos);
    void detachRequested();
    void expandToggleRequested();
    void viewAdjusted();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void placeDetachButton();

    struct MeasurementLine
    {
        QPointF start;
        QPointF end;
        int slice = 0;
        QPointF labelOffset = QPointF(9, -22);
        bool labelMoved = false;
        QColor color;
    };

    enum class AnnotationType { Angle, Rectangle, Oval, Text, Arrow, Polygon, Brush, Point, OpenPolygon, DynamicAngle, PerpendicularAxis, Pencil, TTGT, LayerRoi, Cobb };
    struct Annotation
    {
        AnnotationType type = AnnotationType::Angle;
        QVector<QPointF> points;
        QString text;
        int slice = 0;
        QPointF labelOffset = QPointF(8, -18); // viewport px, Horos-style draggable label
        int groupId = 0;                       // 0 = ungrouped
        bool locked = false;
        bool selectable = true;
        bool generated = false;
        int thickness = 2;
    };

    struct UndoEntry
    {
        bool isMeasurement = true;
        int slice = 0;
    };

    struct Selection
    {
        bool isMeasurement = false;
        int index = -1;
        int handleIndex = -1;
        bool draggingBody = false;
    };

    double fitScale() const;
    QTransform imageTransform() const;
    void applyZoomFactor(double factor);
    QPointF viewportToImage(const QPointF &point) const;
    QPointF imageToViewport(const QPointF &point) const;
    QString measurementText(const MeasurementLine &line) const;
    const MeasurementLine *previousLength(const MeasurementLine &line) const;
    double cobbAngleDegrees(const MeasurementLine &first, const MeasurementLine &second) const;
    double calibratedLength(const QVector<QPointF> &points, bool closed) const;
    QString annotationText(const Annotation &annotation) const;
    QString roiStatsText(const Annotation &annotation) const;
    void paintAnnotation(QPainter &painter, const Annotation &annotation) const;
    void finishClickAnnotationIfReady();
    void addClickPoint(const QPointF &point);
    bool isClickTool() const;
    void openTextEditor(const QPointF &imagePos, int annotationIndex);
    void commitTextEditor();
    bool eventFilter(QObject *watched, QEvent *event) override;
    int labelAt(const QPointF &viewPos) const;
    int measurementLabelAt(const QPointF &viewPos) const;
    QRectF labelRectFor(const Annotation &annotation, const QFontMetrics &metrics) const;
    QRectF measurementLabelRect(const MeasurementLine &line, const QFontMetrics &metrics) const;
    QFont roiLabelFont() const;
    void appendMeasurement(const MeasurementLine &line);
    void appendAnnotation(const Annotation &annotation);
    bool roisVisible() const;
    bool isClosedRoiType(AnnotationType type) const;
    double selectionTolerance() const;
    double distToSegment(const QPointF &point, const QPointF &a, const QPointF &b) const;
    bool pointInPolygon(const QVector<QPointF> &polygon, const QPointF &point) const;
    QVector<QPair<QPointF, QPointF>> roiSegments(const Annotation &annotation) const;
    bool closedShapeHit(const Annotation &annotation, const QPointF &imagePos, double tolerance) const;
    bool openShapeHit(const Annotation &annotation, const QPointF &imagePos, double tolerance) const;
    QVector<QPointF> roiHandles(const Annotation &annotation) const;
    int handleIndexAt(const QVector<QPointF> &handles, const QPointF &viewPos) const;
    bool selectionValid() const;
    Selection hitTestSelection(const QPointF &viewPos) const;
    void moveSelectedVertex(const QPointF &imagePos);
    void translateSelected(const QPointF &delta);
    void deleteSelection();
    void drawSelection(QPainter &painter) const;
    QVector<QPointF> shapeToPolygon(const Annotation &annotation) const;
    int pickRepulseTarget(const QPointF &imagePos) const;
    void repulseStroke(const QPointF &center);
    const QImage &invertedLensImage() const;
    QString annotationTypeName(AnnotationType type) const;
    bool annotationTypeFromName(const QString &name, AnnotationType &type) const;
    QVector<QPointF> closedRoiPolygon(const Annotation &annotation) const;
    QImage roiMask(const Annotation &annotation) const;
    bool sameRoiSeries(const Annotation &a, const Annotation &b) const;
    double roiAreaPx(const Annotation &annotation) const;
    bool pixelValue(int slice, int x, int y, double &value) const;
    int maxRoiSlice() const;
    bool loadRoiFile(const QString &filePath, bool replace);
    int growRegionOnSlice(const QPointF &seed, double lowerBound, double upperBound,
                          QVector<QPoint> &filled) const;

    QImage m_image;
    QImage m_fusionImage;
    double m_fusionOpacity = 0.5;
    mutable QImage m_lensImage;
    mutable bool m_lensDirty = true;
    QStringList m_overlayLines;
    CornerOverlay m_cornerOverlay;
    QRect m_orientationHitRect;
    QRect m_detachHitRect;
    bool m_detachOverlayVisible = false;
    QToolButton *m_detachButton = nullptr;
    QPointF m_overlayMouse;
    bool m_overlayMouseValid = false;
    bool m_patientGeometryValid = false;
    double m_patientOrigin[3] = {0.0, 0.0, 0.0};
    double m_patientRow[3] = {1.0, 0.0, 0.0};
    double m_patientColumn[3] = {0.0, 1.0, 0.0};
    ToolMode m_toolMode = ToolMode::WindowLevel;
    ToolMode m_rightToolMode = ToolMode::Zoom;
    ToolMode m_savedLeftTool = ToolMode::WindowLevel;
    bool m_usingRightTool = false;
    int m_scrollAccum = 0;
    AnnotationLevel m_annotationLevel = AnnotationLevel::Full;
    double m_userZoom = 1.0;
    double m_rotationDegrees = 0.0;
    bool m_flipH = false;
    bool m_flipV = false;
    QPointF m_panOffset;
    QPoint m_lastMousePos;
    bool m_dragging = false;
    bool m_modifierRotate = false;
    bool m_measuring = false;
    MeasurementLine m_activeMeasurement;
    QVector<MeasurementLine> m_measurements;
    QVector<Annotation> m_annotations;
    QVector<UndoEntry> m_undoHistory;
    int m_currentSlice = 0;
    Annotation m_activeAnnotation;
    QVector<QPointF> m_clickPoints;
    QPointF m_hoverImagePos;
    bool m_hoverValid = false;
    QLineEdit *m_textEditor = nullptr;
    QPointF m_textEditorImagePos;
    int m_textEditorIndex = -1;
    bool m_textEditorCancelled = false;
    int m_labelDragIndex = -1;
    bool m_labelDragMeasurement = false;
    QPointF m_labelDragStart;
    QPointF m_labelDragOrigin;
    bool m_drawingAnnotation = false;
    bool m_polygonBuilding = false;
    double m_rowSpacing = 1.0;
    double m_columnSpacing = 1.0;
    // Patient direction at the right and bottom image edges (axial by default).
    QString m_rightLetter = QStringLiteral("L");
    QString m_downLetter = QStringLiteral("P");
    bool m_hasPixelSpacing = false;
    std::function<bool(int, int, double &)> m_pixelValueProvider;
    std::function<bool(int, int, int, double &)> m_volumeProvider;
    std::function<bool(int, int, int, double)> m_pixelWriter;
    int m_sliceCount = 0;
    double m_sliceSpacing = 1.0;
    int m_nextGroupId = 0;
    Selection m_selection;
    bool m_selDragging = false;
    QPointF m_selLastImage;
    bool m_repulsing = false;
    int m_repulseIndex = -1;
    QPoint m_rightPressPos;
    bool m_rightPressed = false;
    bool m_rightDragged = false;
    bool m_contextMenuBlocked = false;
    bool m_contextMenuEmitted = false;
    QVector<QPair<QPointF, QPointF>> m_crossLines;
    bool m_roiNameOnly = false;
    bool m_roiInfoIfSelected = false;
    bool m_displayCobb = true;
    int m_roiThickness = 2;
    int m_roiFontSize = 11;
    QPointF m_loupeImagePos;
    bool m_loupeVisible = false;
};
