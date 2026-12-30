#include "EndoscopyWindow.h"
#include "Horos3DChrome.h"
#include "ScreenCapture.h"
#include "Viewport3DTools.h"
#include "HorosVrCluts.h"
#include "MprWindow.h"
#include "ViewerOverlay.h"

#include <QCoreApplication>
#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QMenuBar>
#include <QPainter>
#include <QPixmap>
#include <QPointF>
#include <QSplitter>
#include <QToolButton>
#include <QMessageBox>
#include <QMouseEvent>
#include <QProgressDialog>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSlider>
#include <QTimer>
#include <QToolBar>
#include <QMetaObject>
#include <QVBoxLayout>

#include <QVTKOpenGLStereoWidget.h>
#include <vtkCamera.h>
#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkInteractorStyleTrackballCamera.h>
#include <vtkNew.h>
#include <vtkProperty.h>
#include <vtkRenderWindow.h>
#include <vtkRenderWindowInteractor.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

static DicomImageReader::VolumeData downsampleXYZ(const DicomImageReader::VolumeData &in, int factorXY, int factorZ)
{
    factorXY=std::max(1,factorXY);factorZ=std::max(1,factorZ);
    if(factorXY==1&&factorZ==1)return in;
    DicomImageReader::VolumeData out;
    out.width=in.width/factorXY;out.height=in.height/factorXY;out.depth=in.depth/factorZ;
    out.spacingX=in.spacingX*factorXY;out.spacingY=in.spacingY*factorXY;out.spacingZ=in.spacingZ*factorZ;
    if(out.width<=0||out.height<=0||out.depth<=0)return DicomImageReader::VolumeData();
    out.voxels.resize(size_t(out.width)*out.height*out.depth);
    const int count=factorXY*factorXY*factorZ;
    for(int z=0;z<out.depth;++z)for(int y=0;y<out.height;++y)for(int x=0;x<out.width;++x){
        int sum=0;
        for(int dz=0;dz<factorZ;++dz)for(int dy=0;dy<factorXY;++dy)for(int dx=0;dx<factorXY;++dx){
            const size_t srcZ=size_t(z)*factorZ+dz,srcY=size_t(y)*factorXY+dy,srcX=size_t(x)*factorXY+dx;
            sum+=in.voxels[(srcZ*in.height+srcY)*in.width+srcX];
        }
        out.voxels[(size_t(z)*out.height+y)*out.width+x]=int16_t(std::lround(double(sum)/count));
    }
    return out;
}

namespace {
constexpr int kEndoMprFast = 192;
constexpr int kEndoMprFinal = 384;

struct EndoPlaneBasis { QVector3D u, v, normal; };

EndoPlaneBasis endoPlaneBasis(MprSliceView::Plane plane)
{
    switch (plane) {
    case MprSliceView::Plane::Axial:
        return {QVector3D(1,0,0), QVector3D(0,1,0), QVector3D(0,0,1)};
    case MprSliceView::Plane::Coronal:
        return {QVector3D(1,0,0), QVector3D(0,0,-1), QVector3D(0,-1,0)};
    case MprSliceView::Plane::Sagittal:
        return {QVector3D(0,1,0), QVector3D(0,0,-1), QVector3D(1,0,0)};
    }
    return {QVector3D(1,0,0), QVector3D(0,1,0), QVector3D(0,0,1)};
}

QVector3D endoVolumeCenter(const DicomImageReader::VolumeData &vol)
{
    return QVector3D(float(vol.width * vol.spacingX * 0.5),
                     float(vol.height * vol.spacingY * 0.5),
                     float(vol.depth * vol.spacingZ * 0.5));
}

void endoPlaneFov(const DicomImageReader::VolumeData &vol, const EndoPlaneBasis &f, double &fovU, double &fovV)
{
    const QVector3D half(float(vol.width * vol.spacingX * 0.5),
                         float(vol.height * vol.spacingY * 0.5),
                         float(vol.depth * vol.spacingZ * 0.5));
    double maxU = 0.0, maxV = 0.0;
    for (int ix = -1; ix <= 1; ix += 2)
        for (int iy = -1; iy <= 1; iy += 2)
            for (int iz = -1; iz <= 1; iz += 2) {
                const QVector3D corner(ix * half.x(), iy * half.y(), iz * half.z());
                maxU = std::max(maxU, double(std::abs(QVector3D::dotProduct(corner, f.u))));
                maxV = std::max(maxV, double(std::abs(QVector3D::dotProduct(corner, f.v))));
            }
    fovU = std::max(2.0, 2.0 * maxU * 1.03);
    fovV = std::max(2.0, 2.0 * maxV * 1.03);
}

QVector3D endoPlaneOrigin(const DicomImageReader::VolumeData &vol, const EndoPlaneBasis &f, const QVector3D &center)
{
    const QVector3D vc = endoVolumeCenter(vol);
    const QVector3D delta = vc - center;
    return center + f.u * QVector3D::dotProduct(delta, f.u) + f.v * QVector3D::dotProduct(delta, f.v);
}

QPointF endoImagePixelForMm(const DicomImageReader::VolumeData &vol, MprSliceView::Plane plane,
                            const QVector3D &center, const QVector3D &mm, int outSize,
                            double fovU, double fovV)
{
    const EndoPlaneBasis f = endoPlaneBasis(plane);
    const double stepU = fovU / outSize, stepV = fovV / outSize;
    const QVector3D origin = endoPlaneOrigin(vol, f, center);
    const double cu = outSize / 2.0 + QVector3D::dotProduct(mm - origin, f.u) / stepU;
    const double cv = outSize / 2.0 + QVector3D::dotProduct(mm - origin, f.v) / stepV;
    return QPointF(cu, cv);
}

QVector3D endoMmForImagePixel(const DicomImageReader::VolumeData &vol, MprSliceView::Plane plane,
                              const QVector3D &center, double u, double vCoord, int outSize,
                              double fovU, double fovV)
{
    const EndoPlaneBasis f = endoPlaneBasis(plane);
    const double stepU = fovU / outSize, stepV = fovV / outSize;
    const QVector3D origin = endoPlaneOrigin(vol, f, center);
    return origin + f.u * ((u - outSize / 2.0) * stepU) + f.v * ((vCoord - outSize / 2.0) * stepV);
}

QVector<QPointF> endoCrossDirs(MprSliceView::Plane plane)
{
    static const int other[3][2] = {{1,2},{0,2},{0,1}};
    const int i = int(plane);
    const EndoPlaneBasis f = endoPlaneBasis(plane);
    QVector<QPointF> dirs;
    for (int s = 0; s < 2; ++s) {
        const QVector3D d = QVector3D::crossProduct(
            f.normal, endoPlaneBasis(static_cast<MprSliceView::Plane>(other[i][s])).normal);
        const QPointF dir(QVector3D::dotProduct(d, f.u), QVector3D::dotProduct(d, f.v));
        const double len = std::hypot(dir.x(), dir.y());
        dirs << (len > 1e-4 ? dir / len : QPointF(0,0));
    }
    return dirs;
}

QImage endoReslicePlane(const DicomImageReader::VolumeData &vol, MprSliceView::Plane plane,
                        const QVector3D &center, double fovU, double fovV, int outSize,
                        double wl, double ww, bool fast)
{
    const EndoPlaneBasis f = endoPlaneBasis(plane);
    const double stepU = fovU / outSize, stepV = fovV / outSize;
    const QVector3D origin = endoPlaneOrigin(vol, f, center);
    const double sx = vol.spacingX, sy = vol.spacingY, sz = vol.spacingZ;
    const int W = vol.width, H = vol.height, D = vol.depth;
    const int16_t *vox = vol.voxels.data();
    const QVector3D duMm = f.u * stepU, dvMm = f.v * stepV;
    const double he = outSize / 2.0;
    const double ox = (origin.x() - he * (duMm.x() + dvMm.x())) / sx;
    const double oy = (origin.y() - he * (duMm.y() + dvMm.y())) / sy;
    const double oz = (origin.z() - he * (duMm.z() + dvMm.z())) / sz;
    const double dux = duMm.x() / sx, duy = duMm.y() / sy, duz = duMm.z() / sz;
    const double dvx = dvMm.x() / sx, dvy = dvMm.y() / sy, dvz = dvMm.z() / sz;
    const bool interp = !fast;
    const double xMax = W - 1.0, yMax = H - 1.0, zMax = D - 1.0;
    const size_t rowStride = size_t(W), slabStride = size_t(H) * size_t(W);
    auto sampleAt = [&](double x, double y, double z) -> double {
        if (x < 0.0 || y < 0.0 || z < 0.0 || x > xMax || y > yMax || z > zMax) return -3024.0;
        if (!interp) return double(vox[(size_t(int(z + 0.5)) * H + int(y + 0.5)) * W + int(x + 0.5)]);
        const int x0 = std::clamp(int(std::floor(x)), 0, W - 2);
        const int y0 = std::clamp(int(std::floor(y)), 0, H - 2);
        const int z0 = std::clamp(int(std::floor(z)), 0, D - 2);
        const double fx = x - x0, fy = y - y0, fz = z - z0;
        const size_t b = size_t(z0) * slabStride + size_t(y0) * rowStride + size_t(x0);
        const double c00 = vox[b] * (1 - fx) + vox[b + 1] * fx;
        const double c01 = vox[b + slabStride] * (1 - fx) + vox[b + slabStride + 1] * fx;
        const double c10 = vox[b + rowStride] * (1 - fx) + vox[b + rowStride + 1] * fx;
        const double c11 = vox[b + rowStride + slabStride] * (1 - fx) + vox[b + rowStride + slabStride + 1] * fx;
        const double c0 = c00 * (1 - fy) + c10 * fy;
        const double c1 = c01 * (1 - fy) + c11 * fy;
        return c0 * (1 - fz) + c1 * fz;
    };
    QImage image(outSize, outSize, QImage::Format_Grayscale8);
    const double low = wl - ww / 2.0, scale = 255.0 / std::max(1.0, ww);
    for (int py = 0; py < outSize; ++py) {
        double rx = ox + py * dvx, ry = oy + py * dvy, rz = oz + py * dvz;
        uchar *line = image.scanLine(py);
        for (int px = 0; px < outSize; ++px, rx += dux, ry += duy, rz += duz) {
            const double val = sampleAt(rx, ry, rz);
            line[px] = uchar(std::clamp((val - low) * scale, 0.0, 255.0) + 0.5);
        }
    }
    return image;
}

QIcon endoscopyCrossIcon()
{
    QPixmap pixmap(64, 64);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.fillRect(QRect(29, 3, 6, 58), QColor(27, 182, 31));
    painter.fillRect(QRect(3, 29, 58, 6), QColor(27, 182, 31));
    return QIcon(pixmap);
}
}

DicomImageReader::VolumeData EndoscopyWindow::makeRenderVolume() const
{
    const int factorXY=(m_volume.width>=384&&m_volume.height>=384)?3:(m_volume.width>=256?2:1);
    const int factorZ=(m_volume.depth>300)?3:((m_volume.depth>140)?2:1);
    return downsampleXYZ(m_volume,factorXY,factorZ);
}

EndoscopyWindow::EndoscopyWindow(const StudyRecord &record,QWidget *parent):QMainWindow(parent),m_record(record)
{
    setAttribute(Qt::WA_DeleteOnClose);setWindowTitle(QStringLiteral("Endoscopy: %1 — Radiova").arg(record.displaySeries()));resize(980,760);
    Horos3DChrome::addMenuBar(this, QStringLiteral("3D Viewer"));
    if(!m_reader.loadSeries(record.filePaths)){QMessageBox::warning(this,"Endoscopy",m_reader.errorString());QMetaObject::invokeMethod(this,"close",Qt::QueuedConnection);return;}
    QProgressDialog progress(QStringLiteral("Building 3D volume…"),QString(),0,100,this);progress.setWindowModality(Qt::WindowModal);progress.setMinimumDuration(200);
    m_volume=m_reader.buildVolume(record.rowSpacing,record.columnSpacing,[&](int done,int total){progress.setValue(done*100/total);QCoreApplication::processEvents();});
    if(!m_volume.valid()){QMessageBox::information(this,"Endoscopy",QStringLiteral("Endoscopy requires a multi-slice grayscale series (at least 2 slices)."));QMetaObject::invokeMethod(this,"close",Qt::QueuedConnection);return;}

    // Horos Endoscopy.xib layout: 2x2 grid — axial/coronal MPR on top,
    // sagittal MPR + the 3D endoscopy view on the bottom.
    auto *central = new QWidget(this);
    auto *centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(5, 0, 5, 6);
    centralLayout->setSpacing(0);
    auto *outerSplit = new QSplitter(Qt::Vertical, central);
    outerSplit->setHandleWidth(9);
    auto *topSplit = new QSplitter(Qt::Horizontal, outerSplit);
    topSplit->setHandleWidth(9);
    auto *bottomSplit = new QSplitter(Qt::Horizontal, outerSplit);
    bottomSplit->setHandleWidth(9);
    m_axialView = new MprSliceView(MprSliceView::Plane::Axial);
    m_coronalView = new MprSliceView(MprSliceView::Plane::Coronal);
    m_sagittalView = new MprSliceView(MprSliceView::Plane::Sagittal);
    topSplit->addWidget(m_axialView);
    topSplit->addWidget(m_coronalView);
    m_glContainer = new QWidget;
    bottomSplit->addWidget(m_sagittalView);
    bottomSplit->addWidget(m_glContainer);
    outerSplit->addWidget(topSplit);
    outerSplit->addWidget(bottomSplit);
    centralLayout->addWidget(outerSplit);
    setCentralWidget(central);
    m_glContainer->setAutoFillBackground(true);
    m_glContainer->setStyleSheet(QStringLiteral("background:#000;"));
    m_glContainer->setMinimumSize(200,180);
    m_glContainer->installEventFilter(this);
    m_vtkWidget=new QVTKOpenGLStereoWidget(m_glContainer);
    m_vtkWidget->installEventFilter(this);

    vtkNew<vtkGenericOpenGLRenderWindow> renderWindow;m_vtkWidget->setRenderWindow(renderWindow);
    m_renderer=vtkSmartPointer<vtkRenderer>::New();m_renderer->SetBackground(0,0,0);renderWindow->AddRenderer(m_renderer);
    m_corners.attach(m_renderer);
    vtkNew<vtkInteractorStyleTrackballCamera> style;m_vtkWidget->interactor()->SetInteractorStyle(style);
    m_vtkWidget->interactor()->SetDesiredUpdateRate(30.0);m_vtkWidget->interactor()->SetStillUpdateRate(0.001);

    m_renderVolume=makeRenderVolume();
    m_imageData=vtkSmartPointer<vtkImageData>::New();m_imageData->SetDimensions(m_renderVolume.width,m_renderVolume.height,m_renderVolume.depth);m_imageData->SetSpacing(m_renderVolume.spacingX,m_renderVolume.spacingY,m_renderVolume.spacingZ);m_imageData->AllocateScalars(VTK_SHORT,1);
    std::memcpy(m_imageData->GetScalarPointer(),m_renderVolume.voxels.data(),m_renderVolume.voxels.size()*sizeof(int16_t));

    m_mapper=vtkSmartPointer<vtkSmartVolumeMapper>::New();m_mapper->SetInputData(m_imageData);m_mapper->SetRequestedRenderModeToGPU();
    m_mapper->SetAutoAdjustSampleDistances(1);m_mapper->SetInteractiveAdjustSampleDistances(1);m_mapper->SetInteractiveUpdateRate(30.0);m_mapper->SetUseJittering(1);m_mapper->SetSampleDistance(-1.0f);
    m_property=vtkSmartPointer<vtkVolumeProperty>::New();m_property->SetDisableGradientOpacity(1);m_property->SetInterpolationTypeToLinear();m_property->ShadeOn();m_property->SetAmbient(0.12);m_property->SetDiffuse(0.64);m_property->SetSpecular(0.73);m_property->SetSpecularPower(50.0);
    m_color=vtkSmartPointer<vtkColorTransferFunction>::New();m_opacity=vtkSmartPointer<vtkPiecewiseFunction>::New();m_property->SetColor(m_color);m_property->SetScalarOpacity(m_opacity);
    m_actor=vtkSmartPointer<vtkVolume>::New();m_actor->SetMapper(m_mapper);m_actor->SetProperty(m_property);m_renderer->AddVolume(m_actor);

    // Fly-path polyline (hidden until "Path" generates waypoints).
    m_pathPoints=vtkSmartPointer<vtkPoints>::New();m_pathLines=vtkSmartPointer<vtkCellArray>::New();
    m_pathData=vtkSmartPointer<vtkPolyData>::New();m_pathData->SetPoints(m_pathPoints);m_pathData->SetLines(m_pathLines);
    vtkNew<vtkPolyDataMapper> pathMapper;pathMapper->SetInputData(m_pathData);
    m_pathActor=vtkSmartPointer<vtkActor>::New();m_pathActor->SetMapper(pathMapper);
    m_pathActor->GetProperty()->SetColor(0.2,0.9,1.0);m_pathActor->GetProperty()->SetLineWidth(2.0);m_pathActor->GetProperty()->SetOpacity(0.85);
    m_pathActor->VisibilityOff();m_renderer->AddActor(m_pathActor);

    QToolBar *tb = Horos3DChrome::addToolbar(this, QStringLiteral("Endoscopy"));
    auto *mprTools = new QWidget;
    auto *mprLayout = new QHBoxLayout(mprTools);
    mprLayout->setContentsMargins(0, 0, 0, 0);
    mprLayout->setSpacing(0);
    struct MprToolSpec { const char *resource; const char *tip; MprSliceView::Tool tool; };
    const MprToolSpec mprSpecs[] = {
        {":/icons/WLWW.png", "Window Level (Option + click)", MprSliceView::Tool::Wl},
        {":/icons/Move.png", "Move (Apple + click)", MprSliceView::Tool::Move},
        {":/icons/Zoom.png", "Zoom (Right button or shift + click)", MprSliceView::Tool::Zoom},
        {":/icons/Rotate.png", "Rotate (Ctrl + click)", MprSliceView::Tool::Rotate},
        {":/icons/Stack.png", "Naviguate in the serie", MprSliceView::Tool::Scroll},
        {":/icons/Length.png", "", MprSliceView::Tool::Measure},
        {nullptr, "Move the planes (hide/show planes with Space key)", MprSliceView::Tool::Navigate}
    };
    auto *mprToolGroup = new QButtonGroup(mprTools);
    mprToolGroup->setExclusive(true);
    for (const MprToolSpec &spec : mprSpecs) {
        auto *button = Horos3DChrome::toolButton(mprTools, spec.resource ? QString::fromLatin1(spec.resource) : QString(), QString::fromLatin1(spec.tip), true);
        button->setFixedSize(30, 34);
        if (!spec.resource) button->setIcon(endoscopyCrossIcon());
        button->setChecked(spec.tool == MprSliceView::Tool::Navigate);
        mprToolGroup->addButton(button);
        mprLayout->addWidget(button);
        const MprSliceView::Tool tool = spec.tool;
        connect(button, &QToolButton::clicked, this, [this, tool](bool) {
            for (MprSliceView *view : {m_axialView, m_coronalView, m_sagittalView})
                if (view) view->setTool(tool);
        });
    }
    tb->addWidget(Horos3DChrome::labeledItem(tb, mprTools, QStringLiteral("MPR Mouse button function")));
    auto *spacerLeft = new QWidget(tb);
    spacerLeft->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacerLeft);
    tb->addSeparator();
    auto *spacerRight = new QWidget(tb);
    spacerRight->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacerRight);
    m_flyAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/FlyThru.png")), QStringLiteral("Fly Thru"));
    m_flyAction->setToolTip(QStringLiteral("Fly Thru Set up"));
    m_flyAction->setCheckable(true);
    connect(m_flyAction, &QAction::toggled, this, [this](bool on) { setFly(on); });

    auto shadingText = [](double ambient, double diffuse, double specular, double specularPower) {
        return QStringLiteral("Ambient: %1\nDiffuse: %2\nSpecular: %3-%4")
            .arg(ambient, 0, 'f', 1).arg(diffuse, 0, 'f', 1)
            .arg(specular, 0, 'f', 1).arg(specularPower, 0, 'f', 1);
    };
    auto *shadeView = new QWidget(tb);
    shadeView->setFixedSize(178, 43);
    shadeView->setToolTip(QStringLiteral("Shading Properties"));
    auto *shadeLayout = new QHBoxLayout(shadeView);
    shadeLayout->setContentsMargins(3, 2, 3, 2);
    shadeLayout->setSpacing(5);
    auto *shadeButtons = new QVBoxLayout;
    shadeButtons->setContentsMargins(0, 0, 0, 0);
    shadeButtons->setSpacing(1);
    auto *shade = new QCheckBox(QStringLiteral("Shading"), shadeView);
    shade->setChecked(true);
    auto *editShading = new QPushButton(QStringLiteral("Edit"), shadeView);
    editShading->setFixedSize(52, 18);
    shadeButtons->addWidget(shade);
    shadeButtons->addWidget(editShading, 0, Qt::AlignLeft);
    shadeLayout->addLayout(shadeButtons);
    auto *shadeValues = new QLabel(shadingText(0.1, 0.6, 0.7, 50.0), shadeView);
    shadeValues->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    shadeValues->setStyleSheet(QStringLiteral("color:#222;font-size:9px;"));
    shadeLayout->addWidget(shadeValues, 1);
    connect(shade, &QCheckBox::toggled, this, [this](bool on) {
        if (m_property) m_property->SetShade(on ? 1 : 0);
        if (m_vtkWidget && m_vtkWidget->renderWindow()) m_vtkWidget->renderWindow()->Render();
    });
    connect(editShading, &QPushButton::clicked, this, [this, shadeValues, shadingText]() {
        if (!m_property) return;
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("Shading"));
        auto *form = new QFormLayout(&dialog);
        auto makeSpin = [&dialog](double value, double maximum, int decimals, double step) {
            auto *spin = new QDoubleSpinBox(&dialog);
            spin->setRange(0.0, maximum);
            spin->setDecimals(decimals);
            spin->setSingleStep(step);
            spin->setValue(value);
            return spin;
        };
        auto *ambient = makeSpin(m_property->GetAmbient(), 1.0, 2, 0.01);
        auto *diffuse = makeSpin(m_property->GetDiffuse(), 1.0, 2, 0.01);
        auto *specular = makeSpin(m_property->GetSpecular(), 4.0, 2, 0.01);
        auto *specularPower = makeSpin(m_property->GetSpecularPower(), 50.0, 1, 1.0);
        form->addRow(QStringLiteral("Ambient Coefficient:"), ambient);
        form->addRow(QStringLiteral("Diffuse Coefficient:"), diffuse);
        form->addRow(QStringLiteral("Specular Coefficient:"), specular);
        form->addRow(QStringLiteral("Specular Power:"), specularPower);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted) return;
        m_property->SetAmbient(ambient->value());
        m_property->SetDiffuse(diffuse->value());
        m_property->SetSpecular(specular->value());
        m_property->SetSpecularPower(specularPower->value());
        shadeValues->setText(shadingText(ambient->value(), diffuse->value(), specular->value(), specularPower->value()));
        if (m_vtkWidget && m_vtkWidget->renderWindow()) m_vtkWidget->renderWindow()->Render();
    });
    tb->addWidget(Horos3DChrome::labeledItem(tb, shadeView, QStringLiteral("Shading")));

    auto *tools3d = new QWidget;
    auto *tools3dLayout = new QHBoxLayout(tools3d);
    tools3dLayout->setContentsMargins(0, 0, 0, 0);
    tools3dLayout->setSpacing(0);
    struct Tool3DSpec { const char *resource; const char *tip; bool selected; };
    const Tool3DSpec tool3dSpecs[] = {
        {":/icons/WLWW.png", "Window Level (Option + click)", false},
        {":/icons/Move.png", "Move (Apple + click)", false},
        {":/icons/Zoom.png", "Zoom (Right button or shift + click)", false},
        {":/icons/Rotate.png", "Rotate (Apple + Option + click)", false},
        {":/icons/3DRotate.png", "Rotate around the focal point", false},
        {":/icons/3DRotateCamera.png", "Rotate the camera", true},
        {":/icons/Point.png", "Measurement", false}
    };
    auto *tools3dGroup = new QButtonGroup(tools3d);
    tools3dGroup->setExclusive(true);
    for (const Tool3DSpec &spec : tool3dSpecs) {
        auto *button = Horos3DChrome::toolButton(tools3d, QString::fromLatin1(spec.resource), QString::fromLatin1(spec.tip), true);
        button->setFixedSize(30, 35);
        button->setChecked(spec.selected);
        tools3dGroup->addButton(button, tools3dGroup->buttons().size());
        tools3dLayout->addWidget(button);
    }
    auto *mouseTools = new Viewport3DTools(m_vtkWidget, m_renderer, this);
    mouseTools->hooks.windowLevel = [this](double dx, double dy) {
        m_vrWw = std::max(1.0, m_vrWw + dx * 2.0);
        m_vrWl -= dy * 2.0;
        updateTransferFunctions();
    };
    mouseTools->hooks.dragStarted = [this] {
        setFastRender(true);
        if (m_cameraInsideTimer)
            m_cameraInsideTimer->start();
    };
    mouseTools->hooks.dragFinished = [this] {
        if (m_cameraInsideTimer)
            m_cameraInsideTimer->stop();
        setFastRender(false);
        syncMprFromCamera(false);
        m_vtkWidget->renderWindow()->Render();
    };
    mouseTools->setTool(Viewport3DTools::CameraRotate);
    mouseTools->keepAnnotations(m_record.seriesKey, QStringLiteral("endoscopy"));
    connect(tools3dGroup, &QButtonGroup::idClicked, mouseTools, [mouseTools](int id) {
        static const int tool[] = {Viewport3DTools::WindowLevel, Viewport3DTools::Move, Viewport3DTools::Zoom,
                                   Viewport3DTools::Roll, Viewport3DTools::Orbit, Viewport3DTools::CameraRotate,
                                   Viewport3DTools::Length};
        mouseTools->setTool(tool[id]);
    });
    tb->addWidget(Horos3DChrome::labeledItem(tb, tools3d, QStringLiteral("3D Mouse button function")));
    auto *pathAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/PathAssistant.png")), QStringLiteral("Path Assistant"));
    connect(pathAction, &QAction::triggered, this, &EndoscopyWindow::buildPath);
    m_insideAction = new QAction(this);
    m_insideAction->setCheckable(true);
    connect(m_insideAction, &QAction::toggled, this, [this](bool on) { setInside(on); });
    m_speedSlider = new QSlider(Qt::Horizontal, tb);
    m_speedSlider->setRange(1, 10);
    m_speedSlider->setValue(3);
    m_speedSlider->hide();

    m_mprCenterMm = endoVolumeCenter(m_volume);
    m_mprWl = m_reader.defaultWindowCenter();
    m_mprWw = m_reader.defaultWindowWidth();

    auto clampMprCenter = [this]() {
        m_mprCenterMm.setX(std::clamp(m_mprCenterMm.x(), 0.0f, float(m_volume.width * m_volume.spacingX)));
        m_mprCenterMm.setY(std::clamp(m_mprCenterMm.y(), 0.0f, float(m_volume.height * m_volume.spacingY)));
        m_mprCenterMm.setZ(std::clamp(m_mprCenterMm.z(), 0.0f, float(m_volume.depth * m_volume.spacingZ)));
    };
    auto moveCameraToMprCenter = [this]() {
        if (!m_renderer || !m_imageData || m_renderVolume.width <= 0 || m_renderVolume.height <= 0 || m_renderVolume.depth <= 0) return;
        const double rx = double(m_renderVolume.width * m_renderVolume.spacingX) / std::max(1e-9, double(m_volume.width * m_volume.spacingX));
        const double ry = double(m_renderVolume.height * m_renderVolume.spacingY) / std::max(1e-9, double(m_volume.height * m_volume.spacingY));
        const double rz = double(m_renderVolume.depth * m_renderVolume.spacingZ) / std::max(1e-9, double(m_volume.depth * m_volume.spacingZ));
        if (vtkCamera *camera = m_renderer->GetActiveCamera()) {
            double pos[3], foc[3];
            camera->GetPosition(pos); camera->GetFocalPoint(foc);
            const double tx = m_mprCenterMm.x() * rx, ty = m_mprCenterMm.y() * ry, tz = m_mprCenterMm.z() * rz;
            const double dx = tx - pos[0], dy = ty - pos[1], dz = tz - pos[2];
            camera->SetPosition(tx, ty, tz);
            camera->SetFocalPoint(foc[0] + dx, foc[1] + dy, foc[2] + dz);
            m_renderer->ResetCameraClippingRange();
            if (m_vtkWidget && m_vtkWidget->renderWindow()) m_vtkWidget->renderWindow()->Render();
        }
    };
    auto requestFinalMpr = [this]() {
        if (!m_mprFinalTimer) {
            m_mprFinalTimer = new QTimer(this);
            m_mprFinalTimer->setSingleShot(true);
            m_mprFinalTimer->setInterval(250);
            connect(m_mprFinalTimer, &QTimer::timeout, this, [this] { updateMprViews(false); });
        }
        m_mprFinalTimer->start();
    };
    auto handleMprCrosshair = [this, clampMprCenter, moveCameraToMprCenter](MprSliceView::Plane plane, double u, double v) {
        if (!m_volume.valid() || m_mprOutSize <= 0) return;
        const EndoPlaneBasis f = endoPlaneBasis(plane);
        double fovU = 0.0, fovV = 0.0;
        endoPlaneFov(m_volume, f, fovU, fovV);
        m_mprCenterMm = endoMmForImagePixel(m_volume, plane, m_mprCenterMm, u, v, m_mprOutSize, fovU, fovV);
        clampMprCenter();
        moveCameraToMprCenter();
        updateMprViews(true);
    };
    connect(m_axialView, &MprSliceView::crosshairMoved, this,
            [handleMprCrosshair](double u, double v) { handleMprCrosshair(MprSliceView::Plane::Axial, u, v); });
    connect(m_coronalView, &MprSliceView::crosshairMoved, this,
            [handleMprCrosshair](double u, double v) { handleMprCrosshair(MprSliceView::Plane::Coronal, u, v); });
    connect(m_sagittalView, &MprSliceView::crosshairMoved, this,
            [handleMprCrosshair](double u, double v) { handleMprCrosshair(MprSliceView::Plane::Sagittal, u, v); });
    for (MprSliceView *view : {m_axialView, m_coronalView, m_sagittalView}) {
        connect(view, &MprSliceView::interactionStateChanged, this, [this](bool active) {
            if (!active) updateMprViews(false);
        });
        connect(view, &MprSliceView::windowDelta, this, [this, requestFinalMpr](int dx, int dy) {
            m_mprWw = std::max(1.0, m_mprWw + dx * m_mprWw * 0.01);
            m_mprWl -= dy * m_mprWw * 0.005;
            updateMprViews(true);
            requestFinalMpr();
        });
        connect(view, &MprSliceView::sliceDelta, this, [this, view, clampMprCenter, moveCameraToMprCenter, requestFinalMpr](int delta) {
            const MprSliceView::Plane plane = view->plane();
            const double nominal = plane == MprSliceView::Plane::Axial ? m_volume.spacingZ : plane == MprSliceView::Plane::Coronal ? m_volume.spacingY : m_volume.spacingX;
            m_mprCenterMm += endoPlaneBasis(plane).normal * float(delta * nominal);
            clampMprCenter();
            moveCameraToMprCenter();
            updateMprViews(true);
            requestFinalMpr();
        });
    }

    m_flyTimer=new QTimer(this);m_flyTimer->setInterval(33);connect(m_flyTimer,&QTimer::timeout,this,&EndoscopyWindow::flyStep);
    m_cameraInsideTimer=new QTimer(this);m_cameraInsideTimer->setInterval(33);
    connect(m_cameraInsideTimer,&QTimer::timeout,this,[this]{
        if(clampCameraInside()&&m_vtkWidget&&m_vtkWidget->renderWindow())m_vtkWidget->renderWindow()->Render();
    });
    // Restore crisp rendering shortly after the last wheel tick.
    m_dprRestoreTimer=new QTimer(this);m_dprRestoreTimer->setSingleShot(true);m_dprRestoreTimer->setInterval(350);
    connect(m_dprRestoreTimer,&QTimer::timeout,this,[this]{if(!m_flying){setFastRender(false);syncMprFromCamera(false);}});

    m_property->SetAmbient(0.12);m_property->SetDiffuse(0.64);
    m_property->SetSpecular(0.73);m_property->SetSpecularPower(50.0);
    updateTransferFunctions();
    m_renderer->ResetCamera();
    if (vtkCamera *camera = m_renderer->GetActiveCamera()) {
        camera->SetParallelProjection(0);
        camera->SetViewAngle(60.0);
    }
    setInside(true);
    syncMprFromCamera(false);
    syncOverlayGeometry();
}

void EndoscopyWindow::resizeEvent(QResizeEvent *event){QMainWindow::resizeEvent(event);syncOverlayGeometry();}
void EndoscopyWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    syncOverlayGeometry();
    if (m_vtkWidget && m_vtkWidget->renderWindow()) {
        m_vtkWidget->renderWindow()->Render();
        m_vtkWidget->update();
        QTimer::singleShot(120, this, [this]() {
            syncOverlayGeometry();
            if (m_vtkWidget && m_vtkWidget->renderWindow()) {
                m_vtkWidget->renderWindow()->Render();
                m_vtkWidget->update();
            }
        });
    }
}
void EndoscopyWindow::syncOverlayGeometry(){if(!m_glContainer||!m_vtkWidget)return;m_vtkWidget->setGeometry(m_glContainer->rect());refreshCornerOverlay();}

void EndoscopyWindow::refreshCornerOverlay()
{
    if(!m_vtkWidget)return;
    // The endoscopy 3D pane follows OsiriX and leaves the study metadata off.
    ViewerCornerText text;
    text.enabled=false;
    m_corners.setText(text,{},m_vtkWidget->width(),m_vtkWidget->height());
    if(m_vtkWidget->renderWindow())m_vtkWidget->renderWindow()->Render();
}

void EndoscopyWindow::updateMprViews(bool fast)
{
    if(!m_volume.valid())return;
    if(!m_axialView||!m_coronalView||!m_sagittalView)return;
    const int outSize=fast?kEndoMprFast:kEndoMprFinal;
    m_mprOutSize=outSize;
    struct Spec{MprSliceView *view;MprSliceView::Plane plane;int count;double nominal;};
    const Spec specs[3]={
        {m_axialView,MprSliceView::Plane::Axial,m_volume.depth,m_volume.spacingZ},
        {m_coronalView,MprSliceView::Plane::Coronal,m_volume.height,m_volume.spacingY},
        {m_sagittalView,MprSliceView::Plane::Sagittal,m_volume.width,m_volume.spacingX}
    };
    const QVector3D vc=endoVolumeCenter(m_volume);
    for(const Spec &s:specs){
        const EndoPlaneBasis f=endoPlaneBasis(s.plane);
        double fovU=0.0,fovV=0.0;
        endoPlaneFov(m_volume,f,fovU,fovV);
        const QImage image=endoReslicePlane(m_volume,s.plane,m_mprCenterMm,fovU,fovV,outSize,m_mprWl,m_mprWw,fast);
        const QPointF cross=endoImagePixelForMm(m_volume,s.plane,m_mprCenterMm,m_mprCenterMm,outSize,fovU,fovV);
        const QVector<QPointF> dirs=endoCrossDirs(s.plane);
        const double mmOffset=QVector3D::dotProduct(m_mprCenterMm-vc,f.normal);
        const int slice=std::clamp(int(std::lround(mmOffset/std::max(1e-6,s.nominal)+(s.count-1)/2.0)),0,std::max(0,s.count-1));
        s.view->setPlaneAxes(f.u,f.v);
        s.view->setContent(image,fovU/outSize,fovV/outSize,cross.x(),cross.y(),slice,s.count,m_mprWl,m_mprWw,true,dirs.value(0),dirs.value(1),0.0,mmOffset);
        const int volumeSlice=s.plane==MprSliceView::Plane::Axial?slice:int(std::lround(m_mprCenterMm.z()/std::max(1e-6,m_volume.spacingZ)));
        const int frame=m_volume.frameIndexForSlice(volumeSlice,m_reader.frameCount());
        s.view->setCornerText(makeStudyCornerText(m_record,m_reader,frame,image.size(),m_mprWl,m_mprWw,slice,s.count,s.view->zoom()*100.0,s.view->viewRotation()));
        s.view->setPatientMapper(&m_reader,&m_volume);
        const double stepU=fovU/outSize,stepV=fovV/outSize;
        const QVector3D origin=endoPlaneOrigin(m_volume,f,m_mprCenterMm);
        const QVector3D pixel00=origin+f.u*float((0.0-outSize/2.0)*stepU)+f.v*float((0.0-outSize/2.0)*stepV);
        s.view->setPlaneMillimetres(pixel00,f.u,f.v,stepU,stepV);
    }
}

bool EndoscopyWindow::clampCameraInside()
{
    if (!m_renderer || !m_imageData) return false;
    vtkCamera *camera = m_renderer->GetActiveCamera();
    if (!camera) return false;
    const double *b = m_imageData->GetBounds();
    const double minExtent = std::min({b[1] - b[0], b[3] - b[2], b[5] - b[4]});
    if (minExtent <= 0.0) return false;
    const double pad = minExtent * 0.01;
    double pos[3], foc[3], clipped[3];
    camera->GetPosition(pos);
    camera->GetFocalPoint(foc);
    for (int axis = 0; axis < 3; ++axis) {
        const double lo = b[axis * 2] + pad, hi = b[axis * 2 + 1] - pad;
        clipped[axis] = lo < hi ? std::clamp(pos[axis], lo, hi) : (b[axis * 2] + b[axis * 2 + 1]) * 0.5;
    }
    const bool moved = std::abs(clipped[0] - pos[0]) > 1e-9 || std::abs(clipped[1] - pos[1]) > 1e-9 || std::abs(clipped[2] - pos[2]) > 1e-9;
    const bool projectionChanged = camera->GetParallelProjection() != 0 || std::abs(camera->GetViewAngle() - 60.0) > 1e-9;
    if (!moved && !projectionChanged) return false;
    const double dx = clipped[0] - pos[0], dy = clipped[1] - pos[1], dz = clipped[2] - pos[2];
    camera->SetPosition(clipped[0], clipped[1], clipped[2]);
    camera->SetFocalPoint(foc[0] + dx, foc[1] + dy, foc[2] + dz);
    camera->SetParallelProjection(0);
    camera->SetViewAngle(60.0);
    m_renderer->ResetCameraClippingRange();
    return true;
}

void EndoscopyWindow::syncMprFromCamera(bool fast)
{
    if(!m_renderer||!m_imageData||!m_volume.valid())return;
    vtkCamera *camera=m_renderer->GetActiveCamera();
    if(!camera)return;
    if(clampCameraInside()&&m_vtkWidget&&m_vtkWidget->renderWindow())m_vtkWidget->renderWindow()->Render();
    double pos[3];camera->GetPosition(pos);
    const double rx=double(m_renderVolume.width*m_renderVolume.spacingX)/std::max(1e-9,double(m_volume.width*m_volume.spacingX));
    const double ry=double(m_renderVolume.height*m_renderVolume.spacingY)/std::max(1e-9,double(m_volume.height*m_volume.spacingY));
    const double rz=double(m_renderVolume.depth*m_renderVolume.spacingZ)/std::max(1e-9,double(m_volume.depth*m_volume.spacingZ));
    m_mprCenterMm=QVector3D(float(pos[0]*rx),float(pos[1]*ry),float(pos[2]*rz));
    m_mprCenterMm.setX(std::clamp(m_mprCenterMm.x(),0.0f,float(m_volume.width*m_volume.spacingX)));
    m_mprCenterMm.setY(std::clamp(m_mprCenterMm.y(),0.0f,float(m_volume.height*m_volume.spacingY)));
    m_mprCenterMm.setZ(std::clamp(m_mprCenterMm.z(),0.0f,float(m_volume.depth*m_volume.spacingZ)));
    updateMprViews(fast);
}

void EndoscopyWindow::setFastRender(bool fast)
{
    if(!m_vtkWidget)return;
    const double want=fast?1.0:0.0; // 0 = native widget DPR (crisp still)
    if(m_vtkWidget->customDevicePixelRatio()!=want)m_vtkWidget->setCustomDevicePixelRatio(want);
}

bool EndoscopyWindow::eventFilter(QObject *obj, QEvent *event)
{
    if(obj==m_glContainer&&event->type()==QEvent::Resize){syncOverlayGeometry();return QMainWindow::eventFilter(obj,event);}
    if(obj!=m_vtkWidget)return QMainWindow::eventFilter(obj,event);
    // Any button drag → low-res frames for the whole gesture; crisp on release.
    if(event->type()==QEvent::MouseButtonPress){setFastRender(true);if(m_cameraInsideTimer)m_cameraInsideTimer->start();return QMainWindow::eventFilter(obj,event);}
    if(event->type()==QEvent::MouseButtonRelease){if(m_cameraInsideTimer)m_cameraInsideTimer->stop();setFastRender(false);syncMprFromCamera(false);return QMainWindow::eventFilter(obj,event);}
    if(event->type()==QEvent::Wheel){setFastRender(true);m_dprRestoreTimer->start();}
    if(event->type()==QEvent::Resize)refreshCornerOverlay();
    return QMainWindow::eventFilter(obj,event);
}

// Horos Endoscopy defaults (EndoscopyVRController load3DState):
// WL -300 / WW 700, the Endoscopy CLUT from DefaultsOsiriX.m, the
// Logarithmic Table opacity ramp and the Endoscopy shading preset.
void EndoscopyWindow::updateTransferFunctions()
{
    if(!m_mapper)return;
    m_color->RemoveAllPoints();m_opacity->RemoveAllPoints();
    const double low=m_vrWl-m_vrWw/2.0, width=std::max(1.0,m_vrWw);
    for(int i=0;i<256;++i){
        const double hu=low+width*(i/255.0);
        const double t=i/255.0;
        m_color->AddRGBPoint(hu,kHorosEndoscopyRed[i]/255.0,
                             kHorosEndoscopyGreen[i]/255.0,
                             kHorosEndoscopyBlue[i]/255.0);
        m_opacity->AddPoint(hu,std::log10(1.0+t*9.0));
    }
    m_vtkWidget->renderWindow()->Render();
}

void EndoscopyWindow::buildPath()
{
    if(!m_renderer||!m_imageData)return;
    vtkCamera*camera=m_renderer->GetActiveCamera();if(!camera)return;
    const double*b=m_imageData->GetBounds();
    const QVector3D center(float(b[0]+b[1])*0.5f,float(b[2]+b[3])*0.5f,float(b[4]+b[5])*0.5f);
    double pos[3],foc[3];camera->GetPosition(pos);camera->GetFocalPoint(foc);
    QVector3D dir(float(foc[0]-pos[0]),float(foc[1]-pos[1]),float(foc[2]-pos[2]));
    if(dir.length()<1e-6f)dir=QVector3D(0,0,-1);
    dir.normalize();
    // Ray/AABB slab test on the line p(t) = center + dir*t → [t0,t1] inside.
    double t0=-1e30,t1=1e30;
    const double o[3]={center.x(),center.y(),center.z()},d[3]={dir.x(),dir.y(),dir.z()};
    for(int a=0;a<3;++a){
        const double lo=b[a*2],hi=b[a*2+1];
        if(std::abs(d[a])<1e-9){if(o[a]<lo||o[a]>hi){t0=1;t1=0;break;}continue;}
        double ta=(lo-o[a])/d[a],tb=(hi-o[a])/d[a];if(ta>tb)std::swap(ta,tb);
        t0=std::max(t0,ta);t1=std::min(t1,tb);
    }
    if(t1<=t0)return;
    m_path.clear();
    const int N=8;const double pad=0.06*(t1-t0);
    for(int k=0;k<N;++k){
        const double t=t0+pad+(t1-t0-2.0*pad)*k/(N-1);
        m_path<<center+dir*float(t);
    }
    m_pathLen=0.0;for(int i=1;i<m_path.size();++i)m_pathLen+=(m_path[i]-m_path[i-1]).length();
    m_flyS=0.0;
    m_pathPoints->Reset();
    for(const QVector3D &p:m_path)m_pathPoints->InsertNextPoint(p.x(),p.y(),p.z());
    m_pathLines->Reset();
    if(m_path.size()>=2){std::vector<vtkIdType> ids(m_path.size());for(vtkIdType i=0;i<m_path.size();++i)ids[i]=i;m_pathLines->InsertNextCell(vtkIdType(m_path.size()),ids.data());}
    m_pathData->Modified();m_pathActor->VisibilityOn();
    m_vtkWidget->renderWindow()->Render();
}

QVector3D EndoscopyWindow::pathPoint(double s) const
{
    if(m_path.isEmpty())return QVector3D();
    if(m_path.size()==1||m_pathLen<=0.0)return m_path.first();
    s=std::fmod(s,m_pathLen);if(s<0.0)s+=m_pathLen;
    double acc=0.0;
    for(int i=1;i<m_path.size();++i){
        const double seg=(m_path[i]-m_path[i-1]).length();
        if(acc+seg>=s&&seg>1e-9)return m_path[i-1]+float((s-acc)/seg)*(m_path[i]-m_path[i-1]);
        acc+=seg;
    }
    return m_path.last();
}

void EndoscopyWindow::setInside(bool on)
{
    if(!m_renderer||!m_imageData)return;
    vtkCamera*camera=m_renderer->GetActiveCamera();if(!camera)return;
    if(!on){
        m_renderer->ResetCamera();
        camera->SetParallelProjection(0);
        camera->SetViewAngle(60.0);
        m_vtkWidget->renderWindow()->Render();
        syncMprFromCamera(false);
        return;
    }
    double pos[3],foc[3];camera->GetPosition(pos);camera->GetFocalPoint(foc);
    QVector3D dir(float(foc[0]-pos[0]),float(foc[1]-pos[1]),float(foc[2]-pos[2]));
    if(dir.length()<1e-6f)dir=QVector3D(0,0,-1);
    dir.normalize();
    const double*b=m_imageData->GetBounds();
    const QVector3D center(float(b[0]+b[1])*0.5f,float(b[2]+b[3])*0.5f,float(b[4]+b[5])*0.5f);
    const float minExtent=float(std::min({b[1]-b[0],b[3]-b[2],b[5]-b[4]}));
    const double diag=std::sqrt((b[1]-b[0])*(b[1]-b[0])+(b[3]-b[2])*(b[3]-b[2])+(b[5]-b[4])*(b[5]-b[4]));
    // 30% of the smallest extent either side of centre is always inside the box.
    const QVector3D p=center-dir*(0.30f*minExtent),f=center+dir*(0.30f*minExtent);
    camera->SetPosition(p.x(),p.y(),p.z());camera->SetFocalPoint(f.x(),f.y(),f.z());
    camera->SetParallelProjection(0);camera->SetViewAngle(60.0);
    m_renderer->ResetCameraClippingRange();
    camera->SetClippingRange(std::max(0.01,double(minExtent)*0.01),std::max(1.0,diag*4.0));
    m_vtkWidget->renderWindow()->Render();
    syncMprFromCamera(false);
}

void EndoscopyWindow::setFly(bool on)
{
    if(on){
        if(m_path.size()<2)buildPath();
        if(m_path.size()<2||m_pathLen<=0.0){if(m_flyAction)m_flyAction->setChecked(false);return;}
        m_flying=true;setFastRender(true);m_flyTimer->start();
    }else{
        m_flyTimer->stop();m_flying=false;setFastRender(false);
        m_vtkWidget->renderWindow()->Render();
        syncMprFromCamera(false);
    }
}

void EndoscopyWindow::flyStep()
{
    if(!m_renderer||m_path.size()<2||m_pathLen<=0.0)return;
    vtkCamera*camera=m_renderer->GetActiveCamera();if(!camera)return;
    const double spacing=(m_renderVolume.spacingX+m_renderVolume.spacingY+m_renderVolume.spacingZ)/3.0;
    const double step=(m_speedSlider?m_speedSlider->value():3)*spacing;
    m_flyS+=step;if(m_flyS>=m_pathLen)m_flyS-=m_pathLen; // loop the flight
    // Look ahead so the camera turns into corners instead of sliding sideways.
    const QVector3D p=pathPoint(m_flyS),f=pathPoint(m_flyS+std::max(step*6.0,m_pathLen*0.08));
    camera->SetPosition(p.x(),p.y(),p.z());camera->SetFocalPoint(f.x(),f.y(),f.z());
    camera->SetParallelProjection(0);camera->SetViewAngle(60.0);
    m_renderer->ResetCameraClippingRange();m_vtkWidget->renderWindow()->Render();
    if((++m_flyTick%2)==0)syncMprFromCamera(true);
}
