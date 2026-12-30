#pragma once

#include "../core/DicomImageReader.h"
#include "../core/StudyRecord.h"

#include <QByteArray>
#include <QRect>
#include <QSize>
#include <QString>
#include <QStringList>

#include <vtkSmartPointer.h>

class QPainter;
class vtkRenderer;
class vtkTextActor;

// Same corner strings the 2D viewer paints in ImageViewport.
struct ViewerCornerText {
    bool enabled = true;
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
    QString zoomAngle;
    QStringList lowerRight;
};

ViewerCornerText makeStudyCornerText(const StudyRecord &record, const DicomImageReader &reader, int frameIndex,
                                     const QSize &imageSize, double windowCenter, double windowWidth,
                                     int logicalIndex, int count, double zoomPercent, double angleDegrees);

void paintViewerCorners(QPainter &painter, const QRect &rect, const ViewerCornerText &text,
                        const QStringList &cursorLines);

void paintHorosRulers(QPainter &painter, int width, int height, double scaleX, double scaleY,
                      double columnSpacing, double rowSpacing);

// Volume millimetres are measured from the first voxel corner. Patient
// millimetres follow ImagePositionPatient and ImageOrientationPatient.
bool volumeMmToPatient(const DicomImageReader &reader, const DicomImageReader::VolumeData &volume,
                       double xMm, double yMm, double zMm, double patient[3]);

// VTK display-space copy of the same corners, for windows whose GL surface
// cannot host a QWidget overlay.
class ViewerVtkCorners
{
public:
    void attach(vtkRenderer *renderer);
    void setText(const ViewerCornerText &text, const QStringList &cursorLines, int pixelWidth, int pixelHeight);

private:
    void ensureActors();
    vtkSmartPointer<vtkTextActor> m_topLeft;
    vtkSmartPointer<vtkTextActor> m_topRight;
    vtkSmartPointer<vtkTextActor> m_lowerLeft;
    vtkSmartPointer<vtkTextActor> m_lowerRight;
    vtkRenderer *m_renderer = nullptr;
    QByteArray m_topLeftText;
    QByteArray m_topRightText;
    QByteArray m_lowerLeftText;
    QByteArray m_lowerRightText;
};
