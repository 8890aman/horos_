#pragma once

#include "../core/StudyRecord.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QVector>
#include <functional>

class QRubberBand;
class QWidget;

class ScreenCaptureSession : public QObject
{
    Q_OBJECT
public:
    explicit ScreenCaptureSession(QWidget *host, const StudyRecord &record);
    void watch(QWidget *target);
    void setArmed(bool armed);
    bool armed() const { return m_armed; }
    void captureWidget(QWidget *target);
    void setRecord(const StudyRecord &record);
    void setGrabber(std::function<QImage(QWidget *, const QRect &, bool annotations)> grabber);

signals:
    void armedChanged(bool armed);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void installOn(QWidget *widget);
    void finishSelection(QWidget *target, const QRect &rect);
    void refreshPanelImage(bool annotations);
    QImage grabSelection(QWidget *target, const QRect &rect, bool annotations) const;
    void showExportPanel(const QImage &image, const QPoint &globalPos);
    void applyCursor(bool armed);

    QWidget *m_host = nullptr;
    StudyRecord m_record;
    QVector<QPointer<QWidget>> m_targets;
    bool m_armed = false;
    bool m_dragging = false;
    QPointer<QWidget> m_dragTarget;
    QPoint m_origin;
    QRubberBand *m_band = nullptr;
    std::function<QImage(QWidget *, const QRect &, bool)> m_grabber;
    QPointer<QWidget> m_lastTarget;
    QRect m_lastRect;
    QPointer<QWidget> m_panel;
};
