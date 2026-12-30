#pragma once

#include "../core/PhaseGroups.h"
#include "../core/DicomImageReader.h"
#include "../core/StudyRecord.h"

#include <QDialog>
#include <QImage>
#include <QJsonObject>
#include <QMainWindow>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

class DatabaseStore;
class QLabel;

class HistogramWindow : public QDialog
{
    Q_OBJECT
public:
    explicit HistogramWindow(QWidget *parent = nullptr);
    void setHistogram(const QVector<int> &bins, double minValue, double maxValue, const QString &title);
private:
    QLabel *m_plot = nullptr;
    QLabel *m_caption = nullptr;
};

class RoiVolumeWindow : public QDialog
{
    Q_OBJECT
public:
    explicit RoiVolumeWindow(QWidget *parent = nullptr);
    void setVolumeText(const QString &text);
private:
    QLabel *m_text = nullptr;
};

class ThreeDPositionPanel : public QDialog
{
    Q_OBJECT
public:
    explicit ThreeDPositionPanel(QWidget *parent = nullptr);
    void setPosition(const double position[3], int slice, int count);
signals:
    void sliceRequested(int slice);
private:
    QLabel *m_position = nullptr;
    class QSpinBox *m_slice = nullptr;
};

class LoupeWidget : public QWidget
{
public:
    explicit LoupeWidget(QWidget *parent = nullptr);
    void showAt(const QImage &image, const QPointF &imagePos, const QPoint &globalPos);
    void hideLoupe();
protected:
    void paintEvent(QPaintEvent *event) override;
private:
    QImage m_image;
    QPointF m_center;
};

class FlyThruDialog : public QDialog
{
    Q_OBJECT
public:
    explicit FlyThruDialog(QWidget *parent = nullptr);
signals:
    void playRequested();
    void stopRequested();
};

class ThickSlabPanel : public QDialog
{
    Q_OBJECT
public:
    explicit ThickSlabPanel(QWidget *parent = nullptr);
    void setThickness(int samples, double mm);
signals:
    void thicknessChanged(int samples);
private:
    class QSlider *m_slider = nullptr;
    QLabel *m_label = nullptr;
};

class FourDViewerWindow : public QMainWindow
{
    Q_OBJECT
public:
    FourDViewerWindow(const StudyRecord &record, const QVector<TimePhase> &phases, QWidget *parent = nullptr);
};

class CalciumScoringWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit CalciumScoringWindow(const StudyRecord &record, QWidget *parent = nullptr);
};

class PetCtOrthogonalWindow : public QMainWindow
{
    Q_OBJECT
public:
    PetCtOrthogonalWindow(const StudyRecord &ct, const StudyRecord &pet, QWidget *parent = nullptr);
};

void showSubtractionPanel(QWidget *parent, DicomImageReader &reader, int frameCount,
                          const std::function<int(int)> &physicalIndex, const std::function<void()> &refresh);
QString workspacePath(const QString &seriesKey);
bool saveWorkspaceFile(const StudyRecord &record, const QJsonObject &state);
QJsonObject loadWorkspaceFile(const QString &seriesKey);
