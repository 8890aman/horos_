#include "Viewport3DTools.h"
#include "SeriesState.h"

#include <QJsonArray>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QVTKOpenGLStereoWidget.h>
#include <QVTKOpenGLWindow.h>
#include <QWheelEvent>

#include <vtkActor2D.h>
#include <vtkCamera.h>
#include <vtkCellArray.h>
#include <vtkCellPicker.h>
#include <vtkCommand.h>
#include <vtkCoordinate.h>
#include <vtkMath.h>
#include <vtkImageData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper2D.h>
#include <vtkProperty2D.h>
#include <vtkRenderWindow.h>
#include <vtkRenderer.h>
#include <vtkTextActor.h>
#include <vtkTextProperty.h>
#include <vtkTexture.h>
#include <vtkVolume.h>
#include <vtkVolumeCollection.h>
#include <vtkWindowToImageFilter.h>

#include <algorithm>
#include <cmath>

namespace
{
constexpr double kPi = 3.14159265358979323846;

vtkSmartPointer<vtkActor2D> polylineActor(const std::vector<std::array<double, 3>> &points,
                                          bool worldCoordinates)
{
    vtkNew<vtkPoints> vtkpoints;
    for (const auto &p : points)
        vtkpoints->InsertNextPoint(p[0], p[1], p[2]);
    vtkNew<vtkCellArray> lines;
    lines->InsertNextCell(static_cast<vtkIdType>(points.size()));
    for (size_t i = 0; i < points.size(); ++i)
        lines->InsertCellPoint(static_cast<vtkIdType>(i));
    vtkNew<vtkPolyData> data;
    data->SetPoints(vtkpoints);
    data->SetLines(lines);
    vtkNew<vtkPolyDataMapper2D> mapper;
    mapper->SetInputData(data);
    vtkNew<vtkCoordinate> coordinate;
    if (worldCoordinates)
        coordinate->SetCoordinateSystemToWorld();
    else
        coordinate->SetCoordinateSystemToDisplay();
    mapper->SetTransformCoordinate(coordinate);
    auto actor = vtkSmartPointer<vtkActor2D>::New();
    actor->SetMapper(mapper);
    actor->GetProperty()->SetColor(1.0, 0.92, 0.25);
    actor->GetProperty()->SetLineWidth(2.0);
    return actor;
}

// Rendering a screenshot rounds the camera slightly, so no exact comparison.
bool sameView(const std::array<double, 14> &a, const std::array<double, 14> &b)
{
    for (size_t i = 0; i < a.size(); ++i)
        if (std::abs(a[i] - b[i]) > 1e-6 * std::max(1.0, std::abs(a[i])))
            return false;
    return true;
}

double distance(const std::array<double, 3> &a, const std::array<double, 3> &b)
{
    return std::sqrt(vtkMath::Distance2BetweenPoints(a.data(), b.data()));
}
}

Viewport3DTools::Viewport3DTools(QVTKOpenGLStereoWidget *view, vtkRenderer *renderer, QObject *parent)
    : QObject(parent), m_view(view), m_renderer(renderer)
{
    m_picker = vtkSmartPointer<vtkCellPicker>::New();
    m_picker->SetTolerance(0.002);
    m_picker->SetVolumeOpacityIsovalue(0.08);
    m_picker->PickClippingPlanesOn();
    // Mouse input lands on the embedded native window, which hands every event
    // to the VTK camera even when a filter on the widget swallowed it. Only a
    // filter on the window itself can keep the model still during a tool drag.
    m_view->embeddedOpenGLWindow()->installEventFilter(this);
    m_view->installEventFilter(this);
    m_observed = renderer;
    m_observer = renderer->AddObserver(vtkCommand::StartEvent, this, &Viewport3DTools::dropStaleOutline);
}

Viewport3DTools::~Viewport3DTools()
{
    if (m_observed)
        m_observed->RemoveObserver(m_observer);
}

void Viewport3DTools::setTool(int tool)
{
    m_tool = tool;
    m_drag = -1;
    hide(m_preview);
    m_preview = {};
    clearOutline();
    const Qt::CursorShape shape = tool == Move ? Qt::SizeAllCursor
        : (tool >= Length ? Qt::CrossCursor : Qt::ArrowCursor);
    m_view->setCursor(shape);
    render();
}

QStringList Viewport3DTools::annotationLabels() const
{
    QStringList labels;
    for (const Annotation &annotation : m_annotations)
        labels << annotation.label;
    return labels;
}

void Viewport3DTools::removeLastAnnotation()
{
    if (m_annotations.empty())
        return;
    hide(m_annotations.back());
    m_annotations.pop_back();
    saveAnnotations();
    render();
}

namespace
{
QJsonArray toJson(const std::array<double, 3> &p)
{
    return QJsonArray{p[0], p[1], p[2]};
}

std::array<double, 3> toWorld(const QJsonValue &value)
{
    const QJsonArray a = value.toArray();
    return {a.at(0).toDouble(), a.at(1).toDouble(), a.at(2).toDouble()};
}
}

void Viewport3DTools::saveAnnotations() const
{
    if (m_seriesKey.isEmpty())
        return;
    QJsonArray all;
    for (const Annotation &annotation : m_annotations) {
        QJsonArray lines;
        for (const auto &line : annotation.lines) {
            QJsonArray points;
            for (const World &point : line)
                points << toJson(point);
            lines << points;
        }
        all << QJsonObject{{QStringLiteral("label"), annotation.label}, {QStringLiteral("text"), annotation.text},
                           {QStringLiteral("anchor"), toJson(annotation.anchor)},
                           {QStringLiteral("cross"), annotation.cross}, {QStringLiteral("lines"), lines}};
    }
    SeriesState::save(m_seriesKey, m_section, all.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(all));
}

void Viewport3DTools::keepAnnotations(const QString &seriesKey, const QString &section)
{
    m_seriesKey = seriesKey;
    m_section = section;
    for (const QJsonValue &value : SeriesState::load(seriesKey, section).toArray()) {
        const QJsonObject object = value.toObject();
        Annotation annotation;
        annotation.label = object.value(QStringLiteral("label")).toString();
        annotation.text = object.value(QStringLiteral("text")).toString();
        annotation.anchor = toWorld(object.value(QStringLiteral("anchor")));
        annotation.cross = object.value(QStringLiteral("cross")).toBool();
        for (const QJsonValue &line : object.value(QStringLiteral("lines")).toArray()) {
            std::vector<World> points;
            for (const QJsonValue &point : line.toArray())
                points.push_back(toWorld(point));
            annotation.lines.push_back(points);
        }
        if (annotation.cross)
            m_points = std::max(m_points, annotation.label.toInt());
        makeProps(annotation);
        show(annotation);
        m_annotations.push_back(annotation);
    }
}

bool Viewport3DTools::eventFilter(QObject *object, QEvent *event)
{
    // Keep menu shortcuts from taking Return, Delete and Esc from a pending outline.
    if (event->type() == QEvent::ShortcutOverride && m_tool == Cut && !m_lasso.isEmpty()) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Delete
            || key == Qt::Key_Backspace || key == Qt::Key_Escape) {
            event->accept();
            return true;
        }
        return false;
    }
    if (event->type() == QEvent::KeyPress)
        return keyPress(static_cast<QKeyEvent *>(event));
    if (event->type() == QEvent::ContextMenu)
        return m_tool == Cut;
    // Mouse events forwarded on to the widget were already seen on the window.
    if (object == m_view)
        return false;
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick: // VTK treats a double click as a press
        return mousePress(static_cast<QMouseEvent *>(event));
    case QEvent::MouseMove:
        return mouseMove(static_cast<QMouseEvent *>(event));
    case QEvent::MouseButtonRelease:
        return mouseRelease(static_cast<QMouseEvent *>(event));
    case QEvent::Wheel:
        // Zooming would slide the model out from under a pending outline.
        if (!m_lasso.isEmpty())
            return true;
        if (!wheelZooms)
            return false;
        zoom(static_cast<QWheelEvent *>(event)->angleDelta().y() > 0 ? -12.0 : 12.0);
        return true;
    default:
        return false;
    }
}

bool Viewport3DTools::mousePress(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton)
        return false;
    if (m_tool == Cut && event->button() == Qt::RightButton)
        return true; // the menu opens on release
    int tool = m_tool;
    if (tool != Cut && tool != Bone) {
        if (event->modifiers() & Qt::AltModifier)
            tool = WindowLevel;
        else if (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))
            tool = Move;
        else if (event->button() == Qt::RightButton || (event->modifiers() & Qt::ShiftModifier))
            tool = Zoom;
    }
    if (tool != Cut && hooks.passThrough && hooks.passThrough(event->position())) {
        m_drag = -1;
        return false;
    }
    // Orbit stays on the VTK trackball, as does window/level where there is none.
    if (tool == Orbit || (tool == WindowLevel && !hooks.windowLevel)) {
        m_drag = -1;
        return false;
    }
    m_drag = tool;
    m_press = m_last = event->position();
    if (tool == Cut) {
        m_view->setFocus(Qt::MouseFocusReason); // Return, Delete and Esc come here
        // As in Horos, each click or drag adds to the outline.
        if (m_lasso.isEmpty()) {
            freeze();
            m_outlineView = viewState();
        }
        m_lasso << event->position();
        updateLasso();
    }
    if (hooks.dragStarted)
        hooks.dragStarted();
    return true;
}

bool Viewport3DTools::mouseMove(QMouseEvent *event)
{
    if (m_drag < 0 || !(event->buttons() & (Qt::LeftButton | Qt::RightButton)))
        return false;
    const QPointF now = event->position();
    const QPointF from = m_last;
    const double dx = now.x() - from.x();
    const double dy = now.y() - from.y();
    m_last = now;
    switch (m_drag) {
    case WindowLevel: hooks.windowLevel(dx, dy); break;
    case Move: pan(dx, dy); break;
    case Zoom: zoom(dy); break;
    case Roll: roll(from, now); break;
    case CameraRotate: turnCamera(dx, dy); break;
    case Cut:
        m_lasso << now;
        updateLasso();
        break;
    case Length:
    case Oval:
    case Arrow:
        hide(m_preview);
        m_preview = buildMeasurement(m_drag, m_press, now);
        show(m_preview);
        render();
        break;
    default:
        break;
    }
    return true;
}

bool Viewport3DTools::mouseRelease(QMouseEvent *event)
{
    if (m_tool == Cut && event->button() == Qt::RightButton) {
        if (m_drag < 0 && hooks.cutMenu)
            hooks.cutMenu(event->globalPosition().toPoint());
        return true;
    }
    if (m_drag < 0)
        return false;
    const int tool = m_drag;
    m_drag = -1;
    const QPointF now = event->position();
    const double moved = std::hypot(now.x() - m_press.x(), now.y() - m_press.y());
    if (tool == Cut) {
        if (moved >= 4.0) {
            m_lasso << now;
            updateLasso();
        }
    } else if (tool == Bone) {
        if (hooks.click && moved < 6.0)
            hooks.click(m_press);
    } else if (tool == Point) {
        if (moved < 6.0) {
            Annotation point = buildMeasurement(Point, m_press, m_press);
            point.label = QString::number(++m_points);
            point.text = QStringLiteral("  ") + point.label;
            makeProps(point);
            show(point);
            m_annotations.push_back(point);
            saveAnnotations();
            render();
        }
    } else if (tool == Length || tool == Oval || tool == Arrow) {
        hide(m_preview);
        m_preview = {};
        if (moved >= 4.0) {
            Annotation annotation = buildMeasurement(tool, m_press, now);
            show(annotation);
            m_annotations.push_back(annotation);
            saveAnnotations();
        }
        render();
    }
    if (hooks.dragFinished)
        hooks.dragFinished();
    return true;
}

bool Viewport3DTools::keyPress(QKeyEvent *event)
{
    if (m_tool == Cut) {
        // Horos: Return keeps the inside, Delete removes it, Esc drops the outline.
        switch (event->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter: applyOutline(false); return true;
        case Qt::Key_Delete:
        case Qt::Key_Backspace: applyOutline(true); return true;
        case Qt::Key_Escape:
            if (m_lasso.isEmpty())
                return false;
            clearOutline();
            return true;
        case Qt::Key_Left:
        case Qt::Key_Right:
        case Qt::Key_Up:
        case Qt::Key_Down:
            if (!m_lasso.isEmpty())
                return true;
            break;
        default:
            break;
        }
    }
    switch (event->key()) {
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (m_annotations.empty())
            return false;
        removeLastAnnotation();
        return true;
    case Qt::Key_Left: orbit(5.0, 0.0); return true;
    case Qt::Key_Right: orbit(-5.0, 0.0); return true;
    case Qt::Key_Up: orbit(0.0, -5.0); return true;
    case Qt::Key_Down: orbit(0.0, 5.0); return true;
    default:
        return false;
    }
}

void Viewport3DTools::render()
{
    m_renderer->ResetCameraClippingRange();
    m_view->renderWindow()->Render();
}

void Viewport3DTools::pan(double dx, double dy)
{
    vtkCamera *camera = m_renderer->GetActiveCamera();
    double position[3], focal[3], up[3], view[3], right[3];
    camera->GetPosition(position);
    camera->GetFocalPoint(focal);
    camera->GetViewUp(up);
    camera->GetDirectionOfProjection(view);
    vtkMath::Cross(view, up, right);
    if (vtkMath::Normalize(right) < 1e-9 || vtkMath::Normalize(up) < 1e-9)
        return;
    const double height = std::max(1, m_view->height());
    const double scale = camera->GetParallelProjection()
        ? (2.0 * camera->GetParallelScale() / height)
        : (2.0 * camera->GetDistance() * std::tan(vtkMath::RadiansFromDegrees(camera->GetViewAngle()) * 0.5) / height);
    // Dragging right moves the model right, so the camera moves the other way.
    for (int i = 0; i < 3; ++i) {
        const double shift = right[i] * (-dx * scale) + up[i] * (dy * scale);
        position[i] += shift;
        focal[i] += shift;
    }
    camera->SetPosition(position);
    camera->SetFocalPoint(focal);
    render();
}

void Viewport3DTools::zoom(double dy)
{
    vtkCamera *camera = m_renderer->GetActiveCamera();
    const double factor = std::exp(dy * 0.01);
    if (camera->GetParallelProjection())
        camera->SetParallelScale(std::max(1.0, camera->GetParallelScale() * factor));
    else
        camera->Dolly(1.0 / factor);
    render();
}

void Viewport3DTools::roll(const QPointF &from, const QPointF &to)
{
    const QPointF center(m_view->width() / 2.0, m_view->height() / 2.0);
    const double before = std::atan2(from.y() - center.y(), from.x() - center.x());
    const double after = std::atan2(to.y() - center.y(), to.x() - center.x());
    double delta = (after - before) * 180.0 / kPi;
    if (delta > 180.0)
        delta -= 360.0;
    if (delta < -180.0)
        delta += 360.0;
    // Screen angles grow clockwise, camera roll turns the model the other way.
    m_renderer->GetActiveCamera()->Roll(-delta);
    render();
}

void Viewport3DTools::orbit(double azimuth, double elevation)
{
    vtkCamera *camera = m_renderer->GetActiveCamera();
    camera->Azimuth(azimuth);
    camera->Elevation(elevation);
    camera->OrthogonalizeViewUp();
    render();
}

void Viewport3DTools::turnCamera(double dx, double dy)
{
    vtkCamera *camera = m_renderer->GetActiveCamera();
    camera->Yaw(dx * 0.2);
    camera->Pitch(dy * 0.2);
    camera->OrthogonalizeViewUp();
    render();
}

// Render pixels per widget pixel. Below the screen's ratio while a window
// renders its drag frames at low resolution.
double Viewport3DTools::renderScale() const
{
    return double(m_view->renderWindow()->GetSize()[0]) / std::max(1, m_view->width());
}

void Viewport3DTools::toDisplay(const QPointF &position, double &x, double &y) const
{
    // VTK display coords are render pixels from the bottom left.
    const double scale = renderScale();
    x = position.x() * scale;
    y = (m_view->height() - position.y()) * scale;
}

QPointF Viewport3DTools::toWidget(const World &world) const
{
    m_renderer->SetWorldPoint(world[0], world[1], world[2], 1.0);
    m_renderer->WorldToDisplay();
    const double *display = m_renderer->GetDisplayPoint();
    const double scale = renderScale();
    return QPointF(display[0] / scale, m_view->height() - display[1] / scale);
}

Viewport3DTools::World Viewport3DTools::atDepth(const QPointF &position, const World &reference) const
{
    m_renderer->SetWorldPoint(reference[0], reference[1], reference[2], 1.0);
    m_renderer->WorldToDisplay();
    const double depth = m_renderer->GetDisplayPoint()[2];
    double x = 0.0;
    double y = 0.0;
    toDisplay(position, x, y);
    m_renderer->SetDisplayPoint(x, y, depth);
    m_renderer->DisplayToWorld();
    double world[4];
    m_renderer->GetWorldPoint(world);
    const double w = world[3] != 0.0 ? world[3] : 1.0;
    return {world[0] / w, world[1] / w, world[2] / w};
}

// The visible surface under the cursor, or the focal plane over empty space.
Viewport3DTools::World Viewport3DTools::pick(const QPointF &position) const
{
    double x = 0.0;
    double y = 0.0;
    toDisplay(position, x, y);
    if (m_picker->Pick(x, y, 0.0, m_renderer)) {
        double world[3];
        m_picker->GetPickPosition(world);
        return {world[0], world[1], world[2]};
    }
    World focal;
    m_renderer->GetActiveCamera()->GetFocalPoint(focal.data());
    return atDepth(position, focal);
}

Viewport3DTools::Annotation Viewport3DTools::buildMeasurement(int tool, const QPointF &from, const QPointF &to) const
{
    Annotation annotation;
    if (tool == Point) {
        annotation.anchor = pick(from);
        annotation.cross = true;
        return annotation; // the caller numbers it and makes the props
    }
    if (tool == Length) {
        const World a = pick(from);
        const World b = pick(to);
        annotation.label = QStringLiteral("%1 mm").arg(distance(a, b), 0, 'f', 1);
        annotation.lines = {{a, b}};
        annotation.anchor = b;
        annotation.text = QStringLiteral("  ") + annotation.label;
    } else if (tool == Arrow) {
        // Horos arrows point where the drag started.
        const World tip = pick(from);
        const World tail = atDepth(to, tip);
        const QPointF tipAt = toWidget(tip);
        const double angle = std::atan2(to.y() - tipAt.y(), to.x() - tipAt.x());
        auto head = [&](double spread) {
            return atDepth(tipAt + 14.0 * QPointF(std::cos(angle + spread), std::sin(angle + spread)), tip);
        };
        annotation.lines = {{tail, tip}, {head(0.45), tip, head(-0.45)}};
        annotation.label = QStringLiteral("arrow");
    } else if (tool == Oval) {
        const QPointF centre = (from + to) / 2.0;
        const double rx = std::abs(to.x() - from.x()) / 2.0;
        const double ry = std::abs(to.y() - from.y()) / 2.0;
        const World at = pick(centre);
        std::vector<World> outline;
        for (int i = 0; i <= 72; ++i) {
            const double angle = i * 2.0 * kPi / 72.0;
            outline.push_back(atDepth(centre + QPointF(rx * std::cos(angle), ry * std::sin(angle)), at));
        }
        annotation.lines = {outline};
        const double width = distance(atDepth(centre - QPointF(rx, 0), at), atDepth(centre + QPointF(rx, 0), at));
        const double height = distance(atDepth(centre - QPointF(0, ry), at), atDepth(centre + QPointF(0, ry), at));
        annotation.label = QStringLiteral("%1 x %2 mm, %3 cm\u00B2")
                               .arg(width, 0, 'f', 1).arg(height, 0, 'f', 1)
                               .arg(kPi * width * height / 400.0, 0, 'f', 2);
        annotation.anchor = outline.front();
        annotation.text = QStringLiteral("  ") + annotation.label;
    }
    makeProps(annotation);
    return annotation;
}

void Viewport3DTools::makeProps(Annotation &annotation) const
{
    const qreal dpr = m_view->devicePixelRatioF();
    for (const auto &line : annotation.lines)
        annotation.props.push_back(polylineActor(line, true));
    if (annotation.cross) {
        // A screen-sized cross that stays on its patient position.
        const double arm = 6.0 * dpr;
        for (const auto &ends : {std::array<double, 4>{-arm, 0.0, arm, 0.0}, std::array<double, 4>{0.0, -arm, 0.0, arm}}) {
            auto cross = polylineActor({{ends[0], ends[1], 0.0}, {ends[2], ends[3], 0.0}}, false);
            vtkPolyDataMapper2D::SafeDownCast(cross->GetMapper())->SetTransformCoordinate(nullptr);
            cross->GetPositionCoordinate()->SetCoordinateSystemToWorld();
            cross->GetPositionCoordinate()->SetValue(annotation.anchor[0], annotation.anchor[1], annotation.anchor[2]);
            annotation.props.push_back(cross);
        }
    }
    if (annotation.text.isEmpty())
        return;
    auto text = vtkSmartPointer<vtkTextActor>::New();
    text->SetInput(annotation.text.toUtf8().constData());
    text->GetPositionCoordinate()->SetCoordinateSystemToWorld();
    text->GetPositionCoordinate()->SetValue(annotation.anchor[0], annotation.anchor[1], annotation.anchor[2]);
    text->GetTextProperty()->SetColor(1.0, 0.92, 0.25);
    text->GetTextProperty()->SetFontSize(int(std::lround(14.0 * dpr)));
    text->GetTextProperty()->SetShadow(1);
    annotation.props.push_back(text);
}

void Viewport3DTools::show(const Annotation &annotation)
{
    for (const auto &prop : annotation.props)
        m_renderer->AddViewProp(prop);
}

void Viewport3DTools::hide(const Annotation &annotation)
{
    for (const auto &prop : annotation.props)
        m_renderer->RemoveViewProp(prop);
}

void Viewport3DTools::updateLasso()
{
    if (m_lassoActor)
        m_renderer->RemoveViewProp(m_lassoActor);
    m_lassoActor = nullptr;
    if (!m_lasso.isEmpty()) {
        QPolygonF outline = m_lasso;
        if (outline.size() >= 3)
            outline << outline.first();
        else if (outline.size() == 1) // mark the first clicked point
            outline = QPolygonF(QRectF(outline.first() - QPointF(2, 2), QSizeF(4, 4)));
        std::vector<World> points;
        for (const QPointF &p : std::as_const(outline)) {
            double x = 0.0;
            double y = 0.0;
            toDisplay(p, x, y);
            points.push_back({x, y, 0.0});
        }
        m_lassoActor = polylineActor(points, false);
        m_lassoActor->GetProperty()->SetColor(m_outlineColor.redF(), m_outlineColor.greenF(), m_outlineColor.blueF());
        m_renderer->AddViewProp(m_lassoActor);
    }
    m_view->renderWindow()->Render();
}

void Viewport3DTools::applyOutline(bool inside)
{
    const QPolygonF outline = m_lasso;
    const bool current = sameView(viewState(), m_outlineView);
    clearOutline();
    if (hooks.lasso && current && outline.size() >= 3
        && outline.boundingRect().width() > 4 && outline.boundingRect().height() > 4)
        hooks.lasso(outline, inside);
}

void Viewport3DTools::freeze()
{
    thaw();
    vtkVolumeCollection *volumes = m_renderer->GetVolumes();
    volumes->InitTraversal();
    while (vtkVolume *volume = volumes->GetNextVolume())
        if (volume->GetVisibility())
            m_frozen.push_back(volume);
    if (m_frozen.empty())
        return;
    vtkNew<vtkWindowToImageFilter> filter;
    filter->SetInput(m_view->renderWindow());
    filter->SetInputBufferTypeToRGB();
    filter->ReadFrontBufferOff();
    filter->Update();
    vtkNew<vtkTexture> texture;
    texture->SetInputData(filter->GetOutput());
    m_renderer->SetBackgroundTexture(texture);
    m_renderer->SetTexturedBackground(true);
    for (vtkProp *volume : m_frozen)
        volume->SetVisibility(false);
}

void Viewport3DTools::thaw()
{
    if (m_frozen.empty())
        return;
    for (vtkProp *volume : m_frozen)
        volume->SetVisibility(true);
    m_frozen.clear();
    m_renderer->SetTexturedBackground(false);
    m_renderer->SetBackgroundTexture(nullptr);
}

void Viewport3DTools::clearOutline()
{
    thaw();
    m_lasso.clear();
    updateLasso();
}

void Viewport3DTools::setOutlineColor(const QColor &color)
{
    m_outlineColor = color;
    updateLasso();
}

std::array<double, 14> Viewport3DTools::viewState() const
{
    vtkCamera *camera = m_renderer->GetActiveCamera();
    std::array<double, 14> state{};
    camera->GetPosition(state.data());
    camera->GetFocalPoint(state.data() + 3);
    camera->GetViewUp(state.data() + 6);
    state[9] = camera->GetViewAngle();
    state[10] = camera->GetParallelScale();
    state[11] = camera->GetParallelProjection();
    state[12] = m_view->width();
    state[13] = m_view->height();
    return state;
}

void Viewport3DTools::dropStaleOutline()
{
    if (m_lasso.isEmpty() || sameView(viewState(), m_outlineView))
        return;
    thaw();
    m_lasso.clear();
    if (m_lassoActor)
        m_renderer->RemoveViewProp(m_lassoActor);
    m_lassoActor = nullptr;
}

// Reads VTK's own frame: QOpenGLWindow::grabFramebuffer() can return a stale one.
QImage Viewport3DTools::grabView(QVTKOpenGLStereoWidget *view)
{
    vtkNew<vtkWindowToImageFilter> filter;
    filter->SetInput(view->renderWindow());
    filter->SetInputBufferTypeToRGB();
    filter->ReadFrontBufferOff();
    filter->Update();
    vtkImageData *frame = filter->GetOutput();
    int size[3];
    frame->GetDimensions(size);
    if (size[0] < 1 || size[1] < 1 || frame->GetNumberOfScalarComponents() != 3)
        return {};
    const QImage bottomUp(static_cast<const uchar *>(frame->GetScalarPointer()), size[0], size[1],
                          size[0] * 3, QImage::Format_RGB888);
    return bottomUp.flipped(Qt::Vertical);
}

QImage Viewport3DTools::grabWithVtk(QWidget *target, const QRect &rect)
{
    const QRect area = rect.isNull() ? target->rect() : rect;
    QImage image = target->grab(area).toImage();
    QList<QVTKOpenGLStereoWidget *> views = target->findChildren<QVTKOpenGLStereoWidget *>();
    if (auto *self = dynamic_cast<QVTKOpenGLStereoWidget *>(target))
        views << self;
    if (views.isEmpty())
        return image;
    QPainter painter(&image);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    for (QVTKOpenGLStereoWidget *view : views) {
        if (!view->isVisible())
            continue;
        const QPoint origin = view == target ? QPoint() : view->mapTo(target, QPoint());
        // The painter works in the image's logical coordinates.
        painter.drawImage(QRect(origin - area.topLeft(), view->size()), grabView(view));
    }
    return image;
}
