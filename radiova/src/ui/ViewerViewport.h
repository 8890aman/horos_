#pragma once

#include "ImageViewport.h"

#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

// ImageViewport keeps its camera state private; this subclass re-declares the
// mutators it needs (they are non-virtual in the base) and tracks the resulting
// view state so ViewerWindow can query it for "actual size", navigation help
// and settings propagation. Arbitrary-precision zoom/pan/rotation is applied by
// feeding the base class synthetic drag gestures — exactly what its own mouse
// handlers do (right-drag = zoom, middle-drag = pan, left-drag in Rotate mode).
class ViewerViewport : public ImageViewport
{
public:
    explicit ViewerViewport(QWidget *parent = nullptr)
        : ImageViewport(parent)
    {
    }

    double zoomFactor() const { return m_zoomTrack; }
    double rotationDegrees() const { return m_rotationTrack; }
    QPointF panOffset() const { return m_panTrack; }
    bool isFlippedH() const { return m_flipHTrack; }
    bool isFlippedV() const { return m_flipVTrack; }
    ToolMode toolMode() const { return m_toolTrack; }

    void setToolMode(ToolMode mode)
    {
        ImageViewport::setToolMode(mode);
        m_toolTrack = mode;
    }

    void zoomIn()
    {
        ImageViewport::zoomIn();
        m_zoomTrack = clampZoom(m_zoomTrack * 1.2);
    }

    void zoomOut()
    {
        ImageViewport::zoomOut();
        m_zoomTrack = clampZoom(m_zoomTrack / 1.2);
    }

    void rotateClockwise()
    {
        setRotationDegrees(m_rotationTrack + 90.0);
    }

    void setRotationDegrees(double degrees)
    {
        ImageViewport::setRotationDegrees(degrees);
        m_rotationTrack = std::fmod(degrees, 360.0);
        if (m_rotationTrack < 0.0)
            m_rotationTrack += 360.0;
    }

    void flipHorizontal()
    {
        ImageViewport::flipHorizontal();
        m_flipHTrack = !m_flipHTrack;
    }

    void flipVertical()
    {
        ImageViewport::flipVertical();
        m_flipVTrack = !m_flipVTrack;
    }

    void resetView()
    {
        ImageViewport::resetView();
        m_zoomTrack = 1.0;
        m_rotationTrack = 0.0;
        m_flipHTrack = false;
        m_flipVTrack = false;
        m_panTrack = QPointF();
    }

    // Applies an exact multiplicative zoom factor (base API only offers 1.2x steps).
    void applyExactZoom(double factor)
    {
        if (!(factor > 0.0) || !std::isfinite(factor))
            return;
        const int dy = qRound(240.0 * (1.0 - factor));
        const ToolMode previous = m_toolTrack;
        if (previous == ToolMode::Pan)
            setToolMode(ToolMode::Zoom); // in Pan mode the base pans on right-drag
        synthesizeDrag(Qt::RightButton, QPointF(0, dy));
        if (previous == ToolMode::Pan)
            setToolMode(previous);
        m_zoomTrack = clampZoom(m_zoomTrack * factor);
    }

    void panBy(const QPointF &delta)
    {
        if (delta.isNull())
            return;
        synthesizeDrag(Qt::MiddleButton, delta);
        m_panTrack += delta;
    }

    void rotateBy(double degrees)
    {
        if (std::abs(degrees) < 0.01)
            return;
        const ToolMode previous = m_toolTrack;
        setToolMode(ToolMode::Rotate);
        synthesizeDrag(Qt::LeftButton, QPointF(degrees * 2.0, 0)); // base: dx * 0.5 deg
        setToolMode(previous);
        m_rotationTrack = std::fmod(m_rotationTrack + degrees + 360.0, 360.0);
    }

    // Mirrors ImageViewport::fitScale() using the tracked rotation.
    double fitScaleEstimate() const
    {
        const QImage image = currentImage();
        if (image.isNull() || width() <= 0 || height() <= 0)
            return 1.0;
        const double radians = m_rotationTrack * M_PI / 180.0;
        const double c = std::abs(std::cos(radians));
        const double s = std::abs(std::sin(radians));
        const double iw = image.width() * c + image.height() * s;
        const double ih = image.width() * s + image.height() * c;
        if (iw <= 0.0 || ih <= 0.0)
            return 1.0;
        return std::min(width() / iw, height() / ih);
    }

    double displayScale() const { return fitScaleEstimate() * m_zoomTrack; }

    // Horos "Actual Size": one image pixel maps to one screen pixel.
    void setActualSize()
    {
        const double fit = fitScaleEstimate();
        if (fit > 0.0 && m_zoomTrack > 0.0)
            applyExactZoom(1.0 / (fit * m_zoomTrack));
    }

    void applyViewState(double zoom, double rotation, const QPointF &pan, bool flipH, bool flipV)
    {
        setViewTransform(zoom, rotation, pan, flipH, flipV);
        m_zoomTrack = clampZoom(zoom > 0.0 ? zoom : 1.0);
        m_rotationTrack = std::fmod(rotation, 360.0);
        if (m_rotationTrack < 0.0)
            m_rotationTrack += 360.0;
        m_panTrack = pan;
        m_flipHTrack = flipH;
        m_flipVTrack = flipV;
    }

    void syncViewTrack()
    {
        m_zoomTrack = userZoom();
        m_rotationTrack = ImageViewport::rotationDegrees();
        m_panTrack = ImageViewport::panOffset();
        m_flipHTrack = flippedHorizontally();
        m_flipVTrack = flippedVertically();
    }

protected:
    void wheelEvent(QWheelEvent *event) override
    {
        const bool zoomGesture = (event->modifiers() & Qt::ControlModifier) || m_toolTrack == ToolMode::Zoom;
        ImageViewport::wheelEvent(event);
        if (zoomGesture)
            m_zoomTrack = clampZoom(m_zoomTrack * (event->angleDelta().y() > 0 ? 1.12 : 1.0 / 1.12));
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        m_trackLastPos = event->pos();
        m_rightPressPos = event->pos();
        m_rightDragged = false;
        m_modifierRotate = event->button() == Qt::LeftButton
            && (event->modifiers() & Qt::ControlModifier)
            && (event->modifiers() & Qt::AltModifier);
        if (event->button() & (Qt::LeftButton | Qt::MiddleButton))
            m_trackDragging = true;
        else if (event->button() == Qt::RightButton)
            m_trackDragging = false;
        ImageViewport::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (m_synthesizing) {
            ImageViewport::mouseMoveEvent(event);
            return;
        }
        if ((event->buttons() & Qt::RightButton) && !m_trackDragging) {
            if ((event->pos() - m_rightPressPos).manhattanLength() < 4) {
                ImageViewport::mouseMoveEvent(event);
                return;
            }
            m_rightDragged = true;
            m_trackDragging = true;
            m_trackLastPos = m_rightPressPos;
        }
        const QPoint delta = event->pos() - m_trackLastPos;
        m_trackLastPos = event->pos();
        if (m_trackDragging) {
            // Same branch order as the base class drag handler.
            if (m_toolTrack == ToolMode::Pan || (event->buttons() & Qt::MiddleButton)) {
                m_panTrack += QPointF(delta);
            } else if (m_toolTrack == ToolMode::Zoom || (event->buttons() & Qt::RightButton)) {
                m_zoomTrack = clampZoom(m_zoomTrack * (1.0 - delta.y() / 240.0));
            } else if ((m_toolTrack == ToolMode::Rotate || m_modifierRotate) && (event->buttons() & Qt::LeftButton)) {
                m_rotationTrack = std::fmod(m_rotationTrack + delta.x() * 0.5 + 360.0, 360.0);
            }
        }
        ImageViewport::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        m_trackDragging = false;
        m_modifierRotate = false;
        ImageViewport::mouseReleaseEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        if (m_synthesizing) {
            event->accept();
            return;
        }
        ImageViewport::contextMenuEvent(event);
        m_rightDragged = false;
    }

private:
    static double clampZoom(double zoom) { return std::clamp(zoom, 0.08, 24.0); }

    void synthesizeDrag(Qt::MouseButton button, const QPointF &delta)
    {
        m_synthesizing = true;
        setContextMenuBlocked(true);
        const QPointF start(width() / 2.0, height() / 2.0);
        const QPointingDevice *device = QPointingDevice::primaryPointingDevice();
        const QPointF globalStart = mapToGlobal(start.toPoint());
        QMouseEvent press(QEvent::MouseButtonPress, start, start, globalStart, button, button, Qt::NoModifier, device);
        ImageViewport::mousePressEvent(&press);
        const QPointF end = start + delta;
        const QPointF globalEnd = mapToGlobal(end.toPoint());
        QMouseEvent move(QEvent::MouseMove, end, end, globalEnd, Qt::NoButton, button, Qt::NoModifier, device);
        ImageViewport::mouseMoveEvent(&move);
        QMouseEvent release(QEvent::MouseButtonRelease, end, end, globalEnd, button, Qt::NoButton, Qt::NoModifier, device);
        ImageViewport::mouseReleaseEvent(&release);
        setContextMenuBlocked(false);
        m_synthesizing = false;
    }

    double m_zoomTrack = 1.0;
    double m_rotationTrack = 0.0;
    QPointF m_panTrack;
    bool m_flipHTrack = false;
    bool m_flipVTrack = false;
    ToolMode m_toolTrack = ToolMode::WindowLevel;
    QPoint m_trackLastPos;
    QPoint m_rightPressPos;
    bool m_trackDragging = false;
    bool m_rightDragged = false;
    bool m_synthesizing = false;
    bool m_modifierRotate = false;
};
