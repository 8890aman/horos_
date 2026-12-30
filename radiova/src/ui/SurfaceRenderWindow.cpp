#include "SurfaceRenderWindow.h"
#include "Horos3DChrome.h"
#include "ScreenCapture.h"
#include "Viewport3DTools.h"
#include "ViewerOverlay.h"
#include "ViewerWindow.h"

#include <QAction>
#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QButtonGroup>
#include <QCoreApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenuBar>
#include <QToolButton>
#include <QVBoxLayout>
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

#include <QVTKOpenGLStereoWidget.h>
#include <vtkAnnotatedCubeActor.h>
#include <vtkCamera.h>
#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkInteractorStyleTrackballCamera.h>
#include <vtkNew.h>
#include <vtkOrientationMarkerWidget.h>
#include <vtkProperty.h>
#include <vtkRenderWindow.h>
#include <vtkRenderWindowInteractor.h>
#include <vtkSTLWriter.h>

#include <algorithm>
#include <cmath>
#include <cstring>

static void fitParallelSurface(vtkRenderer *renderer, vtkActor *actor, double fill)
{
    if (!renderer || !actor)
        return;
    vtkCamera *camera = renderer->GetActiveCamera();
    if (!camera || !camera->GetParallelProjection())
        return;
    double bounds[6];
    actor->GetBounds(bounds);
    if (bounds[0] > bounds[1] || bounds[2] > bounds[3] || bounds[4] > bounds[5])
        return;
    camera->OrthogonalizeViewUp();
    double up[3], vpn[3];
    camera->GetViewUp(up);
    camera->GetViewPlaneNormal(vpn);
    double right[3] = {up[1] * vpn[2] - up[2] * vpn[1], up[2] * vpn[0] - up[0] * vpn[2], up[0] * vpn[1] - up[1] * vpn[0]};
    const double rightLen = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
    const double upLen = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (rightLen < 1e-9 || upLen < 1e-9)
        return;
    for (int i = 0; i < 3; ++i) {
        right[i] /= rightLen;
        up[i] /= upLen;
    }
    const double cx = 0.5 * (bounds[0] + bounds[1]);
    const double cy = 0.5 * (bounds[2] + bounds[3]);
    const double cz = 0.5 * (bounds[4] + bounds[5]);
    double minU = 1e300, maxU = -1e300, minV = 1e300, maxV = -1e300;
    for (int i = 0; i < 8; ++i) {
        const double p[3] = {(i & 1) ? bounds[1] : bounds[0], (i & 2) ? bounds[3] : bounds[2], (i & 4) ? bounds[5] : bounds[4]};
        const double u = (p[0] - cx) * right[0] + (p[1] - cy) * right[1] + (p[2] - cz) * right[2];
        const double v = (p[0] - cx) * up[0] + (p[1] - cy) * up[1] + (p[2] - cz) * up[2];
        minU = std::min(minU, u); maxU = std::max(maxU, u);
        minV = std::min(minV, v); maxV = std::max(maxV, v);
    }
    int *size = renderer->GetSize();
    if (!size || size[0] < 2 || size[1] < 2)
        return;
    const double aspect = double(size[0]) / double(size[1]);
    const double scale = std::max(0.5 * (maxV - minV), 0.5 * (maxU - minU) / aspect) / fill;
    const double distance = std::max(camera->GetDistance(), 1.0);
    camera->SetFocalPoint(cx, cy, cz);
    camera->SetPosition(cx + distance * vpn[0], cy + distance * vpn[1], cz + distance * vpn[2]);
    camera->SetParallelScale(std::max(scale, 1.0));
    renderer->ResetCameraClippingRange();
}

// Box downsample used for the Horos SR 0.5 in-plane resolution default.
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

DicomImageReader::VolumeData SurfaceRenderWindow::makeRenderVolume() const
{
    // Horos SR default resolution is 0.5 (vtkImageResample on X/Y only).
    const int factorXY=(m_volume.width>=2&&m_volume.height>=2)?2:1;
    const int factorZ=1;
    return downsampleXYZ(m_volume,factorXY,factorZ);
}

SurfaceRenderWindow::~SurfaceRenderWindow()
{
    if (m_orientationWidget)
        m_orientationWidget->Off();
}

SurfaceRenderWindow::SurfaceRenderWindow(const StudyRecord &record,QWidget *parent):QMainWindow(parent),m_record(record)
{
    setAttribute(Qt::WA_DeleteOnClose);setWindowTitle(QStringLiteral("3D Surface Rendering: %1 — Radiova").arg(record.displaySeries()));resize(980,760);
    Horos3DChrome::addMenuBar(this, QStringLiteral("3D Viewer"));
    if(!m_reader.loadSeries(record.filePaths)){QMessageBox::warning(this,"3D SR",m_reader.errorString());QMetaObject::invokeMethod(this,"close",Qt::QueuedConnection);return;}
    QProgressDialog progress(QStringLiteral("Building 3D volume…"),QString(),0,100,this);progress.setWindowModality(Qt::WindowModal);progress.setMinimumDuration(200);
    m_volume=m_reader.buildVolume(record.rowSpacing,record.columnSpacing,[&](int done,int total){progress.setValue(done*100/total);QCoreApplication::processEvents();});
    if(!m_volume.valid()){QMessageBox::information(this,"3D SR",QStringLiteral("Surface rendering requires a multi-slice grayscale series (at least 2 slices)."));QMetaObject::invokeMethod(this,"close",Qt::QueuedConnection);return;}

    m_glContainer=new QWidget(this);setCentralWidget(m_glContainer);
    m_glContainer->setAutoFillBackground(true);
    m_glContainer->setStyleSheet(QStringLiteral("background:#000;"));
    m_vtkWidget=new QVTKOpenGLStereoWidget(m_glContainer);
    m_vtkWidget->installEventFilter(this);
    m_vtkWidget->setMouseTracking(true);

    vtkNew<vtkGenericOpenGLRenderWindow> renderWindow;m_vtkWidget->setRenderWindow(renderWindow);
    m_renderer=vtkSmartPointer<vtkRenderer>::New();m_renderer->SetBackground(0.02,0.02,0.04);renderWindow->AddRenderer(m_renderer);
    m_corners.attach(m_renderer);
    vtkNew<vtkInteractorStyleTrackballCamera> style;m_vtkWidget->interactor()->SetInteractorStyle(style);
    m_vtkWidget->interactor()->SetDesiredUpdateRate(30.0);m_vtkWidget->interactor()->SetStillUpdateRate(0.001);

    m_renderVolume=makeRenderVolume();
    m_imageData=vtkSmartPointer<vtkImageData>::New();m_imageData->SetDimensions(m_renderVolume.width,m_renderVolume.height,m_renderVolume.depth);m_imageData->SetSpacing(m_renderVolume.spacingX,m_renderVolume.spacingY,m_renderVolume.spacingZ);m_imageData->AllocateScalars(VTK_SHORT,1);
    std::memcpy(m_imageData->GetScalarPointer(),m_renderVolume.voxels.data(),m_renderVolume.voxels.size()*sizeof(int16_t));

    // Flying edges → decimate 0.5 → smooth 20 iterations → smooth normals →
    // plain shaded actor (no per-vertex scalars; colour comes from the actor
    // property). Matches Horos SR defaults.
    m_contour=vtkSmartPointer<vtkFlyingEdges3D>::New();m_contour->SetInputData(m_imageData);m_contour->SetValue(0,m_isoValue);m_contour->ComputeNormalsOff();m_contour->ComputeGradientsOff();
    m_decimate=vtkSmartPointer<vtkDecimatePro>::New();m_decimate->SetInputConnection(m_contour->GetOutputPort());m_decimate->SetTargetReduction(0.5);m_decimate->SetPreserveTopology(true);
    m_smooth=vtkSmartPointer<vtkSmoothPolyDataFilter>::New();m_smooth->SetInputConnection(m_decimate->GetOutputPort());m_smooth->SetNumberOfIterations(20);
    m_normals=vtkSmartPointer<vtkPolyDataNormals>::New();m_normals->SetInputConnection(m_smooth->GetOutputPort());m_normals->SetFeatureAngle(120.0);
    m_mapper=vtkSmartPointer<vtkPolyDataMapper>::New();m_mapper->SetInputConnection(m_normals->GetOutputPort());m_mapper->ScalarVisibilityOff();
    m_actor=vtkSmartPointer<vtkActor>::New();m_actor->SetMapper(m_mapper);
    m_actor->GetProperty()->SetColor(1.0,1.0,1.0);m_actor->GetProperty()->SetAmbient(0.15);m_actor->GetProperty()->SetDiffuse(0.9);m_actor->GetProperty()->SetSpecular(0.3);m_actor->GetProperty()->SetSpecularPower(15.0);m_actor->GetProperty()->SetInterpolationToPhong();
    m_renderer->AddActor(m_actor);
    m_contour2=vtkSmartPointer<vtkFlyingEdges3D>::New();m_contour2->SetInputData(m_imageData);m_contour2->SetValue(0,m_isoValue2);m_contour2->ComputeNormalsOff();m_contour2->ComputeGradientsOff();
    m_decimate2=vtkSmartPointer<vtkDecimatePro>::New();m_decimate2->SetInputConnection(m_contour2->GetOutputPort());m_decimate2->SetTargetReduction(0.5);m_decimate2->SetPreserveTopology(true);
    m_smooth2=vtkSmartPointer<vtkSmoothPolyDataFilter>::New();m_smooth2->SetInputConnection(m_decimate2->GetOutputPort());m_smooth2->SetNumberOfIterations(20);
    m_normals2=vtkSmartPointer<vtkPolyDataNormals>::New();m_normals2->SetInputConnection(m_smooth2->GetOutputPort());m_normals2->SetFeatureAngle(120.0);
    m_mapper2=vtkSmartPointer<vtkPolyDataMapper>::New();m_mapper2->SetInputConnection(m_normals2->GetOutputPort());m_mapper2->ScalarVisibilityOff();
    m_actor2=vtkSmartPointer<vtkActor>::New();m_actor2->SetMapper(m_mapper2);
    m_actor2->GetProperty()->SetColor(0.9,0.75,0.55);m_actor2->GetProperty()->SetOpacity(0.45);m_actor2->SetVisibility(0);
    m_renderer->AddActor(m_actor2);

    // Horos SRView: annotated orientation cube, on by default, top-right.
    auto cube = vtkSmartPointer<vtkAnnotatedCubeActor>::New();
    cube->SetXPlusFaceText("L");
    cube->SetXMinusFaceText("R");
    cube->SetYPlusFaceText("P");
    cube->SetYMinusFaceText("A");
    cube->SetZPlusFaceText("S");
    cube->SetZMinusFaceText("I");
    cube->SetFaceTextScale(0.67);
    cube->GetXPlusFaceProperty()->SetColor(0, 0, 1);
    cube->GetXMinusFaceProperty()->SetColor(0, 0, 1);
    cube->GetYPlusFaceProperty()->SetColor(0, 1, 0);
    cube->GetYMinusFaceProperty()->SetColor(0, 1, 0);
    cube->GetZPlusFaceProperty()->SetColor(1, 0, 0);
    cube->GetZMinusFaceProperty()->SetColor(1, 0, 0);
    cube->SetTextEdgesVisibility(1);
    cube->SetCubeVisibility(1);
    cube->SetFaceTextVisibility(1);
    m_orientationWidget = vtkSmartPointer<vtkOrientationMarkerWidget>::New();
    m_orientationWidget->SetOrientationMarker(cube);
    m_orientationWidget->SetInteractor(m_vtkWidget->interactor());
    m_orientationWidget->SetViewport(0.90, 0.90, 1, 1);
    m_orientationWidget->InteractiveOff();

    QToolBar *tb = Horos3DChrome::addToolbar(this, QStringLiteral("3D SR"));
    auto *tools = new QWidget;
    auto *toolsLayout = new QHBoxLayout(tools);
    toolsLayout->setContentsMargins(0, 0, 0, 0);
    // Horos SR.xib mouse tools: Zoom, Rotate, Move, 3DRotate (default), 3DRotateCamera, Point.
    const char *toolIcons[] = {":/icons/Zoom.png", ":/icons/Rotate.png", ":/icons/Move.png", ":/icons/3DRotate.png", ":/icons/3DRotateCamera.png", ":/icons/Point.png"};
    const char *toolTips[] = {"Zoom", "Rotate", "Move", "3DRotate", "3DRotateCamera", "Point"};
    auto *toolGroup = new QButtonGroup(tools);
    toolGroup->setExclusive(true);
    for (int i = 0; i < 6; ++i) {
        auto *button = Horos3DChrome::toolButton(tools, QString::fromLatin1(toolIcons[i]), QString::fromLatin1(toolTips[i]), true);
        button->setChecked(i == 3);
        toolGroup->addButton(button, i);
        toolsLayout->addWidget(button);
    }
    tb->addWidget(Horos3DChrome::labeledItem(tb, tools, QStringLiteral("Mouse button function")));
    auto *mouseTools = new Viewport3DTools(m_vtkWidget, m_renderer, this);
    mouseTools->hooks.dragStarted = [this] { setFastRender(true); };
    mouseTools->hooks.dragFinished = [this] { setFastRender(false); m_vtkWidget->renderWindow()->Render(); };
    mouseTools->setTool(Viewport3DTools::Orbit);
    mouseTools->keepAnnotations(m_record.seriesKey, QStringLiteral("surface"));
    connect(toolGroup, &QButtonGroup::idClicked, mouseTools, [mouseTools](int id) {
        static const int tool[] = {Viewport3DTools::Zoom, Viewport3DTools::Roll, Viewport3DTools::Move,
                                   Viewport3DTools::Orbit, Viewport3DTools::CameraRotate, Viewport3DTools::Point};
        mouseTools->setTool(tool[id]);
    });
    // Horos Orientation is the cube toggle. The plane buttons live only under Orientations.
    auto *orientAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/OrientationWidget.png")), QStringLiteral("Orientation"));
    orientAction->setCheckable(true);
    orientAction->setChecked(true);
    orientAction->setToolTip(QStringLiteral("Show orientation cube"));
    connect(orientAction, &QAction::toggled, this, [this](bool on) {
        if (!m_orientationWidget)
            return;
        m_orientationCubeVisible = on;
        if (on)
            m_orientationWidget->On();
        else
            m_orientationWidget->Off();
        if (m_vtkWidget && m_vtkWidget->renderWindow())
            m_vtkWidget->renderWindow()->Render();
    });
    m_presetCombo = Horos3DChrome::popup(this, {QStringLiteral("Bone"), QStringLiteral("Soft Tissue"), QStringLiteral("Skin"), QStringLiteral("Dense Bone")});
    m_isoSlider = new QSlider(Qt::Horizontal, this);
    m_isoSlider->setRange(-1000, 3000);
    m_isoSlider->setValue(300);
    m_presetCombo->hide();
    m_isoSlider->hide();
    connect(m_presetCombo, &QComboBox::currentIndexChanged, this, [this](int i) { static const int iso[] = {300, 40, -500, 800}; m_isoSlider->setValue(iso[i]); });
    connect(m_isoSlider, &QSlider::valueChanged, this, [this](int v) { m_isoValue = v; rebuildSurface(); });
    auto *settingsAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Surface.png")), QStringLiteral("Surface Settings"));
    settingsAction->setToolTip(QStringLiteral("Change Surface Settings"));
    connect(settingsAction, &QAction::triggered, this, [this]() {
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("Quality"));
        auto *form = new QFormLayout(&dialog);
        auto *preset = Horos3DChrome::popup(&dialog, {QStringLiteral("Bone"), QStringLiteral("Soft Tissue"), QStringLiteral("Skin"), QStringLiteral("Dense Bone")});
        preset->setCurrentIndex(m_presetCombo->currentIndex());
        auto *iso = new QSlider(Qt::Horizontal, &dialog);
        iso->setRange(-1000, 3000);
        iso->setValue(m_isoSlider->value());
        form->addRow(QStringLiteral("Pixel value:"), iso);
        form->addRow(QStringLiteral("Predefined values:"), preset);
        auto *smooth = new QSlider(Qt::Horizontal, &dialog);
        smooth->setRange(0, 40);
        smooth->setValue(m_smoothIterations);
        auto *opacity = new QSlider(Qt::Horizontal, &dialog);
        opacity->setRange(10, 100);
        opacity->setValue(m_surfaceOpacity);
        form->addRow(QStringLiteral("Smooth:"), smooth);
        form->addRow(QStringLiteral("Opacity:"), opacity);
        auto *second = new QCheckBox(QStringLiteral("Second iso-contour"), &dialog);
        second->setChecked(m_secondContour);
        auto *iso2 = new QSlider(Qt::Horizontal, &dialog);
        iso2->setRange(-1000, 3000);
        iso2->setValue(int(m_isoValue2));
        auto *resolution = new QSlider(Qt::Horizontal, &dialog);
        resolution->setRange(0, 90);
        resolution->setValue(int(m_decimateReduction * 100.0));
        auto *color = new QPushButton(QStringLiteral("Surface Color"), &dialog);
        form->addRow(QString(), second);
        form->addRow(QStringLiteral("Second pixel value:"), iso2);
        form->addRow(QStringLiteral("Decimate %:"), resolution);
        form->addRow(QString(), color);
        QColor chosen(int(m_surfaceRed * 255.0), int(m_surfaceGreen * 255.0), int(m_surfaceBlue * 255.0));
        connect(color, &QPushButton::clicked, &dialog, [&dialog, &chosen]() {
            const QColor next = QColorDialog::getColor(chosen, &dialog, QStringLiteral("Surface Color"));
            if (next.isValid())
                chosen = next;
        });
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form->addRow(buttons);
        connect(preset, &QComboBox::currentIndexChanged, iso, [iso](int i) { static const int values[] = {300, 40, -500, 800}; iso->setValue(values[i]); });
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted)
            return;
        m_presetCombo->setCurrentIndex(preset->currentIndex());
        m_isoSlider->setValue(iso->value());
        m_smoothIterations = smooth->value();
        m_surfaceOpacity = opacity->value();
        m_secondContour = second->isChecked();
        m_isoValue2 = iso2->value();
        m_decimateReduction = resolution->value() / 100.0;
        m_surfaceRed = chosen.redF();
        m_surfaceGreen = chosen.greenF();
        m_surfaceBlue = chosen.blueF();
        if (m_smooth)
            m_smooth->SetNumberOfIterations(m_smoothIterations);
        if (m_smooth2)
            m_smooth2->SetNumberOfIterations(m_smoothIterations);
        if (m_decimate)
            m_decimate->SetTargetReduction(m_decimateReduction);
        if (m_decimate2)
            m_decimate2->SetTargetReduction(m_decimateReduction);
        if (m_actor) {
            m_actor->GetProperty()->SetOpacity(m_surfaceOpacity / 100.0);
            m_actor->GetProperty()->SetColor(m_surfaceRed, m_surfaceGreen, m_surfaceBlue);
        }
        if (m_actor2)
            m_actor2->SetVisibility(m_secondContour ? 1 : 0);
        rebuildSurface();
    });
    auto *stl = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Export.png")), QStringLiteral("Export 3D-SR"));
    connect(stl, &QAction::triggered, this, &SurfaceRenderWindow::exportStl);
    auto *spacer = new QWidget(tb);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);
    auto *stereoAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/windows.png")), QStringLiteral("Stereo"));
    stereoAction->setCheckable(true);
    connect(stereoAction, &QAction::toggled, this, [this](bool on) {
        if (!m_vtkWidget || !m_vtkWidget->renderWindow())
            return;
        m_vtkWidget->renderWindow()->SetStereoRender(on);
        m_vtkWidget->renderWindow()->SetStereoTypeToAnaglyph();
        m_vtkWidget->renderWindow()->Render();
    });
    auto *roiAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/ROIManager.png")), QStringLiteral("ROI Manager"));
    connect(roiAction, &QAction::triggered, this, [this]() {
        QWidget *widget = parentWidget();
        while (widget) {
            if (auto *viewer = qobject_cast<ViewerWindow *>(widget)) {
                viewer->runCommand(QStringLiteral("roi.manager"));
                return;
            }
            widget = widget->parentWidget();
        }
        QMessageBox::information(this, QStringLiteral("ROI Manager"), QStringLiteral("Open the 2D viewer to manage ROIs."));
    });
    auto *movieAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/QTExport.png")), QStringLiteral("Movie Export"));
    connect(movieAction, &QAction::triggered, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Movie Export"));
        if (dir.isEmpty() || !m_renderer)
            return;
        vtkCamera *camera = m_renderer->GetActiveCamera();
        for (int i = 0; i < 36; ++i) {
            if (camera)
                camera->Azimuth(10.0);
            if (m_vtkWidget && m_vtkWidget->renderWindow())
                m_vtkWidget->renderWindow()->Render();
            Viewport3DTools::grabView(m_vtkWidget).save(dir + QStringLiteral("/frame-%1.png").arg(i, 3, 10, QLatin1Char('0')));
        }
        QMessageBox::information(this, QStringLiteral("Movie Export"), QStringLiteral("Saved 36 frames to %1").arg(dir));
    });
    auto *dicomAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Export.png")), QStringLiteral("DICOM File"));
    // The export panel writes the view as a DICOM file or an image.
    auto *capture = new ScreenCaptureSession(this, m_record);
    connect(dicomAction, &QAction::triggered, this, [this, capture]() { capture->captureWidget(m_glContainer); });
    auto *orient = new QWidget;
    auto *orientLayout = new QHBoxLayout(orient);
    orientLayout->setContentsMargins(0, 0, 0, 0);
    const char *orientIcons[] = {":/icons/AxialSmall.png", ":/icons/CorSmall.png", ":/icons/SagSmall.png", ":/icons/SagSmallOpposite.png"};
    const char *orientTips[] = {"Axial", "Coronal", "Sagittal", "Sagittal Opposite"};
    for (int i = 0; i < 4; ++i) {
        auto *button = Horos3DChrome::toolButton(orient, QString::fromLatin1(orientIcons[i]), QString::fromLatin1(orientTips[i]), false);
        orientLayout->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, i]() {
            if (!m_renderer) return;
            vtkCamera *camera = m_renderer->GetActiveCamera();
            if (!camera) return;
            const double distance = camera->GetDistance();
            camera->SetFocalPoint(0, 0, 0);
            if (i == 0) { camera->SetPosition(0, 0, -1); camera->SetViewUp(0, -1, 0); }
            else if (i == 1) { camera->SetPosition(0, -1, 0); camera->SetViewUp(0, 0, 1); }
            else if (i == 2) { camera->SetPosition(1, 0, 0); camera->SetViewUp(0, 0, 1); }
            else { camera->SetPosition(-1, 0, 0); camera->SetViewUp(0, 0, 1); }
            camera->ComputeViewPlaneNormal();
            camera->OrthogonalizeViewUp();
            if (i != 1) camera->Dolly(1.5);
            m_renderer->ResetCamera();
            double center[3], normal[3];
            camera->GetFocalPoint(center);
            camera->GetViewPlaneNormal(normal);
            camera->SetPosition(center[0] + distance * normal[0], center[1] + distance * normal[1], center[2] + distance * normal[2]);
            fitParallelSurface(m_renderer, m_actor, 0.90);
            m_renderer->ResetCameraClippingRange();
            if (m_vtkWidget && m_vtkWidget->renderWindow()) m_vtkWidget->renderWindow()->Render();
        });
    }
    tb->addWidget(Horos3DChrome::labeledItem(tb, orient, QStringLiteral("Orientations")));
    auto *flyAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/FlyThru.png")), QStringLiteral("Fly Thru"));
    flyAction->setCheckable(true);
    auto *flyTimer = new QTimer(this);
    flyTimer->setInterval(40);
    connect(flyTimer, &QTimer::timeout, this, [this]() {
        if (!m_renderer)
            return;
        if (vtkCamera *camera = m_renderer->GetActiveCamera())
            camera->Azimuth(2.0);
        if (m_vtkWidget && m_vtkWidget->renderWindow())
            m_vtkWidget->renderWindow()->Render();
    });
    connect(flyAction, &QAction::toggled, this, [flyTimer](bool on) {
        if (on)
            flyTimer->start();
        else
            flyTimer->stop();
    });
    auto *colorPopup = Horos3DChrome::popup(tb, {QStringLiteral("Bone"), QStringLiteral("White"), QStringLiteral("Skin")});
    connect(colorPopup, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_actor)
            return;
        if (index == 1)
            m_actor->GetProperty()->SetColor(1.0, 1.0, 1.0);
        else if (index == 2)
            m_actor->GetProperty()->SetColor(0.86, 0.68, 0.58);
        else
            m_actor->GetProperty()->SetColor(0.92, 0.88, 0.78);
        if (m_vtkWidget && m_vtkWidget->renderWindow())
            m_vtkWidget->renderWindow()->Render();
    });
    tb->addWidget(Horos3DChrome::labeledItem(tb, colorPopup, QStringLiteral("Color")));

    // Restore crisp rendering shortly after the last wheel tick.
    m_dprRestoreTimer=new QTimer(this);m_dprRestoreTimer->setSingleShot(true);m_dprRestoreTimer->setInterval(350);
    connect(m_dprRestoreTimer,&QTimer::timeout,this,[this]{setFastRender(false);});

    resetCamera();
    syncOverlayGeometry();
}

void SurfaceRenderWindow::resetCamera()
{
    if(!m_renderer)return;
    vtkCamera *camera=m_renderer->GetActiveCamera();
    if(!camera)return;

    // Horos SRView resetImage, then saView. Default surface view is sagittal.
    camera->SetParallelProjection(true);
    camera->SetViewAngle(30.0);
    if (m_vtkWidget && m_vtkWidget->renderWindow() && m_vtkWidget->width() > 40 && m_vtkWidget->height() > 40) {
        const qreal dpr = m_vtkWidget->devicePixelRatioF();
        m_vtkWidget->renderWindow()->SetSize(std::max(1, int(std::lround(m_vtkWidget->width() * dpr))),
                                             std::max(1, int(std::lround(m_vtkWidget->height() * dpr))));
    }
    camera->SetViewUp(0,1,0);
    camera->SetFocalPoint(0,0,0);
    camera->SetPosition(0,0,1);
    camera->SetRoll(180);
    camera->Dolly(1.5);
    m_renderer->ResetCamera();

    const double distance = camera->GetDistance();
    camera->SetFocalPoint(0,0,0);
    camera->SetPosition(1,0,0);
    camera->ComputeViewPlaneNormal();
    camera->SetViewUp(0,0,1);
    camera->OrthogonalizeViewUp();
    camera->Dolly(1.5);
    m_renderer->ResetCamera();
    double center[3], normal[3];
    camera->GetFocalPoint(center);
    camera->GetViewPlaneNormal(normal);
    camera->SetPosition(center[0]+distance*normal[0], center[1]+distance*normal[1], center[2]+distance*normal[2]);
    fitParallelSurface(m_renderer, m_actor, 0.90);
    m_renderer->ResetCameraClippingRange();
}

void SurfaceRenderWindow::resizeEvent(QResizeEvent *event){QMainWindow::resizeEvent(event);syncOverlayGeometry();}
void SurfaceRenderWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    syncOverlayGeometry();
    if (m_vtkWidget && m_vtkWidget->renderWindow()) {
        m_vtkWidget->renderWindow()->Render();
        if (m_orientationWidget && m_orientationCubeVisible && !m_orientationWidget->GetEnabled())
            m_orientationWidget->On();
        m_vtkWidget->update();
        QTimer::singleShot(120, this, [this]() {
            syncOverlayGeometry();
            if (m_vtkWidget && m_vtkWidget->renderWindow()) {
                resetCamera();
                if (m_orientationWidget && m_orientationCubeVisible)
                    m_orientationWidget->On();
                m_vtkWidget->renderWindow()->Render();
                m_vtkWidget->update();
            }
        });
    }
}
void SurfaceRenderWindow::syncOverlayGeometry(){if(!m_glContainer)return;m_vtkWidget->setGeometry(m_glContainer->rect());refreshCornerOverlay();}

void SurfaceRenderWindow::refreshCornerOverlay()
{
    if(!m_vtkWidget)return;
    // OsiriX surface rendering keeps the orientation cube, not the 2D study metadata.
    ViewerCornerText text;
    text.enabled=false;
    m_corners.setText(text,{},m_vtkWidget->width(),m_vtkWidget->height());
    if(m_vtkWidget->renderWindow())m_vtkWidget->renderWindow()->Render();
}

void SurfaceRenderWindow::setFastRender(bool fast)
{
    if(!m_vtkWidget)return;
    const double want=fast?1.0:0.0; // 0 = native widget DPR (crisp still)
    if(m_vtkWidget->customDevicePixelRatio()!=want)m_vtkWidget->setCustomDevicePixelRatio(want);
}

bool SurfaceRenderWindow::eventFilter(QObject *obj, QEvent *event)
{
    if(obj!=m_vtkWidget)return QMainWindow::eventFilter(obj,event);
    // Any button drag → low-res frames for the whole gesture; crisp on release.
    if(event->type()==QEvent::MouseButtonPress){setFastRender(true);return QMainWindow::eventFilter(obj,event);}
    if(event->type()==QEvent::MouseButtonRelease){setFastRender(false);return QMainWindow::eventFilter(obj,event);}
    if(event->type()==QEvent::Wheel){setFastRender(true);m_dprRestoreTimer->start();}
    if(event->type()==QEvent::Resize)refreshCornerOverlay();
    return QMainWindow::eventFilter(obj,event);
}

void SurfaceRenderWindow::rebuildSurface()
{
    if(!m_contour)return;
    m_contour->SetValue(0,m_isoValue);m_contour->Update();
    if (m_contour2 && m_secondContour) {
        m_contour2->SetValue(0, m_isoValue2);
        m_contour2->Update();
    }
    m_vtkWidget->renderWindow()->Render();
}

void SurfaceRenderWindow::exportStl()
{
    if(!m_contour)return;
    const QString fn=QFileDialog::getSaveFileName(this,QStringLiteral("Export STL"),QStringLiteral("surface.stl"),QStringLiteral("STL mesh (*.stl)"));
    if(fn.isEmpty())return;
    m_contour->Update();
    vtkNew<vtkSTLWriter> writer;writer->SetFileName(fn.toUtf8().constData());writer->SetInputData(m_contour->GetOutput());writer->Write();
    if(writer->GetErrorCode())QMessageBox::warning(this,QStringLiteral("3D SR"),QStringLiteral("Could not write %1").arg(fn));
}
