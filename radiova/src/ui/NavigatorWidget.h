#pragma once

#include "ViewerViewport.h"

#include <QPainter>
#include <QTransform>

// Small thumbnail of the active pane with a rectangle marking the region
// currently visible in the viewport (Horos navigator). Rebuilds the same
// transform the viewport uses, from the tracked view state.
class NavigatorWidget : public QWidget
{
public:
    explicit NavigatorWidget(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setMinimumSize(140, 140);
    }

    void setSource(ViewerViewport *viewport)
    {
        if (m_source == viewport)
            return;
        m_source = viewport;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(28, 30, 32));
        const QImage image = m_source ? m_source->currentImage() : QImage();
        if (image.isNull()) {
            painter.setPen(QColor(150, 150, 150));
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("No image"));
            return;
        }

        const QRectF target = fitRect(image.size());
        painter.drawImage(target, image);

        // Viewport-to-image transform (mirrors ImageViewport::imageTransform()).
        const double scale = m_source->displayScale();
        if (scale > 0.0 && m_source->width() > 0 && m_source->height() > 0) {
            QTransform toScreen;
            toScreen.translate(m_source->width() / 2.0 + m_source->panOffset().x(),
                               m_source->height() / 2.0 + m_source->panOffset().y());
            toScreen.scale(scale, scale);
            toScreen.rotate(m_source->rotationDegrees());
            toScreen.scale(m_source->isFlippedH() ? -1.0 : 1.0, m_source->isFlippedV() ? -1.0 : 1.0);
            toScreen.translate(-image.width() / 2.0, -image.height() / 2.0);
            bool invertible = false;
            const QTransform toImage = toScreen.inverted(&invertible);
            if (invertible) {
                const QPolygonF viewPoly = toImage.map(QRectF(0, 0, m_source->width(), m_source->height()));
                const double k = target.width() / image.width();
                QPolygonF thumbPoly;
                for (const QPointF &p : viewPoly)
                    thumbPoly << target.topLeft() + QPointF(p.x() * k, p.y() * k);
                painter.setPen(QPen(QColor(80, 190, 255), 1.4));
                painter.setBrush(QColor(80, 190, 255, 40));
                painter.drawPolygon(thumbPoly);
            }
        }
    }

private:
    QRectF fitRect(const QSize &imageSize) const
    {
        const double k = std::min((width() - 8.0) / std::max(1, imageSize.width()),
                                  (height() - 8.0) / std::max(1, imageSize.height()));
        const QSizeF scaled(imageSize.width() * k, imageSize.height() * k);
        return QRectF(QPointF((width() - scaled.width()) / 2.0, (height() - scaled.height()) / 2.0), scaled);
    }

    ViewerViewport *m_source = nullptr;
};
