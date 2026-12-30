#include "MprWindow.h"
#include "Horos3DChrome.h"
#include "ScreenCapture.h"
#include "ViewerOverlay.h"
#include "../core/BatchExporter.h"

#include <QAction>
#include <QActionGroup>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCoreApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QMenuBar>
#include <QToolButton>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QCursor>
#include <QProgressDialog>
#include <QPushButton>
#include <QQuaternion>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QSize>
#include <QSlider>
#include <QSplitter>
#include <QSaveFile>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonArray>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTextStream>
#include <QTransform>
#include <QVBoxLayout>
#include <QUrl>
#include <QUrlQuery>
#include <QVector2D>
#include <QWheelEvent>
#include <QtConcurrent/QtConcurrent>

#include <dcmtk/dcmdata/dcfilefo.h>
#include <dcmtk/dcmdata/dctk.h>
#include <dcmtk/dcmdata/dcuid.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr int kMprInteractiveSize = 192;
constexpr int kMprFinalSize = 384;
}

static const QColor axialColor(235,85,85);
static const QColor coronalColor(70,215,115);
static const QColor sagittalColor(75,155,255);
static const QColor toolGreen(80,255,90);

// Straightened curved-MPR image (tCurvedROI). Embedded in Curved MPR, or shown
// as a floating window when a path is finished from another MPR mode.
class CprResultWindow : public QWidget
{
public:
    explicit CprResultWindow(const QImage &image,QWidget *parent=nullptr,bool asWindow=true):QWidget(parent),m_image(image)
    {
        if(asWindow){setWindowFlag(Qt::Window);setWindowTitle(QStringLiteral("Curved MPR"));setAttribute(Qt::WA_DeleteOnClose);}
        const double ar=image.isNull()?0.3:double(image.height())/image.width();
        const int w=std::clamp(image.width(),240,1100);resize(w,std::clamp(int(w*ar),60,600));
        setMinimumSize(220,120);
    }
    void setImage(const QImage &image){m_image=image;update();}
    void setTransverse(const QImage &top,const QImage &mid,const QImage &bot){m_top=top;m_mid=mid;m_bot=bot;update();}
    void setCrosshairsVisible(bool visible){m_crosshairs=visible;update();}
protected:
    void paintEvent(QPaintEvent*)override
    {
        QPainter p(this);p.fillRect(rect(),Qt::black);
        const int gap=2,thumb=std::clamp(std::min(height()/3-gap,72),48,96);
        const QRect mainR(0,0,std::max(40,width()-thumb-gap),height());
        if(m_image.isNull()){p.setPen(QColor(180,180,180));p.drawText(mainR,Qt::AlignCenter,QStringLiteral("Draw a curved path"));}
        else{
            p.setRenderHint(QPainter::SmoothPixmapTransform,true);
            const double s=std::min(double(mainR.width())/m_image.width(),double(mainR.height())/m_image.height());
            const double w=m_image.width()*s,h=m_image.height()*s;
            const QRectF imgR(mainR.x()+(mainR.width()-w)/2.0,mainR.y()+(mainR.height()-h)/2.0,w,h);
            p.drawImage(imgR,m_image);
            if(m_crosshairs){
                p.setRenderHint(QPainter::Antialiasing,true);
                p.setPen(QPen(QColor(235,85,85,180),1.0,Qt::DashLine));
                const QPointF c=imgR.center();
                p.drawLine(QPointF(imgR.left(),c.y()),QPointF(imgR.right(),c.y()));
                p.drawLine(QPointF(c.x(),imgR.top()),QPointF(c.x(),imgR.bottom()));
            }
        }
        const QImage thumbs[3]={m_top,m_mid,m_bot};
        for(int i=0;i<3;++i){
            const QRect tr(width()-thumb,i*(thumb+gap),thumb,thumb);
            p.fillRect(tr,QColor(8,8,8));
            if(thumbs[i].isNull())continue;
            p.setRenderHint(QPainter::SmoothPixmapTransform,true);
            const double s=std::min(double(tr.width())/thumbs[i].width(),double(tr.height())/thumbs[i].height());
            const double w=thumbs[i].width()*s,h=thumbs[i].height()*s;
            const QRectF thumbR(tr.x()+(tr.width()-w)/2.0,tr.y()+(tr.height()-h)/2.0,w,h);
            p.drawImage(thumbR,thumbs[i]);
            if(m_crosshairs){
                p.setRenderHint(QPainter::Antialiasing,true);
                p.setPen(QPen(QColor(255,255,255,120),1.0));
                const QPointF c=thumbR.center();
                p.drawLine(QPointF(c.x()-5,c.y()),QPointF(c.x()+5,c.y()));
                p.drawLine(QPointF(c.x(),c.y()-5),QPointF(c.x(),c.y()+5));
            }
        }
    }
private:
    QImage m_image,m_top,m_mid,m_bot;
    bool m_crosshairs=true;
};

MprSliceView::MprSliceView(Plane plane, QWidget *parent) : QWidget(parent), m_plane(plane)
{
    setMinimumSize(260,210);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);
}

void MprSliceView::setContent(const QImage &image,double spacingU,double spacingV,double crossU,double crossV,
                              int slice,int count,double wl,double ww,bool crosshairs,
                              const QPointF &lineDirA,const QPointF &lineDirB,double tiltDegrees,double sliceOffsetMm)
{
    m_image=image;m_spacingU=spacingU;m_spacingV=spacingV;m_crossU=crossU;m_crossV=crossV;
    m_slice=slice;m_count=count;m_wl=wl;m_ww=ww;m_crosshairs=crosshairs;
    m_lineDirA=lineDirA;m_lineDirB=lineDirB;m_tiltDegrees=tiltDegrees;m_sliceOffsetMm=sliceOffsetMm;
    update();
}

void MprSliceView::setTool(Tool tool)
{
    if(m_tool==tool)return;
    m_tool=tool;m_rotating=false;m_leftDragging=false;m_hoverHandle=-1;m_measuring=false;
    m_panning=false;m_zooming=false;m_scrolling=false;m_viewRotating=false;
    if(tool!=Tool::Cpr){m_pathPx.clear();m_pathNodesPx.clear();m_pathNodeOnPlane.clear();}
    if(tool==Tool::Move)setCursor(Qt::OpenHandCursor);
    else if(tool==Tool::Zoom)setCursor(Qt::SizeVerCursor);
    else if(tool==Tool::Scroll)setCursor(Qt::SizeVerCursor);
    else if(tool==Tool::Rotate)setCursor(Qt::CrossCursor);
    else if(tool==Tool::Wl)setCursor(Qt::SizeVerCursor);
    else setCursor(Qt::CrossCursor);
    update();
}

void MprSliceView::setPlaneAxes(const QVector3D &u,const QVector3D &v)
{
    m_axisU=u;m_axisV=v;
}

void MprSliceView::resetView()
{
    m_zoom=1.0;m_pan=QPointF(0.0,0.0);m_viewRotation=0.0;update();
}

void MprSliceView::setZoom(double zoom)
{
    zoom=std::clamp(zoom,0.2,20.0);
    if(std::abs(zoom-m_zoom)<1e-9)return;
    m_zoom=zoom;update();
}

void MprSliceView::setMouseMarker(bool visible,const QPointF &imagePos)
{
    m_mouseMarkerVisible=visible;m_mouseMarkerPos=imagePos;update();
}

void MprSliceView::setViewRotation(double degrees)
{
    if(!std::isfinite(degrees))return;
    m_viewRotation=std::fmod(degrees,360.0);
    if(m_viewRotation<0.0)m_viewRotation+=360.0;
    update();
}

void MprSliceView::rotateViewBy(double degrees)
{
    setViewRotation(m_viewRotation+degrees);
}

QPointF MprSliceView::unrotatedPos(const QPointF &pos) const
{
    if(std::abs(m_viewRotation)<1e-6)return pos;
    const QPointF c=imageRect().center();
    QTransform t;
    t.translate(c.x(),c.y());
    t.rotate(-m_viewRotation);
    t.translate(-c.x(),-c.y());
    return t.map(pos);
}

QPointF MprSliceView::rotatedPos(const QPointF &pos) const
{
    if(std::abs(m_viewRotation)<1e-6)return pos;
    const QPointF c=imageRect().center();
    QTransform t;
    t.translate(c.x(),c.y());
    t.rotate(m_viewRotation);
    t.translate(-c.x(),-c.y());
    return t.map(pos);
}

QVector3D MprSliceView::screenAxis(const QPointF &screenDir) const
{
    const QPointF origin=unrotatedPos(QPointF(0.0,0.0));
    const QPointF tip=unrotatedPos(screenDir);
    const QPointF d=tip-origin;
    return m_axisU*float(d.x())+m_axisV*float(d.y());
}

void MprSliceView::clearMeasurement()
{
    m_measureValid=false;m_measuring=false;update();
}

// Anatomical edge letters: world +x runs R→L, +y runs A→P, +z runs I→S
// (standard radiological axial convention — no patient-orientation tags are
// honoured, matching the rest of the viewer).
QString MprSliceView::edgeLetter(const QVector3D &dir)
{
    static const char *pos[3]={"L","P","S"},*neg[3]={"R","A","I"};
    const float a[3]={std::abs(dir.x()),std::abs(dir.y()),std::abs(dir.z())};
    const int i=a[0]>=a[1]?(a[0]>=a[2]?0:2):(a[1]>=a[2]?1:2);
    const float c=i==0?dir.x():i==1?dir.y():dir.z();
    return QString::fromLatin1(c>=0.0f?pos[i]:neg[i]);
}

void MprSliceView::setFiducial(bool visible,const QPointF &imagePos,const QString &label)
{
    m_fiducialVisible=visible;m_fiducialPos=imagePos;m_fiducialLabel=label;update();
}

void MprSliceView::setPathOverlay(const QPolygonF &curvePx,const QPolygonF &nodePx,const QVector<char> &nodeOnPlane)
{
    m_pathPx=curvePx;m_pathNodesPx=nodePx;m_pathNodeOnPlane=nodeOnPlane;update();
}

void MprSliceView::setCprCreating(bool creating)
{
    m_cprCreating=creating;update();
}

void MprSliceView::setCornerText(const ViewerCornerText &text)
{
    m_cornerText=text;update();
}

void MprSliceView::setRawPlane(const double *values,int size)
{
    m_rawValues=values;m_rawSize=size;
}

void MprSliceView::setPatientMapper(const DicomImageReader *reader,const DicomImageReader::VolumeData *volume)
{
    m_patientReader=reader;m_patientVolume=volume;
}

void MprSliceView::setPlaneMillimetres(const QVector3D &origin,const QVector3D &u,const QVector3D &v,double stepU,double stepV)
{
    m_planeOriginMm=origin;m_planeU=u;m_planeV=v;m_stepU=stepU;m_stepV=stepV;m_planeMmValid=true;
}

QRectF MprSliceView::imageRect() const
{
    if(m_image.isNull())return QRectF();
    const double physicalW=m_image.width()*m_spacingU,physicalH=m_image.height()*m_spacingV;
    const double scale=std::min((width()-12.0)/physicalW,(height()-12.0)/physicalH)*m_zoom;
    const double ox=(width()-physicalW*scale)/2.0+m_pan.x(),oy=(height()-physicalH*scale)/2.0+m_pan.y();
    return QRectF(ox,oy,physicalW*scale,physicalH*scale);
}

// Zoom centred on a screen point: the image point under `pos` stays fixed.
// imageRect() = C + zoom*(fit - C) + pan, so pan must absorb the centre shift.
void MprSliceView::zoomAt(const QPointF &pos,double factor)
{
    const double old=m_zoom;
    m_zoom=std::clamp(m_zoom*factor,0.2,20.0);
    const double f=m_zoom/old;
    if(std::abs(f-1.0)<1e-9)return;
    const QPointF c(width()/2.0,height()/2.0);
    m_pan+=(f-1.0)*(c+m_pan-pos);
    update();
    emit zoomChanged();
}

QPointF MprSliceView::imagePoint(const QPointF &pos) const
{
    if(m_image.isNull())return pos;
    const QRectF r=imageRect();
    const double scaleX=r.width()/(m_image.width()*m_spacingU),scaleY=r.height()/(m_image.height()*m_spacingV);
    return {(pos.x()-r.x())/scaleX/m_spacingU,(pos.y()-r.y())/scaleY/m_spacingV};
}

QPointF MprSliceView::crosshairScreenPos() const
{
    const QRectF r=imageRect();
    if(m_image.isNull())return r.center();
    const double sx=r.width()/m_image.width(),sy=r.height()/m_image.height();
    return QPointF(r.x()+m_crossU*sx,r.y()+m_crossV*sy);
}

QVector<QPointF> MprSliceView::rotationDots() const
{
    QVector<QPointF> dots;
    if(!m_crosshairs||m_image.isNull())return dots;
    const QRectF r=imageRect();
    const QPointF c=crosshairScreenPos();
    const QPointF dirs[2]={m_lineDirA,m_lineDirB};
    for(const QPointF &dir:dirs){
        const double len=std::hypot(dir.x(),dir.y());
        if(len<1e-6)continue;
        const QPointF unit=dir/len;
        for(int side:{-1,1}){
            const QPointF ray=unit*double(side);
            double edge=1e9;
            if(std::abs(ray.x())>1e-6){
                const double tx=((ray.x()>0.0?r.right():r.left())-c.x())/ray.x();
                if(tx>0.0)edge=std::min(edge,tx);
            }
            if(std::abs(ray.y())>1e-6){
                const double ty=((ray.y()>0.0?r.bottom():r.top())-c.y())/ray.y();
                if(ty>0.0)edge=std::min(edge,ty);
            }
            if(edge>1e8)continue;
            const double along=edge*0.5;
            if(along<30.0||edge-along<8.0)continue;
            dots<<c+ray*along;
        }
    }
    return dots;
}

int MprSliceView::crosshairHit(const QPointF &pos) const
{
    if(!m_crosshairs||m_image.isNull())return 0;
    const QPointF c=crosshairScreenPos();
    // Horos mouseOnLines: a 10 px box moves the centre, and either line within 10 px rotates.
    if(std::abs(pos.x()-c.x())<=10.0&&std::abs(pos.y()-c.y())<=10.0)return 2;
    for(const QPointF &dot:rotationDots()){
        if(std::hypot(pos.x()-dot.x(),pos.y()-dot.y())<=10.0)return 1;
    }
    auto lineDistance=[&](const QPointF &dir){
        const double len=std::hypot(dir.x(),dir.y());
        if(len<1e-6)return 1e9;
        const QPointF unit=dir/len;
        const QPointF d=pos-c;
        return std::abs(d.x()*unit.y()-d.y()*unit.x());
    };
    if(lineDistance(m_lineDirA)<=10.0||lineDistance(m_lineDirB)<=10.0)return 1;
    return 0;
}

void MprSliceView::paintEvent(QPaintEvent *)
{
    QPainter p(this);p.fillRect(rect(),Qt::black);
    if(m_image.isNull())return;
    const QRectF r=imageRect();
    p.save();
    if(std::abs(m_viewRotation)>1e-6){
        const QPointF c=r.center();
        p.translate(c);
        p.rotate(m_viewRotation);
        p.translate(-c);
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform,true);
    p.drawImage(r,m_image);
    if(m_crosshairs){
        const QPointF c=crosshairScreenPos();
        QColor lineColors[2];
        if(m_plane==Plane::Axial){lineColors[0]=coronalColor;lineColors[1]=sagittalColor;}
        else if(m_plane==Plane::Coronal){lineColors[0]=axialColor;lineColors[1]=sagittalColor;}
        else{lineColors[0]=axialColor;lineColors[1]=coronalColor;}
        const QPointF dirs[2]={m_lineDirA,m_lineDirB};
        const double L=std::hypot(r.width(),r.height())+2.0;
        p.setRenderHint(QPainter::Antialiasing,true);
        p.save();p.setClipRect(r);
        for(int k=0;k<2;++k){
            const double len=std::hypot(dirs[k].x(),dirs[k].y());
            if(len<1e-6)continue;
            const QPointF unit=dirs[k]/len;
            p.setPen(QPen(lineColors[k],2.0));
            p.drawLine(c-unit*L,c+unit*L);
        }
        const QVector<QPointF> dots=rotationDots();
        const QPointF hover=unrotatedPos(mapFromGlobal(QCursor::pos()));
        for(int i=0;i<dots.size();++i){
            const QPointF d=dots[i]-c;
            const double la=std::max(1e-6,std::hypot(m_lineDirA.x(),m_lineDirA.y()));
            const double lb=std::max(1e-6,std::hypot(m_lineDirB.x(),m_lineDirB.y()));
            const double da=std::abs(d.x()*m_lineDirA.y()-d.y()*m_lineDirA.x())/la;
            const double db=std::abs(d.x()*m_lineDirB.y()-d.y()*m_lineDirB.x())/lb;
            const QColor color=da<=db?lineColors[0]:lineColors[1];
            const bool hot=m_rotating||std::hypot(hover.x()-dots[i].x(),hover.y()-dots[i].y())<=10.0;
            const double radius=hot?8.0:6.0;
            p.setPen(QPen(QColor(0,0,0,200),1.5));
            p.setBrush(color);
            p.drawEllipse(dots[i],radius,radius);
            if(m_rotating){
                p.setPen(QPen(Qt::white,1.0));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(dots[i],radius+1.5,radius+1.5);
            }
        }
        p.restore();
    }
    const double sx=r.width()/m_image.width(),sy=r.height()/m_image.height();
    if(!m_pathPx.isEmpty()||!m_pathNodesPx.isEmpty()){
        QPolygonF scr;scr.reserve(m_pathPx.size());
        for(const QPointF &pt:m_pathPx)scr<<QPointF(r.x()+pt.x()*sx,r.y()+pt.y()*sy);
        p.setRenderHint(QPainter::Antialiasing,true);
        p.setPen(QPen(m_cprCreating?QColor(255,28,20):toolGreen,2.0));p.setBrush(Qt::NoBrush);
        if(scr.size()>=2)p.drawPolyline(scr);
        for(int i=0;i<m_pathNodesPx.size();++i){
            const QPointF pt(r.x()+m_pathNodesPx[i].x()*sx,r.y()+m_pathNodesPx[i].y()*sy);
            const bool on=i<m_pathNodeOnPlane.size()?bool(m_pathNodeOnPlane[i]):true;
            QColor c=m_cprCreating?QColor(255,28,20):toolGreen;c.setAlpha(on?255:70);
            p.setPen(QPen(c,1.6));p.setBrush(Qt::NoBrush);p.drawEllipse(pt,3.2,3.2);
        }
        if(m_tool==Tool::Cpr&&m_cprCreating&&m_hoverInside&&!m_pathNodesPx.isEmpty()){
            const QPointF last=m_pathNodesPx.last();
            p.setPen(QPen(QColor(255,28,20,160),1.25,Qt::DashLine));
            p.drawLine(QPointF(r.x()+last.x()*sx,r.y()+last.y()*sy),QPointF(r.x()+m_hoverImagePt.x()*sx,r.y()+m_hoverImagePt.y()*sy));
        }
    }
    if(m_fiducialVisible){
        const QPointF c(r.x()+m_fiducialPos.x()*sx,r.y()+m_fiducialPos.y()*sy);
        p.setRenderHint(QPainter::Antialiasing,true);
        p.setPen(QPen(toolGreen,2.0));
        p.drawLine(c+QPointF(-8,0),c+QPointF(8,0));p.drawLine(c+QPointF(0,-8),c+QPointF(0,8));
        p.drawText(c+QPointF(10,-10),m_fiducialLabel);
    }
    // Measure ruler: kept in image pixels so it survives reslices and tracks
    // the pane through zoom/pan. mm = sqrt((du*su)^2 + (dv*sv)^2) — true mm.
    if(m_measuring||m_measureValid){
        const QPointF a(r.x()+m_measureA.x()*sx,r.y()+m_measureA.y()*sy);
        const QPointF b(r.x()+m_measureB.x()*sx,r.y()+m_measureB.y()*sy);
        const double mm=std::hypot((m_measureB.x()-m_measureA.x())*m_spacingU,
                                   (m_measureB.y()-m_measureA.y())*m_spacingV);
        p.setRenderHint(QPainter::Antialiasing,true);
        p.setPen(QPen(QColor(255,196,60),m_measuring?1.25:1.75,m_measuring?Qt::DashLine:Qt::SolidLine));
        p.drawLine(a,b);p.drawEllipse(a,3.0,3.0);p.drawEllipse(b,3.0,3.0);
        p.setPen(QColor(255,224,140));
        p.drawText(QLineF(a,b).pointAt(0.5)+QPointF(8,-8),QStringLiteral("%1 mm").arg(mm,0,'f',1));
    }
    if(m_mouseMarkerVisible){
        const QPointF c(r.x()+m_mouseMarkerPos.x()*sx,r.y()+m_mouseMarkerPos.y()*sy);
        const QColor color=m_plane==Plane::Axial?axialColor:m_plane==Plane::Coronal?coronalColor:sagittalColor;
        p.setRenderHint(QPainter::Antialiasing,true);
        p.setPen(QPen(QColor(0,0,0,210),3.4));
        p.setBrush(color);
        p.drawEllipse(c,4.0,4.0);
        p.setPen(QPen(QColor(255,255,255,220),1.1));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c,5.0,5.0);
    }
    p.restore();
    // Orientation letters at the midpoints of the four pane edges, derived
    // from the pane's in-plane world axes after the display rotation.
    p.setRenderHint(QPainter::Antialiasing,true);
    p.setPen(QColor(255,255,255,220));
    QFont f=p.font();f.setBold(true);p.setFont(f);
    const int inset=14,cy=height()/2,cx=width()/2;
    p.drawText(QRect(0,cy-inset,inset+4,inset*2),Qt::AlignCenter,edgeLetter(-screenAxis(QPointF(1.0,0.0))));
    p.drawText(QRect(width()-inset-4,cy-inset,inset+4,inset*2),Qt::AlignCenter,edgeLetter(screenAxis(QPointF(1.0,0.0))));
    p.drawText(QRect(cx-inset,0,inset*2,inset+4),Qt::AlignCenter,edgeLetter(-screenAxis(QPointF(0.0,1.0))));
    p.drawText(QRect(cx-inset,height()-inset-4,inset*2,inset+4),Qt::AlignCenter,edgeLetter(screenAxis(QPointF(0.0,1.0))));
    f.setBold(false);p.setFont(f);
    const double scaleX=m_image.width()>0?r.width()/m_image.width():0.0;
    const double scaleY=m_image.height()>0?r.height()/m_image.height():0.0;
    paintHorosRulers(p,width(),height(),scaleX,scaleY,m_spacingU,m_spacingV);
    QStringList cursorLines;
    if(m_hoverInside){
        const int px=int(std::floor(m_hoverImagePt.x()));
        const int py=int(std::floor(m_hoverImagePt.y()));
        if(px>=0&&py>=0&&px<m_image.width()&&py<m_image.height()){
            QString value=QStringLiteral("-");
            if(m_rawValues&&m_rawSize==m_image.width()&&py*m_rawSize+px<m_rawSize*m_image.height())
                value=QString::number(m_rawValues[py*m_rawSize+px],'f',2);
            cursorLines<<QStringLiteral("X: %1 px Y: %2 px Value: %3").arg(px).arg(py).arg(value);
            const QVector3D volumeMm=m_planeMmValid
                ?m_planeOriginMm+m_planeU*float(m_hoverImagePt.x()*m_stepU)+m_planeV*float(m_hoverImagePt.y()*m_stepV)
                :QVector3D(float(m_hoverImagePt.x()*m_spacingU),float(m_hoverImagePt.y()*m_spacingV),0.0f);
            double patient[3]={};
            if(m_patientReader&&m_patientVolume
               &&volumeMmToPatient(*m_patientReader,*m_patientVolume,volumeMm.x(),volumeMm.y(),volumeMm.z(),patient)){
                cursorLines<<QStringLiteral("X: %1 mm Y: %2 mm Z: %3 mm").arg(patient[0],0,'f',2).arg(patient[1],0,'f',2).arg(patient[2],0,'f',2);
            }else{
                cursorLines<<QStringLiteral("X: %1 mm Y: %2 mm Z: %3 mm").arg(volumeMm.x(),0,'f',2).arg(volumeMm.y(),0,'f',2).arg(volumeMm.z(),0,'f',2);
            }
        }
    }
    ViewerCornerText text=m_cornerText;
    if(text.imageSize.isEmpty())
        text.imageSize=QStringLiteral("Image size: %1 x %2").arg(m_image.width()).arg(m_image.height());
    text.windowLevel=QStringLiteral("WL: %1 WW: %2").arg(QString::number(m_wl,'f',0),QString::number(m_ww,'f',0));
    text.zoomAngle=QStringLiteral("Zoom: %1% Angle: %2").arg(qRound(m_zoom*100.0)).arg(qRound(m_viewRotation)%360);
    if(text.imagePosition.isEmpty()&&m_count>0)
        text.imagePosition=QStringLiteral("Im: %1/%2").arg(m_slice+1).arg(m_count);
    paintViewerCorners(p,rect(),text,cursorLines);
}

void MprSliceView::mousePressEvent(QMouseEvent *e)
{
    m_lastPos=e->pos();
    const QPointF pos=unrotatedPos(e->position());
    if(e->button()==Qt::MiddleButton){
        // Middle-drag pans the pane (Horos tMove-style, no tool needed).
        m_panning=true;setCursor(Qt::ClosedHandCursor);e->accept();return;
    }
    if(e->button()==Qt::RightButton&&m_tool==Tool::Measure){
        m_measureValid=false;m_measuring=false;update();e->accept();return;
    }
    if(e->button()==Qt::LeftButton){
        // Horos rotates from either crosshair line and moves the centre from the 10 px box.
        const int hit=crosshairHit(pos);
        if(hit==2&&m_tool!=Tool::Move&&m_tool!=Tool::Zoom&&m_tool!=Tool::Scroll&&m_tool!=Tool::Rotate){
            m_leftDragging=true;
            const QPointF pt=imagePoint(pos);emit crosshairMoved(pt.x(),pt.y());
            emit interactionStateChanged(true);
        }else if(hit==1&&m_tool!=Tool::Move&&m_tool!=Tool::Zoom&&m_tool!=Tool::Scroll&&m_tool!=Tool::Rotate){
            const QPointF c=crosshairScreenPos();
            m_rotating=true;m_hoverHandle=1;m_lastAngle=std::atan2(pos.y()-c.y(),pos.x()-c.x());
            emit interactionStateChanged(true);
        }else if(m_tool==Tool::Move){
            m_panning=true;setCursor(Qt::ClosedHandCursor);
        }else if(m_tool==Tool::Zoom){
            m_zooming=true;
        }else if(m_tool==Tool::Scroll){
            m_scrolling=true;m_scrollAccum=0.0;
        }else if(m_tool==Tool::Rotate||(e->modifiers()&Qt::ControlModifier)){
            const QPointF c=imageRect().center();
            m_viewRotating=true;m_lastAngle=std::atan2(e->position().y()-c.y(),e->position().x()-c.x());
        }else if(m_tool==Tool::Measure){
            if(imageRect().contains(pos)){
                m_measuring=true;m_measureA=m_measureB=imagePoint(pos);m_measureValid=false;update();
            }
        }else if(m_tool==Tool::Wl){
            // WL uses the existing right-drag path; left-drag is handled in mouseMove.
        }else if(m_tool==Tool::Cpr){
            if(!(e->flags()&Qt::MouseEventCreatedDoubleClick)&&m_cprCreating&&imageRect().contains(pos)){
                const QPointF pt=imagePoint(pos);emit toolClicked(pt.x(),pt.y());
            }
        }else if(m_tool!=Tool::Navigate){
            if(imageRect().contains(pos)){
                const QPointF pt=imagePoint(pos);emit toolClicked(pt.x(),pt.y());
            }
        }else{
            m_leftDragging=true;const QPointF pt=imagePoint(pos);emit crosshairMoved(pt.x(),pt.y());emit interactionStateChanged(true);
        }
        e->accept();
    }
}

void MprSliceView::mouseMoveEvent(QMouseEvent *e)
{
    const QPointF pos=unrotatedPos(e->position());
    m_hoverInside=imageRect().contains(pos);
    if(m_hoverInside){
        m_hoverImagePt=imagePoint(pos);
        emit mousePositionMoved(m_hoverImagePt.x(),m_hoverImagePt.y());
        update();
    }
    if(m_rotating){
        const QPointF c=crosshairScreenPos();
        const double angle=std::atan2(pos.y()-c.y(),pos.x()-c.x());
        double delta=angle-m_lastAngle;
        while(delta>M_PI)delta-=2.0*M_PI;
        while(delta<-M_PI)delta+=2.0*M_PI;
        m_lastAngle=angle;
        if(std::abs(delta)>1e-6)emit planeRotated(delta*180.0/M_PI);
        e->accept();return;
    }
    if(m_viewRotating){
        const QPointF c=imageRect().center();
        const double angle=std::atan2(e->position().y()-c.y(),e->position().x()-c.x());
        double delta=angle-m_lastAngle;
        while(delta>M_PI)delta-=2.0*M_PI;
        while(delta<-M_PI)delta+=2.0*M_PI;
        m_lastAngle=angle;
        if(std::abs(delta)>1e-6)rotateViewBy(delta*180.0/M_PI);
        e->accept();return;
    }
    if(m_panning){
        m_pan+=pos-unrotatedPos(m_lastPos);m_lastPos=e->pos();update();e->accept();return;
    }
    if(m_zooming){
        const int dy=e->pos().y()-m_lastPos.y();
        m_lastPos=e->pos();
        if(dy)zoomAt(pos,1.0-dy/240.0);
        e->accept();return;
    }
    if(m_scrolling){
        m_scrollAccum+=e->pos().y()-m_lastPos.y();
        m_lastPos=e->pos();
        while(m_scrollAccum>=8.0){emit sliceDelta(1);m_scrollAccum-=8.0;}
        while(m_scrollAccum<=-8.0){emit sliceDelta(-1);m_scrollAccum+=8.0;}
        e->accept();return;
    }
    if(m_leftDragging){
        const QPointF pt=imagePoint(pos);emit crosshairMoved(pt.x(),pt.y());e->accept();return;
    }
    if(m_measuring){
        m_measureB=imagePoint(pos);update();e->accept();return;
    }
    if(m_tool!=Tool::Navigate){
        if(m_tool==Tool::Cpr&&m_cprCreating&&!m_pathPx.isEmpty())update();
        if(e->buttons()&Qt::RightButton||(m_tool==Tool::Wl&&e->buttons()&Qt::LeftButton)){emit windowDelta(e->pos().x()-m_lastPos.x(),e->pos().y()-m_lastPos.y());m_lastPos=e->pos();e->accept();return;}
        const int hover=crosshairHit(pos);
        if(hover!=m_hoverHandle){
            m_hoverHandle=hover;
            Qt::CursorShape shape=Qt::CrossCursor;
            if(hover==1&&m_tool!=Tool::Move&&m_tool!=Tool::Zoom&&m_tool!=Tool::Scroll&&m_tool!=Tool::Rotate)shape=Qt::PointingHandCursor;
            else if(hover==2)shape=Qt::OpenHandCursor;
            else if(m_tool==Tool::Move)shape=Qt::OpenHandCursor;
            else if(m_tool==Tool::Zoom||m_tool==Tool::Scroll||m_tool==Tool::Wl)shape=Qt::SizeVerCursor;
            setCursor(shape);update();
        }
        e->accept();return;
    }
    if(e->buttons()&Qt::RightButton){
        emit windowDelta(e->pos().x()-m_lastPos.x(),e->pos().y()-m_lastPos.y());m_lastPos=e->pos();e->accept();return;
    }
    const int hover=crosshairHit(pos);
    if(hover!=m_hoverHandle){m_hoverHandle=hover;setCursor(hover==1?Qt::PointingHandCursor:hover==2?Qt::OpenHandCursor:Qt::CrossCursor);update();}
}

void MprSliceView::mouseReleaseEvent(QMouseEvent *e)
{
    if(e->button()==Qt::MiddleButton&&m_panning){
        m_panning=false;setCursor(m_tool==Tool::Move?Qt::OpenHandCursor:Qt::CrossCursor);e->accept();return;
    }
    if(e->button()==Qt::LeftButton&&m_measuring){
        m_measuring=false;m_measureValid=true;update();e->accept();return;
    }
    if(e->button()==Qt::LeftButton&&(m_rotating||m_leftDragging||m_panning||m_zooming||m_scrolling||m_viewRotating)){
        const bool finishedNav=m_rotating||m_leftDragging;
        m_rotating=false;m_leftDragging=false;m_zooming=false;m_scrolling=false;m_viewRotating=false;
        if(m_panning){m_panning=false;setCursor(m_tool==Tool::Move?Qt::OpenHandCursor:Qt::CrossCursor);}
        if(finishedNav)emit interactionStateChanged(false);
        e->accept();
    }
}

void MprSliceView::mouseDoubleClickEvent(QMouseEvent *e)
{
    if(m_tool==Tool::Cpr&&e->button()==Qt::LeftButton){
        const QPointF pt=imagePoint(unrotatedPos(e->position()));
        emit pathFinished(pt.x(),pt.y());e->accept();return;
    }
    if(e->button()==Qt::LeftButton){resetView();e->accept();return;}
    QWidget::mouseDoubleClickEvent(e);
}

void MprSliceView::wheelEvent(QWheelEvent *e)
{
    // Ctrl+wheel zooms about the cursor; a plain wheel scrolls slices.
    if(e->modifiers()&Qt::ControlModifier){
        zoomAt(unrotatedPos(e->position()),e->angleDelta().y()>0?1.2:1.0/1.2);e->accept();return;
    }
    emit sliceDelta(e->angleDelta().y()>0?-1:1);
}

MprWindow::PlaneFrame MprWindow::planeBasis(MprSliceView::Plane plane) const
{
    return m_basis[static_cast<int>(plane)];
}

void MprWindow::resetBases()
{
    m_basis[0]={QVector3D(1,0,0),QVector3D(0,1,0),QVector3D(0,0,1)};   // Axial
    m_basis[1]={QVector3D(1,0,0),QVector3D(0,0,-1),QVector3D(0,-1,0)}; // Coronal, superior at the top
    m_basis[2]={QVector3D(0,1,0),QVector3D(0,0,-1),QVector3D(1,0,0)};  // Sagittal, superior at the top
    m_angleMPR[0]=m_angleMPR[1]=m_angleMPR[2]=0.0;
}

QVector3D MprWindow::volumeCenter() const
{
    return QVector3D(m_volume.width*m_volume.spacingX/2.0,m_volume.height*m_volume.spacingY/2.0,m_volume.depth*m_volume.spacingZ/2.0);
}

void MprWindow::planeFov(MprSliceView::Plane plane,double &fovU,double &fovV) const
{
    const PlaneFrame f=planeBasis(plane);
    const QVector3D half(m_volume.width*m_volume.spacingX/2.0,m_volume.height*m_volume.spacingY/2.0,m_volume.depth*m_volume.spacingZ/2.0);
    double maxU=0,maxV=0;
    for(int ix=-1;ix<=1;ix+=2)for(int iy=-1;iy<=1;iy+=2)for(int iz=-1;iz<=1;iz+=2){
        const QVector3D corner=QVector3D(ix*half.x(),iy*half.y(),iz*half.z());
        maxU=std::max(maxU,double(std::abs(QVector3D::dotProduct(corner,f.u))));
        maxV=std::max(maxV,double(std::abs(QVector3D::dotProduct(corner,f.v))));
    }
    fovU=std::max(2.0,2.0*maxU*1.03);
    fovV=std::max(2.0,2.0*maxV*1.03);
}

int MprWindow::renderSize(bool interactive) const
{
    if(interactive)
        return kMprInteractiveSize;
    return std::max(64,kMprFinalSize/std::clamp(m_lod,1,6));
}

QPointF MprWindow::crosshairPixel(MprSliceView::Plane plane,bool interactive,double fovU,double fovV) const
{
    return imagePixelForMm(plane,m_centerMm,interactive,fovU,fovV);
}

QPointF MprWindow::imagePixelForMm(MprSliceView::Plane plane,const QVector3D &mm,bool interactive,double fovU,double fovV) const
{
    const PlaneFrame f=planeBasis(plane);const int outSize=renderSize(interactive);
    const double stepU=fovU/outSize,stepV=fovV/outSize;
    const QVector3D vc=volumeCenter(),delta=vc-m_centerMm;
    const QVector3D planeOrigin=m_centerMm+QVector3D::dotProduct(delta,f.u)*f.u+QVector3D::dotProduct(delta,f.v)*f.v;
    const double cu=outSize/2.0+QVector3D::dotProduct(mm-planeOrigin,f.u)/stepU;
    const double cv=outSize/2.0+QVector3D::dotProduct(mm-planeOrigin,f.v)/stepV;
    return QPointF(cu,cv);
}

QPointF MprWindow::imagePixelForMm(MprSliceView::Plane plane,const QVector3D &mm) const
{
    const int i=static_cast<int>(plane);
    double fovU=m_fovU[i],fovV=m_fovV[i];
    if(fovU<=0.0||fovV<=0.0)planeFov(plane,fovU,fovV);
    return imagePixelForMm(plane,mm,m_interacting,fovU,fovV);
}

QVector3D MprWindow::mmForImagePixel(MprSliceView::Plane plane,double u,double v) const
{
    const int i=static_cast<int>(plane);
    double fovU=m_fovU[i],fovV=m_fovV[i];
    if(fovU<=0.0||fovV<=0.0)planeFov(plane,fovU,fovV);
    const PlaneFrame f=planeBasis(plane);const int outSize=renderSize(m_interacting);
    const double stepU=fovU/outSize,stepV=fovV/outSize;
    const QVector3D vc=volumeCenter(),delta=vc-m_centerMm;
    const QVector3D planeOrigin=m_centerMm+QVector3D::dotProduct(delta,f.u)*f.u+QVector3D::dotProduct(delta,f.v)*f.v;
    return planeOrigin+f.u*((u-outSize/2.0)*stepU)+f.v*((v-outSize/2.0)*stepV);
}

QVector<QPointF> MprWindow::crossLineDirections(MprSliceView::Plane plane) const
{
    // True plane-intersection directions in this plane's image coordinates,
    // matching Horos MPRController::computeCrossReferenceLines. Slot 0 is the
    // "first" other plane (coronal on axial, axial elsewhere), slot 1 the second.
    static const int other[3][2]={{1,2},{0,2},{0,1}};
    const int i=static_cast<int>(plane);
    const PlaneFrame &f=m_basis[i];
    QVector<QPointF> dirs;
    for(int s=0;s<2;++s){
        const QVector3D d=QVector3D::crossProduct(f.normal,m_basis[other[i][s]].normal);
        const QPointF dir(QVector3D::dotProduct(d,f.u),QVector3D::dotProduct(d,f.v));
        const double len=std::hypot(dir.x(),dir.y());
        dirs<<(len>1e-4?dir/len:QPointF(0,0));
    }
    return dirs;
}

// Resample one MPR plane into raw HU values. Pure function of m_volume +
// plane geometry (m_basis/m_centerMm/m_projection) — safe to run on a worker
// thread concurrently for different planes.
MprWindow::ResliceResult MprWindow::reslicePlane(MprSliceView::Plane plane,bool interactive,double fovU,double fovV) const
{
    const int outSize=renderSize(interactive);
    const PlaneFrame f=planeBasis(plane);
    const double stepU=fovU/outSize,stepV=fovV/outSize;
    const QVector3D vc=volumeCenter(),delta=vc-m_centerMm;
    const QVector3D planeOrigin=m_centerMm+QVector3D::dotProduct(delta,f.u)*f.u+QVector3D::dotProduct(delta,f.v)*f.v;
    // Samples either side of the plane along its normal — the per-pane slab
    // slider sets the total count (slider N → half = N/2 → ~N samples).
    const int half=m_projection==Projection::Off?0:std::clamp(m_slabThickness[static_cast<int>(plane)]/2,0,25);
    const double normalStep=std::min({m_volume.spacingX,m_volume.spacingY,m_volume.spacingZ});
    // Voxel-space inner loop: all positions expressed as mm/spacing so each
    // pixel needs only three adds (row-start accumulation), no QVector3D math.
    const double sx=m_volume.spacingX,sy=m_volume.spacingY,sz=m_volume.spacingZ;
    const int W=m_volume.width,H=m_volume.height,D=m_volume.depth;
    const int16_t *vox=m_volume.voxels.data();
    const QVector3D duMm=f.u*stepU,dvMm=f.v*stepV;
    const double he=outSize/2.0;
    const double ox=(planeOrigin.x()-he*(duMm.x()+dvMm.x()))/sx;
    const double oy=(planeOrigin.y()-he*(duMm.y()+dvMm.y()))/sy;
    const double oz=(planeOrigin.z()-he*(duMm.z()+dvMm.z()))/sz;
    const double dux=duMm.x()/sx,duy=duMm.y()/sy,duz=duMm.z()/sz;
    const double dvx=dvMm.x()/sx,dvy=dvMm.y()/sy,dvz=dvMm.z()/sz;
    const double dnx=f.normal.x()*normalStep/sx,dny=f.normal.y()*normalStep/sy,dnz=f.normal.z()*normalStep/sz;
    const bool interp=!interactive;
    const double xMax=W-1.0,yMax=H-1.0,zMax=D-1.0;
    const size_t rowStride=W,slabStride=size_t(H)*W;
    auto sampleAt=[&](double x,double y,double z)->double{
        if(x<0.0||y<0.0||z<0.0||x>xMax||y>yMax||z>zMax)return -3024.0;
        if(!interp)return double(vox[(size_t(int(z+0.5))*H+int(y+0.5))*W+int(x+0.5)]);
        const int x0=std::clamp(int(std::floor(x)),0,W-2),y0=std::clamp(int(std::floor(y)),0,H-2),z0=std::clamp(int(std::floor(z)),0,D-2);
        const double fx=x-x0,fy=y-y0,fz=z-z0;
        const size_t b=size_t(z0)*slabStride+size_t(y0)*rowStride+x0;
        const double c00=vox[b]*(1-fx)+vox[b+1]*fx;
        const double c01=vox[b+slabStride]*(1-fx)+vox[b+slabStride+1]*fx;
        const double c10=vox[b+rowStride]*(1-fx)+vox[b+rowStride+1]*fx;
        const double c11=vox[b+rowStride+slabStride]*(1-fx)+vox[b+rowStride+slabStride+1]*fx;
        const double c0=c00*(1-fy)+c10*fy,c1=c01*(1-fy)+c11*fy;
        return c0*(1-fz)+c1*fz;
    };
    ResliceResult res;res.size=outSize;res.vals.resize(outSize*outSize);
    double *dst=res.vals.data();
    const Projection proj=m_projection;
    for(int py=0;py<outSize;++py){
        double rx=ox+py*dvx,ry=oy+py*dvy,rz=oz+py*dvz;
        double *out=dst+size_t(py)*outSize;
        for(int px=0;px<outSize;++px,rx+=dux,ry+=duy,rz+=duz){
            double v;
            if(proj==Projection::Off)v=sampleAt(rx,ry,rz);
            else if(proj==Projection::Mip){double acc=-1e9;for(int k=-half;k<=half;++k)acc=std::max(acc,sampleAt(rx+k*dnx,ry+k*dny,rz+k*dnz));v=acc;}
            else if(proj==Projection::MinIp){double acc=1e9;for(int k=-half;k<=half;++k)acc=std::min(acc,sampleAt(rx+k*dnx,ry+k*dny,rz+k*dnz));v=acc;}
            else{double sum=0;for(int k=-half;k<=half;++k)sum+=sampleAt(rx+k*dnx,ry+k*dny,rz+k*dnz);v=sum/(2*half+1);}
            out[px]=v;
        }
    }
    return res;
}

void MprWindow::rewindowPlane(MprSliceView::Plane plane)
{
    const int i=static_cast<int>(plane);
    if(m_rawSize[i]<=0||m_rawVals[i].size()<m_rawSize[i]*m_rawSize[i]){m_dirtyMask|=1<<i;return;}
    m_planeImage[i]=applyWindowClut(m_rawVals[i],m_rawSize[i],m_rawSize[i]);
}

QImage MprWindow::applyWindowClut(const QVector<double> &vals,int w,int h) const
{
    QImage gray(w,h,QImage::Format_Grayscale8);
    const double low=m_wl-m_ww/2.0,scale=255.0/std::max(1.0,m_ww);
    for(int y=0;y<h;++y){uchar*line=gray.scanLine(y);for(int x=0;x<w;++x)line[x]=uchar(std::clamp((vals[y*w+x]-low)*scale,0.0,255.0)+0.5);}
    if(m_clutIndex==1){for(int y=0;y<h;++y){uchar*l=gray.scanLine(y);for(int x=0;x<w;++x)l[x]=255-l[x];}return gray;}
    if(m_clutIndex<2)return gray;
    QImage rgb(w,h,QImage::Format_RGB888);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        const int g=gray.constScanLine(y)[x];QColor c;
        if(m_clutIndex==2)c=QColor(std::min(255,g*2),std::max(0,(g-80)*2),std::max(0,(g-180)*3));
        else if(m_clutIndex==3)c=QColor::fromHsv((270*(255-g)/255)%360,255,255);
        else c=QColor(std::min(255,g*2),g,std::max(0,g-170));
        uchar*l=rgb.scanLine(y);l[x*3]=c.red();l[x*3+1]=c.green();l[x*3+2]=c.blue();
    }
    return rgb;
}

void MprWindow::clampCenter()
{
    m_centerMm.setX(std::clamp(m_centerMm.x(),0.0f,float(m_volume.width*m_volume.spacingX)));
    m_centerMm.setY(std::clamp(m_centerMm.y(),0.0f,float(m_volume.height*m_volume.spacingY)));
    m_centerMm.setZ(std::clamp(m_centerMm.z(),0.0f,float(m_volume.depth*m_volume.spacingZ)));
}

void MprWindow::moveCrosshair(MprSliceView::Plane plane,double u,double v)
{
    const int i=static_cast<int>(plane);
    double fovU=m_fovU[i],fovV=m_fovV[i];
    if(fovU<=0.0||fovV<=0.0)planeFov(plane,fovU,fovV);
    const PlaneFrame f=planeBasis(plane);const QPointF cross=crosshairPixel(plane,m_interacting,fovU,fovV);
    const int outSize=renderSize(m_interacting);
    m_centerMm+=(u-cross.x())*(fovU/outSize)*f.u+(v-cross.y())*(fovV/outSize)*f.v;
    // The drag stays inside pane i's geometric plane, so its image is unchanged;
    // only the two OTHER planes pivot to keep passing through m_centerMm.
    // If clamping clipped the move it may no longer be in-plane — reslice all.
    const QVector3D unclamped=m_centerMm;clampCenter();
    m_dirtyMask=(m_centerMm==unclamped)?(0x7&~(1<<i)):0x7;
    updatePlanes();
}

void MprWindow::moveAlongNormal(MprSliceView::Plane plane,int steps)
{
    const int i=static_cast<int>(plane);
    double nominal=plane==MprSliceView::Plane::Axial?m_volume.spacingZ:plane==MprSliceView::Plane::Coronal?m_volume.spacingY:m_volume.spacingX;
    m_centerMm+=planeBasis(plane).normal*(steps*nominal);
    // Moving along normal i stays inside the other planes (they all share
    // m_centerMm and each contains the other normals) — reslice plane i only.
    const QVector3D unclamped=m_centerMm;clampCenter();
    m_dirtyMask=(m_centerMm==unclamped)?(1<<i):0x7;
    updatePlanes();
}

void MprWindow::setNormalPosition(MprSliceView::Plane plane,int index)
{
    const int i=static_cast<int>(plane);
    const PlaneFrame f=planeBasis(plane);
    const int count=plane==MprSliceView::Plane::Axial?m_volume.depth:plane==MprSliceView::Plane::Coronal?m_volume.height:m_volume.width;
    const double nominal=plane==MprSliceView::Plane::Axial?m_volume.spacingZ:plane==MprSliceView::Plane::Coronal?m_volume.spacingY:m_volume.spacingX;
    const double target=(index-(count-1)/2.0)*nominal;
    const double current=QVector3D::dotProduct(m_centerMm-volumeCenter(),f.normal);
    m_centerMm+=f.normal*(target-current);
    const QVector3D unclamped=m_centerMm;clampCenter();
    m_dirtyMask=(m_centerMm==unclamped)?(1<<i):0x7;
    updatePlanes();
}

void MprWindow::rotatePlane(MprSliceView::Plane plane,double deltaDegrees)
{
    // Horos MPRDCMView::angleMPR semantics: the dragged pane keeps its own
    // basis fixed (its image never spins); the OTHER two planes are rotated
    // rigidly about this pane's normal through m_centerMm, so the cross lines
    // on this pane tilt and the other planes reslice at the new angle.
    const int i=static_cast<int>(plane);
    m_angleMPR[i]+=deltaDegrees;
    while(m_angleMPR[i]>180.0)m_angleMPR[i]-=360.0;
    while(m_angleMPR[i]<=-180.0)m_angleMPR[i]+=360.0;
    const QQuaternion q=QQuaternion::fromAxisAndAngle(m_basis[i].normal.normalized(),static_cast<float>(deltaDegrees));
    for(int j=0;j<3;++j){
        if(j==i)continue;
        QVector3D u=q.rotatedVector(m_basis[j].u);
        QVector3D v=q.rotatedVector(m_basis[j].v);
        u.normalize();
        const QVector3D n=QVector3D::crossProduct(u,v).normalized();
        v=QVector3D::crossProduct(n,u);
        m_basis[j]={u,v.normalized(),n};
    }
    // Pane i's basis and center are untouched: its image stays pixel-identical
    // (only its cross-line directions tilt). Reslice the two rotated planes.
    m_dirtyMask=0x7&~(1<<i);
    updatePlanes();
}

void MprWindow::updatePlanes()
{
    if(!m_volume.valid())return;
    const bool fast=m_interacting;
    const int outSize=renderSize(fast);
    struct Spec{MprSliceView*view;MprSliceView::Plane plane;QSlider*slider;int count;};
    const QVector<Spec> specs={{m_axial,MprSliceView::Plane::Axial,m_axialSlider,m_volume.depth},{m_coronal,MprSliceView::Plane::Coronal,m_coronalSlider,m_volume.height},{m_sagittal,MprSliceView::Plane::Sagittal,m_sagittalSlider,m_volume.width}};
    // Refresh the cached FOV once per update (basis-dependent).
    for(const Spec &s:specs)planeFov(s.plane,m_fovU[static_cast<int>(s.plane)],m_fovV[static_cast<int>(s.plane)]);
    // Resample only the planes flagged dirty; when more than one is dirty,
    // run the reslices concurrently on the global thread pool (reslicePlane
    // only reads m_volume and geometry, so this is race-free).
    if(m_dirtyMask){
        ResliceResult res[3];
        int dirtyIdx[3],nDirty=0;
        for(const Spec &s:specs)if(m_dirtyMask&(1<<static_cast<int>(s.plane)))dirtyIdx[nDirty++]=static_cast<int>(s.plane);
        if(nDirty>1){
            QFuture<ResliceResult> futs[3];
            for(int k=0;k<nDirty;++k){
                const int i=dirtyIdx[k];
                const MprSliceView::Plane pl=static_cast<MprSliceView::Plane>(i);
                const double fovU=m_fovU[i],fovV=m_fovV[i];
                futs[k]=QtConcurrent::run(QThreadPool::globalInstance(),[this,pl,fast,fovU,fovV]{return reslicePlane(pl,fast,fovU,fovV);});
            }
            for(int k=0;k<nDirty;++k)res[dirtyIdx[k]]=futs[k].result();
        }else{
            const int i=dirtyIdx[0];
            res[i]=reslicePlane(static_cast<MprSliceView::Plane>(i),fast,m_fovU[i],m_fovV[i]);
        }
        for(int k=0;k<nDirty;++k){
            const int i=dirtyIdx[k];
            m_rawVals[i]=std::move(res[i].vals);m_rawSize[i]=res[i].size;m_rawIsInteractive[i]=fast;
            m_planeImage[i]=applyWindowClut(m_rawVals[i],m_rawSize[i],m_rawSize[i]);
        }
        m_dirtyMask=0;
    }
    for(const Spec &s:specs){
        if(!s.view)continue;
        const int i=static_cast<int>(s.plane);
        const double stepU=m_fovU[i]/outSize,stepV=m_fovV[i]/outSize;
        const QPointF cross=crosshairPixel(s.plane,fast,m_fovU[i],m_fovV[i]);
        const QVector<QPointF> dirs=crossLineDirections(s.plane);
        const double nominal=s.plane==MprSliceView::Plane::Axial?m_volume.spacingZ:s.plane==MprSliceView::Plane::Coronal?m_volume.spacingY:m_volume.spacingX;
        const PlaneFrame bf=planeBasis(s.plane);
        const double mmOffset=QVector3D::dotProduct(m_centerMm-volumeCenter(),bf.normal);
        int slice=std::clamp(int(std::lround(mmOffset/nominal+(s.count-1)/2.0)),0,s.count-1);
        s.view->setPlaneAxes(bf.u,bf.v);
        QImage shown = m_planeImage[i];
        if (m_fusionEnabled && !shown.isNull()) {
            shown = shown.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < shown.height(); ++y) {
                QRgb *line = reinterpret_cast<QRgb *>(shown.scanLine(y));
                for (int x = 0; x < shown.width(); ++x) {
                    const int gray = qGray(line[x]);
                    line[x] = qRgb(std::min(255, gray + 40), gray / 2, gray / 3);
                }
            }
        }
        s.view->setContent(shown,stepU,stepV,cross.x(),cross.y(),slice,s.count,m_wl,m_ww,m_crosshairs,dirs[0],dirs[1],m_angleMPR[i],mmOffset);
        const int volumeSlice=s.plane==MprSliceView::Plane::Axial?slice:int(std::lround(m_centerMm.z()/std::max(1e-6,m_volume.spacingZ)));
        const int frame=m_volume.frameIndexForSlice(volumeSlice,m_reader.frameCount());
        s.view->setCornerText(makeStudyCornerText(m_record,m_reader,frame,m_planeImage[i].size(),m_wl,m_ww,slice,s.count,s.view->zoom()*100.0,s.view->viewRotation()));
        s.view->setRawPlane(m_rawVals[i].constData(),m_rawSize[i]);
        s.view->setPatientMapper(&m_reader,&m_volume);
        const QVector3D delta=volumeCenter()-m_centerMm;
        const QVector3D planeOrigin=m_centerMm+QVector3D::dotProduct(delta,bf.u)*bf.u+QVector3D::dotProduct(delta,bf.v)*bf.v;
        const QVector3D pixel00=planeOrigin+bf.u*float((0.0-outSize/2.0)*stepU)+bf.v*float((0.0-outSize/2.0)*stepV);
        s.view->setPlaneMillimetres(pixel00,bf.u,bf.v,stepU,stepV);
        if(s.slider&&s.slider->value()!=slice){QSignalBlocker b(s.slider);s.slider->setValue(slice);}
    }
    updateOverlays();
}

// Re-project the fiducial marker and the CPR path into every pane's current
// image pixel grid — must run after every reslice/geometry change.
void MprWindow::updateOverlays()
{
    const QString label=m_fiducialSet?QStringLiteral("P1 (%1, %2, %3) mm").arg(m_fiducialMm.x(),0,'f',1).arg(m_fiducialMm.y(),0,'f',1).arg(m_fiducialMm.z(),0,'f',1):QString();
    for(MprSliceView*v:{m_axial,m_coronal,m_sagittal}){
        if(v)v->setFiducial(m_fiducialSet,m_fiducialSet?imagePixelForMm(v->plane(),m_fiducialMm):QPointF(),label);
    }
    const QVector<QVector3D> curve=sampleCprCurve();
    for(MprSliceView *v:{m_axial,m_coronal,m_sagittal}){
        if(!v)continue;
        QPolygonF curvePx,nodePx;QVector<char> onPlane;
        curvePx.reserve(curve.size());nodePx.reserve(m_cprPath.size());onPlane.reserve(m_cprPath.size());
        for(const QVector3D &p:curve)curvePx<<imagePixelForMm(v->plane(),p);
        const QVector3D n=planeBasis(v->plane()).normal.normalized();
        const double thick=std::max(0.6,v->plane()==MprSliceView::Plane::Axial?m_volume.spacingZ:v->plane()==MprSliceView::Plane::Coronal?m_volume.spacingY:m_volume.spacingX);
        for(const QVector3D &p:m_cprPath){
            nodePx<<imagePixelForMm(v->plane(),p);
            onPlane<<char(std::abs(QVector3D::dotProduct(p-m_centerMm,n))<=thick);
        }
        v->setPathOverlay(curvePx,nodePx,onPlane);
        v->setCprCreating(m_cprCreating);
    }
}

void MprWindow::placeFiducial(MprSliceView::Plane plane,double u,double v)
{
    m_fiducialMm=mmForImagePixel(plane,u,v);m_fiducialSet=true;updateOverlays();
}

void MprWindow::addCprPoint(MprSliceView::Plane plane,double u,double v)
{
    if(!m_cprCreating&&m_cprPath.isEmpty())
        m_cprCreating=true;
    if(!m_cprCreating)
        return;
    if(m_cprPath.isEmpty())
        m_cprPlane=plane;
    const QVector3D mm=mmForImagePixel(plane,u,v);
    m_cprPath<<mm;
    m_centerMm=mm;clampCenter();m_dirtyMask=0x7;updatePlanes();
    refreshCprViews();
}

double MprWindow::sampleVolumeMm(const QVector3D &mm) const
{
    const double x=mm.x()/m_volume.spacingX,y=mm.y()/m_volume.spacingY,z=mm.z()/m_volume.spacingZ;
    const int W=m_volume.width,H=m_volume.height,D=m_volume.depth;
    if(x<0.0||y<0.0||z<0.0||x>W-1.0||y>H-1.0||z>D-1.0)
        return -3024.0;
    const int x0=std::clamp(int(std::floor(x)),0,W-2),y0=std::clamp(int(std::floor(y)),0,H-2),z0=std::clamp(int(std::floor(z)),0,D-2);
    const double fx=x-x0,fy=y-y0,fz=z-z0;
    const size_t rowStride=W,slabStride=size_t(H)*W;
    const int16_t *vox=m_volume.voxels.data();
    const size_t b=size_t(z0)*slabStride+size_t(y0)*rowStride+x0;
    const double c00=vox[b]*(1-fx)+vox[b+1]*fx;
    const double c01=vox[b+slabStride]*(1-fx)+vox[b+slabStride+1]*fx;
    const double c10=vox[b+rowStride]*(1-fx)+vox[b+rowStride+1]*fx;
    const double c11=vox[b+rowStride+slabStride]*(1-fx)+vox[b+rowStride+slabStride+1]*fx;
    const double c0=c00*(1-fy)+c10*fy,c1=c01*(1-fy)+c11*fy;
    return c0*(1-fz)+c1*fz;
}

QVector<QVector3D> MprWindow::sampleCprCurve() const
{
    QVector<QVector3D> curve;
    if(m_cprPath.isEmpty())
        return curve;
    if(m_cprPath.size()==1){
        curve<<m_cprPath.first();
        return curve;
    }
    auto catmull=[](const QVector3D &p0,const QVector3D &p1,const QVector3D &p2,const QVector3D &p3,double t){
        const float t2=float(t*t),t3=float(t2*t),tf=float(t);
        return 0.5f*((p1*2.0f)+(-p0+p2)*tf+(p0*2.0f-p1*5.0f+p2*4.0f-p3)*t2+(-p0+p1*3.0f-p2*3.0f+p3)*t3);
    };
    const double baseStep=std::max(0.25,std::min({m_volume.spacingX,m_volume.spacingY,m_volume.spacingZ}));
    const double step=m_highRes?std::max(0.25,baseStep/1.5):baseStep;
    for(int i=0;i<m_cprPath.size()-1;++i){
        const QVector3D p0=m_cprPath[std::max(0,i-1)];
        const QVector3D p1=m_cprPath[i];
        const QVector3D p2=m_cprPath[i+1];
        const QVector3D p3=m_cprPath[std::min(int(m_cprPath.size())-1,i+2)];
        const int n=std::max(1,int(std::ceil((p2-p1).length()/step)));
        for(int k=0;k<n;++k)
            curve<<catmull(p0,p1,p2,p3,double(k)/n);
    }
    curve<<m_cprPath.last();
    return curve;
}

QImage MprWindow::buildStraightenedCpr() const
{
    const QVector<QVector3D> curve=sampleCprCurve();
    if(curve.size()<2)
        return {};
    const QVector3D viewNormal=planeBasis(m_cprPlane).normal.normalized();
    const double baseStep=std::max(0.25,std::min({m_volume.spacingX,m_volume.spacingY,m_volume.spacingZ}));
    const double step=m_highRes?std::max(0.25,baseStep/1.5):baseStep;
    double fovU=0.0,fovV=0.0;planeFov(m_cprPlane,fovU,fovV);
    const double halfWidth=std::clamp(std::max(fovU,fovV)*0.22,24.0,90.0);
    const int rows=std::clamp(int(std::round((2.0*halfWidth)/step))+1,32,512);
    const int cols=std::min(int(curve.size()),2048);
    QVector<double> vals(size_t(cols)*rows);
    QVector3D prevPerp;
    for(int c=0;c<cols;++c){
        const int i=std::clamp(int(std::lround(double(c)*(curve.size()-1)/std::max(1,cols-1))),0,int(curve.size())-1);
        QVector3D tangent;
        if(i==0)tangent=curve[1]-curve[0];
        else if(i==curve.size()-1)tangent=curve[i]-curve[i-1];
        else tangent=curve[i+1]-curve[i-1];
        if(tangent.lengthSquared()<1e-8f)tangent=QVector3D(0,0,1);
        tangent.normalize();
        QVector3D normal=viewNormal;
        if(std::abs(m_cprAngle)>1e-6)
            normal=QQuaternion::fromAxisAndAngle(tangent,float(m_cprAngle)).rotatedVector(viewNormal);
        QVector3D perp=QVector3D::crossProduct(normal,tangent);
        if(perp.lengthSquared()<1e-8f)
            perp=QVector3D::crossProduct(QVector3D(0,0,1),tangent);
        if(perp.lengthSquared()<1e-8f)
            perp=QVector3D::crossProduct(QVector3D(0,1,0),tangent);
        perp.normalize();
        if(c>0&&QVector3D::dotProduct(perp,prevPerp)<0.0f)
            perp=-perp;
        prevPerp=perp;
        for(int r=0;r<rows;++r){
            const double offset=-halfWidth+(2.0*halfWidth)*r/std::max(1,rows-1);
            vals[size_t(r)*cols+c]=sampleVolumeMm(curve[i]+perp*float(offset));
        }
    }
    return applyWindowClut(vals,cols,rows);
}

QImage MprWindow::buildStretchedCpr() const
{
    const QVector<QVector3D> curve=sampleCprCurve();
    if(curve.size()<2)
        return {};
    const PlaneFrame f=planeBasis(m_cprPlane);
    const double baseStep=std::max(0.25,std::min({m_volume.spacingX,m_volume.spacingY,m_volume.spacingZ}));
    const double step=m_highRes?std::max(0.25,baseStep/1.5):baseStep;
    double fovU=0.0,fovV=0.0;planeFov(m_cprPlane,fovU,fovV);
    const double halfWidth=std::clamp(std::max(fovU,fovV)*0.22,24.0,90.0);
    const int rows=std::clamp(int(std::round((2.0*halfWidth)/step))+1,32,512);
    const int cols=std::min(int(curve.size()),2048);
    QVector<double> vals(size_t(cols)*rows);
    QVector3D stretchedNormal=f.normal.normalized();
    const QVector3D direction=curve.last()-curve.first();
    if(std::abs(m_cprAngle)>1e-6&&direction.lengthSquared()>1e-8f)
        stretchedNormal=QQuaternion::fromAxisAndAngle(direction.normalized(),float(m_cprAngle)).rotatedVector(stretchedNormal);
    for(int c=0;c<cols;++c){
        const int i=std::clamp(int(std::lround(double(c)*(curve.size()-1)/std::max(1,cols-1))),0,int(curve.size())-1);
        for(int r=0;r<rows;++r){
            const double offset=-halfWidth+(2.0*halfWidth)*r/std::max(1,rows-1);
            vals[size_t(r)*cols+c]=sampleVolumeMm(curve[i]+stretchedNormal*float(offset));
        }
    }
    return applyWindowClut(vals,cols,rows);
}

QImage MprWindow::buildTransverseCpr(double relative) const
{
    const QVector<QVector3D> curve=sampleCprCurve();
    if(curve.size()<2)
        return {};
    const int i=std::clamp(int(std::lround(relative*(curve.size()-1))),0,int(curve.size())-1);
    QVector3D tangent;
    if(i==0)tangent=curve[1]-curve[0];
    else if(i==curve.size()-1)tangent=curve[i]-curve[i-1];
    else tangent=curve[i+1]-curve[i-1];
    if(tangent.lengthSquared()<1e-8f)tangent=planeBasis(m_cprPlane).normal;
    tangent.normalize();
    QVector3D baseNormal=planeBasis(m_cprPlane).normal;
    if(std::abs(m_cprAngle)>1e-6)
        baseNormal=QQuaternion::fromAxisAndAngle(tangent,float(m_cprAngle)).rotatedVector(baseNormal);
    QVector3D u=QVector3D::crossProduct(baseNormal,tangent);
    if(u.lengthSquared()<1e-8f)u=QVector3D::crossProduct(QVector3D(0,0,1),tangent);
    if(u.lengthSquared()<1e-8f)u=QVector3D::crossProduct(QVector3D(0,1,0),tangent);
    u.normalize();
    QVector3D v=QVector3D::crossProduct(tangent,u).normalized();
    const int n=m_highRes?144:96;const double fov=48.0,step=fov/n;
    QVector<double> vals(n*n);
    for(int y=0;y<n;++y)for(int x=0;x<n;++x){
        const double ou=(x-n/2.0)*step,ov=(y-n/2.0)*step;
        vals[y*n+x]=sampleVolumeMm(curve[i]+u*float(ou)+v*float(ov));
    }
    return applyWindowClut(vals,n,n);
}

void MprWindow::refreshCprViews()
{
    if(m_cprPath.size()<2){
        if(m_cprView){
            auto*cpr=static_cast<CprResultWindow*>(m_cprView);
            cpr->setImage(QImage());cpr->setTransverse(QImage(),QImage(),QImage());
        }
        return;
    }
    const QImage img=m_cprStretched?buildStretchedCpr():buildStraightenedCpr();
    if(m_mode==Mode::Curved&&m_cprView){
        auto*cpr=static_cast<CprResultWindow*>(m_cprView);
        cpr->setImage(img);
        cpr->setTransverse(buildTransverseCpr(0.18),buildTransverseCpr(0.50),buildTransverseCpr(0.82));
    }
}

bool MprWindow::cprNodeNear(MprSliceView::Plane plane,double u,double v) const
{
    for(const QVector3D &p:m_cprPath){
        const QPointF px=imagePixelForMm(plane,p);
        if(std::hypot(px.x()-u,px.y()-v)<=10.0)
            return true;
    }
    return false;
}

void MprWindow::resumeCprCreation()
{
    m_cprCreating=true;
    updateOverlays();
}

void MprWindow::clearCprPath()
{
    m_cprPath.clear();
    m_cprCreating=true;
    updateOverlays();
    refreshCprViews();
}

// Horos: double-click / Enter / Esc stop creation, then keep the finished path.
void MprWindow::stopCprCreation()
{
    if(!m_cprCreating)
        return;
    m_cprCreating=false;
    if(m_cprPath.size()<=2)
        m_cprPath.clear();
    updateOverlays();
    refreshCprViews();
    if(m_mode!=Mode::Curved&&m_cprPath.size()>=2){
        const QImage cpr=m_cprStretched?buildStretchedCpr():buildStraightenedCpr();
        auto*win=new CprResultWindow(cpr,this,true);
        win->setTransverse(buildTransverseCpr(0.18),buildTransverseCpr(0.50),buildTransverseCpr(0.82));
        win->show();
    }
}

bool MprWindow::saveCurvedPath(const QString &file) const
{
    if(!hasCurvedPath())
        return false;
    QJsonArray points;
    for(const QVector3D &p:m_cprPath)
        points<<QJsonArray{p.x(),p.y(),p.z()};
    const QJsonObject path{{QStringLiteral("seriesInstanceUid"),m_record.seriesInstanceUid},
                           {QStringLiteral("plane"),static_cast<int>(m_cprPlane)},
                           {QStringLiteral("points"),points}};
    QSaveFile out(file);
    if(!out.open(QIODevice::WriteOnly))
        return false;
    out.write(QJsonDocument(path).toJson());
    return out.commit();
}

bool MprWindow::loadCurvedPath(const QString &file)
{
    QFile in(file);
    if(!m_volume.valid()||!in.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject path=QJsonDocument::fromJson(in.readAll()).object();
    QVector<QVector3D> points;
    for(const QJsonValue &value:path.value(QStringLiteral("points")).toArray()){
        const QJsonArray p=value.toArray();
        points<<QVector3D(float(p.at(0).toDouble()),float(p.at(1).toDouble()),float(p.at(2).toDouble()));
    }
    if(points.size()<2)
        return false;
    armTool(MprSliceView::Tool::Cpr);
    m_cprPath=points;
    m_cprPlane=static_cast<MprSliceView::Plane>(std::clamp(path.value(QStringLiteral("plane")).toInt(),0,2));
    m_cprCreating=false;
    m_centerMm=points.first();clampCenter();m_dirtyMask=0x7;updatePlanes();
    updateOverlays();
    refreshCprViews();
    return true;
}

// Composite snapshot: axial left, coronal/sagittal stacked on the right —
// the same arrangement as the 3-pane splitter.
QImage MprWindow::compositeImage() const
{
    const QImage ax=m_axial->grab().toImage(),co=m_coronal->grab().toImage(),sa=m_sagittal->grab().toImage();
    const int rightW=std::max(co.width(),sa.width()),w=ax.width()+rightW,h=std::max(ax.height(),co.height()+sa.height());
    QImage out(w,h,QImage::Format_RGB32);out.fill(Qt::black);
    QPainter p(&out);p.drawImage(0,0,ax);p.drawImage(ax.width(),0,co);p.drawImage(ax.width(),co.height(),sa);p.end();
    return out;
}

void MprWindow::exportDicom()
{
    QString fn=QFileDialog::getSaveFileName(this,QStringLiteral("Export DICOM File"),QStringLiteral("mpr.dcm"),QStringLiteral("DICOM file (*.dcm)"));
    if(fn.isEmpty())return;
    if(!fn.endsWith(QStringLiteral(".dcm"),Qt::CaseInsensitive))fn+=QStringLiteral(".dcm");

    const QImage image=compositeImage().convertToFormat(QImage::Format_RGB888);
    if(image.isNull()||image.width()<1||image.height()<1){
        QMessageBox::warning(this,QStringLiteral("DICOM"),QStringLiteral("The MPR image is empty."));
        return;
    }
    const int w=image.width(),h=image.height();
    QByteArray pixels(w*h*3,'\0');
    for(int y=0;y<h;++y)
        std::memcpy(pixels.data()+y*w*3,image.constScanLine(y),size_t(w)*3);
    if(pixels.size()&1)pixels.append('\0');

    DcmFileFormat fileFormat;
    DcmDataset *ds=fileFormat.getDataset();
    char uid[100]={0};
    dcmGenerateUniqueIdentifier(uid);
    const QString sopInstanceUid=QString::fromLatin1(uid);
    uid[0]='\0';dcmGenerateUniqueIdentifier(uid);
    const QString seriesInstanceUid=QString::fromLatin1(uid);
    uid[0]='\0';dcmGenerateUniqueIdentifier(uid);
    const QString studyInstanceUid=m_record.studyInstanceUid.isEmpty()?QString::fromLatin1(uid):m_record.studyInstanceUid;
    const QString today=QDate::currentDate().toString(QStringLiteral("yyyyMMdd"));
    const QString now=QTime::currentTime().toString(QStringLiteral("HHmmss"));
    auto put=[ds](const DcmTagKey &key,const QString &value){
        if(!value.isEmpty())ds->putAndInsertString(key,value.toUtf8().constData());
    };
    put(DCM_SOPClassUID,QStringLiteral("1.2.840.10008.5.1.4.1.1.7"));
    put(DCM_SOPInstanceUID,sopInstanceUid);
    put(DCM_StudyInstanceUID,studyInstanceUid);
    put(DCM_SeriesInstanceUID,seriesInstanceUid);
    put(DCM_Modality,QStringLiteral("OT"));
    put(DCM_ImageType,QStringLiteral("DERIVED\\SECONDARY\\MPR"));
    put(DCM_PatientName,m_record.patientName);
    put(DCM_PatientID,m_record.patientId);
    put(DCM_PatientBirthDate,m_record.patientBirthDate);
    put(DCM_StudyDate,m_record.studyDate.size()==8?m_record.studyDate:today);
    put(DCM_StudyTime,m_record.studyTime.isEmpty()?now:m_record.studyTime.left(6));
    put(DCM_SeriesDate,m_record.seriesDate.size()==8?m_record.seriesDate:today);
    put(DCM_SeriesTime,m_record.seriesTime.isEmpty()?now:m_record.seriesTime.left(6));
    put(DCM_StudyDescription,m_record.studyDescription);
    put(DCM_SeriesDescription,QStringLiteral("MPR - %1").arg(m_record.displaySeries()));
    put(DCM_AccessionNumber,m_record.accessionNumber);
    put(DCM_ReferringPhysicianName,m_record.referringPhysician);
    put(DCM_InstitutionName,m_record.institutionName);
    put(DCM_ConversionType,QStringLiteral("WSD"));
    put(DCM_PixelSpacing,QStringLiteral("1\\1"));
    ds->putAndInsertString(DCM_SeriesNumber,"900");
    ds->putAndInsertString(DCM_InstanceNumber,"1");
    ds->putAndInsertUint16(DCM_Rows,Uint16(h));
    ds->putAndInsertUint16(DCM_Columns,Uint16(w));
    ds->putAndInsertUint16(DCM_SamplesPerPixel,3);
    ds->putAndInsertString(DCM_PhotometricInterpretation,"RGB");
    ds->putAndInsertUint16(DCM_BitsAllocated,8);
    ds->putAndInsertUint16(DCM_BitsStored,8);
    ds->putAndInsertUint16(DCM_HighBit,7);
    ds->putAndInsertUint16(DCM_PixelRepresentation,0);
    ds->putAndInsertUint16(DCM_PlanarConfiguration,0);
    ds->putAndInsertUint8Array(DCM_PixelData,reinterpret_cast<const Uint8*>(pixels.constData()),static_cast<unsigned long>(pixels.size()));
    const OFCondition result=fileFormat.saveFile(fn.toLocal8Bit().constData(),EXS_LittleEndianExplicit);
    if(result.bad())QMessageBox::warning(this,QStringLiteral("DICOM"),QStringLiteral("Could not save %1: %2").arg(fn,QString::fromLatin1(result.text())));
}

void MprWindow::exportMovie()
{
    QString fn=QFileDialog::getSaveFileName(this,QStringLiteral("Movie Export"),QStringLiteral("mpr.avi"),QStringLiteral("AVI movie (*.avi)"));
    if(fn.isEmpty())return;
    if(!fn.endsWith(QStringLiteral(".avi"),Qt::CaseInsensitive))fn+=QStringLiteral(".avi");
    QProgressDialog progress(QStringLiteral("Exporting movie…"),QString(),0,std::max(1,int(m_record.filePaths.size())),this);
    progress.setWindowModality(Qt::WindowModal);progress.setMinimumDuration(200);
    BatchExporter exporter;
    const QString error=exporter.exportMovie(m_record,fn,10,[&](int done,int total,const QString &){
        progress.setMaximum(std::max(1,total));progress.setValue(done);QCoreApplication::processEvents();
    });
    progress.setValue(progress.maximum());
    if(!error.isEmpty())QMessageBox::warning(this,QStringLiteral("Movie Export"),error);
}

void MprWindow::emailComposite()
{
    const QString stamp=QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss"));
    const QString dirPath=QDir::temp().filePath(QStringLiteral("radiova-mpr-email-%1").arg(stamp));
    if(!QDir().mkpath(dirPath)){
        QMessageBox::warning(this,QStringLiteral("Email"),QStringLiteral("Could not create temporary folder %1").arg(dirPath));
        return;
    }
    const QString path=dirPath+QStringLiteral("/mpr.jpg");
    if(!compositeImage().save(path,"JPG",92)){
        QMessageBox::warning(this,QStringLiteral("Email"),QStringLiteral("Could not save %1").arg(path));
        return;
    }
    QUrl url(QStringLiteral("mailto:"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("subject"),QStringLiteral("MPR image"));
    query.addQueryItem(QStringLiteral("body"),QStringLiteral("MPR image file:\n%1\n\nAttach this file to the message.").arg(path));
    url.setQuery(query);
    QDesktopServices::openUrl(url);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dirPath));
}

void MprWindow::updateMousePosition(MprSliceView::Plane plane,double u,double v)
{
    if(!m_mousePosition)return;
    const QVector3D mm=mmForImagePixel(plane,u,v);
    for(MprSliceView *view:sliceViews()){
        if(view)view->setMouseMarker(true,imagePixelForMm(view->plane(),mm));
    }
}


MprWindow::MprWindow(const StudyRecord &record,QWidget *parent,Mode mode):QMainWindow(parent),m_record(record),m_mode(mode)
{
    setAttribute(Qt::WA_DeleteOnClose);
    const QString kind=m_mode==Mode::Orthogonal?QStringLiteral("Orthogonal MPR"):m_mode==Mode::Volume?QStringLiteral("MPR"):QStringLiteral("Curved MPR");
    setWindowTitle(QStringLiteral("%1: %2 — Radiova").arg(kind, record.displaySeries()));
    Horos3DChrome::addMenuBar(this, m_mode==Mode::Orthogonal?QStringLiteral("2D Viewer"):QStringLiteral("3D Viewer"));
    if(m_mode==Mode::Orthogonal)resize(560,860);
    else if(m_mode==Mode::Volume)resize(980,720);
    else resize(1280,800);
    setStyleSheet(QStringLiteral(
        "QToolBar{background:#efefef;border:0;border-bottom:1px solid #d2d2d2;padding:2px 4px;spacing:2px;}"
        "QToolButton{color:#1a1a1a;background:transparent;border:1px solid transparent;border-radius:4px;padding:3px;}"
        "QToolButton:hover{background:#e2e8f0;border-color:#c5d0de;}"
        "QToolButton:pressed,QToolButton:checked{background:#d5e4f7;border-color:#8eadd4;}"
        "QToolButton::menu-indicator{subcontrol-origin:padding;subcontrol-position:bottom right;width:8px;height:8px;}"
        "QMenu{background:#fbfbfb;color:#1a1a1a;border:1px solid #bdbdbd;}"
        "QMenu::item{padding:5px 24px 5px 22px;}"
        "QMenu::item:selected{background:#2f66c4;color:white;}"));
    resetBases();
    if(!m_reader.loadSeries(record.filePaths)){QMessageBox::warning(this,"MPR",m_reader.errorString());QMetaObject::invokeMethod(this,"close",Qt::QueuedConnection);return;}
    QProgressDialog progress(QStringLiteral("Building 3D volume…"),QString(),0,100,this);progress.setWindowModality(Qt::WindowModal);progress.setMinimumDuration(200);
    m_volume=m_reader.buildVolume(record.rowSpacing,record.columnSpacing,[&](int done,int total){progress.setValue(done*100/total);QCoreApplication::processEvents();});
    if(!m_volume.valid()){QMessageBox::information(this,"MPR",QStringLiteral("MPR requires a multi-slice grayscale series (at least 2 slices)."));QMetaObject::invokeMethod(this,"close",Qt::QueuedConnection);return;}
    m_centerMm=volumeCenter();m_wl=m_reader.defaultWindowCenter();m_ww=m_reader.defaultWindowWidth();
    const double minSpacing=std::max(0.001,std::min({m_volume.spacingX,m_volume.spacingY,m_volume.spacingZ}));
    const double defaultSlabMm=m_volume.spacingZ>1.0?1.0:std::max(0.001,m_volume.spacingZ);
    m_defaultSlabSamples=std::clamp(int(std::lround(defaultSlabMm/minSpacing)),1,50);
    for(int i=0;i<3;++i)m_slabThickness[i]=m_defaultSlabSamples;
    m_projection=Projection::Mip;
    QToolBar *tb = Horos3DChrome::addToolbar(this, QStringLiteral("MPR"));
    auto makeAction = [this](const QString &text) {
        auto *action = new QAction(text, this);
        action->setCheckable(true);
        return action;
    };
    m_wlAction = makeAction(QStringLiteral("WL/WW"));
    m_moveAction = makeAction(QStringLiteral("Move"));
    m_zoomAction = makeAction(QStringLiteral("Zoom"));
    m_rotateAction = makeAction(QStringLiteral("Rotate"));
    m_scrollAction = makeAction(QStringLiteral("Scroll"));
    m_measureAction = makeAction(QStringLiteral("Length"));
    if (m_mode == Mode::Orthogonal)
        m_crossAction = makeAction(QStringLiteral("Cross"));
    else
        m_pointAction = makeAction(QStringLiteral("3D Point"));
    if (m_mode != Mode::Orthogonal)
        m_cprAction = makeAction(QStringLiteral("CPR"));

    auto *tools = new QWidget;
    auto *toolsLayout = new QHBoxLayout(tools);
    toolsLayout->setContentsMargins(0, 0, 0, 0);
    toolsLayout->setSpacing(0);
    auto *toolGroup = new QButtonGroup(tools);
    toolGroup->setExclusive(true);
    auto addTool = [&](QAction *action, const QString &resource, const QString &tip, MprSliceView::Tool tool) {
        auto *button = Horos3DChrome::toolButton(tools, resource, tip);
        toolGroup->addButton(button);
        toolsLayout->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, action, tool]() {
            action->setChecked(true);
            armTool(tool);
        });
        connect(action, &QAction::toggled, button, &QToolButton::setChecked);
    };
    if (m_mode == Mode::Curved)
        addTool(m_cprAction, QStringLiteral(":/icons/curvedROI.png"), QStringLiteral("Curved Path"), MprSliceView::Tool::Cpr);
    addTool(m_wlAction, QStringLiteral(":/icons/WLWW.png"), QStringLiteral("Window Level"), MprSliceView::Tool::Wl);
    addTool(m_moveAction, QStringLiteral(":/icons/Move.png"), QStringLiteral("Move"), MprSliceView::Tool::Move);
    addTool(m_zoomAction, QStringLiteral(":/icons/Zoom.png"), QStringLiteral("Zoom"), MprSliceView::Tool::Zoom);
    addTool(m_rotateAction, QStringLiteral(":/icons/Rotate.png"), QStringLiteral("Rotate"), MprSliceView::Tool::Rotate);
    addTool(m_scrollAction, QStringLiteral(":/icons/Stack.png"), QStringLiteral("Navigate"), MprSliceView::Tool::Scroll);
    if (m_mode == Mode::Orthogonal) {
        addTool(m_measureAction, QStringLiteral(":/icons/Length.png"), QStringLiteral("Length"), MprSliceView::Tool::Measure);
        addTool(m_crossAction, QStringLiteral(":/icons/Axis.png"), QStringLiteral("Move the planes"), MprSliceView::Tool::Navigate);
    } else {
        addTool(m_pointAction, QStringLiteral(":/icons/3DRotateCamera.png"), QStringLiteral("ROI Tool"), MprSliceView::Tool::Point);
        auto *pointButton = qobject_cast<QToolButton *>(toolsLayout->itemAt(toolsLayout->count() - 1)->widget());
        auto *roiMenu = new QMenu(tools);
        roiMenu->addAction(QStringLiteral("Length"), this, [this]() { armTool(MprSliceView::Tool::Measure); });
        roiMenu->addAction(QStringLiteral("Point"), this, [this]() { armTool(MprSliceView::Tool::Point); });
        if (m_cprAction)
            roiMenu->addAction(QStringLiteral("Curved Path"), this, [this]() { armTool(MprSliceView::Tool::Cpr); });
        if (pointButton && m_mode != Mode::Curved) {
            pointButton->setMenu(roiMenu);
            pointButton->setPopupMode(QToolButton::MenuButtonPopup);
        }
        addTool(m_measureAction, QStringLiteral(":/icons/Length.png"), QStringLiteral("Length"), MprSliceView::Tool::Measure);
    }
    if (m_mode == Mode::Curved) {
        for (int i = 0; i < toolsLayout->count(); ++i) {
            if (auto *button = qobject_cast<QToolButton *>(toolsLayout->itemAt(i)->widget())) {
                button->setFixedSize(26, 30);
                button->setIconSize(QSize(22, 22));
            }
        }
    }
    tb->addWidget(Horos3DChrome::labeledItem(tb, tools, m_mode == Mode::Orthogonal ? QStringLiteral("Mouse button function") : QStringLiteral("Tools")));
    auto *screenCapture = new ScreenCaptureSession(this, m_record);
    auto *screenshotButton = Horos3DChrome::toolButton(tb, QStringLiteral(":/icons/ScreenCapture.png"), QStringLiteral("Capture selected portion"), true);
    screenshotButton->setFixedSize(42, 36);
    screenshotButton->setIconSize(QSize(32, 32));
    tb->addWidget(Horos3DChrome::labeledItem(tb, screenshotButton, QStringLiteral("Screenshot")));
    connect(screenshotButton, &QToolButton::toggled, screenCapture, &ScreenCaptureSession::setArmed);
    connect(screenCapture, &ScreenCaptureSession::armedChanged, screenshotButton, &QToolButton::setChecked);

    auto *wlView = new QWidget;
    wlView->setFixedSize(168, 58);
    auto *wlForm = new QVBoxLayout(wlView);
    wlForm->setContentsMargins(0, 0, 0, 0);
    wlForm->setSpacing(1);
    auto addWlRow = [&](const QString &caption, QComboBox *combo) {
        auto *row = new QWidget(wlView);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(3);
        auto *label = new QLabel(caption, row);
        label->setFixedWidth(50);
        label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        label->setStyleSheet(QStringLiteral("font-size:10px;"));
        combo->setMinimumContentsLength(6);
        combo->setMinimumWidth(108);
        combo->setFixedSize(108, 17);
        row->setFixedHeight(18);
        rowLayout->addWidget(label);
        rowLayout->addWidget(combo);
        wlForm->addWidget(row);
    };
    auto *wl = Horos3DChrome::popup(wlView, {QStringLiteral("Default WL & WW"), QStringLiteral("Full dynamic"), QStringLiteral("CT Abdomen (40/400)"), QStringLiteral("CT Bone (300/1500)"), QStringLiteral("CT Brain (40/80)"), QStringLiteral("CT Lung (-600/1500)"), QStringLiteral("CT Angio (300/600)"), QStringLiteral("CT Soft Tissue (40/350)")});
    auto *clut = Horos3DChrome::popup(wlView, {QStringLiteral("No CLUT"), QStringLiteral("B/W Inverse"), QStringLiteral("PET"), QStringLiteral("Hot Metal"), QStringLiteral("Rainbow"), QStringLiteral("Fire")});
    auto *opacity = Horos3DChrome::popup(wlView, {QStringLiteral("Linear Table"), QStringLiteral("Logarithmic Table")});
    opacity->setEnabled(false);
    addWlRow(QStringLiteral("WL/WW:"), wl);
    addWlRow(QStringLiteral("CLUT:"), clut);
    if (m_mode != Mode::Orthogonal)
        addWlRow(QStringLiteral("Opacity:"), opacity);
    else
        opacity->hide(); // Orthogonal MPR has no opacity row
    connect(wl, &QComboBox::currentIndexChanged, this, [this](int i) {
        static double p[][2] = {{0, 0}, {0, 0}, {40, 400}, {300, 1500}, {40, 80}, {-600, 1500}, {300, 600}, {40, 350}};
        if (i <= 1) { m_wl = m_reader.defaultWindowCenter(); m_ww = m_reader.defaultWindowWidth(); }
        else { m_wl = p[i][0]; m_ww = p[i][1]; }
        m_dirtyMask = 0x7;
        updatePlanes();
    });
    connect(clut, &QComboBox::currentIndexChanged, this, [this](int i) { setClutIndex(i == 0 ? 0 : i); });
    if (m_mode == Mode::Curved) {
        wlView->setFixedSize(156, 58);
        for (QComboBox *combo : {wl, clut, opacity}) {
            combo->setMinimumWidth(100);
            combo->setFixedSize(100, 17);
        }
    }
    tb->addWidget(Horos3DChrome::labeledItem(tb, wlView, m_mode == Mode::Orthogonal ? QStringLiteral("WL/WW & CLUT") : QStringLiteral("WL & WW")));

    if (m_mode == Mode::Orthogonal) {
        auto *orient = new QWidget;
        auto *orientLayout = new QHBoxLayout(orient);
        orientLayout->setContentsMargins(0, 0, 0, 0);
        orientLayout->setSpacing(0);
        const char *orientIcons[] = {":/icons/AxialSmall.png", ":/icons/CorSmall.png", ":/icons/SagSmall.png"};
        for (int i = 0; i < 3; ++i) {
            auto *button = Horos3DChrome::toolButton(orient, QString::fromLatin1(orientIcons[i]), QStringLiteral("Orientation"), false);
            orientLayout->addWidget(button);
            connect(button, &QToolButton::clicked, this, [this]() { resetMpr(); });
        }
        tb->addWidget(Horos3DChrome::labeledItem(tb, orient, QStringLiteral("Orientation")));
        auto *fusion = Horos3DChrome::popup(tb, {QStringLiteral("No Fusion"), QStringLiteral("Fusion")});
        connect(fusion, &QComboBox::currentIndexChanged, this, [this](int index) {
            m_fusionEnabled = index == 1;
            m_dirtyMask = 0x7;
            updatePlanes();
        });
        tb->addWidget(Horos3DChrome::labeledItem(tb, fusion, QStringLiteral("Fusion")));
    }
    if (m_mode == Mode::Curved) {
        auto *lod = new QWidget(tb);
        lod->setFixedWidth(70);
        auto *lodLayout = new QVBoxLayout(lod);
        lodLayout->setContentsMargins(0, 0, 0, 0);
        lodLayout->setSpacing(0);
        auto *lodEnds = new QWidget(lod);
        auto *lodEndsLayout = new QHBoxLayout(lodEnds);
        lodEndsLayout->setContentsMargins(0, 0, 0, 0);
        auto *fine = new QLabel(QStringLiteral("Fine"), lodEnds);
        auto *coarse = new QLabel(QStringLiteral("Coarse"), lodEnds);
        fine->setStyleSheet(QStringLiteral("font-size:9px;"));
        coarse->setStyleSheet(QStringLiteral("font-size:9px;"));
        fine->setFixedHeight(12);
        coarse->setFixedHeight(12);
        lodEnds->setFixedHeight(12);
        lodEndsLayout->addWidget(fine);
        lodEndsLayout->addStretch();
        lodEndsLayout->addWidget(coarse);
        auto *lodSlider = new QSlider(Qt::Horizontal, lod);
        lodSlider->setRange(1, 6);
        lodSlider->setValue(1);
        lodSlider->setFixedWidth(70);
        m_lodSlider = lodSlider;
        connect(lodSlider, &QSlider::valueChanged, this, [this](int v) {
            m_lod = std::clamp(v, 1, 6);
            m_dirtyMask = 0x7;
            updatePlanes();
        });
        lodLayout->addWidget(lodEnds);
        lodLayout->addWidget(lodSlider);
        tb->addWidget(Horos3DChrome::labeledItem(tb, lod, QStringLiteral("LOD")));

        auto *angle = new QWidget(tb);
        angle->setFixedWidth(100);
        auto *angleLayout = new QVBoxLayout(angle);
        angleLayout->setContentsMargins(0, 0, 0, 0);
        angleLayout->setSpacing(0);
        auto *angleEnds = new QWidget(angle);
        auto *angleEndsLayout = new QHBoxLayout(angleEnds);
        angleEndsLayout->setContentsMargins(0, 0, 0, 0);
        auto *angleMin = new QLabel(QStringLiteral("0"), angleEnds);
        auto *angleMax = new QLabel(QStringLiteral("360"), angleEnds);
        angleMin->setStyleSheet(QStringLiteral("font-size:9px;"));
        angleMax->setStyleSheet(QStringLiteral("font-size:9px;"));
        angleMin->setFixedHeight(12);
        angleMax->setFixedHeight(12);
        angleEnds->setFixedHeight(12);
        angleEndsLayout->addWidget(angleMin);
        angleEndsLayout->addStretch();
        angleEndsLayout->addWidget(angleMax);
        auto *angleSlider = new QSlider(Qt::Horizontal, angle);
        angleSlider->setRange(0, 360);
        angleSlider->setValue(0);
        angleSlider->setFixedWidth(100);
        connect(angleSlider, &QSlider::valueChanged, this, [this](int v) {
            m_cprAngle = double(v);
            refreshCprViews();
        });
        angleLayout->addWidget(angleEnds);
        angleLayout->addWidget(angleSlider);
        tb->addWidget(Horos3DChrome::labeledItem(tb, angle, QStringLiteral("Curved MPR Angle")));

        auto radioPair = [](QWidget *parent, const QString &first, const QString &second, int width) {
            auto *box = new QWidget(parent);
            box->setFixedWidth(width);
            auto *layout = new QVBoxLayout(box);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(0);
            auto *group = new QButtonGroup(box);
            auto *a = new QRadioButton(first, box);
            auto *b = new QRadioButton(second, box);
            a->setStyleSheet(QStringLiteral("QRadioButton{font-size:10px;spacing:2px;}"));
            b->setStyleSheet(QStringLiteral("QRadioButton{font-size:10px;spacing:2px;}"));
            a->setChecked(true);
            group->addButton(a, 0);
            group->addButton(b, 1);
            layout->addWidget(a);
            layout->addWidget(b);
            return box;
        };
        auto *cprType = radioPair(tb, QStringLiteral("Straightened"), QStringLiteral("Stretched"), 96);
        connect(cprType->findChild<QButtonGroup *>(), &QButtonGroup::idClicked, this, [this](int i) {
            m_cprStretched = i == 1;
            refreshCprViews();
        });
        tb->addWidget(Horos3DChrome::labeledItem(tb, cprType, QStringLiteral("Reformation Type")));

        auto *resolution = radioPair(tb, QStringLiteral("Standard"), QStringLiteral("High-Res"), 66);
        connect(resolution->findChild<QButtonGroup *>(), &QButtonGroup::idClicked, this, [this](int i) {
            m_highRes = i == 1;
            refreshCprViews();
        });
        tb->addWidget(Horos3DChrome::labeledItem(tb, resolution, QStringLiteral("Resolution")));

        auto *pathAssistant = new QWidget(tb);
        pathAssistant->setFixedWidth(84);
        auto *pathLayout = new QHBoxLayout(pathAssistant);
        pathLayout->setContentsMargins(0, 0, 0, 0);
        pathLayout->setSpacing(2);
        auto *pathButton = Horos3DChrome::toolButton(pathAssistant, QStringLiteral(":/icons/PathAssistant.png"), QStringLiteral("Automatically finds a path between two points"), false);
        pathButton->setFixedSize(28, 32);
        connect(pathButton, &QToolButton::clicked, this, [this]() { resumeCprCreation(); });
        auto *pathSide = new QWidget(pathAssistant);
        auto *pathSideLayout = new QVBoxLayout(pathSide);
        pathSideLayout->setContentsMargins(0, 0, 0, 0);
        pathSideLayout->setSpacing(0);
        auto *pathCaption = new QLabel(QStringLiteral("simplification"), pathSide);
        pathCaption->setAlignment(Qt::AlignCenter);
        pathCaption->setStyleSheet(QStringLiteral("font-size:9px;"));
        pathCaption->setFixedHeight(12);
        pathSide->setFixedWidth(52);
        auto *pathSlider = new QSlider(Qt::Horizontal, pathSide);
        pathSlider->setRange(0, 100);
        pathSlider->setValue(100);
        pathSlider->setFixedWidth(52);
        pathSideLayout->addWidget(pathCaption);
        pathSideLayout->addWidget(pathSlider);
        pathLayout->addWidget(pathButton);
        pathLayout->addWidget(pathSide);
        tb->addWidget(Horos3DChrome::labeledItem(tb, pathAssistant, QStringLiteral("Path Assistant")));

        auto *pathMode = radioPair(tb, QStringLiteral("Creation Mode"), QStringLiteral("Editing Mode"), 96);
        connect(pathMode->findChild<QButtonGroup *>(), &QButtonGroup::idClicked, this, [this](int i) {
            if (i == 0)
                resumeCprCreation();
            else
                stopCprCreation();
        });
        tb->addWidget(Horos3DChrome::labeledItem(tb, pathMode, QStringLiteral("Path Mode")));
        auto *deleteNode = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Trash.png")), QStringLiteral("Delete Node"));
        deleteNode->setToolTip(QStringLiteral("Delete the last curved-path node"));
        connect(deleteNode, &QAction::triggered, this, [this]() {
            if (m_cprPath.isEmpty())
                return;
            m_cprPath.removeLast();
            updateOverlays();
            refreshCprViews();
        });
    }

    auto *slabView = new QWidget;
    const bool orthogonalSlab = m_mode == Mode::Orthogonal;
    slabView->setFixedSize(orthogonalSlab ? 232 : 177, 40);
    auto *slabLayout = new QVBoxLayout(slabView);
    slabLayout->setContentsMargins(0, 0, 0, 0);
    slabLayout->setSpacing(2);

    auto *slabModeRow = new QWidget(slabView);
    auto *slabModeRowLayout = new QHBoxLayout(slabModeRow);
    slabModeRowLayout->setContentsMargins(orthogonalSlab ? 1 : 8, 0, orthogonalSlab ? 4 : 1, 0);
    slabModeRowLayout->setSpacing(orthogonalSlab ? 4 : 0);
    QCheckBox *slabActive = nullptr;
    if (orthogonalSlab) {
        slabActive = new QCheckBox(QStringLiteral("Mode:"), slabModeRow);
        slabActive->setStyleSheet(QStringLiteral("font-size:10px;"));
        slabActive->setFixedWidth(54);
        slabModeRowLayout->addWidget(slabActive);
    } else {
        auto *modeLabel = new QLabel(QStringLiteral("Mode:"), slabModeRow);
        modeLabel->setFixedWidth(36);
        modeLabel->setStyleSheet(QStringLiteral("font-size:10px;"));
        slabModeRowLayout->addWidget(modeLabel);
    }
    auto *slabMode = orthogonalSlab
        ? Horos3DChrome::popup(slabModeRow, {QStringLiteral("Mean"), QStringLiteral("MIP - Max Intensity Projection"), QStringLiteral("MinIP - Min Intensity Projection")})
        : Horos3DChrome::popup(slabModeRow, {QStringLiteral("MIP - Max Intensity Projection"), QStringLiteral("minIP - Min Intensity Projection"), QStringLiteral("Mean"), QStringLiteral("Volume Rendering")});
    slabMode->setMaximumWidth(orthogonalSlab ? 170 : 132);
    slabMode->setFixedSize(orthogonalSlab ? 166 : 132, 17);
    if (orthogonalSlab)
        slabMode->setCurrentIndex(1);
    slabModeRowLayout->addWidget(slabMode);

    auto *slabRow = new QWidget(slabView);
    auto *slabRowLayout = new QHBoxLayout(slabRow);
    slabRowLayout->setContentsMargins(orthogonalSlab ? 1 : 4, 0, orthogonalSlab ? 5 : 2, 0);
    slabRowLayout->setSpacing(4);
    auto *slabMm = new QLineEdit(QString::number(m_defaultSlabSamples), slabRow);
    slabMm->setAlignment(Qt::AlignCenter);
    slabMm->setFixedSize(orthogonalSlab ? 30 : 47, 17);
    slabMm->setStyleSheet(QStringLiteral("font-size:10px;padding:0px;"));
    auto *slabSlider = new QSlider(Qt::Horizontal, slabRow);
    slabSlider->setRange(0, 50);
    slabSlider->setValue(m_defaultSlabSamples);
    slabSlider->setFixedWidth(orthogonalSlab ? 190 : 114);
    m_slabModeCombo = slabMode;
    m_slabActiveCheck = slabActive;
    m_slabSlider = slabSlider;
    m_slabEdit = slabMm;
    slabRowLayout->addWidget(slabMm);
    slabRowLayout->addWidget(slabSlider);
    slabLayout->addWidget(slabModeRow);
    slabLayout->addWidget(slabRow);
    auto applySlab = [this, slabMode, slabSlider, slabActive, orthogonalSlab]() {
        if (slabActive && !slabActive->isChecked()) {
            setSlabMode(0, 0);
            return;
        }
        const int index = slabMode->currentIndex();
        int mode = index + 1;
        if (orthogonalSlab)
            mode = index == 0 ? 3 : index == 1 ? 1 : 2;
        else if (index == 3)
            mode = 1;
        setSlabMode(mode, slabSlider->value());
    };
    connect(slabMode, &QComboBox::currentIndexChanged, this, applySlab);
    connect(slabSlider, &QSlider::valueChanged, this, [slabMm, applySlab](int v) { slabMm->setText(QString::number(v)); applySlab(); });
    connect(slabMm, &QLineEdit::editingFinished, this, [slabMm, slabSlider]() {
        bool ok = false;
        const int v = slabMm->text().toInt(&ok);
        if (ok)
            slabSlider->setValue(std::clamp(v, slabSlider->minimum(), slabSlider->maximum()));
        else
            slabMm->setText(QString::number(slabSlider->value()));
    });
    if (slabActive) {
        slabSlider->setEnabled(false);
        connect(slabActive, &QCheckBox::toggled, this, [slabSlider, applySlab](bool on) {
            slabSlider->setEnabled(on);
            applySlab();
        });
        m_projection = Projection::Off;
    }
    if (m_mode == Mode::Curved) {
        slabView->setFixedSize(118, 40);
        slabMode->setMinimumWidth(112);
        slabMode->setFixedSize(112, 17);
        slabSlider->setFixedWidth(70);
    }
    if (m_mode != Mode::Curved)
        tb->addWidget(Horos3DChrome::labeledItem(tb, slabView, QStringLiteral("Thick Slab")));

    if (m_mode == Mode::Volume) {
        auto *shade = new QWidget;
        shade->setFixedSize(169, 35);
        auto *shadeLayout = new QHBoxLayout(shade);
        shadeLayout->setContentsMargins(0, 0, 0, 0);
        shadeLayout->setSpacing(8);
        auto *shadeButtons = new QWidget(shade);
        shadeButtons->setFixedWidth(65);
        auto *shadeButtonsLayout = new QVBoxLayout(shadeButtons);
        shadeButtonsLayout->setContentsMargins(0, 0, 0, 0);
        shadeButtonsLayout->setSpacing(0);
        auto *shadeEdit = new QPushButton(QStringLiteral("Edit"), shadeButtons);
        shadeEdit->setFixedSize(45, 18);
        auto *shadeCheck = new QCheckBox(QStringLiteral("Shading"), shadeButtons);
        shadeCheck->setStyleSheet(QStringLiteral("font-size:10px;"));
        shadeCheck->setFixedHeight(17);
        shadeButtonsLayout->addWidget(shadeEdit, 0, Qt::AlignLeft);
        shadeButtonsLayout->addWidget(shadeCheck, 0, Qt::AlignLeft);
        auto *shadeValues = new QLabel(shade);
        shadeValues->setFixedWidth(82);
        shadeValues->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        shadeValues->setStyleSheet(QStringLiteral("font-size:9px;"));
        auto updateShadeValues = [this, shadeValues]() {
            shadeValues->setText(QStringLiteral("Ambient: %1\nDiffuse: %2\nSpecular: %3, %4")
                .arg(m_shadeAmbient, 0, 'f', 2).arg(m_shadeDiffuse, 0, 'f', 2)
                .arg(m_shadeSpecular, 0, 'f', 2).arg(m_shadeSpecularPower, 0, 'f', 1));
        };
        updateShadeValues();
        shadeLayout->addWidget(shadeButtons);
        shadeLayout->addWidget(shadeValues);
        connect(shadeCheck, &QCheckBox::toggled, this, [this](bool on) { m_shadingEnabled = on; });
        connect(shadeEdit, &QPushButton::clicked, this, [this, updateShadeValues]() {
            auto *panel = new QWidget(this, Qt::Window | Qt::Tool);
            panel->setWindowTitle(QStringLiteral("Shading"));
            panel->setAttribute(Qt::WA_DeleteOnClose);
            panel->setFixedSize(320, 170);
            auto *layout = new QGridLayout(panel);
            layout->setContentsMargins(12, 10, 12, 10);
            layout->setHorizontalSpacing(8);
            const struct { const char *name; double *value; double scale; int maximum; } rows[] = {
                {"Ambient", &m_shadeAmbient, 0.01, 100},
                {"Diffuse", &m_shadeDiffuse, 0.01, 100},
                {"Specular", &m_shadeSpecular, 0.01, 400},
                {"Specular Power", &m_shadeSpecularPower, 0.1, 500},
            };
            for (int i = 0; i < 4; ++i) {
                auto *label = new QLabel(QString::fromLatin1(rows[i].name), panel);
                auto *slider = new QSlider(Qt::Horizontal, panel);
                slider->setRange(0, rows[i].maximum);
                slider->setValue(int(std::lround(*rows[i].value / rows[i].scale)));
                layout->addWidget(label, i, 0);
                layout->addWidget(slider, i, 1);
                connect(slider, &QSlider::valueChanged, panel, [this, value = rows[i].value, scale = rows[i].scale, updateShadeValues](int v) {
                    *value = v * scale;
                    updateShadeValues();
                });
            }
            panel->show();
        });
        tb->addWidget(Horos3DChrome::labeledItem(tb, shade, QStringLiteral("Shading")));
    }
    if (m_mode == Mode::Orthogonal) {
        auto *movie = new QWidget;
        movie->setFixedSize(176, 35);
        auto *movieLayout = new QGridLayout(movie);
        movieLayout->setContentsMargins(4, 3, 2, 1);
        movieLayout->setHorizontalSpacing(2);
        movieLayout->setVerticalSpacing(1);
        auto *posLabel = new QLabel(QStringLiteral("Pos:"), movie);
        posLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        posLabel->setFixedSize(22, 12);
        posLabel->setStyleSheet(QStringLiteral("font-size:10px;"));
        auto *posSlider = new QSlider(Qt::Horizontal, movie);
        posSlider->setRange(0, std::max(0, m_volume.depth - 1));
        m_cineIndex=(m_volume.depth - 1) / 2;
        posSlider->setValue(m_cineIndex);
        posSlider->setFixedSize(95, 12);
        auto *playButton = new QPushButton(QStringLiteral("Play"), movie);
        playButton->setFixedSize(37, 18);
        auto *rateLabel = new QLabel(QStringLiteral("Rate:"), movie);
        rateLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        rateLabel->setFixedSize(26, 12);
        rateLabel->setStyleSheet(QStringLiteral("font-size:10px;"));
        auto *rateSlider = new QSlider(Qt::Horizontal, movie);
        rateSlider->setRange(1, 60);
        rateSlider->setValue(10);
        rateSlider->setFixedSize(95, 12);
        auto *rateText = new QLabel(movie);
        rateText->setFixedSize(43, 12);
        rateText->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        rateText->setStyleSheet(QStringLiteral("font-size:10px;"));
        movieLayout->addWidget(posLabel, 0, 0);
        movieLayout->addWidget(posSlider, 0, 1);
        movieLayout->addWidget(playButton, 0, 2, 2, 1, Qt::AlignVCenter);
        movieLayout->addWidget(rateLabel, 1, 0);
        movieLayout->addWidget(rateSlider, 1, 1);
        movieLayout->addWidget(rateText, 1, 2, Qt::AlignRight);
        m_cinePosSlider = posSlider;
        auto updateRate = [this, rateText](int fps) {
            m_cineFps = fps;
            rateText->setText(QStringLiteral("%1 im/s").arg(fps));
            if (m_cineTimer)
                m_cineTimer->setInterval(1000 / fps);
        };
        updateRate(10);
        connect(rateSlider, &QSlider::valueChanged, this, updateRate);
        connect(posSlider, &QSlider::valueChanged, this, [this](int v) {
            m_cineIndex = v;
            setNormalPosition(MprSliceView::Plane::Axial, v);
        });
        connect(playButton, &QPushButton::clicked, this, [this, playButton]() {
            if (!m_cineTimer)
                return;
            if (m_cineTimer->isActive()) {
                m_cineTimer->stop();
                playButton->setText(QStringLiteral("Play"));
            } else {
                m_cineTimer->start();
                playButton->setText(QStringLiteral("Stop"));
            }
        });
        tb->addWidget(Horos3DChrome::labeledItem(tb, movie, QStringLiteral("4D Player")));
        auto *exportAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Export.png")), QStringLiteral("DICOM File"));
        connect(exportAction, &QAction::triggered, this, &MprWindow::exportDicom);
        auto *spacer = new QWidget(tb);
        spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        tb->addWidget(spacer);
        auto *movieAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/QTExport.png")), QStringLiteral("Movie Export"));
        connect(movieAction, &QAction::triggered, this, &MprWindow::exportMovie);
        auto *emailAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Mail.png")), QStringLiteral("Email"));
        connect(emailAction, &QAction::triggered, this, &MprWindow::emailComposite);
    } else {
        auto *views = new QWidget;
        auto *viewsLayout = new QHBoxLayout(views);
        viewsLayout->setContentsMargins(0, 0, 0, 0);
        viewsLayout->setSpacing(0);
        const char *viewIcons[] = {":/icons/2DMPRnormalPosition.png", ":/icons/2DMPRhorizontalPosition.png", ":/icons/2DMPRverticalPosition.png"};
        auto *viewGroup = new QButtonGroup(views);
        for (int i = 0; i < 3; ++i) {
            auto *button = Horos3DChrome::toolButton(views, QString::fromLatin1(viewIcons[i]), QStringLiteral("Views"));
            if (m_mode == Mode::Curved) {
                button->setFixedSize(26, 30);
                button->setIconSize(QSize(22, 22));
            }
            button->setChecked(i == 1);
            viewGroup->addButton(button, i);
            viewsLayout->addWidget(button);
            connect(button, &QToolButton::clicked, this, [this, i]() { setViewsPosition(i); });
        }
        if (m_mode == Mode::Curved) {
            tb->addWidget(Horos3DChrome::labeledItem(tb, views, QStringLiteral("Views")));
            tb->addWidget(Horos3DChrome::labeledItem(tb, slabView, QStringLiteral("Thick Slab")));
        }
        auto *spacer = new QWidget(tb);
        spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        tb->addWidget(spacer);
        if (m_mode != Mode::Curved)
            tb->addWidget(Horos3DChrome::labeledItem(tb, views, QStringLiteral("Views")));
        auto *resetAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Reset.png")), QStringLiteral("Reset"));
        connect(resetAction, &QAction::triggered, this, &MprWindow::resetMpr);
        auto *exportAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Export.png")), QStringLiteral("DICOM"));
        connect(exportAction, &QAction::triggered, this, &MprWindow::exportDicom);
        if (m_mode == Mode::Curved) {
            auto *curvedPathAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/curvedPath.png")), QStringLiteral("Curved Path"));
            connect(curvedPathAction, &QAction::triggered, this, [this]() {
                if (m_cprPath.isEmpty())
                    return;
                const QString fn = QFileDialog::getSaveFileName(this, QStringLiteral("Save Curved Path"), QStringLiteral("path.curvedpath"), QStringLiteral("Curved Path (*.curvedpath *.txt)"));
                if (fn.isEmpty())
                    return;
                QFile file(fn);
                if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    QMessageBox::warning(this, QStringLiteral("Curved Path"), QStringLiteral("Could not save %1").arg(fn));
                    return;
                }
                QTextStream out(&file);
                out << "# Radiova curved path (mm)\n";
                for (const QVector3D &p : m_cprPath)
                    out << p.x() << ' ' << p.y() << ' ' << p.z() << '\n';
            });
        } else {
            auto *best = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/BestRendering.png")), QStringLiteral("Best"));
            connect(best, &QAction::triggered, this, [this]() { m_interacting = false; m_dirtyMask = 0x7; updatePlanes(); });
            auto *movieAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/QTExport.png")), QStringLiteral("Movie Export"));
            connect(movieAction, &QAction::triggered, this, &MprWindow::exportMovie);
        }
        m_axisAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/MPRAxisShow.png")), QStringLiteral("Axis"));
        if (m_mode == Mode::Curved) {
            auto *cprAxis = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/MPRAxisShow.png")), QStringLiteral("CPR Axis"));
            cprAxis->setCheckable(true);
            cprAxis->setChecked(true);
            connect(cprAxis, &QAction::toggled, this, [this](bool on) {
                if (auto *cpr = static_cast<CprResultWindow *>(m_cprView))
                    cpr->setCrosshairsVisible(on);
            });
        }
        m_axisAction->setCheckable(true);
        m_axisAction->setChecked(true);
        connect(m_axisAction, &QAction::toggled, this, [this](bool on) {
            setCrosshairsVisible(on);
            m_axisAction->setIcon(Horos3DChrome::icon(on ? QStringLiteral(":/icons/MPRAxisShow.png") : QStringLiteral(":/icons/MPRAxisHide.png")));
        });
        auto *mouseAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/MPRMousePositionHide.png")), QStringLiteral("Mouse Position"));
        mouseAction->setCheckable(true);
        connect(mouseAction, &QAction::toggled, this, [this, mouseAction](bool on) {
            m_mousePosition = on;
            mouseAction->setIcon(Horos3DChrome::icon(on ? QStringLiteral(":/icons/MPRMousePositionShow.png") : QStringLiteral(":/icons/MPRMousePositionHide.png")));
            if (!on)
                for (MprSliceView *view : sliceViews())
                    if (view)
                        view->setMouseMarker(false, QPointF());
        });
        auto *syncZoomAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Propagate.png")), QStringLiteral("Sync Zoom"));
        syncZoomAction->setCheckable(true);
        connect(syncZoomAction, &QAction::toggled, this, [this, syncZoomAction](bool on) {
            m_syncZoom = on;
            syncZoomAction->setIcon(Horos3DChrome::icon(on ? QStringLiteral(":/icons/PropagateOn.png") : QStringLiteral(":/icons/Propagate.png")));
            if (on && m_axial) {
                const double zoom = m_axial->zoom();
                for (MprSliceView *view : sliceViews())
                    if (view)
                        view->setZoom(zoom);
            }
        });
    }
    m_cineTimer=new QTimer(this);m_cineTimer->setInterval(1000/std::max(1,m_cineFps));
    connect(m_cineTimer,&QTimer::timeout,this,[this]{
        if(m_volume.depth<=0)return;
        m_cineIndex=(m_cineIndex+1)%m_volume.depth;
        if(m_cinePosSlider){QSignalBlocker blocker(m_cinePosSlider);m_cinePosSlider->setValue(m_cineIndex);}
        setNormalPosition(MprSliceView::Plane::Axial,m_cineIndex);
    });
    auto*esc=new QAction(this);esc->setShortcut(QKeySequence(Qt::Key_Escape));esc->setShortcutContext(Qt::WindowShortcut);addAction(esc);
    connect(esc,&QAction::triggered,this,[this]{
        if(m_cprAction&&m_cprAction->isChecked()){
            if(m_cprCreating)stopCprCreation();
            else clearCprPath();
        }
        else if(m_pointAction&&m_pointAction->isChecked()){m_pointAction->setChecked(false);}
        else if(m_measureAction&&m_measureAction->isChecked()){for(MprSliceView*v:{m_axial,m_coronal,m_sagittal})if(v)v->clearMeasurement();}
    });
    auto*enter=new QAction(this);enter->setShortcuts({QKeySequence(Qt::Key_Return),QKeySequence(Qt::Key_Enter)});enter->setShortcutContext(Qt::WindowShortcut);addAction(enter);
    connect(enter,&QAction::triggered,this,[this]{if(m_cprAction&&m_cprAction->isChecked())stopCprCreation();});
    auto*space=new QAction(this);space->setShortcut(QKeySequence(Qt::Key_Space));space->setShortcutContext(Qt::WindowShortcut);addAction(space);
    connect(space,&QAction::triggered,this,[this]{if(m_axisAction)m_axisAction->trigger();});
    m_axial=new MprSliceView(MprSliceView::Plane::Axial);m_coronal=new MprSliceView(MprSliceView::Plane::Coronal);m_sagittal=new MprSliceView(MprSliceView::Plane::Sagittal);
    m_axialSlider=new QSlider(Qt::Horizontal);m_coronalSlider=new QSlider(Qt::Horizontal);m_sagittalSlider=new QSlider(Qt::Horizontal);
    m_axialSlider->setRange(0,m_volume.depth-1);m_coronalSlider->setRange(0,m_volume.height-1);m_sagittalSlider->setRange(0,m_volume.width-1);
    // Thin per-pane slab-thickness slider under each slice slider (samples
    // along the plane normal; the Slab combo picks the projection mode).
    auto attach=[this](MprSliceView*v,QSlider*s,QSlider*t){
        t->setRange(0,50);t->setValue(m_defaultSlabSamples);t->setFixedHeight(14);t->setToolTip(QStringLiteral("Slab thickness (samples along normal)"));
        auto*w=new QWidget;auto*l=new QVBoxLayout(w);l->setContentsMargins(0,0,0,0);l->setSpacing(0);l->addWidget(v,1);l->addWidget(s);l->addWidget(t);return w;};
    auto*axialSlab=new QSlider(Qt::Horizontal),*coronalSlab=new QSlider(Qt::Horizontal),*sagittalSlab=new QSlider(Qt::Horizontal);
    m_paneSlabSliders[0]=axialSlab;m_paneSlabSliders[1]=coronalSlab;m_paneSlabSliders[2]=sagittalSlab;
    m_axialPane=attach(m_axial,m_axialSlider,axialSlab);
    m_coronalPane=attach(m_coronal,m_coronalSlider,coronalSlab);
    m_sagittalPane=attach(m_sagittal,m_sagittalSlider,sagittalSlab);
    QWidget *axialPane=m_axialPane;
    QWidget *coronalPane=m_coronalPane;
    QWidget *sagittalPane=m_sagittalPane;
    if(m_mode==Mode::Orthogonal){
        // As in Horos: side by side, stacked only on a portrait screen.
        const bool portrait=screen()->size().height()>screen()->size().width();
        auto*split=new QSplitter(portrait?Qt::Vertical:Qt::Horizontal,this);
        split->addWidget(axialPane);split->addWidget(coronalPane);split->addWidget(sagittalPane);
        split->setSizes({1000,1000,1000});
        setCentralWidget(split);
    }else if(m_mode==Mode::Volume){
        auto*split=new QSplitter(Qt::Horizontal,this);auto*left=new QSplitter(Qt::Vertical,split);
        left->addWidget(coronalPane);left->addWidget(sagittalPane);split->addWidget(left);split->addWidget(axialPane);
        split->setStretchFactor(0,1);split->setStretchFactor(1,1);setCentralWidget(split);
    }else{
        auto*split=new QSplitter(Qt::Horizontal,this);auto*left=new QSplitter(Qt::Vertical,split);auto*right=new QSplitter(Qt::Vertical,split);
        left->addWidget(coronalPane);left->addWidget(axialPane);
        m_cprView=new CprResultWindow(QImage(),right,false);
        right->addWidget(m_cprView);right->addWidget(sagittalPane);
        split->addWidget(left);split->addWidget(right);split->setStretchFactor(0,1);split->setStretchFactor(1,1);setCentralWidget(split);
    }
    if (auto *capture = findChild<ScreenCaptureSession *>())
        capture->watch(centralWidget());
    connect(m_axialSlider,&QSlider::valueChanged,this,[this](int v){setNormalPosition(MprSliceView::Plane::Axial,v);});
    connect(m_coronalSlider,&QSlider::valueChanged,this,[this](int v){setNormalPosition(MprSliceView::Plane::Coronal,v);});
    connect(m_sagittalSlider,&QSlider::valueChanged,this,[this](int v){setNormalPosition(MprSliceView::Plane::Sagittal,v);});
    connect(axialSlab,&QSlider::valueChanged,this,[this](int v){m_slabThickness[0]=v;m_dirtyMask|=1;updatePlanes();});
    connect(coronalSlab,&QSlider::valueChanged,this,[this](int v){m_slabThickness[1]=v;m_dirtyMask|=2;updatePlanes();});
    connect(sagittalSlab,&QSlider::valueChanged,this,[this](int v){m_slabThickness[2]=v;m_dirtyMask|=4;updatePlanes();});
    for(MprSliceView*v:{m_axial,m_coronal,m_sagittal}){
        connect(v,&MprSliceView::crosshairMoved,this,[this,v](double u,double vv){moveCrosshair(v->plane(),u,vv);});
        connect(v,&MprSliceView::planeRotated,this,[this,v](double d){rotatePlane(v->plane(),d);});
        connect(v,&MprSliceView::interactionStateChanged,this,[this](bool active){fprintf(stderr,"[interact] %d\n",int(active));m_interacting=active;m_dirtyMask=0x7;updatePlanes();});
        // WL/WW drag: re-window the cached raw planes — zero resampling.
        connect(v,&MprSliceView::windowDelta,this,[this](int dx,int dy){m_ww=std::max(1.0,m_ww+dx*m_ww*0.01);m_wl-=dy*m_ww*0.005;rewindowPlane(MprSliceView::Plane::Axial);rewindowPlane(MprSliceView::Plane::Coronal);rewindowPlane(MprSliceView::Plane::Sagittal);updatePlanes();});
        connect(v,&MprSliceView::sliceDelta,this,[this,v](int d){moveAlongNormal(v->plane(),d);});
        connect(v,&MprSliceView::toolClicked,this,[this,v](double u,double vv){
            if(m_pointAction&&m_pointAction->isChecked())placeFiducial(v->plane(),u,vv);
            else if(m_cprAction&&m_cprAction->isChecked())addCprPoint(v->plane(),u,vv);
        });
        connect(v,&MprSliceView::pathFinished,this,[this,v](double u,double vv){
            if(!m_cprAction||!m_cprAction->isChecked())return;
            if(m_cprCreating)stopCprCreation();
            else if(cprNodeNear(v->plane(),u,vv))resumeCprCreation();
        });
        connect(v,&MprSliceView::zoomChanged,this,[this,v]{
            if(!m_syncZoom)return;
            const double zoom=v->zoom();
            for(MprSliceView *other:sliceViews())if(other&&other!=v)other->setZoom(zoom);
        });
        connect(v,&MprSliceView::mousePositionMoved,this,[this,v](double u,double vv){updateMousePosition(v->plane(),u,vv);});
    }
    armTool(m_mode==Mode::Orthogonal?MprSliceView::Tool::Navigate:MprSliceView::Tool::Wl);
    updatePlanes();
}

QVector<MprSliceView *> MprWindow::sliceViews() const
{
    return {m_axial, m_coronal, m_sagittal};
}

void MprWindow::armTool(MprSliceView::Tool tool)
{
    auto setChecked = [](QAction *action, bool on) {
        if (!action)
            return;
        action->setChecked(on);
    };
    setChecked(m_wlAction, tool == MprSliceView::Tool::Wl);
    setChecked(m_moveAction, tool == MprSliceView::Tool::Move);
    setChecked(m_zoomAction, tool == MprSliceView::Tool::Zoom);
    setChecked(m_scrollAction, tool == MprSliceView::Tool::Scroll);
    setChecked(m_pointAction, tool == MprSliceView::Tool::Point);
    setChecked(m_cprAction, tool == MprSliceView::Tool::Cpr);
    setChecked(m_crossAction, tool == MprSliceView::Tool::Navigate);
    setChecked(m_measureAction, tool == MprSliceView::Tool::Measure);
    if (tool != MprSliceView::Tool::Point) {
        m_fiducialSet = false;
        updateOverlays();
    }
    if (tool != MprSliceView::Tool::Cpr) {
        m_cprPath.clear();
        m_cprCreating = true;
        updateOverlays();
        refreshCprViews();
    } else {
        m_cprCreating = true;
    }
    for (MprSliceView *view : sliceViews()) {
        if (!view)
            continue;
        view->setTool(tool);
    }
}

void MprWindow::setViewRotation(double degrees)
{
    for (MprSliceView *view : sliceViews())
        if (view)
            view->setViewRotation(degrees);
}

void MprWindow::rotateViewBy(double degrees)
{
    for (MprSliceView *view : sliceViews())
        if (view)
            view->rotateViewBy(degrees);
}

void MprWindow::resetMpr()
{
    m_centerMm = volumeCenter();
    resetBases();
    m_obliqueDegrees = 0;
    m_wl = m_reader.defaultWindowCenter();
    m_ww = m_reader.defaultWindowWidth();
    m_projection = m_slabActiveCheck ? Projection::Off : Projection::Mip;
    m_interacting = false;
    m_lod = 1;
    for (int i = 0; i < 3; ++i)
        m_slabThickness[i] = m_defaultSlabSamples;
    if (m_lodSlider) {
        QSignalBlocker blocker(m_lodSlider);
        m_lodSlider->setValue(1);
    }
    if (m_slabModeCombo) {
        QSignalBlocker blocker(m_slabModeCombo);
        m_slabModeCombo->setCurrentIndex(m_slabActiveCheck ? 1 : 0);
    }
    if (m_slabActiveCheck) {
        QSignalBlocker blocker(m_slabActiveCheck);
        m_slabActiveCheck->setChecked(false);
    }
    if (m_slabSlider) {
        QSignalBlocker blocker(m_slabSlider);
        m_slabSlider->setValue(m_defaultSlabSamples);
        m_slabSlider->setEnabled(!m_slabActiveCheck);
    }
    if (m_slabEdit)
        m_slabEdit->setText(QString::number(m_defaultSlabSamples));
    for (QSlider *slider : m_paneSlabSliders) {
        if (!slider)
            continue;
        QSignalBlocker blocker(slider);
        slider->setValue(m_defaultSlabSamples);
    }
    for (MprSliceView *view : sliceViews())
        if (view)
            view->resetView();
    m_dirtyMask = 0x7;
    updatePlanes();
}

void MprWindow::setCrosshairsVisible(bool visible)
{
    m_crosshairs = visible;
    updatePlanes();
}

void MprWindow::setClutIndex(int index)
{
    m_clutIndex = std::clamp(index, 0, 4);
    m_dirtyMask = 0x7;
    updatePlanes();
}

void MprWindow::setSlabMode(int mode, int thickness)
{
    m_projection = mode <= 0 ? Projection::Off : mode == 1 ? Projection::Mip : mode == 2 ? Projection::MinIp : Projection::Mean;
    for (int i = 0; i < 3; ++i)
        m_slabThickness[i] = std::max(0, thickness);
    m_dirtyMask = 0x7;
    updatePlanes();
}

void MprWindow::setViewsPosition(int position)
{
    if (!m_axialPane || !m_coronalPane || !m_sagittalPane || m_mode == Mode::Orthogonal)
        return;
    m_axialPane->setParent(nullptr);
    m_coronalPane->setParent(nullptr);
    m_sagittalPane->setParent(nullptr);
    if (m_cprView)
        m_cprView->setParent(nullptr);
    if (QWidget *old = takeCentralWidget())
        old->deleteLater();

    if (position == 2) {
        auto *split = new QSplitter(Qt::Vertical, this);
        split->addWidget(m_coronalPane);
        split->addWidget(m_sagittalPane);
        split->addWidget(m_axialPane);
        if (m_cprView)
            split->addWidget(m_cprView);
        setCentralWidget(split);
    } else if (position == 0) {
        auto *split = new QSplitter(Qt::Horizontal, this);
        split->addWidget(m_axialPane);
        auto *right = new QSplitter(Qt::Vertical, split);
        right->addWidget(m_coronalPane);
        right->addWidget(m_sagittalPane);
        if (m_cprView)
            right->addWidget(m_cprView);
        split->addWidget(right);
        setCentralWidget(split);
    } else {
        auto *split = new QSplitter(Qt::Horizontal, this);
        auto *left = new QSplitter(Qt::Vertical, split);
        left->addWidget(m_coronalPane);
        left->addWidget(m_sagittalPane);
        split->addWidget(left);
        split->addWidget(m_axialPane);
        if (m_cprView) {
            auto *right = new QSplitter(Qt::Vertical, split);
            right->addWidget(m_cprView);
            split->addWidget(right);
        }
        setCentralWidget(split);
    }
}

