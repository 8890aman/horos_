#include "ImageViewport.h"
#include <QSettings>
#include "ViewerOverlay.h"

#include "../core/RoiStore.h"

#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QHash>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QToolButton>
#include <QLineF>
#include <QMap>
#include <QMouseEvent>
#include <QCursor>
#include <QEnterEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QVector2D>
#include <QWheelEvent>
#include <QResizeEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

QColor measurementPaletteColor(int index)
{
    static const QColor colors[] = {
        QColor(55, 214, 122),
        QColor(80, 190, 255),
        QColor(255, 210, 70),
        QColor(255, 140, 70),
        QColor(230, 120, 255),
        QColor(255, 110, 150),
        QColor(120, 230, 210),
        QColor(190, 220, 80),
    };
    const int count = int(sizeof(colors) / sizeof(colors[0]));
    return colors[((index % count) + count) % count];
}

QColor measurementDrawColor(const QColor &color, int index)
{
    return color.isValid() ? color : measurementPaletteColor(index);
}

QPointF nearestPointOnRect(const QRectF &rect, const QPointF &point)
{
    return QPointF(std::clamp(point.x(), rect.left(), rect.right()),
                   std::clamp(point.y(), rect.top(), rect.bottom()));
}

void drawDottedLeader(QPainter &painter, const QPointF &from, const QRectF &label, const QColor &color)
{
    if (label.contains(from))
        return;
    QPen pen(color, 1.2, Qt::DotLine);
    pen.setCosmetic(true);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawLine(from, nearestPointOnRect(label, from));
}

// Evenly resample a closed polygon to `count` vertices by arc length.
QVector<QPointF> resampleClosedPolygon(const QVector<QPointF> &pts, int count)
{
    QVector<QPointF> p = pts;
    while (p.size() > 1 && p.first() == p.last())
        p.removeLast();
    if (p.size() < 2 || count < 3)
        return p;
    QVector<double> cum(p.size() + 1, 0.0);
    for (int i = 0; i < p.size(); ++i)
        cum[i + 1] = cum[i] + QLineF(p[i], p[(i + 1) % p.size()]).length();
    const double perimeter = cum.last();
    if (perimeter <= 0.0)
        return p;
    QVector<QPointF> out;
    out.reserve(count);
    int seg = 0;
    for (int k = 0; k < count; ++k) {
        const double target = perimeter * k / count;
        while (seg + 1 < cum.size() && cum[seg + 1] < target)
            ++seg;
        const int next = (seg + 1) % p.size();
        const double segLen = cum[seg + 1] - cum[seg];
        const double t = segLen > 0.0 ? (target - cum[seg]) / segLen : 0.0;
        out << p[seg] + (p[next] - p[seg]) * t;
    }
    return out;
}

// Douglas-Peucker on a closed polygon (split at the farthest vertex first).
QVector<QPointF> simplifyPolygon(const QVector<QPointF> &pts, double epsilon)
{
    const int n = pts.size();
    if (n < 4)
        return pts;
    int mid = n / 2;
    double best = -1.0;
    for (int i = 1; i < n; ++i) {
        const double d = QPointF(pts[i] - pts[0]).manhattanLength();
        if (d > best) {
            best = d;
            mid = i;
        }
    }
    QVector<bool> keep(n, false);
    keep[0] = keep[mid] = keep[n - 1] = true;
    std::function<void(int, int)> dp = [&](int lo, int hi) {
        if (hi <= lo + 1)
            return;
        const QPointF ab = pts[hi] - pts[lo];
        const double len = std::hypot(ab.x(), ab.y());
        int farthest = -1;
        double dmax = -1.0;
        for (int i = lo + 1; i < hi; ++i) {
            const QPointF ap = pts[i] - pts[lo];
            const double d = len > 0.0 ? std::abs(ab.x() * ap.y() - ab.y() * ap.x()) / len
                                       : std::hypot(ap.x(), ap.y());
            if (d > dmax) {
                dmax = d;
                farthest = i;
            }
        }
        if (dmax > epsilon && farthest > 0) {
            keep[farthest] = true;
            dp(lo, farthest);
            dp(farthest, hi);
        }
    };
    dp(0, mid);
    dp(mid, n - 1);
    QVector<QPointF> out;
    for (int i = 0; i < n; ++i)
        if (keep[i])
            out << pts[i];
    return out.size() >= 3 ? out : pts;
}

// Outer boundary of a binary Grayscale8 mask via Moore-neighbour tracing.
QVector<QPointF> traceMaskBoundary(const QImage &mask)
{
    const int w = mask.width(), h = mask.height();
    if (w <= 0 || h <= 0)
        return {};
    auto on = [&mask, w, h](int x, int y) {
        return x >= 0 && x < w && y >= 0 && y < h && mask.constScanLine(y)[x] != 0;
    };
    QPoint start(-1, -1);
    for (int y = 0; y < h && start.x() < 0; ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < w; ++x)
            if (row[x] != 0) {
                start = QPoint(x, y);
                break;
            }
    }
    if (start.x() < 0)
        return {};
    // Clockwise neighbour offsets starting at "up".
    static const QPoint cw[8] = {{0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}};
    QVector<QPointF> path;
    path << start;
    QPoint p = start;
    QPoint b = start + QPoint(-1, 0); // backtrack: entered from the left
    QPoint firstC;
    bool haveFirst = false;
    const int maxSteps = 8 * w * h + 16;
    for (int step = 0; step < maxSteps; ++step) {
        int bi = 6; // default: backtrack sits at offset (-1,0)
        for (int i = 0; i < 8; ++i)
            if (p + cw[i] == b) {
                bi = i;
                break;
            }
        int ci = -1;
        for (int k = 1; k <= 8; ++k) {
            const int i = (bi + k) % 8;
            if (on(p.x() + cw[i].x(), p.y() + cw[i].y())) {
                ci = i;
                break;
            }
        }
        if (ci < 0)
            break; // isolated pixel
        const QPoint c = p + cw[ci];
        if (!haveFirst) {
            firstC = c;
            haveFirst = true;
        } else if (p == start && c == firstC) {
            break; // Jacob's stopping criterion
        }
        b = p + cw[(ci + 7) % 8]; // neighbour examined just before c
        p = c;
        path << p;
    }
    return path;
}

QImage maskFromPolygon(const QVector<QPointF> &polygon, const QSize &size)
{
    QImage mask(size, QImage::Format_Grayscale8);
    mask.fill(0);
    if (polygon.size() >= 3) {
        QPainter painter(&mask);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 255, 255));
        painter.drawPolygon(polygon.constData(), polygon.size());
    }
    return mask;
}

// Binary dilation by a filled disk of `radius`, stamping disks at boundary
// pixels only (union with the source mask covers the interior).
QImage dilateMask(const QImage &mask, int radius)
{
    if (radius <= 0)
        return mask;
    const int w = mask.width(), h = mask.height();
    auto off = [&mask, w, h](int x, int y) {
        return x < 0 || x >= w || y < 0 || y >= h || mask.constScanLine(y)[x] == 0;
    };
    QVector<QPoint> border;
    for (int y = 0; y < h; ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < w; ++x)
            if (row[x] != 0 && (off(x - 1, y) || off(x + 1, y) || off(x, y - 1) || off(x, y + 1)))
                border << QPoint(x, y);
    }
    QImage out = mask.copy();
    const int r2 = radius * radius;
    for (const QPoint &p : border) {
        for (int dy = -radius; dy <= radius; ++dy) {
            const int ny = p.y() + dy;
            if (ny < 0 || ny >= h)
                continue;
            const int dxMax = static_cast<int>(std::sqrt(static_cast<double>(r2 - dy * dy)));
            const int x0 = std::max(0, p.x() - dxMax), x1 = std::min(w - 1, p.x() + dxMax);
            uchar *row = out.scanLine(ny);
            for (int x = x0; x <= x1; ++x)
                row[x] = 255;
        }
    }
    return out;
}

QImage erodeMask(const QImage &mask, int radius)
{
    if (radius <= 0)
        return mask;
    const int w = mask.width(), h = mask.height();
    QImage inv(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        const uchar *src = mask.constScanLine(y);
        uchar *dst = inv.scanLine(y);
        for (int x = 0; x < w; ++x)
            dst[x] = src[x] ? 0 : 255;
    }
    const QImage dilated = dilateMask(inv, radius);
    QImage out(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        const uchar *src = dilated.constScanLine(y);
        uchar *dst = out.scanLine(y);
        for (int x = 0; x < w; ++x)
            dst[x] = src[x] ? 0 : 255;
    }
    return out;
}

} // namespace

ImageViewport::ImageViewport(QWidget *parent)
    : QWidget(parent)
{
    setMinimumSize(80, 80);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAutoFillBackground(false);

    m_detachButton = new QToolButton(this);
    m_detachButton->setText(QStringLiteral("Detach"));
    m_detachButton->setToolTip(QStringLiteral("Detach this tile into its own viewer"));
    m_detachButton->setCursor(Qt::PointingHandCursor);
    m_detachButton->setStyleSheet(QStringLiteral(
        "QToolButton { color: #f2f2f2; background: rgba(20, 24, 28, 210); border: 1px solid #d8d8d8;"
        " border-radius: 3px; padding: 1px 8px; font-size: 11px; font-weight: 600; }"
        "QToolButton:hover { background: rgba(47, 102, 196, 220); }"));
    m_detachButton->hide();
    connect(m_detachButton, &QToolButton::clicked, this, &ImageViewport::detachRequested);

    m_textEditor = new QLineEdit(this);
    m_textEditor->hide();
    m_textEditor->setPlaceholderText(QStringLiteral("Label (Enter to save, Esc to cancel)"));
    m_textEditor->setStyleSheet(QStringLiteral(
        "QLineEdit { background: #0a0d0f; color: #91f5b4; border: 1px solid #37d67a;"
        " border-radius: 4px; padding: 2px 8px; font-size: 13px; }"));
    m_textEditor->installEventFilter(this);
    connect(m_textEditor, &QLineEdit::editingFinished, this, &ImageViewport::commitTextEditor);
}

void ImageViewport::openTextEditor(const QPointF &imagePos, int annotationIndex)
{
    m_textEditorImagePos = imagePos;
    m_textEditorIndex = annotationIndex;
    m_textEditorCancelled = false;
    const QPointF viewPos = imageToViewport(imagePos);
    m_textEditor->setGeometry(QRect(viewPos.toPoint() + QPoint(6, -30), QSize(200, 26)));
    m_textEditor->clear();
    m_textEditor->show();
    m_textEditor->setFocus();
}

QRectF ImageViewport::labelRectFor(const Annotation &annotation, const QFontMetrics &metrics) const
{
    if (annotation.points.isEmpty())
        return {};
    const QString label = annotation.type == AnnotationType::Text ? annotation.text : annotationText(annotation);
    if (label.isEmpty())
        return {};
    QPointF anchorPoint = annotation.points.last();
    if (annotation.type == AnnotationType::Rectangle || annotation.type == AnnotationType::Oval ||
        annotation.type == AnnotationType::Arrow || annotation.type == AnnotationType::Text ||
        annotation.type == AnnotationType::LayerRoi)
        anchorPoint = annotation.points.first();
    const QPointF anchor = imageToViewport(anchorPoint) + annotation.labelOffset;
    if (annotation.type == AnnotationType::Text)
        return QRectF(anchor + QPointF(0, -metrics.ascent()),
                      QSizeF(metrics.horizontalAdvance(label), metrics.height()));
    return QRectF(anchor - QPointF(4, 16), QSizeF(metrics.horizontalAdvance(label) + 12, 20));
}

QFont ImageViewport::roiLabelFont() const
{
    QFont roiFont = font();
    roiFont.setPointSize(std::max(8, m_roiFontSize));
    return roiFont;
}

int ImageViewport::labelAt(const QPointF &viewPos) const
{
    if (m_image.isNull() || !roisVisible())
        return -1;
    const QFontMetrics metrics(roiLabelFont());
    for (int i = m_annotations.size() - 1; i >= 0; --i) {
        const Annotation &annotation = m_annotations[i];
        if (annotation.slice != m_currentSlice)
            continue;
        if (labelRectFor(annotation, metrics).contains(viewPos))
            return i;
    }
    return -1;
}

QRectF ImageViewport::measurementLabelRect(const MeasurementLine &line, const QFontMetrics &metrics) const
{
    const QString label = measurementText(line);
    const QPointF origin = imageToViewport(line.end) + line.labelOffset;
    return QRectF(origin, QSizeF(metrics.horizontalAdvance(label) + 12, 20));
}

int ImageViewport::measurementLabelAt(const QPointF &viewPos) const
{
    if (m_image.isNull() || !roisVisible())
        return -1;
    const QFontMetrics metrics(roiLabelFont());
    for (int i = m_measurements.size() - 1; i >= 0; --i) {
        const MeasurementLine &line = m_measurements[i];
        if (line.slice != m_currentSlice)
            continue;
        if (measurementLabelRect(line, metrics).contains(viewPos))
            return i;
    }
    return -1;
}

void ImageViewport::commitTextEditor()
{
    if (!m_textEditor || !m_textEditor->isVisible())
        return;
    const QString text = m_textEditor->text().trimmed();
    m_textEditor->hide();
    if (m_textEditorCancelled) {
        m_textEditorCancelled = false;
        m_textEditorIndex = -1;
        return;
    }
    if (m_textEditorIndex >= 0) {
        if (m_textEditorIndex < m_annotations.size())
            m_annotations[m_textEditorIndex].text = text;
        m_textEditorIndex = -1;
    } else if (!text.isEmpty()) {
        appendAnnotation(Annotation{AnnotationType::Text, {m_textEditorImagePos}, text});
    }
    update();
}

bool ImageViewport::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_textEditor && event->type() == QEvent::KeyPress &&
        static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        m_textEditorCancelled = true;
        m_textEditor->hide();
        setFocus();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void ImageViewport::setImage(const QImage &image)
{
    m_image = image;
    m_lensDirty = true;
    update();
}

void ImageViewport::setFusionImage(const QImage &image, double opacity)
{
    m_fusionImage = image;
    m_fusionOpacity = std::clamp(opacity, 0.0, 1.0);
    update();
}

const QImage &ImageViewport::invertedLensImage() const
{
    if (m_lensDirty) {
        m_lensImage = m_image.convertToFormat(QImage::Format_ARGB32);
        m_lensImage.invertPixels(QImage::InvertRgb);
        m_lensDirty = false;
    }
    return m_lensImage;
}

void ImageViewport::setOverlayLines(const QStringList &lines)
{
    m_overlayLines = lines;
    m_cornerOverlay.enabled = false;
    update();
}

void ImageViewport::setCornerOverlay(const CornerOverlay &overlay)
{
    m_cornerOverlay = overlay;
    m_overlayLines.clear();
    update();
}

void ImageViewport::setDetachOverlayVisible(bool visible)
{
    m_detachOverlayVisible = visible;
    if (!visible)
        m_detachHitRect = QRect();
    m_detachButton->setVisible(visible);
    placeDetachButton();
    update();
}

void ImageViewport::setPatientGeometry(bool valid, const double origin[3], const double rowDirection[3], const double columnDirection[3])
{
    m_patientGeometryValid = valid && origin && rowDirection && columnDirection;
    if (!m_patientGeometryValid)
        return;
    for (int i = 0; i < 3; ++i) {
        m_patientOrigin[i] = origin[i];
        m_patientRow[i] = rowDirection[i];
        m_patientColumn[i] = columnDirection[i];
    }
}

void ImageViewport::setRightToolMode(ToolMode mode)
{
    m_rightToolMode = mode;
}

void ImageViewport::setToolMode(ToolMode mode)
{
    if (mode != m_toolMode) {
        m_measuring = false;
        m_drawingAnnotation = false;
        m_polygonBuilding = false;
        m_clickPoints.clear();
        m_activeAnnotation = Annotation();
        m_hoverValid = false;
        m_labelDragIndex = -1;
        m_labelDragMeasurement = false;
        m_selection = Selection();
        m_selDragging = false;
        m_repulsing = false;
        m_repulseIndex = -1;
        if (m_textEditor && m_textEditor->isVisible())
            m_textEditor->hide();
    }
    m_toolMode = mode;
    if (mode == ToolMode::Pan)
        setCursor(Qt::OpenHandCursor);
    else if (mode == ToolMode::Zoom)
        setCursor(Qt::SizeVerCursor);
    else if (mode == ToolMode::Select)
        setCursor(Qt::ArrowCursor);
    else if (mode == ToolMode::Repulsor)
        setCursor(Qt::BlankCursor);
    else
        setCursor(Qt::CrossCursor);
}

void ImageViewport::setAnnotationLevel(AnnotationLevel level)
{
    m_annotationLevel = level;
    update();
}

void ImageViewport::resetView()
{
    m_userZoom = 1.0;
    m_rotationDegrees = 0.0;
    m_flipH = false;
    m_flipV = false;
    m_panOffset = QPointF();
    update();
    emit viewAdjusted();
}

void ImageViewport::setViewTransform(double zoom, double rotationDegrees, const QPointF &pan, bool flipH, bool flipV)
{
    if (std::isfinite(zoom))
        m_userZoom = std::clamp(zoom, 0.08, 24.0);
    if (std::isfinite(rotationDegrees)) {
        m_rotationDegrees = std::fmod(rotationDegrees, 360.0);
        if (m_rotationDegrees < 0.0)
            m_rotationDegrees += 360.0;
    }
    m_panOffset = pan;
    m_flipH = flipH;
    m_flipV = flipV;
    update();
}

void ImageViewport::zoomIn()
{
    applyZoomFactor(1.2);
}

void ImageViewport::zoomOut()
{
    applyZoomFactor(1.0 / 1.2);
}

void ImageViewport::rotateClockwise()
{
    setRotationDegrees(m_rotationDegrees + 90.0);
}

void ImageViewport::setRotationDegrees(double degrees)
{
    if (!std::isfinite(degrees))
        return;
    m_rotationDegrees = std::fmod(degrees, 360.0);
    if (m_rotationDegrees < 0.0)
        m_rotationDegrees += 360.0;
    update();
    emit viewAdjusted();
}

void ImageViewport::flipHorizontal()
{
    m_flipH = !m_flipH;
    update();
    emit viewAdjusted();
}

void ImageViewport::flipVertical()
{
    m_flipV = !m_flipV;
    update();
    emit viewAdjusted();
}

void ImageViewport::clearMeasurements()
{
    m_measurements.clear();
    m_annotations.clear();
    m_clickPoints.clear();
    m_measuring = false;
    m_drawingAnnotation = false;
    m_polygonBuilding = false;
    m_activeAnnotation = Annotation();
    m_undoHistory.clear();
    m_selection = Selection();
    m_selDragging = false;
    m_repulsing = false;
    m_repulseIndex = -1;
    emit annotationsChanged();
    update();
}

void ImageViewport::setCurrentSlice(int slice)
{
    if (slice == m_currentSlice)
        return;
    m_currentSlice = slice;
    m_measuring = false;
    m_drawingAnnotation = false;
    m_polygonBuilding = false;
    m_clickPoints.clear();
    m_activeAnnotation = Annotation();
    m_hoverValid = false;
    m_labelDragIndex = -1;
    m_labelDragMeasurement = false;
    m_selection = Selection();
    m_selDragging = false;
    m_repulsing = false;
    m_repulseIndex = -1;
    if (m_textEditor && m_textEditor->isVisible())
        m_textEditor->hide();
    update();
}

void ImageViewport::appendMeasurement(const MeasurementLine &line)
{
    MeasurementLine committed = line;
    committed.slice = m_currentSlice;
    if (!committed.color.isValid())
        committed.color = measurementPaletteColor(m_measurements.size());
    m_measurements << committed;
    m_undoHistory << UndoEntry{true, m_currentSlice};
}

void ImageViewport::appendAnnotation(const Annotation &annotation)
{
    Annotation committed = annotation;
    committed.slice = m_currentSlice;
    m_annotations << committed;
    m_undoHistory << UndoEntry{false, m_currentSlice};
    emit annotationsChanged();
}

void ImageViewport::undoLastRoi()
{
    if (m_measuring || m_drawingAnnotation || m_polygonBuilding || !m_clickPoints.isEmpty()) {
        m_measuring = false;
        m_drawingAnnotation = false;
        m_polygonBuilding = false;
        m_clickPoints.clear();
        m_activeAnnotation = Annotation();
        update();
        return;
    }
    if (m_undoHistory.isEmpty())
        return;

    int historyIndex = -1;
    for (int i = m_undoHistory.size() - 1; i >= 0; --i) {
        if (m_undoHistory[i].slice == m_currentSlice) {
            historyIndex = i;
            break;
        }
    }
    if (historyIndex < 0)
        historyIndex = m_undoHistory.size() - 1;

    const UndoEntry entry = m_undoHistory.takeAt(historyIndex);
    if (entry.isMeasurement) {
        for (int i = m_measurements.size() - 1; i >= 0; --i) {
            if (m_measurements[i].slice == entry.slice) {
                m_measurements.removeAt(i);
                break;
            }
        }
    } else {
        for (int i = m_annotations.size() - 1; i >= 0; --i) {
            if (m_annotations[i].slice == entry.slice) {
                m_annotations.removeAt(i);
                break;
            }
        }
    }
    emit annotationsChanged();
    update();
}

void ImageViewport::setPixelSpacing(double rowSpacing, double columnSpacing)
{
    if (rowSpacing > 0.0 && columnSpacing > 0.0) {
        m_rowSpacing = rowSpacing;
        m_columnSpacing = columnSpacing;
        m_hasPixelSpacing = true;
    }
}

void ImageViewport::setPixelValueProvider(std::function<bool(int, int, double &)> provider)
{
    m_pixelValueProvider = std::move(provider);
}

QImage ImageViewport::currentImage() const
{
    return m_image;
}

bool ImageViewport::roisVisible() const
{
    return m_annotationLevel != AnnotationLevel::None;
}

void ImageViewport::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.fillRect(rect(), QColor(5, 7, 8));

    if (m_image.isNull()) {
        painter.setPen(QColor(150, 164, 176));
        QFont font = painter.font();
        font.setPointSize(13);
        painter.setFont(font);
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("No decodable image loaded"));
    } else {
        painter.save();
        painter.setTransform(imageTransform());
        painter.drawImage(0, 0, m_image);
        if (!m_fusionImage.isNull() && m_fusionOpacity > 0.0) {
            painter.save();
            painter.setOpacity(m_fusionOpacity);
            painter.drawImage(QRectF(0, 0, m_image.width(), m_image.height()), m_fusionImage);
            painter.restore();
        }

        if (roisVisible()) {
            QVector<MeasurementLine> lines;
            for (const MeasurementLine &line : m_measurements) {
                if (line.slice == m_currentSlice)
                    lines << line;
            }
            if (m_measuring)
                lines << m_activeMeasurement;
            if (!lines.isEmpty()) {
                painter.setBrush(Qt::NoBrush);
                int committed = 0;
                for (const MeasurementLine &line : m_measurements) {
                    if (line.slice == m_currentSlice)
                        ++committed;
                }
                for (int i = 0; i < lines.size(); ++i) {
                    const bool firstCobb = m_displayCobb && committed >= 2 && i == 0 && !m_measuring;
                    const QColor color = measurementDrawColor(lines[i].color, i);
                    QPen measurementPen(firstCobb ? QColor(255, 220, 40) : color, firstCobb ? 3.2 : 1.6);
                    measurementPen.setCosmetic(true);
                    painter.setPen(measurementPen);
                    painter.drawLine(lines[i].start, lines[i].end);
                }
            }
            for (const Annotation &annotation : m_annotations) {
                if (annotation.slice == m_currentSlice)
                    paintAnnotation(painter, annotation);
            }
            if (m_drawingAnnotation || m_polygonBuilding) {
                paintAnnotation(painter, m_activeAnnotation);
            } else if (!m_clickPoints.isEmpty()) {
                Annotation preview = m_activeAnnotation;
                if (m_hoverValid)
                    preview.points << m_hoverImagePos;
                paintAnnotation(painter, preview);
            }
            if (m_toolMode == ToolMode::Repulsor && m_hoverValid) {
                QPen cursorPen(QColor(255, 255, 255, 110), 1.2, Qt::DashLine);
                cursorPen.setCosmetic(true);
                painter.setPen(cursorPen);
                painter.setBrush(Qt::NoBrush);
                const double r = 40.0 / std::max(0.25, fitScale() * m_userZoom);
                painter.drawEllipse(m_hoverImagePos, r, r);
            }
        }
        painter.restore();

        if (m_toolMode == ToolMode::Repulsor && roisVisible()) {
            bool hasClosedRoi = false;
            for (const Annotation &annotation : m_annotations) {
                if (annotation.slice == m_currentSlice && isClosedRoiType(annotation.type)) {
                    hasClosedRoi = true;
                    break;
                }
            }
            if (!hasClosedRoi) {
                painter.setPen(QColor(255, 220, 80, 200));
                painter.setFont(font());
                painter.drawText(rect(), Qt::AlignTop | Qt::AlignHCenter,
                                 QStringLiteral("Repulsor reshapes an existing ROI — draw a Rectangle, Oval or Brush outline first, then drag over its edge"));
            }
        }

        if (!m_crossLines.isEmpty()) {
            QPen crossPen(QColor(80, 200, 120, 200), 1.2);
            crossPen.setCosmetic(true);
            painter.setPen(crossPen);
            for (const auto &line : m_crossLines)
                painter.drawLine(line.first, line.second);
        }

        if (roisVisible()) {
            painter.save();
            painter.setFont(roiLabelFont());
            painter.setBrush(Qt::NoBrush);
            const QFontMetrics metrics(painter.font());
            QVector<MeasurementLine> lines;
            QVector<int> lineIndexes;
            for (int i = 0; i < m_measurements.size(); ++i) {
                if (m_measurements[i].slice == m_currentSlice) {
                    lines << m_measurements[i];
                    lineIndexes << i;
                }
            }
            if (m_measuring) {
                MeasurementLine preview = m_activeMeasurement;
                preview.color = measurementPaletteColor(m_measurements.size());
                lines << preview;
                lineIndexes << m_measurements.size();
            }
            for (int i = 0; i < lines.size(); ++i) {
                const MeasurementLine &line = lines[i];
                const QColor color = measurementDrawColor(line.color, lineIndexes[i]);
                const QPointF start = imageToViewport(line.start);
                const QPointF end = imageToViewport(line.end);
                painter.setPen(Qt::NoPen);
                painter.setBrush(color);
                painter.drawEllipse(start, 3.5, 3.5);
                painter.drawEllipse(end, 3.5, 3.5);

                const QString label = measurementText(line);
                const QRectF textRect = measurementLabelRect(line, metrics);
                if (line.labelMoved)
                    drawDottedLeader(painter, end, textRect, color);
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(5, 7, 8, 210));
                painter.drawRoundedRect(textRect, 4, 4);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(color.lighter(140));
                painter.drawText(textRect.adjusted(6, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, label);
            }

            QVector<Annotation> labelAnnotations;
            for (const Annotation &annotation : m_annotations) {
                if (annotation.slice == m_currentSlice)
                    labelAnnotations << annotation;
            }
            if (!m_clickPoints.isEmpty() && m_hoverValid) {
                Annotation preview = m_activeAnnotation;
                preview.points = m_clickPoints;
                preview.points << m_hoverImagePos;
                labelAnnotations << preview;
            }
            for (const Annotation &annotation : labelAnnotations) {
                if (annotation.points.isEmpty())
                    continue;
                if (annotation.type == AnnotationType::Text) {
                    if (annotation.text.isEmpty())
                        continue;
                    painter.setPen(QColor(255, 216, 88));
                    painter.drawText(imageToViewport(annotation.points.first()) + annotation.labelOffset,
                                     annotation.text);
                    continue;
                }
                if (m_roiInfoIfSelected && !(m_selection.index >= 0 && !m_selection.isMeasurement
                                             && m_annotations.value(m_selection.index).points == annotation.points
                                             && m_annotations.value(m_selection.index).slice == annotation.slice))
                    continue;
                QString label = m_roiNameOnly
                    ? (annotation.text.isEmpty() ? annotationTypeName(annotation.type) : annotation.text)
                    : annotationText(annotation);
                if (annotation.type == AnnotationType::Cobb && !m_displayCobb)
                    label.clear();
                if (label.isEmpty())
                    continue;
                QPointF anchorPoint = annotation.points.last();
                if (annotation.type == AnnotationType::Rectangle || annotation.type == AnnotationType::Oval ||
                    annotation.type == AnnotationType::Arrow || annotation.type == AnnotationType::LayerRoi)
                    anchorPoint = annotation.points.first();
                const QPointF anchor = imageToViewport(anchorPoint) + annotation.labelOffset;
                const QRectF labelRect(anchor - QPointF(4, 16), QSizeF(metrics.horizontalAdvance(label) + 12, 20));
                if (annotation.labelOffset != QPointF(8, -18))
                    drawDottedLeader(painter, imageToViewport(anchorPoint), labelRect, QColor(145, 245, 180));
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(5, 7, 8, 210));
                painter.drawRoundedRect(labelRect, 4, 4);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QColor(145, 245, 180));
                painter.drawText(anchor, label);
            }
            if (m_selection.index >= 0 && selectionValid())
                drawSelection(painter);
            painter.restore();
        }

        if (m_loupeVisible && m_toolMode == ToolMode::Loupe) {
            const QPointF view = imageToViewport(m_loupeImagePos);
            const QRect loupe(qRound(view.x()) + 16, qRound(view.y()) + 16, 120, 120);
            const int side = 28;
            const QRect source(qRound(m_loupeImagePos.x()) - side / 2, qRound(m_loupeImagePos.y()) - side / 2, side, side);
            painter.save();
            painter.setClipRect(loupe);
            painter.fillRect(loupe, Qt::black);
            painter.drawImage(loupe.adjusted(2, 2, -2, -2), m_image, source);
            painter.setClipping(false);
            painter.setPen(QPen(QColor(80, 200, 120), 2));
            painter.drawRect(loupe.adjusted(0, 0, -1, -1));
            painter.restore();
        }
    }

    if (!m_image.isNull() && m_annotationLevel != AnnotationLevel::None) {
        painter.save();
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QColor(72, 170, 92, 180));
        painter.drawLine(0, 0, 0, height() - 1);
        painter.drawLine(0, height() - 1, width() - 1, height() - 1);
        painter.setPen(QColor(220, 226, 230));
        const QPointF origin = imageToViewport(QPointF(m_image.width() / 2.0, m_image.height() / 2.0));
        const QPointF imageRight = imageToViewport(QPointF(m_image.width() / 2.0 + 1.0, m_image.height() / 2.0)) - origin;
        const QPointF imageDown = imageToViewport(QPointF(m_image.width() / 2.0, m_image.height() / 2.0 + 1.0)) - origin;
        const auto opposite = [](const QString &letter) {
            const QString pairs = QStringLiteral("LRRLAPPASIIS");
            for (int i = 0; i < pairs.size(); i += 2) {
                if (letter == pairs.mid(i, 1))
                    return pairs.mid(i + 1, 1);
            }
            return letter;
        };
        const struct EdgeDir {
            QPointF screen;
            QString letter;
        } dirs[] = {
            {imageRight, m_rightLetter},
            {-imageRight, opposite(m_rightLetter)},
            {imageDown, m_downLetter},
            {-imageDown, opposite(m_downLetter)},
        };
        auto letterToward = [&](const QPointF &screenDir) {
            int best = 0;
            double bestDot = -1e300;
            for (int i = 0; i < 4; ++i) {
                const double dot = dirs[i].screen.x() * screenDir.x() + dirs[i].screen.y() * screenDir.y();
                if (dot > bestDot) {
                    bestDot = dot;
                    best = i;
                }
            }
            return dirs[best].letter;
        };
        painter.drawText(QRect(0, 4, width(), 18), Qt::AlignCenter, letterToward(QPointF(0.0, -1.0)));
        painter.drawText(QRect(0, height() - 22, width(), 18), Qt::AlignCenter, letterToward(QPointF(0.0, 1.0)));
        painter.drawText(QRect(8, 0, 18, height()), Qt::AlignVCenter | Qt::AlignHCenter, letterToward(QPointF(-1.0, 0.0)));
        painter.drawText(QRect(width() - 26, 0, 18, height()), Qt::AlignVCenter | Qt::AlignHCenter, letterToward(QPointF(1.0, 0.0)));
        painter.restore();
    }

    m_orientationHitRect = QRect();
    m_detachHitRect = QRect();
    if (m_annotationLevel == AnnotationLevel::Full || m_annotationLevel == AnnotationLevel::Basic) {
        painter.save();
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.setBrush(Qt::NoBrush);
        QFont overlayFont = painter.font();
        const int overlaySize = std::clamp(QSettings().value(QStringLiteral("annotations/fontSize"), 11).toInt(), 8, 28);
        overlayFont.setPixelSize(overlaySize);
        painter.setFont(overlayFont);
        painter.setPen(QColor(236, 236, 236));
        const int lineHeight = overlaySize + 3;

        if (m_cornerOverlay.enabled) {
            const double scale = fitScale() * m_userZoom;
            const double spacingX = m_columnSpacing > 0.0 ? m_columnSpacing : 1.0;
            const double spacingY = m_rowSpacing > 0.0 ? m_rowSpacing : 1.0;
            // Horos rulers use the displayed image scale: 10 cm, ticks every 10 mm.
            // Spacing under 0.001 mm switches to a 40 mm ruler with 1 mm ticks.
            if (m_hasPixelSpacing && m_columnSpacing > 0.0 && m_rowSpacing > 0.0) {
                const QPointF origin = imageToViewport(QPointF(0.0, 0.0));
                const QPointF stepX = imageToViewport(QPointF(1.0, 0.0)) - origin;
                const QPointF stepY = imageToViewport(QPointF(0.0, 1.0)) - origin;
                const double scaleX = std::hypot(stepX.x(), stepX.y());
                const double scaleY = std::hypot(stepY.x(), stepY.y());
                paintHorosRulers(painter, width(), height(), scaleX, scaleY, m_columnSpacing, m_rowSpacing);
            }
            painter.setPen(QColor(236, 236, 236));

            QStringList topLeft;
            if (!m_cornerOverlay.imageSize.isEmpty())
                topLeft << m_cornerOverlay.imageSize;
            if (!m_cornerOverlay.windowLevel.isEmpty())
                topLeft << m_cornerOverlay.windowLevel;
            const QPoint cursor = mapFromGlobal(QCursor::pos());
            if (rect().contains(cursor)) {
                m_overlayMouse = cursor;
                m_overlayMouseValid = true;
            }
            if (m_overlayMouseValid && !m_image.isNull()) {
                const QPointF imagePoint = viewportToImage(m_overlayMouse);
                const int px = int(std::floor(imagePoint.x()));
                const int py = int(std::floor(imagePoint.y()));
                if (px >= 0 && py >= 0 && px < m_image.width() && py < m_image.height()) {
                    double value = 0.0;
                    const bool haveValue = pixelValue(m_currentSlice, px, py, value);
                    topLeft << QStringLiteral("2D: %1 / %2 px Value: %3")
                                   .arg(px)
                                   .arg(py)
                                   .arg(haveValue ? QString::number(value, 'f', 0) : QStringLiteral("-"));
                    if (m_patientGeometryValid) {
                        const double x = m_patientOrigin[0] + imagePoint.x() * spacingX * m_patientRow[0]
                            + imagePoint.y() * spacingY * m_patientColumn[0];
                        const double y = m_patientOrigin[1] + imagePoint.x() * spacingX * m_patientRow[1]
                            + imagePoint.y() * spacingY * m_patientColumn[1];
                        const double z = m_patientOrigin[2] + imagePoint.x() * spacingX * m_patientRow[2]
                            + imagePoint.y() * spacingY * m_patientColumn[2];
                        topLeft << QStringLiteral("3D: %1 / %2 / %3 mm")
                                       .arg(x, 0, 'f', 2)
                                       .arg(y, 0, 'f', 2)
                                       .arg(z, 0, 'f', 2);
                    } else {
                        topLeft << QStringLiteral("3D: %1 / %2 mm")
                                       .arg(imagePoint.x() * spacingX, 0, 'f', 2)
                                       .arg(imagePoint.y() * spacingY, 0, 'f', 2);
                    }
                }
            }

            QStringList topRight;
            QString patientLine;
            if (m_annotationLevel == AnnotationLevel::Full && !m_cornerOverlay.patientName.isEmpty())
                patientLine = m_cornerOverlay.patientName;
            if (!m_cornerOverlay.patientDetail.isEmpty()) {
                if (!patientLine.isEmpty())
                    patientLine += QLatin1Char(' ');
                patientLine += m_cornerOverlay.patientDetail;
            }
            if (!patientLine.isEmpty())
                topRight << patientLine;
            if (!m_cornerOverlay.studyDescription.isEmpty())
                topRight << m_cornerOverlay.studyDescription;
            if (!m_cornerOverlay.seriesDescription.isEmpty())
                topRight << m_cornerOverlay.seriesDescription;

            QStringList lowerLeft;
            const QString zoomLine = QStringLiteral("%1%").arg(qRound(scale * 100.0));
            const QString angleChoice = QStringLiteral("Angle: %1").arg(qRound(m_rotationDegrees) % 360);
            lowerLeft << zoomLine;
            if (!m_cornerOverlay.imagePosition.isEmpty())
                lowerLeft << m_cornerOverlay.imagePosition;
            if (!m_cornerOverlay.compression.isEmpty())
                lowerLeft << m_cornerOverlay.compression;
            if (!m_cornerOverlay.thickness.isEmpty())
                lowerLeft << m_cornerOverlay.thickness;

            int textLeft = 8;
            if (!m_cornerOverlay.seriesId.isEmpty()) {
                const int badgeWidth = std::max(16, painter.fontMetrics().horizontalAdvance(m_cornerOverlay.seriesId) + 8);
                const QRect badge(6, 6, badgeWidth, 16);
                painter.setPen(QPen(QColor(40, 40, 40), 1));
                painter.setBrush(QColor(255, 214, 64));
                painter.drawRect(badge);
                painter.setPen(Qt::black);
                painter.drawText(badge, Qt::AlignCenter, m_cornerOverlay.seriesId);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QColor(236, 236, 236));
                textLeft = 26;
            }
            int y = 16;
            for (const QString &line : topLeft) {
                painter.drawText(textLeft, y, line);
                y += lineHeight;
            }
            if (m_cornerOverlay.studyToday) {
                const QString today = QStringLiteral("Today");
                const int todayWidth = painter.fontMetrics().horizontalAdvance(today) + 12;
                const QRect todayRect((width() - todayWidth) / 2, 6, todayWidth, 16);
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(46, 160, 67));
                painter.drawRoundedRect(todayRect, 3, 3);
                painter.setPen(Qt::white);
                painter.drawText(todayRect, Qt::AlignCenter, today);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QColor(236, 236, 236));
            }
            y = 16;
            for (const QString &line : topRight) {
                const int textWidth = painter.fontMetrics().horizontalAdvance(line);
                painter.drawText(width() - 8 - textWidth, y, line);
                y += lineHeight;
            }
            y = height() - 22;
            for (int i = lowerLeft.size() - 1; i >= 0; --i) {
                if (i == 0) {
                    const QFontMetrics metrics = painter.fontMetrics();
                    int x = 8;
                    painter.setPen(QColor(236, 236, 236));
                    painter.drawText(x, y, zoomLine);
                    x += metrics.horizontalAdvance(zoomLine) + 10;

                    const auto drawChoice = [&](const QString &label) {
                        const int labelWidth = metrics.horizontalAdvance(label);
                        const QRect chip(x - 3, y - lineHeight + 3, labelWidth + 16, lineHeight);
                        painter.setPen(QPen(QColor(120, 190, 255), 1));
                        painter.setBrush(QColor(18, 32, 48, 180));
                        painter.drawRoundedRect(chip, 2, 2);
                        painter.setPen(QColor(236, 246, 255));
                        painter.drawText(x, y, label);
                        const int ax = x + labelWidth + 4;
                        const int ay = y - 7;
                        const QPoint arrow[3] = {QPoint(ax, ay), QPoint(ax + 6, ay), QPoint(ax + 3, ay + 4)};
                        painter.setPen(Qt::NoPen);
                        painter.setBrush(QColor(170, 214, 255));
                        painter.drawPolygon(arrow, 3);
                        painter.setBrush(Qt::NoBrush);
                        x += labelWidth + 18;
                        return chip;
                    };
                    const QRect angleChip = drawChoice(angleChoice);
                    QRect hit = angleChip;
                    if (!m_cornerOverlay.plane.isEmpty())
                        hit = hit.united(drawChoice(m_cornerOverlay.plane));
                    m_orientationHitRect = hit.adjusted(-2, -2, 2, 2);
                    painter.setPen(QColor(236, 236, 236));
                } else {
                    painter.drawText(8, y, lowerLeft.at(i));
                }
                y -= lineHeight;
            }
            y = height() - 22;
            for (int i = m_cornerOverlay.lowerRight.size() - 1; i >= 0; --i) {
                const QString &line = m_cornerOverlay.lowerRight.at(i);
                const int textWidth = painter.fontMetrics().horizontalAdvance(line);
                painter.drawText(width() - 8 - textWidth, y, line);
                y -= lineHeight;
            }
        } else {
            QStringList lines = m_overlayLines;
            if (m_annotationLevel == AnnotationLevel::Basic && lines.size() >= 2)
                lines.removeFirst();
            int y = 22;
            for (const QString &line : lines) {
                painter.drawText(14, y, line);
                y += 18;
            }
        }
        painter.restore();
    }

    if (hasFocus()) {
        painter.save();
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(220, 32, 32), 2));
        painter.drawRect(rect().adjusted(1, 1, -2, -2));
        painter.restore();
    }
}

void ImageViewport::mousePressEvent(QMouseEvent *event)
{
    setFocus(Qt::MouseFocusReason);
    emit activated();

    if (event->button() == Qt::LeftButton && m_orientationHitRect.contains(event->pos())) {
        emit orientationMenuRequested(event->globalPosition().toPoint());
        event->accept();
        return;
    }
    m_modifierRotate = false;
    if (event->button() == Qt::LeftButton && !m_image.isNull()
        && (event->modifiers() & Qt::ControlModifier) && (event->modifiers() & Qt::AltModifier)) {
        m_modifierRotate = true;
        m_dragging = true;
        m_lastMousePos = event->pos();
        event->accept();
        return;
    }

    if (event->button() == Qt::LeftButton && !m_image.isNull()) {
        const QPointF imagePoint = viewportToImage(event->position());
        const int grabbedLabel = labelAt(event->position());
        if (grabbedLabel >= 0) {
            m_labelDragIndex = grabbedLabel;
            m_labelDragMeasurement = false;
            m_labelDragStart = event->position();
            m_labelDragOrigin = m_annotations[grabbedLabel].labelOffset;
            setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }
        const int grabbedMeasurementLabel = measurementLabelAt(event->position());
        if (grabbedMeasurementLabel >= 0) {
            m_labelDragIndex = grabbedMeasurementLabel;
            m_labelDragMeasurement = true;
            m_labelDragStart = event->position();
            m_labelDragOrigin = m_measurements[grabbedMeasurementLabel].labelOffset;
            setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::Select) {
            // Handles of the already-selected ROI win over picking another ROI.
            if (selectionValid()) {
                const QVector<QPointF> handles = m_selection.isMeasurement
                    ? QVector<QPointF>{m_measurements[m_selection.index].start, m_measurements[m_selection.index].end}
                    : roiHandles(m_annotations[m_selection.index]);
                const int handle = handleIndexAt(handles, event->position());
                if (handle >= 0) {
                    m_selection.handleIndex = handle;
                    m_selection.draggingBody = false;
                    m_selDragging = true;
                    m_selLastImage = imagePoint;
                    event->accept();
                    return;
                }
            }
            Selection hit = hitTestSelection(event->position());
            if (hit.index >= 0) {
                m_selection = hit;
                m_selDragging = true;
                m_selLastImage = imagePoint;
            } else if (m_selection.index >= 0) {
                m_selection = Selection();
            }
            update();
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::Repulsor) {
            m_repulsing = true;
            m_repulseIndex = pickRepulseTarget(imagePoint);
            if (m_repulseIndex >= 0) {
                m_selection.isMeasurement = false;
                m_selection.index = m_repulseIndex;
                m_selection.handleIndex = -1;
                repulseStroke(imagePoint);
            }
            update();
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::GrowRegion) {
            emit growSeedClicked(imagePoint);
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::Measure) {
            m_measuring = true;
            m_activeMeasurement.start = imagePoint;
            m_activeMeasurement.end = imagePoint;
            update();
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::Point) {
            Annotation annotation{AnnotationType::Point, {imagePoint}, QString()};
            appendAnnotation(annotation);
            update();
            event->accept();
            return;
        }
        if (isClickTool()) {
            addClickPoint(imagePoint);
            m_lastMousePos = event->pos();
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::Rectangle || m_toolMode == ToolMode::Oval || m_toolMode == ToolMode::Arrow ||
            m_toolMode == ToolMode::LayerRoi) {
            m_drawingAnnotation = true;
            m_activeAnnotation = Annotation();
            m_activeAnnotation.type = m_toolMode == ToolMode::Rectangle ? AnnotationType::Rectangle :
                                      m_toolMode == ToolMode::Oval ? AnnotationType::Oval :
                                      m_toolMode == ToolMode::LayerRoi ? AnnotationType::LayerRoi : AnnotationType::Arrow;
            m_activeAnnotation.points << imagePoint << imagePoint;
            update();
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::Brush) {
            m_drawingAnnotation = true;
            m_activeAnnotation = Annotation();
            m_activeAnnotation.type = AnnotationType::Brush;
            m_activeAnnotation.points << imagePoint;
            update();
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::Polygon || m_toolMode == ToolMode::OpenPolygon) {
            if (!m_polygonBuilding) {
                m_polygonBuilding = true;
                m_activeAnnotation = Annotation();
                m_activeAnnotation.type = m_toolMode == ToolMode::Polygon ? AnnotationType::Polygon : AnnotationType::OpenPolygon;
            }
            m_activeAnnotation.points << imagePoint;
            update();
            event->accept();
            return;
        }
        if (m_toolMode == ToolMode::Text) {
            // Horos opens an editable text box directly on the image.
            openTextEditor(imagePoint, -1);
            event->accept();
            return;
        }
    }

    if (event->button() == Qt::RightButton) {
        // Horos right-click opens a menu. Right-drag still zooms once the pointer moves.
        m_rightPressed = true;
        m_rightDragged = false;
        m_contextMenuEmitted = false;
        m_rightPressPos = event->pos();
        m_dragging = false;
        m_lastMousePos = event->pos();
        event->accept();
        return;
    }

    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        m_dragging = true;
        m_lastMousePos = event->pos();
        if (m_toolMode == ToolMode::Pan || event->button() == Qt::MiddleButton)
            setCursor(Qt::ClosedHandCursor);
        event->accept();
    }
}

void ImageViewport::leaveEvent(QEvent *event)
{
    m_overlayMouseValid = false;
    m_loupeVisible = false;
    update();
    QWidget::leaveEvent(event);
}

void ImageViewport::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // Also while the pane is not on screen yet: a new pane gets its real size then.
    placeDetachButton();
}

void ImageViewport::placeDetachButton()
{
    m_detachButton->adjustSize();
    m_detachButton->move((width() - m_detachButton->width()) / 2, 24);
    m_detachButton->raise();
}

void ImageViewport::enterEvent(QEnterEvent *event)
{
    QWidget::enterEvent(event);
    // A screenshot cursor is a bitmap. If it is still on the pane after the
    // screenshot tool is turned off, put the current tool cursor back.
    if (cursor().shape() == Qt::BitmapCursor)
        setToolMode(m_toolMode);
}

void ImageViewport::mouseMoveEvent(QMouseEvent *event)
{
    if (cursor().shape() == Qt::BitmapCursor)
        setToolMode(m_toolMode);
    if (m_cornerOverlay.enabled) {
        m_overlayMouse = event->position();
        m_overlayMouseValid = true;
        update();
    }
    if (m_toolMode == ToolMode::Loupe && !m_image.isNull()) {
        m_loupeImagePos = viewportToImage(event->position());
        m_loupeVisible = true;
        update();
    }
    if (m_orientationHitRect.contains(event->pos()))
        setCursor(Qt::PointingHandCursor);
    else if (cursor().shape() == Qt::PointingHandCursor)
        unsetCursor();
    if (m_labelDragIndex >= 0) {
        if (event->buttons() & Qt::LeftButton) {
            const QPointF offset = m_labelDragOrigin + (event->position() - m_labelDragStart);
            if (m_labelDragMeasurement && m_labelDragIndex < m_measurements.size()) {
                m_measurements[m_labelDragIndex].labelOffset = offset;
                m_measurements[m_labelDragIndex].labelMoved = true;
                update();
            } else if (!m_labelDragMeasurement && m_labelDragIndex < m_annotations.size()) {
                m_annotations[m_labelDragIndex].labelOffset = offset;
                update();
            }
        }
        event->accept();
        return;
    }
    if (m_selDragging) {
        if (event->buttons() & Qt::LeftButton) {
            const QPointF imagePoint = viewportToImage(event->position());
            if (m_selection.handleIndex >= 0)
                moveSelectedVertex(imagePoint);
            else
                translateSelected(imagePoint - m_selLastImage);
            m_selLastImage = imagePoint;
            update();
        }
        event->accept();
        return;
    }
    if (m_toolMode == ToolMode::Repulsor && !m_image.isNull()) {
        m_hoverImagePos = viewportToImage(event->position());
        m_hoverValid = true;
        if (m_repulsing && (event->buttons() & Qt::LeftButton))
            repulseStroke(m_hoverImagePos);
        update();
        event->accept();
        return;
    }
    if (isClickTool() && !m_image.isNull()) {
        const QPointF imagePoint = viewportToImage(event->position());
        m_hoverImagePos = imagePoint;
        m_hoverValid = !m_clickPoints.isEmpty();
        update();
        event->accept();
        return;
    }
    if (m_measuring) {
        m_activeMeasurement.end = viewportToImage(event->position());
        update();
        event->accept();
        return;
    }
    if (m_drawingAnnotation) {
        const QPointF point = viewportToImage(event->position());
        if (m_activeAnnotation.type == AnnotationType::Brush)
            m_activeAnnotation.points << point;
        else if (m_activeAnnotation.points.size() >= 2)
            m_activeAnnotation.points[1] = point;
        update();
        event->accept();
        return;
    }

    if (m_rightPressed && (event->buttons() & Qt::RightButton) && !m_rightDragged) {
        if ((event->pos() - m_rightPressPos).manhattanLength() < 4) {
            event->accept();
            return;
        }
        m_rightDragged = true;
        m_dragging = true;
        m_lastMousePos = m_rightPressPos;
        m_savedLeftTool = m_toolMode;
        m_usingRightTool = true;
        setToolMode(m_rightToolMode);
    }

    if (!m_dragging) {
        setCursor(labelAt(event->position()) >= 0 || measurementLabelAt(event->position()) >= 0 ? Qt::SizeAllCursor :
                  m_toolMode == ToolMode::Pan ? Qt::OpenHandCursor :
                  m_toolMode == ToolMode::Zoom ? Qt::SizeVerCursor :
                  m_toolMode == ToolMode::Select ? Qt::ArrowCursor :
                  m_toolMode == ToolMode::Repulsor ? Qt::BlankCursor : Qt::CrossCursor);
        return;
    }

    const QPoint current = event->pos();
    const QPoint delta = current - m_lastMousePos;
    m_lastMousePos = current;

    if (m_toolMode == ToolMode::Pan || event->buttons() & Qt::MiddleButton) {
        m_panOffset += QPointF(delta);
        update();
        emit viewAdjusted();
    } else if (m_toolMode == ToolMode::FusionWl) {
        // Horos tWLBlended: drag windows the fused secondary series, not the base.
        emit fusionWindowDelta(delta.x(), delta.y());
    } else if (m_toolMode == ToolMode::Zoom) {
        applyZoomFactor(1.0 - delta.y() / 240.0);
    } else if (m_toolMode == ToolMode::Rotate || m_modifierRotate) {
        m_rotationDegrees = std::fmod(m_rotationDegrees + delta.x() * 0.5 + 360.0, 360.0);
        update();
        emit viewAdjusted();
    } else if (m_toolMode == ToolMode::Scroll) {
        m_scrollAccum += delta.y();
        while (m_scrollAccum >= 4) {
            emit sliceDelta(1);
            m_scrollAccum -= 4;
        }
        while (m_scrollAccum <= -4) {
            emit sliceDelta(-1);
            m_scrollAccum += 4;
        }
    } else if (m_toolMode == ToolMode::WindowLevel) {
        emit windowLevelDelta(delta.x(), delta.y());
    }

    event->accept();
}

void ImageViewport::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_modifierRotate && event->button() == Qt::LeftButton) {
        m_modifierRotate = false;
        m_dragging = false;
        event->accept();
        return;
    }
    if (m_selDragging && event->button() == Qt::LeftButton) {
        m_selDragging = false;
        m_selection.handleIndex = -1;
        m_selection.draggingBody = false;
        update();
        event->accept();
        return;
    }
    if (m_repulsing && event->button() == Qt::LeftButton) {
        m_repulsing = false;
        m_repulseIndex = -1;
        update();
        event->accept();
        return;
    }
    if (m_labelDragIndex >= 0 && event->button() == Qt::LeftButton) {
        m_labelDragIndex = -1;
        m_labelDragMeasurement = false;
        emit annotationsChanged();
        setToolMode(m_toolMode);
        event->accept();
        return;
    }
    // Click tools: a press-drag-release gesture commits the release position as
    // the next vertex (Horos lets each arm be placed by click OR by drag).
    if (isClickTool() && event->button() == Qt::LeftButton && m_hoverValid && !m_clickPoints.isEmpty()) {
        // Only commit as a new vertex when the pointer actually moved since the
        // press — a plain click already registered its point in mousePress.
        const QPointF delta = m_hoverImagePos - m_clickPoints.last();
        const double pixelDistance = std::hypot(delta.x(), delta.y());
        const double minDrag = 4.0 / std::max(0.25, fitScale() * m_userZoom);
        if (pixelDistance >= minDrag) {
            addClickPoint(m_hoverImagePos);
            m_hoverValid = false;
        }
        m_dragging = false;
        event->accept();
        return;
    }
    if (m_measuring && event->button() == Qt::LeftButton) {
        m_activeMeasurement.end = viewportToImage(event->position());
        const double pixelLength = std::hypot(m_activeMeasurement.end.x() - m_activeMeasurement.start.x(),
                                              m_activeMeasurement.end.y() - m_activeMeasurement.start.y());
        if (pixelLength >= 2.0)
            appendMeasurement(m_activeMeasurement);
        m_measuring = false;
        update();
        event->accept();
        return;
    }
    if (m_drawingAnnotation && event->button() == Qt::LeftButton) {
        const bool keep = m_activeAnnotation.type == AnnotationType::Brush ? m_activeAnnotation.points.size() > 2 :
                          m_activeAnnotation.points.size() >= 2 && m_activeAnnotation.points[0] != m_activeAnnotation.points[1];
        const AnnotationType releasedType = m_activeAnnotation.type;
        const QPointF tail = m_activeAnnotation.points.isEmpty() ? QPointF() : m_activeAnnotation.points.first();
        if (keep && releasedType == AnnotationType::Brush) {
            // tPencil/tPlain: a released brush stroke becomes a closed freehand ROI.
            m_activeAnnotation.type = AnnotationType::Pencil;
            m_activeAnnotation.points << m_activeAnnotation.points.first();
        }
        if (keep)
            appendAnnotation(m_activeAnnotation);
        m_drawingAnnotation = false;
        m_activeAnnotation = Annotation();
        update();
        // Horos: finishing an arrow opens its label box at the arrow tail.
        if (keep && releasedType == AnnotationType::Arrow)
            openTextEditor(tail, m_annotations.size() - 1);
        event->accept();
        return;
    }

    if (event->button() == Qt::RightButton) {
        m_rightPressed = false;
        if (!m_contextMenuBlocked && !m_rightDragged) {
            m_contextMenuEmitted = true;
            emit contextMenuRequested(event->globalPosition().toPoint(), event->pos());
        }
        m_dragging = false;
        if (m_usingRightTool) {
            m_usingRightTool = false;
            setToolMode(m_savedLeftTool);
        } else {
            setToolMode(m_toolMode);
        }
        event->accept();
        return;
    }
    m_dragging = false;
    setToolMode(m_toolMode);
}

void ImageViewport::contextMenuEvent(QContextMenuEvent *event)
{
    if (m_contextMenuBlocked || m_rightDragged || m_contextMenuEmitted) {
        m_rightDragged = false;
        m_contextMenuEmitted = false;
        event->accept();
        return;
    }
    emit contextMenuRequested(event->globalPos(), event->pos());
    event->accept();
}

void ImageViewport::mouseDoubleClickEvent(QMouseEvent *event)
{
    // A quick second click reaches us as a double-click, not a press — register
    // it as a vertex so rapid Horos-style angle clicking isn't dropped.
    if (isClickTool() && event->button() == Qt::LeftButton && !m_image.isNull()) {
        addClickPoint(viewportToImage(event->position()));
        event->accept();
        return;
    }
    if ((m_toolMode == ToolMode::Polygon || m_toolMode == ToolMode::OpenPolygon) && m_polygonBuilding) {
        if (m_activeAnnotation.points.size() >= (m_activeAnnotation.type == AnnotationType::Polygon ? 3 : 2))
            appendAnnotation(m_activeAnnotation);
        m_polygonBuilding = false;
        m_activeAnnotation = Annotation();
        update();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && !m_image.isNull()) {
        emit expandToggleRequested();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void ImageViewport::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() & Qt::ControlModifier || m_toolMode == ToolMode::Zoom)
        applyZoomFactor(event->angleDelta().y() > 0 ? 1.12 : 1.0 / 1.12);
    else
        emit sliceDelta(event->angleDelta().y() > 0 ? -1 : 1);
    event->accept();
}

void ImageViewport::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        if (m_selection.index >= 0 && selectionValid()) {
            deleteSelection();
            update();
            event->accept();
            return;
        }
    }
    if (event->key() == Qt::Key_Escape) {
        if (m_measuring || m_drawingAnnotation || m_polygonBuilding || !m_clickPoints.isEmpty()) {
            m_measuring = false;
            m_drawingAnnotation = false;
            m_polygonBuilding = false;
            m_clickPoints.clear();
            m_activeAnnotation = Annotation();
            update();
            event->accept();
            return;
        }
        if (m_selection.index >= 0) {
            m_selection = Selection();
            m_selDragging = false;
            update();
            event->accept();
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

double ImageViewport::fitScale() const
{
    if (m_image.isNull() || width() <= 0 || height() <= 0)
        return 1.0;

    const double radians = m_rotationDegrees * M_PI / 180.0;
    const double c = std::abs(std::cos(radians));
    const double sn = std::abs(std::sin(radians));
    const double imageWidth = m_image.width() * c + m_image.height() * sn;
    const double imageHeight = m_image.width() * sn + m_image.height() * c;
        return std::min(width() / imageWidth, height() / imageHeight);
}

void ImageViewport::applyZoomFactor(double factor)
{
    m_userZoom = std::clamp(m_userZoom * factor, 0.08, 24.0);
    update();
    emit viewAdjusted();
}

QPointF ImageViewport::viewportToImage(const QPointF &point) const
{
    bool invertible = false;
    const QTransform inverse = imageTransform().inverted(&invertible);
    return invertible ? inverse.map(point) : point;
}

QPointF ImageViewport::imageToViewport(const QPointF &point) const
{
    return imageTransform().map(point);
}

QTransform ImageViewport::imageTransform() const
{
    QTransform transform;
    transform.translate(width() / 2.0 + m_panOffset.x(), height() / 2.0 + m_panOffset.y());
    const double scale = fitScale() * m_userZoom;
    transform.scale(scale, scale);
    transform.rotate(m_rotationDegrees);
    transform.scale(m_flipH ? -1.0 : 1.0, m_flipV ? -1.0 : 1.0);
    transform.translate(-m_image.width() / 2.0, -m_image.height() / 2.0);
    return transform;
}

bool ImageViewport::isClickTool() const
{
    return m_toolMode == ToolMode::Angle || m_toolMode == ToolMode::DynamicAngle ||
           m_toolMode == ToolMode::PerpendicularAxis || m_toolMode == ToolMode::TTGT ||
           m_toolMode == ToolMode::Cobb;
}

void ImageViewport::addClickPoint(const QPointF &point)
{
    if (m_clickPoints.isEmpty()) {
        m_activeAnnotation = Annotation();
        m_activeAnnotation.type = m_toolMode == ToolMode::Angle ? AnnotationType::Angle :
                                  m_toolMode == ToolMode::DynamicAngle ? AnnotationType::DynamicAngle :
                                  m_toolMode == ToolMode::TTGT ? AnnotationType::TTGT :
                                  m_toolMode == ToolMode::Cobb ? AnnotationType::Cobb :
                                  AnnotationType::PerpendicularAxis;
    }
    m_clickPoints << point;
    m_activeAnnotation.points = m_clickPoints;
    finishClickAnnotationIfReady();
    update();
}

void ImageViewport::finishClickAnnotationIfReady()
{
    int required = 0;
    if (m_activeAnnotation.type == AnnotationType::Angle)
        required = 3;
    else if (m_activeAnnotation.type == AnnotationType::DynamicAngle || m_activeAnnotation.type == AnnotationType::Cobb)
        required = 4;
    else if (m_activeAnnotation.type == AnnotationType::TTGT)
        required = 4;
    else if (m_activeAnnotation.type == AnnotationType::PerpendicularAxis)
        required = 3;
    if (required > 0 && m_clickPoints.size() == required) {
        appendAnnotation(m_activeAnnotation);
        m_clickPoints.clear();
        m_activeAnnotation = Annotation();
    }
}

void ImageViewport::paintAnnotation(QPainter &painter, const Annotation &annotation) const
{
    if (annotation.points.isEmpty())
        return;
    QPen pen(annotation.type == AnnotationType::Text ? QColor(255, 216, 88) : QColor(55, 214, 122),
             std::max(1.0, double(annotation.thickness > 0 ? annotation.thickness : m_roiThickness)));
    pen.setCosmetic(true);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    const QVector<QPointF> &p = annotation.points;
    switch (annotation.type) {
    case AnnotationType::Angle:
    case AnnotationType::DynamicAngle:
    case AnnotationType::Cobb:
        if (p.size() > 1) {
            painter.drawLine(p[0], p[1]);
            if (p.size() > 3)
                painter.drawLine(p[2], p[3]);
            else if (p.size() > 2 && annotation.type == AnnotationType::Angle)
                painter.drawLine(p[1], p[2]);
            if (annotation.type == AnnotationType::Cobb && p.size() >= 4) {
                auto extend = [](const QPointF &a, const QPointF &b) {
                    const QPointF d = b - a;
                    return QPair<QPointF, QPointF>(a - d * 0.35, b + d * 0.35);
                };
                QPen construct(QColor(255, 220, 40, 200), 1.0, Qt::DashLine);
                construct.setCosmetic(true);
                painter.setPen(construct);
                const auto first = extend(p[0], p[1]);
                const auto second = extend(p[2], p[3]);
                painter.drawLine(first.first, first.second);
                painter.drawLine(second.first, second.second);
                const QPointF mid1 = (p[0] + p[1]) * 0.5;
                const QPointF mid2 = (p[2] + p[3]) * 0.5;
                const QPointF dir1 = p[1] - p[0];
                const QPointF dir2 = p[3] - p[2];
                const double len1 = std::hypot(dir1.x(), dir1.y());
                const double len2 = std::hypot(dir2.x(), dir2.y());
                if (len1 > 0.0 && len2 > 0.0) {
                    const QPointF n1(-dir1.y() / len1, dir1.x() / len1);
                    const QPointF n2(-dir2.y() / len2, dir2.x() / len2);
                    const double reach = 28.0 / std::max(0.25, fitScale() * m_userZoom);
                    painter.drawLine(mid1 - n1 * reach, mid1 + n1 * reach);
                    painter.drawLine(mid2 - n2 * reach, mid2 + n2 * reach);
                }
                painter.setPen(pen);
            }

            // Horos draws a small arc marking the measured angle.
            const double r = 16.0 / std::max(0.25, fitScale() * m_userZoom);
            if (annotation.type == AnnotationType::Angle && p.size() >= 3) {
                const QVector2D a(p[0] - p[1]), b(p[2] - p[1]);
                if (a.length() > 0 && b.length() > 0) {
                    const double a1 = std::atan2(-a.y(), a.x()) * 180.0 / M_PI;
                    double a2 = std::atan2(-b.y(), b.x()) * 180.0 / M_PI;
                    double span = a2 - a1;
                    while (span > 180.0) span -= 360.0;
                    while (span < -180.0) span += 360.0;
                    painter.drawArc(QRectF(p[1] - QPointF(r, r), QSizeF(2 * r, 2 * r)),
                                    static_cast<int>(a1 * 16), static_cast<int>(span * 16));
                }
            } else if (annotation.type == AnnotationType::DynamicAngle && p.size() >= 4) {
                const QPointF d1 = p[1] - p[0], d2 = p[3] - p[2];
                const double det = d1.x() * d2.y() - d1.y() * d2.x();
                if (std::abs(det) > 1e-9) {
                    const QPointF d3 = p[2] - p[0];
                    const double t = (d3.x() * d2.y() - d3.y() * d2.x()) / det;
                    const QPointF center = p[0] + d1 * t;
                    const QVector2D a(QPointF((p[0] + p[1]) / 2.0) - center);
                    const QVector2D b(QPointF((p[2] + p[3]) / 2.0) - center);
                    if (a.length() > 0 && b.length() > 0) {
                        double a1 = std::atan2(-a.y(), a.x()) * 180.0 / M_PI;
                        double a2 = std::atan2(-b.y(), b.x()) * 180.0 / M_PI;
                        double span = a2 - a1;
                        while (span > 180.0) span -= 360.0;
                        while (span < -180.0) span += 360.0;
                        painter.drawArc(QRectF(center - QPointF(r, r), QSizeF(2 * r, 2 * r)),
                                        static_cast<int>(a1 * 16), static_cast<int>(span * 16));
                    }
                }
            }
        }
        break;
    case AnnotationType::PerpendicularAxis:
        if (p.size() > 1) {
            painter.drawLine(p[0], p[1]);
            if (p.size() > 2) {
                const QPointF a = p[1] - p[0];
                const double len2 = a.x()*a.x()+a.y()*a.y();
                if (len2 > 0.0) {
                    const double t = ((p[2].x()-p[0].x())*a.x() + (p[2].y()-p[0].y())*a.y()) / len2;
                    const QPointF projection = p[0] + a*t;
                    const QPointF n(p[2]-projection);
                    painter.drawLine(projection-n, projection+n);
                }
            }
        }
        break;
    case AnnotationType::Rectangle:
        if (p.size() >= 2) painter.drawRect(QRectF(p[0], p[1]).normalized());
        break;
    case AnnotationType::Oval:
        if (p.size() >= 2) painter.drawEllipse(QRectF(p[0], p[1]).normalized());
        break;
    case AnnotationType::LayerRoi:
        // Horos tLayerROI: a lens into another rendering of the data — the fused
        // series at full opacity when fusion is on, else the inverted image.
        if (p.size() >= 2) {
            const QRectF r = QRectF(p[0], p[1]).normalized();
            if (r.width() > 0.5 && r.height() > 0.5) {
                painter.save();
                painter.setClipRect(r);
                const QRectF target(0, 0, m_image.width(), m_image.height());
                if (!m_fusionImage.isNull())
                    painter.drawImage(target, m_fusionImage);
                else
                    painter.drawImage(target, invertedLensImage());
                painter.restore();
            }
            painter.drawRect(r);
        }
        break;
    case AnnotationType::Arrow:
        if (p.size() >= 2) {
            painter.drawLine(p[0], p[1]);
            const double angle = std::atan2(p[1].y()-p[0].y(), p[1].x()-p[0].x());
            const double size = 8.0 / std::max(0.25, fitScale()*m_userZoom);
            for (int sign : {-1, 1}) {
                const double a = angle + sign * 2.65;
                painter.drawLine(p[1], QPointF(p[1].x()+std::cos(a)*size, p[1].y()+std::sin(a)*size));
            }
        }
        break;
    case AnnotationType::Polygon:
        if (p.size() >= 2) painter.drawPolygon(p.constData(), p.size());
        break;
    case AnnotationType::Pencil:
        if (p.size() >= 3) {
            painter.setBrush(QColor(55, 214, 122, 40));
            painter.drawPolygon(p.constData(), p.size());
            painter.setBrush(Qt::NoBrush);
        } else if (p.size() >= 2) {
            painter.drawPolyline(p.constData(), p.size());
        }
        break;
    case AnnotationType::TTGT:
        if (p.size() >= 2) {
            // p0-p1: posterior condylar tangent (drawn slightly extended), p2: trochlear
            // groove, p3: tibial tuberosity — project both onto the tangent.
            const QPointF d = p[1] - p[0];
            painter.drawLine(p[0] - d * 0.15, p[1] + d * 0.15);
            const double len2 = d.x() * d.x() + d.y() * d.y();
            if (len2 > 0.0 && p.size() >= 3) {
                auto project = [&](int i) {
                    const double t = ((p[i].x() - p[0].x()) * d.x() + (p[i].y() - p[0].y()) * d.y()) / len2;
                    return p[0] + d * t;
                };
                const QPointF proj2 = project(2);
                QPen dashPen(pen.color(), 1.2, Qt::DashLine);
                dashPen.setCosmetic(true);
                painter.setPen(dashPen);
                painter.drawLine(p[2], proj2);
                QPointF proj3;
                if (p.size() >= 4) {
                    proj3 = project(3);
                    painter.drawLine(p[3], proj3);
                }
                painter.setPen(pen);
                if (p.size() >= 4) {
                    QPen highlight(QColor(255, 190, 90), 2.4);
                    highlight.setCosmetic(true);
                    painter.setPen(highlight);
                    painter.drawLine(proj2, proj3);
                    painter.setPen(pen);
                }
            }
        }
        break;
    case AnnotationType::OpenPolygon:
    case AnnotationType::Brush:
        if (p.size() >= 2) painter.drawPolyline(p.constData(), p.size());
        break;
    case AnnotationType::Point: {
        const double size = 7.0 / std::max(0.25, fitScale()*m_userZoom);
        painter.drawLine(p[0]+QPointF(-size,0), p[0]+QPointF(size,0));
        painter.drawLine(p[0]+QPointF(0,-size), p[0]+QPointF(0,size));
        painter.setBrush(QColor(55,214,122));
        painter.drawEllipse(p[0], size/4.0, size/4.0);
        painter.setBrush(Qt::NoBrush);
        break;
    }
    case AnnotationType::Text: {
        QFont font = painter.font();
        font.setPointSizeF(11.0 / std::max(0.25, fitScale()*m_userZoom));
        painter.setFont(font);
        painter.drawText(p[0], annotation.text);
        break;
    }
    }
}

double ImageViewport::calibratedLength(const QVector<QPointF> &points, bool closed) const
{
    if (points.size() < 2)
        return 0.0;
    double length = 0.0;
    const int segments = closed ? points.size() : points.size() - 1;
    for (int i = 0; i < segments; ++i) {
        const QPointF delta = points[(i+1)%points.size()] - points[i];
        length += m_hasPixelSpacing ? std::hypot(delta.x()*m_columnSpacing, delta.y()*m_rowSpacing)
                                    : std::hypot(delta.x(), delta.y());
    }
    return length;
}

QString ImageViewport::roiStatsText(const Annotation &annotation) const
{
    if (!m_pixelValueProvider || annotation.points.size() < 2)
        return {};
    const QVector<QPointF> &p = annotation.points;
    QRectF rect;
    const bool freehand = annotation.type == AnnotationType::Polygon || annotation.type == AnnotationType::Pencil ||
                          annotation.type == AnnotationType::Brush;
    if (annotation.type == AnnotationType::Rectangle || annotation.type == AnnotationType::Oval) {
        rect = QRectF(p[0], p[1]).normalized();
    } else if (freehand && p.size() >= 3) {
        double minX = p[0].x(), maxX = p[0].x(), minY = p[0].y(), maxY = p[0].y();
        for (const QPointF &pt : p) {
            minX = std::min(minX, pt.x()); maxX = std::max(maxX, pt.x());
            minY = std::min(minY, pt.y()); maxY = std::max(maxY, pt.y());
        }
        rect = QRectF(QPointF(minX, minY), QPointF(maxX, maxY)).normalized();
    } else {
        return {};
    }
    if (rect.width() < 1.0 || rect.height() < 1.0)
        return {};
    const int strideX = std::max(1, static_cast<int>(rect.width() / 64.0));
    const int strideY = std::max(1, static_cast<int>(rect.height() / 64.0));
    double sum = 0.0, sum2 = 0.0, minimum = std::numeric_limits<double>::max(), maximum = std::numeric_limits<double>::lowest();
    int count = 0;
    for (int y = std::max(0, static_cast<int>(rect.top())); y <= std::min(m_image.height()-1, static_cast<int>(rect.bottom())); y += strideY) {
        for (int x = std::max(0, static_cast<int>(rect.left())); x <= std::min(m_image.width()-1, static_cast<int>(rect.right())); x += strideX) {
            if (annotation.type == AnnotationType::Oval) {
                const double nx = (x - rect.center().x()) / (rect.width()/2.0);
                const double ny = (y - rect.center().y()) / (rect.height()/2.0);
                if (nx*nx + ny*ny > 1.0)
                    continue;
            } else if (freehand && !pointInPolygon(p, QPointF(x, y))) {
                continue;
            }
            double value = 0.0;
            if (!m_pixelValueProvider(x, y, value))
                continue;
            sum += value;
            sum2 += value*value;
            minimum = std::min(minimum, value);
            maximum = std::max(maximum, value);
            ++count;
        }
    }
    if (count <= 0)
        return {};
    const double mean = sum/count;
    const double sd = std::sqrt(std::max(0.0, sum2/count - mean*mean));
    return QStringLiteral(" · Mean %1 SD %2 Min %3 Max %4").arg(mean,0,'f',1).arg(sd,0,'f',1).arg(minimum,0,'f',0).arg(maximum,0,'f',0);
}

QString ImageViewport::annotationText(const Annotation &annotation) const
{
    const QVector<QPointF> &p = annotation.points;
    auto areaScale = [this]() { return m_hasPixelSpacing ? m_rowSpacing*m_columnSpacing : 1.0; };
    if (annotation.type == AnnotationType::Point && !p.isEmpty()) {
        double value = 0.0;
        const int x = static_cast<int>(std::lround(p[0].x()));
        const int y = static_cast<int>(std::lround(p[0].y()));
        if (m_pixelValueProvider && m_pixelValueProvider(x, y, value))
            return QStringLiteral("(%1, %2) · %3 HU").arg(x).arg(y).arg(value,0,'f',1);
        return QStringLiteral("(%1, %2)").arg(x).arg(y);
    }
    if (annotation.type == AnnotationType::Angle && p.size() == 3) {
        const QVector2D a(p[0]-p[1]), b(p[2]-p[1]);
        if (a.length() > 0 && b.length() > 0) {
            const double dot = QVector2D::dotProduct(a.normalized(), b.normalized());
            return QStringLiteral("%1°").arg(std::acos(std::clamp(dot,-1.0,1.0))*180.0/M_PI,0,'f',1);
        }
    }
    if ((annotation.type == AnnotationType::DynamicAngle || annotation.type == AnnotationType::Cobb) && p.size() == 4) {
        const QVector2D a(p[1]-p[0]), b(p[3]-p[2]);
        if (a.length() > 0 && b.length() > 0) {
            const double dot = QVector2D::dotProduct(a.normalized(), b.normalized());
            const double degrees = std::acos(std::clamp(std::abs(dot),0.0,1.0))*180.0/M_PI;
            if (annotation.type == AnnotationType::Cobb)
                return QStringLiteral("Cobb %1°").arg(degrees, 0, 'f', 1);
            return QStringLiteral("%1°").arg(degrees,0,'f',1);
        }
    }
    if (annotation.type == AnnotationType::PerpendicularAxis && p.size() == 3) {
        const QPointF a = p[1]-p[0];
        const double len2 = a.x()*a.x()+a.y()*a.y();
        if (len2 > 0.0) {
            const double t = ((p[2].x()-p[0].x())*a.x() + (p[2].y()-p[0].y())*a.y()) / len2;
            const QPointF projection = p[0]+a*t;
            const QPointF n = p[2]-projection;
            QVector<QPointF> major{p[0],p[1]};
            QVector<QPointF> minor{projection-n,projection+n};
            const double d1 = calibratedLength(major,false);
            const double d2 = calibratedLength(minor,false);
            return QStringLiteral("%1 × %2 %3").arg(d1,0,'f',1).arg(d2,0,'f',1).arg(m_hasPixelSpacing?"mm":"px");
        }
    }
    if (annotation.type == AnnotationType::LayerRoi && p.size() >= 2)
        return m_fusionImage.isNull() ? QStringLiteral("Lens")
                                      : QStringLiteral("Fusion %1%").arg(qRound(m_fusionOpacity * 100.0));
    if ((annotation.type == AnnotationType::Rectangle || annotation.type == AnnotationType::Oval) && p.size() >= 2) {
        const double area = std::abs((p[1].x()-p[0].x())*(p[1].y()-p[0].y()))*areaScale()*(annotation.type==AnnotationType::Oval?M_PI/4.0:1.0);
        const QString base = m_hasPixelSpacing ? QStringLiteral("%1 mm²").arg(area,0,'f',1) : QStringLiteral("%1 px²").arg(area,0,'f',1);
        return base + roiStatsText(annotation);
    }
    if (annotation.type == AnnotationType::TTGT && p.size() == 4) {
        const QPointF d = p[1] - p[0];
        const double len2 = d.x() * d.x() + d.y() * d.y();
        if (len2 > 0.0) {
            const double t2 = ((p[2].x() - p[0].x()) * d.x() + (p[2].y() - p[0].y()) * d.y()) / len2;
            const double t3 = ((p[3].x() - p[0].x()) * d.x() + (p[3].y() - p[0].y()) * d.y()) / len2;
            const double distance = calibratedLength({p[0] + d * t2, p[0] + d * t3}, false);
            return QStringLiteral("TT-TG: %1 %2").arg(distance, 0, 'f', 1).arg(m_hasPixelSpacing ? "mm" : "px");
        }
    }
    if ((annotation.type == AnnotationType::Polygon || annotation.type == AnnotationType::Pencil ||
         annotation.type == AnnotationType::Brush) && p.size() >= 3) {
        double sum=0; for(int i=0;i<p.size();++i){const QPointF &a=p[i],&b=p[(i+1)%p.size()];sum+=a.x()*b.y()-b.x()*a.y();}
        const double area=std::abs(sum)*0.5*areaScale();
        const QString base = m_hasPixelSpacing ? QStringLiteral("%1 mm²").arg(area,0,'f',1) : QStringLiteral("%1 px²").arg(area,0,'f',1);
        return base + roiStatsText(annotation);
    }
    if (annotation.type == AnnotationType::OpenPolygon && p.size() >= 2) {
        const double length = calibratedLength(p,false);
        return QStringLiteral("%1 %2").arg(length,0,'f',1).arg(m_hasPixelSpacing?"mm":"px");
    }
    if (annotation.type == AnnotationType::Arrow && p.size() >= 2)
        return annotation.text;
    return {};
}

const ImageViewport::MeasurementLine *ImageViewport::previousLength(const MeasurementLine &line) const
{
    const MeasurementLine *previous = nullptr;
    bool matched = false;
    for (const MeasurementLine &other : m_measurements) {
        if (other.slice != line.slice)
            continue;
        if (other.start == line.start && other.end == line.end) {
            matched = true;
            break;
        }
        previous = &other;
    }
    if (!matched && m_measuring && line.start == m_activeMeasurement.start && line.end == m_activeMeasurement.end) {
        previous = nullptr;
        for (const MeasurementLine &other : m_measurements) {
            if (other.slice == line.slice)
                previous = &other;
        }
    }
    return previous;
}

double ImageViewport::cobbAngleDegrees(const MeasurementLine &first, const MeasurementLine &second) const
{
    double px = m_hasPixelSpacing ? m_columnSpacing : 1.0;
    double py = m_hasPixelSpacing ? m_rowSpacing : 1.0;
    if (px == 0.0 || py == 0.0) {
        px = 1.0;
        py = 1.0;
    }
    const double angle1 = std::atan2(first.start.y() * py - first.end.y() * py, first.start.x() * px - first.end.x() * px);
    const double angle2 = std::atan2(second.start.y() * py - second.end.y() * py, second.start.x() * px - second.end.x() * px);
    double angle = (angle1 - angle2) * 180.0 / M_PI;
    if (angle < -180.0)
        angle = -180.0 - angle;
    else if (angle < -90.0)
        angle += 180.0;
    else if (angle < 0.0)
        angle *= -1.0;
    if (angle > 270.0)
        angle = 360.0 - angle;
    else if (angle > 180.0)
        angle -= 180.0;
    else if (angle > 90.0)
        angle = 180.0 - angle;
    return angle;
}

QString ImageViewport::measurementText(const MeasurementLine &line) const
{
    const double dx = line.end.x() - line.start.x();
    const double dy = line.end.y() - line.start.y();
    QString text;
    if (m_hasPixelSpacing) {
        const double millimeters = std::hypot(dx * m_columnSpacing, dy * m_rowSpacing);
        text = QStringLiteral("%1 mm").arg(millimeters, 0, 'f', 1);
    } else {
        const double pixels = std::hypot(dx, dy);
        text = QStringLiteral("%1 px").arg(pixels, 0, 'f', 1);
    }
    if (m_displayCobb) {
        if (const MeasurementLine *previous = previousLength(line))
            text += QStringLiteral("  Angle: %1°").arg(cobbAngleDegrees(*previous, line), 0, 'f', 2);
    }
    return text;
}

void ImageViewport::addLengthMeasurement(const QPointF &start, const QPointF &end)
{
    MeasurementLine line;
    line.start = start;
    line.end = end;
    appendMeasurement(line);
    update();
}

int ImageViewport::lengthMeasurementCount() const
{
    return static_cast<int>(m_measurements.size());
}

QString ImageViewport::lengthMeasurementCaption(int index) const
{
    if (index < 0 || index >= m_measurements.size())
        return {};
    return measurementText(m_measurements[index]);
}

bool ImageViewport::isClosedRoiType(AnnotationType type) const
{
    return type == AnnotationType::Rectangle || type == AnnotationType::Oval ||
           type == AnnotationType::Polygon || type == AnnotationType::Pencil ||
           type == AnnotationType::Brush || type == AnnotationType::LayerRoi;
}

double ImageViewport::selectionTolerance() const
{
    return 6.0 / std::max(0.25, fitScale() * m_userZoom);
}

double ImageViewport::distToSegment(const QPointF &point, const QPointF &a, const QPointF &b) const
{
    const QPointF ab = b - a;
    const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
    const double t = len2 > 0.0
        ? std::clamp(((point.x() - a.x()) * ab.x() + (point.y() - a.y()) * ab.y()) / len2, 0.0, 1.0)
        : 0.0;
    const QPointF projection = a + ab * t;
    return std::hypot(point.x() - projection.x(), point.y() - projection.y());
}

bool ImageViewport::pointInPolygon(const QVector<QPointF> &polygon, const QPointF &point) const
{
    bool inside = false;
    for (int i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const QPointF &a = polygon[i];
        const QPointF &b = polygon[j];
        if ((a.y() > point.y()) != (b.y() > point.y()) &&
            point.x() < (b.x() - a.x()) * (point.y() - a.y()) / (b.y() - a.y()) + a.x())
            inside = !inside;
    }
    return inside;
}

QVector<QPair<QPointF, QPointF>> ImageViewport::roiSegments(const Annotation &annotation) const
{
    const QVector<QPointF> &p = annotation.points;
    QVector<QPair<QPointF, QPointF>> segments;
    auto add = [&segments](const QPointF &a, const QPointF &b) { segments.append({a, b}); };
    switch (annotation.type) {
    case AnnotationType::Angle:
        if (p.size() > 1) add(p[0], p[1]);
        if (p.size() > 2) add(p[1], p[2]);
        break;
    case AnnotationType::DynamicAngle:
    case AnnotationType::Cobb:
        if (p.size() > 1) add(p[0], p[1]);
        if (p.size() > 3) add(p[2], p[3]);
        break;
    case AnnotationType::PerpendicularAxis:
        if (p.size() > 1) add(p[0], p[1]);
        if (p.size() > 2) {
            const QPointF a = p[1] - p[0];
            const double len2 = a.x() * a.x() + a.y() * a.y();
            if (len2 > 0.0) {
                const double t = ((p[2].x() - p[0].x()) * a.x() + (p[2].y() - p[0].y()) * a.y()) / len2;
                const QPointF projection = p[0] + a * t;
                const QPointF n(p[2] - projection);
                add(projection - n, projection + n);
            }
        }
        break;
    case AnnotationType::TTGT:
        if (p.size() > 1) {
            const QPointF d = p[1] - p[0];
            add(p[0] - d * 0.15, p[1] + d * 0.15);
            const double len2 = d.x() * d.x() + d.y() * d.y();
            if (len2 > 0.0 && p.size() >= 3) {
                auto project = [&](int i) {
                    const double t = ((p[i].x() - p[0].x()) * d.x() + (p[i].y() - p[0].y()) * d.y()) / len2;
                    return p[0] + d * t;
                };
                const QPointF proj2 = project(2);
                add(p[2], proj2);
                if (p.size() >= 4) {
                    const QPointF proj3 = project(3);
                    add(p[3], proj3);
                    add(proj2, proj3);
                }
            }
        }
        break;
    case AnnotationType::Arrow:
        if (p.size() > 1) add(p[0], p[1]);
        break;
    case AnnotationType::LayerRoi:
        if (p.size() > 1) {
            const QRectF r = QRectF(p[0], p[1]).normalized();
            add(r.topLeft(), r.topRight());
            add(r.topRight(), r.bottomRight());
            add(r.bottomRight(), r.bottomLeft());
            add(r.bottomLeft(), r.topLeft());
        }
        break;
    default:
        for (int i = 0; i + 1 < p.size(); ++i)
            add(p[i], p[i + 1]);
        break;
    }
    return segments;
}

bool ImageViewport::closedShapeHit(const Annotation &annotation, const QPointF &imagePos, double tolerance) const
{
    const QVector<QPointF> &p = annotation.points;
    if (p.size() < 2)
        return false;
    if (annotation.type == AnnotationType::Rectangle || annotation.type == AnnotationType::LayerRoi) {
        const QRectF r = QRectF(p[0], p[1]).normalized();
        if (r.contains(imagePos))
            return true;
        const QVector<QPointF> corners{r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
        for (int i = 0; i < 4; ++i)
            if (distToSegment(imagePos, corners[i], corners[(i + 1) % 4]) <= tolerance)
                return true;
        return false;
    }
    if (annotation.type == AnnotationType::Oval) {
        const QRectF r = QRectF(p[0], p[1]).normalized();
        if (r.width() <= 0.0 || r.height() <= 0.0)
            return false;
        const double nx = (imagePos.x() - r.center().x()) / (r.width() / 2.0);
        const double ny = (imagePos.y() - r.center().y()) / (r.height() / 2.0);
        const double norm = std::sqrt(nx * nx + ny * ny);
        // Inside, or near the outline (approximate radial distance to the edge).
        return norm <= 1.0 || (norm - 1.0) * std::min(r.width(), r.height()) * 0.5 <= tolerance;
    }
    if (p.size() < 3)
        return distToSegment(imagePos, p.first(), p.last()) <= tolerance;
    if (pointInPolygon(p, imagePos))
        return true;
    for (int i = 0; i < p.size(); ++i)
        if (distToSegment(imagePos, p[i], p[(i + 1) % p.size()]) <= tolerance)
            return true;
    return false;
}

bool ImageViewport::openShapeHit(const Annotation &annotation, const QPointF &imagePos, double tolerance) const
{
    const QVector<QPointF> &p = annotation.points;
    if (p.isEmpty())
        return false;
    if (annotation.type == AnnotationType::Text || annotation.type == AnnotationType::Point)
        return std::hypot(p.first().x() - imagePos.x(), p.first().y() - imagePos.y()) <= tolerance * 1.6;
    for (const auto &segment : roiSegments(annotation))
        if (distToSegment(imagePos, segment.first, segment.second) <= tolerance)
            return true;
    for (const QPointF &v : p)
        if (std::hypot(v.x() - imagePos.x(), v.y() - imagePos.y()) <= tolerance)
            return true;
    return false;
}

QVector<QPointF> ImageViewport::roiHandles(const Annotation &annotation) const
{
    const QVector<QPointF> &p = annotation.points;
    if (p.isEmpty())
        return {};
    if (annotation.type == AnnotationType::Rectangle || annotation.type == AnnotationType::Oval ||
        annotation.type == AnnotationType::LayerRoi) {
        if (p.size() < 2)
            return {p[0]};
        const QRectF r = QRectF(p[0], p[1]).normalized();
        return {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft(),
                QPointF(r.center().x(), r.top()), QPointF(r.right(), r.center().y()),
                QPointF(r.center().x(), r.bottom()), QPointF(r.left(), r.center().y())};
    }
    // Pencil stores its first point twice (closed stroke) — skip the duplicate.
    const int count = annotation.type == AnnotationType::Pencil ? std::max(1, static_cast<int>(p.size()) - 1) : p.size();
    const int stride = std::max(1, (count + 63) / 64);
    QVector<QPointF> handles;
    for (int i = 0; i < count; i += stride)
        handles << p[i];
    return handles;
}

int ImageViewport::handleIndexAt(const QVector<QPointF> &handles, const QPointF &viewPos) const
{
    for (int i = 0; i < handles.size(); ++i)
        if (QLineF(imageToViewport(handles[i]), viewPos).length() <= 7.0)
            return i;
    return -1;
}

bool ImageViewport::selectionValid() const
{
    if (m_selection.index < 0)
        return false;
    if (m_selection.isMeasurement)
        return m_selection.index < m_measurements.size() && m_measurements[m_selection.index].slice == m_currentSlice;
    return m_selection.index < m_annotations.size() && m_annotations[m_selection.index].slice == m_currentSlice;
}

ImageViewport::Selection ImageViewport::hitTestSelection(const QPointF &viewPos) const
{
    if (m_image.isNull() || !roisVisible())
        return {};
    const QPointF imagePos = viewportToImage(viewPos);
    const double tolerance = selectionTolerance();
    for (int i = m_annotations.size() - 1; i >= 0; --i) {
        const Annotation &annotation = m_annotations[i];
        if (annotation.slice != m_currentSlice || !annotation.selectable)
            continue;
        const int handle = handleIndexAt(roiHandles(annotation), viewPos);
        if (handle >= 0)
            return Selection{false, i, handle, false};
        const bool hit = isClosedRoiType(annotation.type)
            ? closedShapeHit(annotation, imagePos, tolerance)
            : openShapeHit(annotation, imagePos, tolerance);
        if (hit)
            return Selection{false, i, -1, true};
    }
    for (int i = m_measurements.size() - 1; i >= 0; --i) {
        const MeasurementLine &line = m_measurements[i];
        if (line.slice != m_currentSlice)
            continue;
        const int handle = handleIndexAt({line.start, line.end}, viewPos);
        if (handle >= 0)
            return Selection{true, i, handle, false};
        if (distToSegment(imagePos, line.start, line.end) <= tolerance)
            return Selection{true, i, -1, true};
    }
    return {};
}

void ImageViewport::moveSelectedVertex(const QPointF &imagePos)
{
    if (!selectionValid() || m_selection.handleIndex < 0)
        return;
    if (m_selection.isMeasurement) {
        MeasurementLine &line = m_measurements[m_selection.index];
        (m_selection.handleIndex == 0 ? line.start : line.end) = imagePos;
        return;
    }
    Annotation &annotation = m_annotations[m_selection.index];
    QVector<QPointF> &p = annotation.points;
    if (annotation.type == AnnotationType::Rectangle || annotation.type == AnnotationType::Oval ||
        annotation.type == AnnotationType::LayerRoi) {
        if (p.size() < 2 || m_selection.handleIndex > 7)
            return;
        QRectF r = QRectF(p[0], p[1]).normalized();
        switch (m_selection.handleIndex) {
        case 0: r.setTopLeft(imagePos); break;
        case 1: r.setTopRight(imagePos); break;
        case 2: r.setBottomRight(imagePos); break;
        case 3: r.setBottomLeft(imagePos); break;
        case 4: r.setTop(imagePos.y()); break;
        case 5: r.setRight(imagePos.x()); break;
        case 6: r.setBottom(imagePos.y()); break;
        case 7: r.setLeft(imagePos.x()); break;
        }
        const QRectF fixed = r.normalized();
        p[0] = fixed.topLeft();
        p[1] = fixed.bottomRight();
        return;
    }
    const int count = annotation.type == AnnotationType::Pencil ? std::max(1, static_cast<int>(p.size()) - 1) : p.size();
    const int stride = std::max(1, (count + 63) / 64);
    const int vertex = m_selection.handleIndex * stride;
    if (vertex < count) {
        p[vertex] = imagePos;
        if (annotation.type == AnnotationType::Pencil && p.size() > 1)
            p.last() = p.first();
    }
}

void ImageViewport::translateSelected(const QPointF &delta)
{
    if (!selectionValid())
        return;
    if (m_selection.isMeasurement) {
        m_measurements[m_selection.index].start += delta;
        m_measurements[m_selection.index].end += delta;
        return;
    }
    const int groupId = m_annotations[m_selection.index].groupId;
    const int slice = m_annotations[m_selection.index].slice;
    for (QPointF &point : m_annotations[m_selection.index].points)
        point += delta;
    if (groupId != 0) {
        // Grouped ROIs translate together in Select mode.
        for (int i = 0; i < m_annotations.size(); ++i) {
            if (i == m_selection.index)
                continue;
            Annotation &other = m_annotations[i];
            if (other.groupId == groupId && other.slice == slice)
                for (QPointF &point : other.points)
                    point += delta;
        }
    }
}

void ImageViewport::deleteSelection()
{
    if (!selectionValid())
        return;
    if (m_selection.isMeasurement)
        m_measurements.removeAt(m_selection.index);
    else
        m_annotations.removeAt(m_selection.index);
    // Keep the undo stack roughly in sync: drop one entry of the same kind/slice.
    for (int i = m_undoHistory.size() - 1; i >= 0; --i) {
        if (m_undoHistory[i].isMeasurement == m_selection.isMeasurement &&
            m_undoHistory[i].slice == m_currentSlice) {
            m_undoHistory.removeAt(i);
            break;
        }
    }
    m_selection = Selection();
    m_selDragging = false;
    emit annotationsChanged();
}

void ImageViewport::drawSelection(QPainter &painter) const
{
    if (!selectionValid())
        return;
    QPen highlight(QColor(255, 255, 255, 230), 1.4, Qt::DashLine);
    highlight.setCosmetic(true);
    painter.setPen(highlight);
    painter.setBrush(Qt::NoBrush);

    QVector<QPointF> handles;
    if (m_selection.isMeasurement) {
        const MeasurementLine &line = m_measurements[m_selection.index];
        painter.drawLine(imageToViewport(line.start), imageToViewport(line.end));
        handles = {line.start, line.end};
    } else {
        const Annotation &annotation = m_annotations[m_selection.index];
        QVector<QPointF> view;
        view.reserve(annotation.points.size());
        for (const QPointF &pt : annotation.points)
            view << imageToViewport(pt);
        switch (annotation.type) {
        case AnnotationType::Rectangle:
        case AnnotationType::LayerRoi:
            if (view.size() >= 2) painter.drawRect(QRectF(view[0], view[1]).normalized());
            break;
        case AnnotationType::Oval:
            if (view.size() >= 2) painter.drawEllipse(QRectF(view[0], view[1]).normalized());
            break;
        case AnnotationType::Polygon:
        case AnnotationType::Pencil:
            if (view.size() >= 3) painter.drawPolygon(view.constData(), view.size());
            break;
        case AnnotationType::DynamicAngle:
            if (view.size() >= 2) painter.drawLine(view[0], view[1]);
            if (view.size() >= 4) painter.drawLine(view[2], view[3]);
            break;
        case AnnotationType::TTGT:
            if (view.size() >= 2) {
                const QPointF d = view[1] - view[0];
                painter.drawLine(view[0] - d * 0.15, view[1] + d * 0.15);
            }
            break;
        case AnnotationType::Point:
        case AnnotationType::Text: {
            const double s = 7.0;
            if (!view.isEmpty())
                painter.drawRect(QRectF(view[0] - QPointF(s, s), QSizeF(2.0 * s, 2.0 * s)));
            break;
        }
        default:
            if (view.size() >= 2) painter.drawPolyline(view.constData(), view.size());
            break;
        }
        handles = roiHandles(annotation);
    }

    painter.setPen(QPen(QColor(30, 40, 35), 1));
    painter.setBrush(QColor(255, 255, 255, 240));
    for (const QPointF &h : handles) {
        const QPointF vh = imageToViewport(h);
        painter.drawRect(QRectF(vh - QPointF(3, 3), QSizeF(6, 6)));
    }
}

QVector<QPointF> ImageViewport::shapeToPolygon(const Annotation &annotation) const
{
    QVector<QPointF> polygon;
    if (annotation.points.size() < 2)
        return polygon;
    const QRectF r = QRectF(annotation.points[0], annotation.points[1]).normalized();
    if (annotation.type == AnnotationType::Oval) {
        for (int i = 0; i < 32; ++i) {
            const double a = 2.0 * M_PI * i / 32.0;
            polygon << QPointF(r.center().x() + std::cos(a) * r.width() / 2.0,
                               r.center().y() + std::sin(a) * r.height() / 2.0);
        }
    } else {
        const QVector<QPointF> corners{r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
        for (int e = 0; e < 4; ++e)
            for (int k = 0; k < 8; ++k)
                polygon << corners[e] + (corners[(e + 1) % 4] - corners[e]) * (k / 8.0);
    }
    return polygon;
}

int ImageViewport::pickRepulseTarget(const QPointF &imagePos) const
{
    if (!m_selection.isMeasurement && selectionValid() &&
        isClosedRoiType(m_annotations[m_selection.index].type))
        return m_selection.index;
    const double tolerance = selectionTolerance();
    for (int i = m_annotations.size() - 1; i >= 0; --i) {
        const Annotation &a = m_annotations[i];
        if (a.slice == m_currentSlice && isClosedRoiType(a.type) && closedShapeHit(a, imagePos, tolerance))
            return i;
    }
    int best = -1;
    double bestDistance = std::numeric_limits<double>::max();
    for (int i = 0; i < m_annotations.size(); ++i) {
        const Annotation &a = m_annotations[i];
        if (a.slice != m_currentSlice || !isClosedRoiType(a.type))
            continue;
        for (const QPointF &v : a.points) {
            const double d = std::hypot(v.x() - imagePos.x(), v.y() - imagePos.y());
            if (d < bestDistance) {
                bestDistance = d;
                best = i;
            }
        }
    }
    return best;
}

void ImageViewport::repulseStroke(const QPointF &center)
{
    if (m_repulseIndex < 0 || m_repulseIndex >= m_annotations.size())
        return;
    Annotation &annotation = m_annotations[m_repulseIndex];
    if (annotation.slice != m_currentSlice || !isClosedRoiType(annotation.type))
        return;
    // Rect/oval outlines can't deform — approximate as a 32-vertex polygon first.
    if (annotation.type == AnnotationType::Rectangle || annotation.type == AnnotationType::Oval) {
        annotation.points = shapeToPolygon(annotation);
        annotation.type = AnnotationType::Polygon;
    }
    const double radius = 40.0 / std::max(0.25, fitScale() * m_userZoom);
    const double strength = 20.0; // image px at brush center, falls off to 0 at the rim
    const int count = annotation.type == AnnotationType::Pencil
        ? std::max(1, static_cast<int>(annotation.points.size()) - 1) : annotation.points.size();
    for (int i = 0; i < count; ++i) {
        QPointF &v = annotation.points[i];
        const QPointF delta = v - center;
        const double distance = std::hypot(delta.x(), delta.y());
        if (distance < 1e-6 || distance >= radius)
            continue;
        const double push = std::min(15.0, (radius - distance) / radius * strength);
        v += delta / distance * push;
    }
    if (annotation.type == AnnotationType::Pencil && annotation.points.size() > 1)
        annotation.points.last() = annotation.points.first();
    update();
}

// ---------------------------------------------------------------------------
// ROI subsystem: persistence, propagation, interpolation, grouping, region ops
// ---------------------------------------------------------------------------

void ImageViewport::setVolumeProvider(std::function<bool(int, int, int, double &)> provider)
{
    m_volumeProvider = std::move(provider);
}

void ImageViewport::setPixelWriter(std::function<bool(int, int, int, double)> writer)
{
    m_pixelWriter = std::move(writer);
}

void ImageViewport::setSliceCount(int count)
{
    m_sliceCount = std::max(0, count);
}

void ImageViewport::setSliceSpacing(double spacing)
{
    if (spacing > 0.0)
        m_sliceSpacing = spacing;
}

int ImageViewport::sliceCount() const
{
    return m_sliceCount > 0 ? m_sliceCount : maxRoiSlice() + 1;
}

int ImageViewport::annotationCount() const
{
    return m_annotations.size();
}

int ImageViewport::selectedAnnotationIndex() const
{
    return !m_selection.isMeasurement && selectionValid() ? m_selection.index : -1;
}

ImageViewport::OverlayHit ImageViewport::overlayAt(const QPoint &viewPos) const
{
    OverlayHit hit;
    if (m_image.isNull() || !roisVisible())
        return hit;

    const int label = labelAt(viewPos);
    if (label >= 0) {
        hit.found = true;
        hit.index = label;
        return hit;
    }

    for (int i = m_measurements.size() - 1; i >= 0; --i) {
        const MeasurementLine &line = m_measurements[i];
        if (line.slice != m_currentSlice)
            continue;
        const QRectF textRect = measurementLabelRect(line, QFontMetrics(roiLabelFont()));
        if (textRect.contains(viewPos)) {
            hit.found = true;
            hit.measurement = true;
            hit.index = i;
            return hit;
        }
    }

    const Selection selected = hitTestSelection(viewPos);
    if (selected.index >= 0) {
        hit.found = true;
        hit.measurement = selected.isMeasurement;
        hit.index = selected.index;
    }
    return hit;
}

QString ImageViewport::overlayMenuTitle(const OverlayHit &hit) const
{
    if (!hit.found)
        return {};
    if (hit.measurement)
        return QStringLiteral("Length");
    return annotationName(hit.index);
}

void ImageViewport::selectOverlay(const OverlayHit &hit)
{
    if (!hit.found)
        return;
    m_selection = Selection{hit.measurement, hit.index, -1, false};
    m_selDragging = false;
    update();
}

bool ImageViewport::removeOverlay(const OverlayHit &hit)
{
    if (!hit.found)
        return false;
    if (hit.measurement) {
        if (hit.index < 0 || hit.index >= m_measurements.size())
            return false;
        m_measurements.removeAt(hit.index);
        if (m_selection.isMeasurement && m_selection.index == hit.index)
            m_selection = Selection();
        else if (m_selection.isMeasurement && m_selection.index > hit.index)
            --m_selection.index;
        emit annotationsChanged();
        update();
        return true;
    }
    return removeAnnotation(hit.index);
}

void ImageViewport::setContextMenuBlocked(bool blocked)
{
    m_contextMenuBlocked = blocked;
}

int ImageViewport::annotationSlice(int index) const
{
    return index >= 0 && index < m_annotations.size() ? m_annotations[index].slice : -1;
}

QString ImageViewport::annotationName(int index) const
{
    if (index < 0 || index >= m_annotations.size())
        return {};
    const Annotation &a = m_annotations[index];
    return a.text.isEmpty() ? annotationTypeName(a.type) : a.text;
}

QString ImageViewport::annotationTypeNameAt(int index) const
{
    return index >= 0 && index < m_annotations.size() ? annotationTypeName(m_annotations[index].type) : QString();
}

int ImageViewport::annotationGroupId(int index) const
{
    return index >= 0 && index < m_annotations.size() ? m_annotations[index].groupId : 0;
}

void ImageViewport::selectAnnotation(int index)
{
    if (index < 0 || index >= m_annotations.size())
        return;
    m_selection = Selection{false, index, -1, false};
    m_selDragging = false;
    update();
}

bool ImageViewport::removeAnnotation(int index)
{
    if (index < 0 || index >= m_annotations.size())
        return false;
    m_annotations.removeAt(index);
    if (!m_selection.isMeasurement && m_selection.index == index)
        m_selection = Selection();
    else if (!m_selection.isMeasurement && m_selection.index > index)
        --m_selection.index;
    emit annotationsChanged();
    update();
    return true;
}

void ImageViewport::renameAnnotation(int index, const QString &name)
{
    if (index < 0 || index >= m_annotations.size())
        return;
    m_annotations[index].text = name;
    emit annotationsChanged();
    update();
}

int ImageViewport::maxRoiSlice() const
{
    int maxSlice = m_currentSlice;
    for (const Annotation &a : m_annotations)
        maxSlice = std::max(maxSlice, a.slice);
    for (const MeasurementLine &line : m_measurements)
        maxSlice = std::max(maxSlice, line.slice);
    return maxSlice;
}

bool ImageViewport::pixelValue(int slice, int x, int y, double &value) const
{
    if (m_volumeProvider)
        return m_volumeProvider(slice, x, y, value);
    if (slice == m_currentSlice && m_pixelValueProvider)
        return m_pixelValueProvider(x, y, value);
    return false;
}

QString ImageViewport::annotationTypeName(AnnotationType type) const
{
    switch (type) {
    case AnnotationType::Angle: return QStringLiteral("angle");
    case AnnotationType::DynamicAngle: return QStringLiteral("dynamicAngle");
    case AnnotationType::PerpendicularAxis: return QStringLiteral("perpendicularAxis");
    case AnnotationType::Rectangle: return QStringLiteral("rectangle");
    case AnnotationType::Oval: return QStringLiteral("oval");
    case AnnotationType::Text: return QStringLiteral("text");
    case AnnotationType::Arrow: return QStringLiteral("arrow");
    case AnnotationType::Polygon: return QStringLiteral("polygon");
    case AnnotationType::OpenPolygon: return QStringLiteral("openPolygon");
    case AnnotationType::Pencil: return QStringLiteral("pencil");
    case AnnotationType::Brush: return QStringLiteral("brush");
    case AnnotationType::Point: return QStringLiteral("point");
    case AnnotationType::TTGT: return QStringLiteral("ttgt");
    case AnnotationType::LayerRoi: return QStringLiteral("layerRoi");
    case AnnotationType::Cobb: return QStringLiteral("cobb");
    }
    return {};
}

bool ImageViewport::annotationTypeFromName(const QString &name, AnnotationType &type) const
{
    static const QHash<QString, AnnotationType> table = {
        {QStringLiteral("angle"), AnnotationType::Angle},
        {QStringLiteral("dynamicAngle"), AnnotationType::DynamicAngle},
        {QStringLiteral("perpendicularAxis"), AnnotationType::PerpendicularAxis},
        {QStringLiteral("rectangle"), AnnotationType::Rectangle},
        {QStringLiteral("oval"), AnnotationType::Oval},
        {QStringLiteral("text"), AnnotationType::Text},
        {QStringLiteral("arrow"), AnnotationType::Arrow},
        {QStringLiteral("polygon"), AnnotationType::Polygon},
        {QStringLiteral("openPolygon"), AnnotationType::OpenPolygon},
        {QStringLiteral("pencil"), AnnotationType::Pencil},
        {QStringLiteral("brush"), AnnotationType::Brush},
        {QStringLiteral("point"), AnnotationType::Point},
        {QStringLiteral("ttgt"), AnnotationType::TTGT},
        {QStringLiteral("layerRoi"), AnnotationType::LayerRoi},
        {QStringLiteral("cobb"), AnnotationType::Cobb},
    };
    const auto it = table.constFind(name);
    if (it == table.constEnd())
        return false;
    type = it.value();
    return true;
}

QVector<RoiStore::RoiEntry> ImageViewport::roiEntries() const
{
    QVector<RoiStore::RoiEntry> rois;
    rois.reserve(m_annotations.size());
    for (const Annotation &a : m_annotations) {
        RoiStore::RoiEntry entry;
        entry.type = annotationTypeName(a.type);
        entry.points = a.points;
        entry.text = a.text;
        entry.slice = a.slice;
        entry.labelOffset = a.labelOffset;
        entry.groupId = a.groupId;
        entry.closed = isClosedRoiType(a.type);
        entry.statsText = roiStatsText(a).trimmed();
        rois << entry;
    }
    return rois;
}

QVector<RoiStore::Measurement> ImageViewport::measurementEntries() const
{
    QVector<RoiStore::Measurement> measurements;
    for (const MeasurementLine &line : m_measurements) {
        RoiStore::Measurement entry{line.start, line.end, line.slice};
        entry.labelOffset = line.labelOffset;
        entry.labelMoved = line.labelMoved;
        entry.color = line.color;
        measurements << entry;
    }
    return measurements;
}

void ImageViewport::replaceAnnotations(const QVector<RoiStore::RoiEntry> &rois,
                                       const QVector<RoiStore::Measurement> &measurements)
{
    m_annotations.clear();
    m_measurements.clear();
    m_undoHistory.clear();
    for (const RoiStore::RoiEntry &entry : rois) {
        AnnotationType type;
        if (!annotationTypeFromName(entry.type, type))
            continue;
        Annotation a;
        a.type = type;
        a.points = entry.points;
        a.text = entry.text;
        a.slice = entry.slice;
        a.labelOffset = entry.labelOffset;
        a.groupId = entry.groupId;
        m_nextGroupId = std::max(m_nextGroupId, entry.groupId);
        m_annotations << a;
    }
    for (int i = 0; i < measurements.size(); ++i) {
        const RoiStore::Measurement &m = measurements[i];
        MeasurementLine line{m.start, m.end, m.slice};
        line.labelOffset = m.labelOffset;
        line.labelMoved = m.labelMoved;
        line.color = m.color.isValid() ? m.color : measurementPaletteColor(i);
        m_measurements << line;
    }
    m_selection = Selection();
    m_selDragging = false;
    emit annotationsChanged();
    update();
}

bool ImageViewport::saveAnnotations(const QString &filePath)
{
    return RoiStore::save(filePath, roiEntries(), measurementEntries());
}

bool ImageViewport::loadRoiFile(const QString &filePath, bool replace)
{
    QVector<RoiStore::RoiEntry> rois;
    QVector<RoiStore::Measurement> measurements;
    if (!RoiStore::load(filePath, rois, measurements))
        return false;
    if (replace) {
        m_annotations.clear();
        m_measurements.clear();
        m_undoHistory.clear();
    }
    for (const RoiStore::RoiEntry &entry : rois) {
        AnnotationType type;
        if (!annotationTypeFromName(entry.type, type))
            continue;
        Annotation a;
        a.type = type;
        a.points = entry.points;
        a.text = entry.text;
        a.slice = entry.slice;
        a.labelOffset = entry.labelOffset;
        a.groupId = entry.groupId;
        m_nextGroupId = std::max(m_nextGroupId, entry.groupId);
        m_annotations << a;
    }
    for (int i = 0; i < measurements.size(); ++i) {
        const RoiStore::Measurement &m = measurements[i];
        MeasurementLine line{m.start, m.end, m.slice};
        line.labelOffset = m.labelOffset;
        line.labelMoved = m.labelMoved;
        line.color = m.color.isValid() ? m.color : measurementPaletteColor(m_measurements.size());
        m_measurements << line;
    }
    m_selection = Selection();
    m_selDragging = false;
    emit annotationsChanged();
    update();
    return true;
}

bool ImageViewport::loadAnnotations(const QString &filePath)
{
    return loadRoiFile(filePath, true);
}

bool ImageViewport::hasSavedAnnotations(const QString &filePath) const
{
    return RoiStore::exists(filePath);
}

bool ImageViewport::exportRois(const QString &filePath)
{
    return saveAnnotations(filePath);
}

bool ImageViewport::importRois(const QString &filePath)
{
    return loadRoiFile(filePath, false);
}

bool ImageViewport::sameRoiSeries(const Annotation &a, const Annotation &b) const
{
    return a.type == b.type && a.text == b.text;
}

int ImageViewport::propagateRoi(int annotationIndex, PropagateMode mode)
{
    if (annotationIndex < 0 || annotationIndex >= m_annotations.size())
        return 0;
    const Annotation source = m_annotations[annotationIndex];
    const int lastSlice = sliceCount() - 1;
    auto alreadyHas = [&](int slice) {
        for (const Annotation &a : m_annotations)
            if (a.slice == slice && a.type == source.type && a.points == source.points)
                return true;
        return false;
    };
    int created = 0;
    auto copyTo = [&](int slice) {
        if (slice == source.slice || slice < 0 || slice > lastSlice || alreadyHas(slice))
            return;
        Annotation copy = source;
        copy.slice = slice;
        m_annotations << copy;
        m_undoHistory << UndoEntry{false, slice};
        ++created;
    };
    switch (mode) {
    case PropagateMode::AllSlices:
        for (int s = 0; s <= lastSlice; ++s) copyTo(s);
        break;
    case PropagateMode::Forward:
        for (int s = source.slice + 1; s <= lastSlice; ++s) copyTo(s);
        break;
    case PropagateMode::Backward:
        for (int s = source.slice - 1; s >= 0; --s) copyTo(s);
        break;
    }
    if (created > 0) {
        emit annotationsChanged();
        update();
    }
    return created;
}

QVector<QPointF> ImageViewport::closedRoiPolygon(const Annotation &annotation) const
{
    switch (annotation.type) {
    case AnnotationType::Rectangle:
    case AnnotationType::Oval:
    case AnnotationType::LayerRoi:
        return shapeToPolygon(annotation);
    case AnnotationType::Polygon:
    case AnnotationType::Brush:
        return annotation.points;
    case AnnotationType::Pencil: {
        QVector<QPointF> p = annotation.points;
        while (p.size() > 1 && p.first() == p.last())
            p.removeLast();
        return p;
    }
    default:
        return {};
    }
}

int ImageViewport::generateMissingRois(int annotationIndex)
{
    if (annotationIndex < 0 || annotationIndex >= m_annotations.size())
        return 0;
    const Annotation source = m_annotations[annotationIndex];
    if (!isClosedRoiType(source.type))
        return 0;
    // Horos interpolates between ROIs of the same series (same type + label).
    QMap<int, QVector<QPointF>> perSlice;
    for (const Annotation &a : m_annotations) {
        if (!sameRoiSeries(a, source) || perSlice.contains(a.slice))
            continue;
        const QVector<QPointF> poly = resampleClosedPolygon(closedRoiPolygon(a), 32);
        if (poly.size() >= 3)
            perSlice.insert(a.slice, poly);
    }
    if (perSlice.size() < 2)
        return 0;
    const QList<int> slices = perSlice.keys();
    int created = 0;
    for (int i = 0; i + 1 < slices.size(); ++i) {
        const int s1 = slices[i], s2 = slices[i + 1];
        if (s2 - s1 < 2)
            continue;
        const QVector<QPointF> &p1 = perSlice[s1], &p2 = perSlice[s2];
        for (int s = s1 + 1; s < s2; ++s) {
            const double t = static_cast<double>(s - s1) / (s2 - s1);
            Annotation interp;
            interp.type = AnnotationType::Polygon;
            interp.slice = s;
            interp.text = source.text;
            interp.points.reserve(p1.size());
            for (int k = 0; k < p1.size(); ++k)
                interp.points << p1[k] + (p2[k] - p1[k]) * t;
            interp.generated = true;
            m_annotations << interp;
            m_undoHistory << UndoEntry{false, s};
            ++created;
        }
    }
    if (created > 0) {
        emit annotationsChanged();
        update();
    }
    return created;
}

double ImageViewport::roiAreaPx(const Annotation &annotation) const
{
    const QVector<QPointF> &p = annotation.points;
    if (p.size() < 2)
        return 0.0;
    if (annotation.type == AnnotationType::Rectangle || annotation.type == AnnotationType::Oval ||
        annotation.type == AnnotationType::LayerRoi) {
        const QRectF r = QRectF(p[0], p[1]).normalized();
        return r.width() * r.height() * (annotation.type == AnnotationType::Oval ? M_PI / 4.0 : 1.0);
    }
    const QVector<QPointF> poly = closedRoiPolygon(annotation);
    if (poly.size() < 3)
        return 0.0;
    double sum = 0.0;
    for (int i = 0; i < poly.size(); ++i) {
        const QPointF &a = poly[i], &b = poly[(i + 1) % poly.size()];
        sum += a.x() * b.y() - b.x() * a.y();
    }
    return std::abs(sum) * 0.5;
}

QString ImageViewport::roiVolumeText(int annotationIndex) const
{
    if (annotationIndex < 0 || annotationIndex >= m_annotations.size())
        return {};
    const Annotation &source = m_annotations[annotationIndex];
    if (!isClosedRoiType(source.type))
        return {};
    // Sum over the ROI "series": same group, or same type + label on any slice.
    double areaSum = 0.0;
    for (const Annotation &a : m_annotations) {
        if (!isClosedRoiType(a.type))
            continue;
        const bool match = (source.groupId != 0 && a.groupId == source.groupId) || sameRoiSeries(a, source);
        if (match)
            areaSum += roiAreaPx(a);
    }
    if (areaSum <= 0.0)
        return {};
    if (m_hasPixelSpacing) {
        const double cubicCm = areaSum * m_rowSpacing * m_columnSpacing * m_sliceSpacing / 1000.0;
        return QStringLiteral("Volume: %1 cm³").arg(cubicCm, 0, 'f', 2);
    }
    return QStringLiteral("Volume: %1 px³").arg(areaSum * m_sliceSpacing, 0, 'f', 0);
}

void ImageViewport::groupSelected(const QVector<int> &annotationIndices)
{
    int valid = 0;
    for (int index : annotationIndices)
        if (index >= 0 && index < m_annotations.size())
            ++valid;
    if (valid < 2)
        return;
    const int groupId = ++m_nextGroupId;
    for (int index : annotationIndices)
        if (index >= 0 && index < m_annotations.size())
            m_annotations[index].groupId = groupId;
    emit annotationsChanged();
    update();
}

void ImageViewport::ungroup(int annotationIndex)
{
    if (annotationIndex < 0 || annotationIndex >= m_annotations.size())
        return;
    const int groupId = m_annotations[annotationIndex].groupId;
    if (groupId == 0)
        return;
    for (Annotation &a : m_annotations)
        if (a.groupId == groupId)
            a.groupId = 0;
    emit annotationsChanged();
    update();
}

QImage ImageViewport::roiMask(const Annotation &annotation) const
{
    if (m_image.isNull() || !isClosedRoiType(annotation.type))
        return {};
    const QVector<QPointF> poly = closedRoiPolygon(annotation);
    if (poly.size() < 3)
        return {};
    return maskFromPolygon(poly, m_image.size());
}

int ImageViewport::mergeSelected(const QVector<int> &annotationIndices)
{
    // Union every listed closed ROI sharing the first valid ROI's slice.
    QVector<int> indices;
    int slice = -1;
    for (int index : annotationIndices) {
        if (index < 0 || index >= m_annotations.size() || !isClosedRoiType(m_annotations[index].type))
            continue;
        if (slice < 0)
            slice = m_annotations[index].slice;
        if (m_annotations[index].slice == slice)
            indices << index;
    }
    if (indices.size() < 2 || m_image.isNull())
        return -1;
    QImage combined(m_image.size(), QImage::Format_Grayscale8);
    combined.fill(0);
    for (int index : indices) {
        const QImage mask = roiMask(m_annotations[index]);
        for (int y = 0; y < combined.height(); ++y) {
            const uchar *src = mask.constScanLine(y);
            uchar *dst = combined.scanLine(y);
            for (int x = 0; x < combined.width(); ++x)
                if (src[x])
                    dst[x] = 255;
        }
    }
    const QVector<QPointF> boundary = simplifyPolygon(traceMaskBoundary(combined), 1.2);
    if (boundary.size() < 3)
        return -1;
    Annotation merged;
    merged.type = AnnotationType::Polygon;
    merged.points = boundary;
    merged.slice = slice;
    merged.text = m_annotations[indices.first()].text;
    merged.groupId = m_annotations[indices.first()].groupId;
    QVector<int> sorted = indices;
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    for (int index : sorted)
        m_annotations.removeAt(index);
    m_annotations << merged;
    m_undoHistory << UndoEntry{false, slice};
    m_selection = Selection{false, static_cast<int>(m_annotations.size()) - 1, -1, false};
    emit annotationsChanged();
    update();
    return m_annotations.size() - 1;
}

QVector<int> ImageViewport::roiHistogram(int annotationIndex, double *minValue, double *maxValue) const
{
    QVector<int> histogram;
    if (annotationIndex < 0 || annotationIndex >= m_annotations.size())
        return histogram;
    const Annotation &annotation = m_annotations[annotationIndex];
    const QImage mask = roiMask(annotation);
    if (mask.isNull())
        return histogram;
    double minimum = std::numeric_limits<double>::max();
    double maximum = std::numeric_limits<double>::lowest();
    int count = 0;
    for (int y = 0; y < mask.height(); ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x) {
            if (!row[x])
                continue;
            double value = 0.0;
            if (!pixelValue(annotation.slice, x, y, value))
                continue;
            minimum = std::min(minimum, value);
            maximum = std::max(maximum, value);
            ++count;
        }
    }
    if (count == 0)
        return histogram;
    if (minValue)
        *minValue = minimum;
    if (maxValue)
        *maxValue = maximum;
    histogram.fill(0, 256);
    const double range = maximum - minimum;
    for (int y = 0; y < mask.height(); ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x) {
            if (!row[x])
                continue;
            double value = 0.0;
            if (!pixelValue(annotation.slice, x, y, value))
                continue;
            const int bin = range > 0.0
                ? std::clamp(static_cast<int>((value - minimum) / range * 255.999), 0, 255) : 0;
            ++histogram[bin];
        }
    }
    return histogram;
}

int ImageViewport::growRegionOnSlice(const QPointF &seed, double lowerBound, double upperBound,
                                     QVector<QPoint> &filled) const
{
    filled.clear();
    if (m_image.isNull())
        return 0;
    const int w = m_image.width(), h = m_image.height();
    const int sx = qRound(seed.x()), sy = qRound(seed.y());
    if (sx < 0 || sx >= w || sy < 0 || sy >= h)
        return 0;
    double seedHu = 0.0;
    if (!pixelValue(m_currentSlice, sx, sy, seedHu))
        return 0;
    const double lo = seedHu + lowerBound, hi = seedHu + upperBound;
    QImage mask(w, h, QImage::Format_Grayscale8);
    mask.fill(0);
    mask.scanLine(sy)[sx] = 255;
    QVector<QPoint> queue;
    queue << QPoint(sx, sy);
    constexpr int maxPixels = 100000;
    for (int head = 0; head < queue.size() && filled.size() < maxPixels; ++head) {
        const QPoint p = queue[head];
        filled << p;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy)
                    continue;
                const int nx = p.x() + dx, ny = p.y() + dy;
                if (nx < 0 || nx >= w || ny < 0 || ny >= h || mask.constScanLine(ny)[nx])
                    continue;
                double value = 0.0;
                if (!pixelValue(m_currentSlice, nx, ny, value) || value < lo || value > hi)
                    continue;
                mask.scanLine(ny)[nx] = 255;
                queue << QPoint(nx, ny);
            }
        }
    }
    return filled.size();
}

int ImageViewport::startGrowRegion(const QPointF &seed, double lowerBound, double upperBound)
{
    QVector<QPoint> filled;
    if (growRegionOnSlice(seed, lowerBound, upperBound, filled) < 3)
        return -1;
    QImage mask(m_image.size(), QImage::Format_Grayscale8);
    mask.fill(0);
    for (const QPoint &p : filled)
        mask.scanLine(p.y())[p.x()] = 255;
    const QVector<QPointF> boundary = simplifyPolygon(traceMaskBoundary(mask), 1.2);
    if (boundary.size() < 3)
        return -1;
    Annotation region;
    region.type = AnnotationType::Polygon;
    region.points = boundary;
    region.slice = m_currentSlice;
    region.text = QStringLiteral("GrowRegion");
    m_annotations << region;
    m_undoHistory << UndoEntry{false, m_currentSlice};
    emit annotationsChanged();
    update();
    return m_annotations.size() - 1;
}

int ImageViewport::growRegion3D(const QPointF &seed, double lowerBound, double upperBound)
{
    if (!m_volumeProvider || m_image.isNull())
        return -1;
    const int w = m_image.width(), h = m_image.height(), depth = sliceCount();
    const int sx = qRound(seed.x()), sy = qRound(seed.y()), sz = m_currentSlice;
    if (sx < 0 || sx >= w || sy < 0 || sy >= h || sz < 0 || sz >= depth)
        return -1;
    double seedHu = 0.0;
    if (!m_volumeProvider(sz, sx, sy, seedHu))
        return -1;
    const double lo = seedHu + lowerBound, hi = seedHu + upperBound;
    QHash<int, QImage> sliceMasks;
    auto visited = [&](int s, int x, int y) {
        const auto it = sliceMasks.constFind(s);
        return it != sliceMasks.constEnd() && it->constScanLine(y)[x] != 0;
    };
    auto mark = [&](int s, int x, int y) {
        QImage &mask = sliceMasks[s];
        if (mask.isNull()) {
            mask = QImage(w, h, QImage::Format_Grayscale8);
            mask.fill(0);
        }
        mask.scanLine(y)[x] = 255;
    };
    struct Seed { int s, x, y; };
    QVector<Seed> queue;
    queue << Seed{sz, sx, sy};
    mark(sz, sx, sy);
    int filled = 0;
    constexpr int maxVoxels = 100000;
    for (int head = 0; head < queue.size() && filled < maxVoxels; ++head) {
        const Seed p = queue[head];
        ++filled;
        for (int ds = -1; ds <= 1; ++ds) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (!ds && !dy && !dx)
                        continue;
                    const int ns = p.s + ds, nx = p.x + dx, ny = p.y + dy;
                    if (ns < 0 || ns >= depth || nx < 0 || nx >= w || ny < 0 || ny >= h || visited(ns, nx, ny))
                        continue;
                    double value = 0.0;
                    if (!m_volumeProvider(ns, nx, ny, value) || value < lo || value > hi)
                        continue;
                    mark(ns, nx, ny);
                    queue << Seed{ns, nx, ny};
                }
            }
        }
    }
    if (filled < 3)
        return -1;
    // Per-slice boundary trace → one grouped Polygon ROI per slice.
    const int groupId = ++m_nextGroupId;
    int firstIndex = -1;
    const QList<int> slices = sliceMasks.keys();
    for (int s : slices) {
        const QVector<QPointF> boundary = simplifyPolygon(traceMaskBoundary(sliceMasks[s]), 1.2);
        if (boundary.size() < 3)
            continue;
        Annotation region;
        region.type = AnnotationType::Polygon;
        region.points = boundary;
        region.slice = s;
        region.text = QStringLiteral("GrowRegion3D");
        region.groupId = groupId;
        m_annotations << region;
        m_undoHistory << UndoEntry{false, s};
        if (firstIndex < 0)
            firstIndex = m_annotations.size() - 1;
    }
    if (firstIndex >= 0) {
        emit annotationsChanged();
        update();
    }
    return firstIndex;
}

bool ImageViewport::morphRoi(int annotationIndex, MorphOp op, int radiusPx)
{
    if (annotationIndex < 0 || annotationIndex >= m_annotations.size())
        return false;
    Annotation &annotation = m_annotations[annotationIndex];
    const QImage mask = roiMask(annotation);
    if (mask.isNull())
        return false;
    const int radius = std::max(1, radiusPx);
    QImage result;
    switch (op) {
    case MorphOp::Erode: result = erodeMask(mask, radius); break;
    case MorphOp::Dilate: result = dilateMask(mask, radius); break;
    case MorphOp::Open: result = dilateMask(erodeMask(mask, radius), radius); break;
    case MorphOp::Close: result = erodeMask(dilateMask(mask, radius), radius); break;
    }
    const QVector<QPointF> boundary = simplifyPolygon(traceMaskBoundary(result), 1.2);
    if (boundary.size() < 3)
        return false; // e.g. eroded away entirely
    annotation.points = boundary;
    annotation.type = AnnotationType::Polygon;
    emit annotationsChanged();
    update();
    return true;
}

bool ImageViewport::setPixelsInside(int annotationIndex, double hu)
{
    if (!m_pixelWriter || annotationIndex < 0 || annotationIndex >= m_annotations.size())
        return false;
    const Annotation &annotation = m_annotations[annotationIndex];
    const QImage mask = roiMask(annotation);
    if (mask.isNull())
        return false;
    bool any = false;
    for (int y = 0; y < mask.height(); ++y) {
        const uchar *row = mask.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            if (row[x])
                any |= m_pixelWriter(annotation.slice, x, y, hu);
    }
    if (any)
        update();
    return any;
}

void ImageViewport::setCrossReferenceLines(const QVector<QPair<QPointF, QPointF>> &lines)
{
    m_crossLines = lines;
    update();
}

void ImageViewport::setRoiDisplay(bool nameOnly, bool infoIfSelected, bool cobbAngle)
{
    m_roiNameOnly = nameOnly;
    m_roiInfoIfSelected = infoIfSelected;
    m_displayCobb = cobbAngle;
    update();
}

void ImageViewport::setRoiStroke(int thickness, int fontSize)
{
    m_roiThickness = std::clamp(thickness, 1, 12);
    m_roiFontSize = std::clamp(fontSize, 8, 28);
    update();
}

void ImageViewport::clearAllAnnotations()
{
    m_annotations.clear();
    m_measurements.clear();
    m_selection = Selection();
    emit annotationsChanged();
    update();
}

int ImageViewport::deleteAnnotationsNamed(const QString &name)
{
    int removed = 0;
    for (int i = m_annotations.size() - 1; i >= 0; --i) {
        if (annotationName(i) == name) {
            m_annotations.removeAt(i);
            ++removed;
        }
    }
    m_selection = Selection();
    if (removed)
        emit annotationsChanged();
    update();
    return removed;
}

void ImageViewport::selectAllAnnotations(bool selected)
{
    if (!selected || m_annotations.isEmpty()) {
        m_selection = Selection();
    } else {
        for (int i = m_annotations.size() - 1; i >= 0; --i) {
            if (m_annotations[i].slice == m_currentSlice) {
                m_selection = Selection{false, i, -1, false};
                break;
            }
        }
    }
    update();
}

bool ImageViewport::flipSelectedRoi(bool horizontal)
{
    if (m_selection.isMeasurement || m_selection.index < 0 || m_selection.index >= m_annotations.size())
        return false;
    Annotation &annotation = m_annotations[m_selection.index];
    if (annotation.locked || annotation.points.isEmpty())
        return false;
    QRectF bounds(annotation.points.first(), QSizeF(0, 0));
    for (const QPointF &point : annotation.points)
        bounds |= QRectF(point, QSizeF(0, 0));
    const QPointF center = bounds.center();
    for (QPointF &point : annotation.points) {
        if (horizontal)
            point.setX(2.0 * center.x() - point.x());
        else
            point.setY(2.0 * center.y() - point.y());
    }
    emit annotationsChanged();
    update();
    return true;
}

void ImageViewport::setSelectedLocked(bool locked)
{
    if (m_selection.isMeasurement || m_selection.index < 0 || m_selection.index >= m_annotations.size())
        return;
    m_annotations[m_selection.index].locked = locked;
    emit annotationsChanged();
}

void ImageViewport::setSelectedSelectable(bool selectable)
{
    if (m_selection.isMeasurement || m_selection.index < 0 || m_selection.index >= m_annotations.size())
        return;
    m_annotations[m_selection.index].selectable = selectable;
    if (!selectable)
        m_selection = Selection();
    emit annotationsChanged();
    update();
}

void ImageViewport::setAllSelectable(bool selectable)
{
    for (Annotation &annotation : m_annotations)
        annotation.selectable = selectable;
    emit annotationsChanged();
    update();
}

void ImageViewport::adjustSelectedThickness(int delta)
{
    if (m_selection.isMeasurement || m_selection.index < 0 || m_selection.index >= m_annotations.size()) {
        setRoiStroke(m_roiThickness + delta, m_roiFontSize);
        return;
    }
    Annotation &annotation = m_annotations[m_selection.index];
    annotation.thickness = std::clamp((annotation.thickness > 0 ? annotation.thickness : m_roiThickness) + delta, 1, 12);
    emit annotationsChanged();
    update();
}

QString ImageViewport::selectedRoiInfo() const
{
    if (m_selection.isMeasurement || m_selection.index < 0 || m_selection.index >= m_annotations.size())
        return QStringLiteral("Select an ROI first.");
    const Annotation &annotation = m_annotations[m_selection.index];
    return QStringLiteral("%1\n%2\nSlice %3\nPoints %4\n%5")
        .arg(annotationName(m_selection.index), annotationTypeName(annotation.type))
        .arg(annotation.slice + 1)
        .arg(annotation.points.size())
        .arg(annotationText(annotation));
}

bool ImageViewport::convertSelectedBrushPolygon()
{
    if (m_selection.isMeasurement || m_selection.index < 0 || m_selection.index >= m_annotations.size())
        return false;
    Annotation &annotation = m_annotations[m_selection.index];
    if (annotation.type == AnnotationType::Brush || annotation.type == AnnotationType::Pencil) {
        annotation.type = AnnotationType::Polygon;
    } else if (annotation.type == AnnotationType::Polygon) {
        annotation.type = AnnotationType::Brush;
    } else {
        return false;
    }
    emit annotationsChanged();
    update();
    return true;
}

int ImageViewport::deleteGeneratedRois()
{
    int removed = 0;
    for (int i = m_annotations.size() - 1; i >= 0; --i) {
        if (m_annotations[i].generated) {
            m_annotations.removeAt(i);
            ++removed;
        }
    }
    m_selection = Selection();
    if (removed)
        emit annotationsChanged();
    update();
    return removed;
}
