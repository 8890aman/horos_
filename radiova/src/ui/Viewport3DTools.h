#pragma once

#include <QColor>
#include <QImage>
#include <QObject>
#include <QPointF>
#include <QPolygonF>
#include <QVector>

#include <vtkSmartPointer.h>
#include <vtkWeakPointer.h>

#include <array>
#include <functional>
#include <vector>

class QKeyEvent;
class QMouseEvent;
class QVTKOpenGLStereoWidget;
class vtkActor2D;
class vtkCellPicker;
class vtkProp;
class vtkRenderer;

// The Horos 3D mouse tools for one VTK view: camera moves, window/level drags,
// the sculpt lasso, and measurements anchored in patient space.
class Viewport3DTools : public QObject
{
public:
    enum Tool { WindowLevel = 0, Move, Zoom, Roll, Orbit, CameraRotate, Length, Point, Oval, Cut, Bone, Arrow };

    struct Hooks
    {
        std::function<void(double dx, double dy)> windowLevel;
        std::function<void(const QPolygonF &, bool inside)> lasso;
        // Right click with the scissor.
        std::function<void(const QPoint &globalPos)> cutMenu;
        std::function<void(const QPointF &)> click;
        // True when the press belongs to a VTK widget such as the crop cube.
        std::function<bool(const QPointF &)> passThrough;
        std::function<void()> dragStarted;
        std::function<void()> dragFinished;
    };

    Viewport3DTools(QVTKOpenGLStereoWidget *view, vtkRenderer *renderer, QObject *parent);
    ~Viewport3DTools() override;

    Hooks hooks;
    bool wheelZooms = false;

    void setTool(int tool);
    int tool() const { return m_tool; }
    int annotationCount() const { return int(m_annotations.size()); }
    QStringList annotationLabels() const;
    void removeLastAnnotation();
    // The scissor outline waits for the user to say which side to remove.
    bool hasOutline() const { return m_lasso.size() >= 3; }
    void applyOutline(bool inside);
    void clearOutline();
    // While outlining, a still picture stands in for the volume so each new
    // point draws at once. Call thaw() when the model changes.
    void thaw();
    QColor outlineColor() const { return m_outlineColor; }
    void setOutlineColor(const QColor &color);
    // Loads this view's measurements for the series and saves every change.
    void keepAnnotations(const QString &seriesKey, const QString &section);

    // QWidget::grab() leaves VTK views black; this reads their framebuffer.
    static QImage grabWithVtk(QWidget *target, const QRect &rect = QRect());
    // The current frame of one VTK view.
    static QImage grabView(QVTKOpenGLStereoWidget *view);

protected:
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    using World = std::array<double, 3>;
    // Patient-space geometry, plus the VTK props that draw it.
    struct Annotation
    {
        std::vector<std::vector<World>> lines;
        World anchor{};
        bool cross = false;
        QString text;
        QString label;
        std::vector<vtkSmartPointer<vtkProp>> props;
    };

    bool mousePress(QMouseEvent *event);
    bool mouseMove(QMouseEvent *event);
    bool mouseRelease(QMouseEvent *event);
    bool keyPress(QKeyEvent *event);

    void pan(double dx, double dy);
    void zoom(double dy);
    void roll(const QPointF &from, const QPointF &to);
    void orbit(double azimuth, double elevation);
    void turnCamera(double dx, double dy);
    void render();

    double renderScale() const;
    void toDisplay(const QPointF &position, double &x, double &y) const;
    QPointF toWidget(const World &world) const;
    World pick(const QPointF &position) const;
    World atDepth(const QPointF &position, const World &reference) const;

    Annotation buildMeasurement(int tool, const QPointF &from, const QPointF &to) const;
    void show(const Annotation &annotation);
    void hide(const Annotation &annotation);
    void makeProps(Annotation &annotation) const;
    void saveAnnotations() const;
    void updateLasso();
    // Camera and view size; an outline is only valid for the view it was drawn on.
    std::array<double, 14> viewState() const;
    void dropStaleOutline();
    void freeze();

    QVTKOpenGLStereoWidget *m_view = nullptr;
    vtkRenderer *m_renderer = nullptr;
    vtkSmartPointer<vtkCellPicker> m_picker;
    vtkSmartPointer<vtkActor2D> m_lassoActor;
    std::vector<Annotation> m_annotations;
    Annotation m_preview;
    QPolygonF m_lasso;
    std::array<double, 14> m_outlineView{};
    QColor m_outlineColor{77, 255, 0}; // Horos scissor green
    vtkWeakPointer<vtkRenderer> m_observed;
    unsigned long m_observer = 0;
    std::vector<vtkProp *> m_frozen; // volumes hidden behind the still picture
    QPointF m_press;
    QPointF m_last;
    int m_tool = Orbit;
    int m_drag = -1;
    int m_points = 0;
    QString m_seriesKey;
    QString m_section;
};
