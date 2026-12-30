#include "VolumeRenderWindow.h"
#include "Horos3DChrome.h"
#include "Viewport3DTools.h"
#include "SeriesState.h"
#include "ScreenCapture.h"
#include "HorosVrCluts.h"
#include "ViewerOverlay.h"

#include <QCoreApplication>
#include <QAction>
#include <QFileDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QAbstractButton>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QProgressDialog>
#include <QKeySequence>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSize>
#include <QSlider>
#include <QTimer>
#include <QButtonGroup>
#include <QCheckBox>
#include <QGridLayout>
#include <QRadioButton>
#include <QMenuBar>
#include <QToolBar>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QListWidget>
#include <QSettings>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QToolButton>
#include <QVBoxLayout>
#include <QMetaObject>

#include <QVTKOpenGLStereoWidget.h>
#include <vtkGPUVolumeRayCastMapper.h>
#include <vtkObjectFactory.h>
#include <QThread>
#include <QtConcurrentMap>
#include <vtkAnnotatedCubeActor.h>
#include <vtkCallbackCommand.h>
#include <vtkCamera.h>
#include <vtkMath.h>
#include <vtkOrientationMarkerWidget.h>
#include <vtkProperty.h>
#include <vtkCoordinate.h>
#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkInteractorStyleTrackballCamera.h>
#include <vtkMatrix4x4.h>
#include <vtkNew.h>
#include <vtkPolyDataMapper2D.h>
#include <vtkProperty2D.h>
#include <vtkRenderWindow.h>
#include <vtkRenderWindowInteractor.h>

#include <algorithm>
#include <cmath>
#include <cstring>

// Lasso points are captured with an event filter on the VTK widget and drawn
// with a vtkActor2D in display coordinates — a QWidget overlay on top of the
// native GL surface cannot composite and renders as a black rectangle.

static void fitParallelCamera(vtkRenderer *renderer, vtkVolume *actor, double fill)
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

DicomImageReader::VolumeData VolumeRenderWindow::makeRenderVolume(int quality) const
{
    int factorXY=1,factorZ=1;
    if(quality==0){
        factorXY=(m_volume.width>=384&&m_volume.height>=384)?3:(m_volume.width>=256?2:1);
        factorZ=(m_volume.depth>300)?3:((m_volume.depth>140)?2:1);
    }else if(quality==1){
        factorXY=(m_volume.width>=384&&m_volume.height>=384)?2:1;
        factorZ=(m_volume.depth>260)?2:1;
    }
    return downsampleXYZ(m_volume,factorXY,factorZ);
}

VolumeRenderWindow::~VolumeRenderWindow()
{
    if (m_orientationWidget)
        m_orientationWidget->Off();
}

namespace
{
// vtkSmartVolumeMapper ties the GPU ray step to the voxel size and ignores
// SetSampleDistance. Unlocking it lets a drag use a longer step.
class RayStepVolumeMapper : public vtkSmartVolumeMapper
{
public:
    static RayStepVolumeMapper *New();
    vtkTypeMacro(RayStepVolumeMapper, vtkSmartVolumeMapper);
    void lockRayStep(bool locked) { this->GPUMapper->SetLockSampleDistanceToInputSpacing(locked); }
};
vtkStandardNewMacro(RayStepVolumeMapper);
}

VolumeRenderWindow::VolumeRenderWindow(const StudyRecord &record,QWidget *parent):QMainWindow(parent),m_record(record)
{
    setAttribute(Qt::WA_DeleteOnClose);setWindowTitle(QStringLiteral("3D Volume Rendering: %1 — Radiova").arg(record.displaySeries()));resize(980,760);
    Horos3DChrome::addMenuBar(this, QStringLiteral("3D Viewer"));
    if(!m_reader.loadSeries(record.filePaths)){QMessageBox::warning(this,"3D",m_reader.errorString());QMetaObject::invokeMethod(this,"close",Qt::QueuedConnection);return;}
    QProgressDialog progress(QStringLiteral("Building 3D volume…"),QString(),0,100,this);progress.setWindowModality(Qt::WindowModal);progress.setMinimumDuration(200);
    m_volume=m_reader.buildVolume(record.rowSpacing,record.columnSpacing,[&](int done,int total){progress.setValue(done*100/total);QCoreApplication::processEvents();});
    if(!m_volume.valid()){QMessageBox::information(this,"3D",QStringLiteral("3D rendering requires a multi-slice grayscale series (at least 2 slices)."));QMetaObject::invokeMethod(this,"close",Qt::QueuedConnection);return;}

    m_glContainer=new QWidget(this);setCentralWidget(m_glContainer);
    m_glContainer->setAutoFillBackground(true);
    m_glContainer->setStyleSheet(QStringLiteral("background:#000;"));
    m_vtkWidget=new QVTKOpenGLStereoWidget(m_glContainer);
    m_vtkWidget->installEventFilter(this);
    // Mouse input lands on the embedded native window, which hands every event
    // to the VTK camera even when a filter on the widget swallowed it. Only a
    // filter on the window itself can keep the volume still during a tool drag.
    m_vtkWidget->embeddedOpenGLWindow()->installEventFilter(this);

    vtkNew<vtkGenericOpenGLRenderWindow> renderWindow;m_vtkWidget->setRenderWindow(renderWindow);
    m_renderer=vtkSmartPointer<vtkRenderer>::New();m_renderer->SetBackground(0,0,0);renderWindow->AddRenderer(m_renderer);
    m_vtkWidget->setMouseTracking(true);
    m_corners.attach(m_renderer);
    vtkNew<vtkInteractorStyleTrackballCamera> style;m_vtkWidget->interactor()->SetInteractorStyle(style);
    m_vtkWidget->interactor()->SetDesiredUpdateRate(0.001);m_vtkWidget->interactor()->SetStillUpdateRate(0.001);

    m_renderVolume=makeRenderVolume(m_qualityIndex);m_originalVoxels=m_renderVolume.voxels;
    m_imageData=vtkSmartPointer<vtkImageData>::New();m_imageData->SetDimensions(m_renderVolume.width,m_renderVolume.height,m_renderVolume.depth);m_imageData->SetSpacing(m_renderVolume.spacingX,m_renderVolume.spacingY,m_renderVolume.spacingZ);m_imageData->AllocateScalars(VTK_SHORT,1);
    std::memcpy(m_imageData->GetScalarPointer(),m_renderVolume.voxels.data(),m_renderVolume.voxels.size()*sizeof(int16_t));

    m_mapper=vtkSmartPointer<RayStepVolumeMapper>::New();m_mapper->SetInputData(m_imageData);m_mapper->SetRequestedRenderModeToGPU();
    m_mapper->SetAutoAdjustSampleDistances(0);m_mapper->SetInteractiveAdjustSampleDistances(0);m_mapper->SetUseJittering(0);m_mapper->SetSampleDistance(-1.0f);
    m_shadingEnabled=QSettings().value(QStringLiteral("viewer/3dShading"),true).toBool();
    m_property=vtkSmartPointer<vtkVolumeProperty>::New();m_property->SetDisableGradientOpacity(1);m_property->SetInterpolationTypeToLinear();m_property->SetShade(m_shadingEnabled ? 1 : 0);m_property->SetAmbient(0.2);m_property->SetDiffuse(0.8);m_property->SetSpecular(0.3);m_property->SetSpecularPower(15.0);
    m_color=vtkSmartPointer<vtkColorTransferFunction>::New();m_opacity=vtkSmartPointer<vtkPiecewiseFunction>::New();m_property->SetColor(m_color);m_property->SetScalarOpacity(m_opacity);
    m_actor=vtkSmartPointer<vtkVolume>::New();m_actor->SetMapper(m_mapper);m_actor->SetProperty(m_property);m_renderer->AddVolume(m_actor);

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

    m_clipPlanes=vtkSmartPointer<vtkPlanes>::New();m_boxRep=vtkSmartPointer<vtkBoxRepresentation>::New();m_boxRep->SetPlaceFactor(1.0);m_boxRep->PlaceWidget(m_imageData->GetBounds());m_boxWidget=vtkSmartPointer<vtkBoxWidget2>::New();m_boxWidget->SetInteractor(m_vtkWidget->interactor());m_boxWidget->SetRepresentation(m_boxRep);
    vtkNew<vtkCallbackCommand> cropCallback;cropCallback->SetCallback(&VolumeRenderWindow::boxInteraction);cropCallback->SetClientData(this);m_boxWidget->AddObserver(vtkCommand::InteractionEvent,cropCallback);
    vtkNew<vtkCallbackCommand> startInteractionCallback;startInteractionCallback->SetCallback(&VolumeRenderWindow::interactionStateChanged);startInteractionCallback->SetClientData(this);m_vtkWidget->interactor()->AddObserver(vtkCommand::StartInteractionEvent,startInteractionCallback);
    vtkNew<vtkCallbackCommand> endInteractionCallback;endInteractionCallback->SetCallback(&VolumeRenderWindow::interactionStateChanged);endInteractionCallback->SetClientData(this);m_vtkWidget->interactor()->AddObserver(vtkCommand::EndInteractionEvent,endInteractionCallback);

    QToolBar *tb = Horos3DChrome::addToolbar(this, QStringLiteral("3D"));
    auto *tools = new QWidget;
    auto *toolsLayout = new QHBoxLayout(tools);
    toolsLayout->setContentsMargins(0, 0, 0, 0);
    toolsLayout->setSpacing(0);
    const char *toolIcons[] = {":/icons/WLWW.png", ":/icons/Move.png", ":/icons/Zoom.png", ":/icons/Rotate.png", ":/icons/3DRotate.png", ":/icons/3DRotateCamera.png", ":/icons/Length.png", ":/icons/Point.png", ":/icons/Oval.png", ":/icons/3DCut.png", ":/icons/Brush.png", ":/icons/Arrow.png"};
    const char *toolTips[] = {"Window Level (Option + click)", "Move (Apple + click)", "Zoom (Right button or shift + click)", "Rotate (Apple + Option + click)", "Rotate around the focal point", "Rotate the camera", "Measurement", "3D Point", "Oval ROI", "Sculpt: draw around the part to remove", "Click on a bone to remove it", "Arrow"};
    m_toolGroup = new QButtonGroup(tools);
    m_toolGroup->setExclusive(true);
    for (int i = 0; i < 12; ++i) {
        auto *button = Horos3DChrome::toolButton(tools, QString::fromLatin1(toolIcons[i]), QString::fromLatin1(toolTips[i]), true);
        button->setFixedSize(20, 28);
        button->setIconSize(QSize(16, 16));
        button->setChecked(i == 4);
        m_toolGroup->addButton(button, i);
        toolsLayout->addWidget(button);
    }
    connect(m_toolGroup, &QButtonGroup::idClicked, this, [this](int id) { setMouseTool(id); });
    tb->addWidget(Horos3DChrome::labeledItem(tb, tools, QStringLiteral("Mouse button function")));

    auto *modeView = new QWidget;
    auto *modeLayout = new QVBoxLayout(modeView);
    modeLayout->setContentsMargins(2, 0, 2, 0);
    modeLayout->setSpacing(0);
    auto *vrMode = new QRadioButton(QStringLiteral("VR"), modeView);
    auto *mipMode = new QRadioButton(QStringLiteral("MIP"), modeView);
    vrMode->setChecked(true);
    modeLayout->addWidget(vrMode);
    modeLayout->addWidget(mipMode);
    connect(vrMode, &QRadioButton::toggled, this, [this](bool on) {
        if (on && m_presetCombo) m_presetCombo->setCurrentIndex(2);
    });
    connect(mipMode, &QRadioButton::toggled, this, [this](bool on) {
        if (on && m_presetCombo) m_presetCombo->setCurrentIndex(6);
    });
    tb->addWidget(Horos3DChrome::labeledItem(tb, modeView, QStringLiteral("Rendering Mode")))->setVisible(false);

    auto *wlView = new QWidget;
    wlView->setFixedSize(200, 54);
    auto *wlForm = new QVBoxLayout(wlView);
    wlForm->setContentsMargins(0, 0, 0, 0);
    wlForm->setSpacing(1);
    auto addWlRow = [&](const QString &caption, QComboBox *combo) {
        auto *row = new QWidget(wlView);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(2);
        auto *label = new QLabel(caption, row);
        label->setFixedWidth(48);
        label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        label->setStyleSheet(QStringLiteral("font-size:10px;"));
        combo->setFixedSize(146, 16);
        row->setFixedHeight(17);
        rowLayout->addWidget(label);
        rowLayout->addWidget(combo);
        wlForm->addWidget(row);
    };
    m_presetCombo = Horos3DChrome::popup(this, {QStringLiteral("Default WL & WW"), QStringLiteral("Full dynamic"), QStringLiteral("Standard"), QStringLiteral("Bone + Skin"), QStringLiteral("Yellow Bone"), QStringLiteral("Vascular"), QStringLiteral("3D MIP"), QStringLiteral("3D MinIP"), QStringLiteral("Airways"), QStringLiteral("Soft + Skin"), QStringLiteral("Glossy")});
    m_presetCombo->hide();
    connect(m_presetCombo, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= kBuiltInPresets) {
            applyPresetState(QJsonDocument::fromJson(m_presetCombo->itemData(i).toByteArray()).object());
            return;
        }
        m_presetIndex = i <= 1 ? 0 : i - 2;
        m_shift = m_ww = 0;
        m_clutChosen = m_opacityChosen = m_userShading = false;
        m_clutIndex = 1;
        m_linearOpacity = false;
        m_clutPopup->setCurrentIndex(1);
        m_opacityPopup->setCurrentIndex(1);
        m_wlPopup->setCurrentIndex(1);
        updateTransferFunctions();
        if (i == 1)
            chooseWindow(2);
    });
    auto *wlPopup = m_wlPopup = Horos3DChrome::popup(wlView, {QStringLiteral("Other"), QStringLiteral("Default WL & WW"), QStringLiteral("Full dynamic"), QStringLiteral("Add Current WL/WW"), QStringLiteral("Set WL/WW Manually")});
    auto *clutPopup = Horos3DChrome::popup(wlView, {QStringLiteral("No CLUT"), QStringLiteral("VR Muscles-Bones"), QStringLiteral("VR Bones"), QStringLiteral("B/W Inverse")});
    auto *opacityPopup = Horos3DChrome::popup(wlView, {QStringLiteral("Linear Table"), QStringLiteral("Logarithmic Inverse Table"), QStringLiteral("Add an Opacity Table")});
    m_clutPopup = clutPopup;
    m_opacityPopup = opacityPopup;
    clutPopup->setCurrentIndex(1);
    opacityPopup->setCurrentIndex(1);
    // Radiova has no opacity table editor.
    if (auto *model = qobject_cast<QStandardItemModel *>(opacityPopup->model()))
        model->item(2)->setEnabled(false);
    wlPopup->setCurrentIndex(1);
    for (const QString &saved : QSettings().value(QStringLiteral("vr/windowPresets")).toStringList())
        wlPopup->addItem(saved.section(QLatin1Char('\t'), 0, 0), saved);
    connect(wlPopup, &QComboBox::activated, this, &VolumeRenderWindow::chooseWindow);
    addWlRow(QStringLiteral("WL/WW:"), wlPopup);
    addWlRow(QStringLiteral("CLUT:"), clutPopup);
    addWlRow(QStringLiteral("Opacity:"), opacityPopup);
    connect(clutPopup, &QComboBox::activated, this, [this](int i) { m_clutIndex = i; m_clutChosen = true; updateTransferFunctions(); });
    connect(opacityPopup, &QComboBox::activated, this, [this](int i) { m_linearOpacity = i == 0; m_opacityChosen = true; updateTransferFunctions(); });
    tb->addWidget(Horos3DChrome::labeledItem(tb, wlView, QStringLiteral("WL/WW & CLUT & Opacity")));

    m_presetCombo->setParent(tb);
    m_presetCombo->setFixedWidth(118);
    refreshPresetList();
    m_presetCombo->show();
    tb->addWidget(Horos3DChrome::labeledItem(tb, m_presetCombo, QStringLiteral("3D Presets")));

    auto *quality = Horos3DChrome::popup(tb, {QStringLiteral("Coarse"), QStringLiteral("Fine")});
    quality->setCurrentIndex(1);
    quality->setFixedWidth(72);
    connect(quality, &QComboBox::currentIndexChanged, this, [this](int i) { m_qualityIndex = i == 0 ? 0 : 2; applyQualitySettings(); rebuildRenderVolume(); });
    tb->addWidget(Horos3DChrome::labeledItem(tb, quality, QStringLiteral("Level of Detail")));

    auto *bestAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/BestRendering.png")), QStringLiteral("Best"));
    connect(bestAction, &QAction::triggered, this, [this, quality]() {
        m_qualityIndex = 2;
        quality->setCurrentIndex(1);
        applyQualitySettings();
        rebuildRenderVolume();
    });

    auto *screenCapture = new ScreenCaptureSession(this, m_record);
    auto *screenshotButton = Horos3DChrome::toolButton(tb, QStringLiteral(":/icons/ScreenCapture.png"), QStringLiteral("Capture selected portion"), true);
    screenshotButton->setFixedSize(34, 32);
    screenshotButton->setIconSize(QSize(26, 26));
    tb->addWidget(Horos3DChrome::labeledItem(tb, screenshotButton, QStringLiteral("Screenshot")));
    connect(screenshotButton, &QToolButton::toggled, screenCapture, &ScreenCaptureSession::setArmed);
    connect(screenCapture, &ScreenCaptureSession::armedChanged, screenshotButton, &QToolButton::setChecked);
    screenCapture->watch(m_glContainer);

    auto *engineView = new QWidget;
    auto *engineLayout = new QVBoxLayout(engineView);
    engineLayout->setContentsMargins(2, 0, 2, 0);
    engineLayout->setSpacing(0);
    auto *cpuEngine = new QRadioButton(QStringLiteral("CPU"), engineView);
    auto *glEngine = new QRadioButton(QStringLiteral("OpenGL"), engineView);
    auto *metalEngine = new QRadioButton(QStringLiteral("Metal"), engineView);
    cpuEngine->setStyleSheet(QStringLiteral("font-size:10px;"));
    glEngine->setStyleSheet(QStringLiteral("font-size:10px;"));
    metalEngine->setStyleSheet(QStringLiteral("font-size:10px;"));
    metalEngine->setEnabled(false);
    metalEngine->setToolTip(QStringLiteral("Metal is only available on macOS"));
    glEngine->setChecked(true);
    engineLayout->addWidget(cpuEngine);
    engineLayout->addWidget(glEngine);
    engineLayout->addWidget(metalEngine);
    connect(cpuEngine, &QRadioButton::toggled, this, [this](bool on) {
        if (on && m_mapper)
            m_mapper->SetRequestedRenderModeToRayCast();
        if (m_vtkWidget && m_vtkWidget->renderWindow())
            m_vtkWidget->renderWindow()->Render();
    });
    connect(glEngine, &QRadioButton::toggled, this, [this](bool on) {
        if (on && m_mapper)
            m_mapper->SetRequestedRenderModeToGPU();
        if (m_vtkWidget && m_vtkWidget->renderWindow())
            m_vtkWidget->renderWindow()->Render();
    });
    tb->addWidget(Horos3DChrome::labeledItem(tb, engineView, QStringLiteral("Engine")));

    auto *shadows = new QSlider(Qt::Horizontal, tb);
    shadows->setRange(0, 100);
    shadows->setValue(0);
    shadows->setFixedWidth(42);
    connect(shadows, &QSlider::valueChanged, this, [this](int value) { m_shadows = value; updateTransferFunctions(); });
    m_shadowSlider = shadows;
    tb->addWidget(Horos3DChrome::labeledItem(tb, shadows, QStringLiteral("Shadows")));

    auto *cropAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/Cropping.png")), QStringLiteral("Crop"));
    cropAction->setCheckable(true);
    cropAction->setToolTip(QStringLiteral("Show and manipulate cropping cube"));
    connect(cropAction, &QAction::triggered, this, [this](bool on) { if (on) m_boxWidget->On(); else m_boxWidget->Off(); m_vtkWidget->renderWindow()->Render(); });

    auto *orientAction = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/OrientationWidget.png")), QStringLiteral("Orientation"));
    orientAction->setCheckable(true);
    orientAction->setChecked(true);
    orientAction->setToolTip(QStringLiteral("Show orientation cube"));
    connect(orientAction, &QAction::toggled, this, [this](bool on) {
        m_orientationCubeVisible = on;
        if (!m_orientationWidget)
            return;
        if (on)
            m_orientationWidget->On();
        else
            m_orientationWidget->Off();
        if (m_vtkWidget && m_vtkWidget->renderWindow())
            m_vtkWidget->renderWindow()->Render();
    });

    auto *shadeView = new QWidget;
    shadeView->setFixedSize(148, 48);
    auto *shadeLayout = new QGridLayout(shadeView);
    shadeLayout->setContentsMargins(1, 0, 1, 0);
    shadeLayout->setSpacing(1);
    auto *shade = m_shadeBox = new QCheckBox(QStringLiteral("Shading"), shadeView);
    shade->setChecked(m_shadingEnabled);
    shade->setStyleSheet(QStringLiteral("font-size:10px;"));
    auto *shadeEdit = new QPushButton(QStringLiteral("Edit"), shadeView);
    shadeEdit->setFixedSize(32, 16);
    m_shadeValues = new QLabel(QStringLiteral("Ambient: 0.2\nDiffuse: 0.8\nSpecular: 0.3-15"), shadeView);
    m_shadeValues->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_shadeValues->setFixedWidth(72);
    m_shadeValues->setStyleSheet(QStringLiteral("font-size:8px;"));
    shadeLayout->addWidget(shade, 0, 0);
    shadeLayout->addWidget(m_shadeValues, 0, 1, 2, 1);
    shadeLayout->addWidget(shadeEdit, 1, 0);
    connect(shade, &QCheckBox::toggled, this, [this](bool on) {
        m_shadingEnabled = on;
        if (m_property)
            m_property->SetShade(on ? 1 : 0);
        if (m_vtkWidget && m_vtkWidget->renderWindow())
            m_vtkWidget->renderWindow()->Render();
    });
    connect(shadeEdit, &QPushButton::clicked, this, [this]() {
        if (!m_property)
            return;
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
        auto *specularPower = makeSpin(m_property->GetSpecularPower(), 128.0, 1, 1.0);
        form->addRow(QStringLiteral("Ambient Coefficent:"), ambient);
        form->addRow(QStringLiteral("Diffuse Coefficient:"), diffuse);
        form->addRow(QStringLiteral("Specular Coefficient:"), specular);
        form->addRow(QStringLiteral("Specular Power:"), specularPower);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted)
            return;
        m_userShading = true;
        m_shading = {ambient->value(), diffuse->value(), specular->value(), specularPower->value()};
        updateTransferFunctions();
    });
    tb->addWidget(Horos3DChrome::labeledItem(tb, shadeView, QStringLiteral("Shading")));
    m_projectionCombo = Horos3DChrome::popup(tb, {QStringLiteral("Perspective"), QStringLiteral("Parallel"), QStringLiteral("Endoscopy")});
    m_projectionCombo->setCurrentIndex(1); // Horos Standard.plist projection 1 is parallel.
    m_projectionCombo->hide();
    connect(m_projectionCombo, &QComboBox::currentIndexChanged, this, [this](int) { applyHorosCamera(false); if (m_vtkWidget) m_vtkWidget->renderWindow()->Render(); });
    auto *projectionView = new QWidget;
    auto *projectionLayout = new QGridLayout(projectionView);
    projectionLayout->setContentsMargins(2, 0, 2, 0);
    projectionLayout->setSpacing(0);
    auto *parallelRadio = new QRadioButton(QStringLiteral("Parallel"), projectionView);
    auto *perspectiveRadio = new QRadioButton(QStringLiteral("Perspective"), projectionView);
    auto *endoRadio = new QRadioButton(QStringLiteral("Endoscopy"), projectionView);
    parallelRadio->setChecked(true);
    projectionLayout->addWidget(parallelRadio, 0, 0);
    projectionLayout->addWidget(endoRadio, 0, 1);
    projectionLayout->addWidget(perspectiveRadio, 1, 0);
    connect(parallelRadio, &QRadioButton::toggled, this, [this](bool on) { if (on && m_projectionCombo) m_projectionCombo->setCurrentIndex(1); });
    connect(perspectiveRadio, &QRadioButton::toggled, this, [this](bool on) { if (on && m_projectionCombo) m_projectionCombo->setCurrentIndex(0); });
    connect(endoRadio, &QRadioButton::toggled, this, [this](bool on) { if (on && m_projectionCombo) m_projectionCombo->setCurrentIndex(2); });
    tb->addWidget(Horos3DChrome::labeledItem(tb, projectionView, QStringLiteral("Perspective")));
    auto *viewAngle = new QSlider(Qt::Horizontal, tb);
    viewAngle->setRange(10, 80);
    viewAngle->setValue(30);
    viewAngle->setFixedWidth(46);
    auto *viewAngleValue = new QLabel(QStringLiteral("30°"), tb);
    auto *viewAngleView = new QWidget;
    auto *viewAngleLayout = new QHBoxLayout(viewAngleView);
    viewAngleLayout->setContentsMargins(0, 0, 0, 0);
    viewAngleLayout->addWidget(viewAngle);
    viewAngleLayout->addWidget(viewAngleValue);
    connect(viewAngle, &QSlider::valueChanged, this, [this, viewAngleValue](int value) {
        viewAngleValue->setText(QStringLiteral("%1°").arg(value));
        if (m_renderer && m_renderer->GetActiveCamera())
            m_renderer->GetActiveCamera()->SetViewAngle(value);
        if (m_vtkWidget && m_vtkWidget->renderWindow())
            m_vtkWidget->renderWindow()->Render();
    });
    tb->addWidget(Horos3DChrome::labeledItem(tb, viewAngleView, QStringLiteral("View Angle")));
    auto *scalarOpacity = new QSlider(Qt::Horizontal, tb);
    scalarOpacity->setRange(0, 100);
    scalarOpacity->setValue(50);
    scalarOpacity->setFixedWidth(46);
    connect(scalarOpacity, &QSlider::valueChanged, this, [this](int value) {
        if (m_actor)
            m_actor->GetProperty()->SetScalarOpacityUnitDistance(std::max(0.1, value / 50.0));
        if (m_vtkWidget && m_vtkWidget->renderWindow())
            m_vtkWidget->renderWindow()->Render();
    });
    tb->addWidget(Horos3DChrome::labeledItem(tb, scalarOpacity, QStringLiteral("Scalar Opacity")));
    auto *filters = Horos3DChrome::popup(tb, {QStringLiteral("No Filter"), QStringLiteral("Smooth"), QStringLiteral("Sharpen")});
    filters->setFixedWidth(74);
    QWidget *filtersItem = Horos3DChrome::labeledItem(tb, filters, QStringLiteral("Filters"));
    tb->addWidget(filtersItem)->setVisible(false);
    auto *clip = new QSlider(Qt::Horizontal, tb);
    clip->setRange(0, 100);
    clip->setValue(100);
    clip->setFixedWidth(56);
    QWidget *clipItem = Horos3DChrome::labeledItem(tb, clip, QStringLiteral("Clipping"));
    tb->addWidget(clipItem)->setVisible(false);

    auto *movieView = new QWidget;
    movieView->setFixedSize(150, 36);
    auto *movieLayout = new QGridLayout(movieView);
    movieLayout->setContentsMargins(2, 0, 2, 0);
    movieLayout->setSpacing(1);
    auto *rateLabel = new QLabel(QStringLiteral("Rate:"), movieView);
    auto *posLabel = new QLabel(QStringLiteral("Pos:"), movieView);
    rateLabel->setStyleSheet(QStringLiteral("font-size:10px;"));
    posLabel->setStyleSheet(QStringLiteral("font-size:10px;"));
    auto *rateSlider = new QSlider(Qt::Horizontal, movieView);
    auto *posSlider = new QSlider(Qt::Horizontal, movieView);
    rateSlider->setRange(1, 60);
    rateSlider->setValue(10);
    rateSlider->setFixedWidth(70);
    posSlider->setRange(0, 0);
    posSlider->setFixedWidth(70);
    auto *rateValue = new QLabel(QStringLiteral("10 im/s"), movieView);
    rateValue->setStyleSheet(QStringLiteral("font-size:10px;"));
    auto *playButton = new QPushButton(QStringLiteral("Play"), movieView);
    playButton->setFixedSize(36, 18);
    movieLayout->addWidget(rateLabel, 0, 0);
    movieLayout->addWidget(rateSlider, 0, 1);
    movieLayout->addWidget(rateValue, 0, 2);
    movieLayout->addWidget(posLabel, 1, 0);
    movieLayout->addWidget(posSlider, 1, 1);
    movieLayout->addWidget(playButton, 1, 2);
    connect(rateSlider, &QSlider::valueChanged, rateValue, [rateValue](int v) { rateValue->setText(QStringLiteral("%1 im/s").arg(v)); });
    tb->addWidget(Horos3DChrome::labeledItem(tb, movieView, QStringLiteral("4D Player")))->setVisible(false);

    auto *spacer = new QWidget(tb);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);
    auto *movieExport = tb->addAction(Horos3DChrome::icon(QStringLiteral(":/icons/QTExport.png")), QStringLiteral("Movie Export"));
    movieExport->setToolTip(QStringLiteral("Export this image as a movie"));
    connect(movieExport, &QAction::triggered, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Movie Export"));
        if (dir.isEmpty() || !m_renderer)
            return;
        vtkCamera *camera = m_renderer->GetActiveCamera();
        for (int i = 0; i < 36; ++i) {
            if (camera)
                camera->Azimuth(10.0);
            m_renderer->ResetCameraClippingRange();
            Viewport3DTools::grabView(m_vtkWidget).save(dir + QStringLiteral("/vr-%1.png").arg(i, 3, 10, QLatin1Char('0')));
        }
        QMessageBox::information(this, QStringLiteral("Movie Export"), QStringLiteral("Saved 36 frames to %1").arg(dir));
    });
    auto *orientations = new QWidget;
    auto *orientationsLayout = new QHBoxLayout(orientations);
    orientationsLayout->setContentsMargins(0, 0, 0, 0);
    const char *savedIcons[] = {":/icons/AxialSmall.png", ":/icons/CorSmall.png", ":/icons/SagSmall.png"};
    for (int i = 0; i < 3; ++i) {
        auto *button = Horos3DChrome::toolButton(orientations, QString::fromLatin1(savedIcons[i]), QStringLiteral("Orientations"), false);
        button->setFixedSize(26, 30);
        orientationsLayout->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, i]() { setOrientation(i); });
    }
    QWidget *orientationsItem = Horos3DChrome::labeledItem(tb, orientations, QStringLiteral("Orientations"));
    tb->addWidget(orientationsItem)->setVisible(false);
    m_flyAction = new QAction(Horos3DChrome::icon(QStringLiteral(":/icons/FlyThru.png")), QStringLiteral("Fly Thru"), this);
    m_flyAction->setCheckable(true);
    connect(m_flyAction, &QAction::toggled, this, [this](bool on) { setFlyThrough(on); });
    tb->addAction(m_flyAction);
    m_flySpeed = new QSlider(Qt::Horizontal, tb);
    m_flySpeed->setRange(1, 10);
    m_flySpeed->setValue(3);
    m_flySpeed->hide();
    m_flyTimer=new QTimer(this);m_flyTimer->setInterval(33);connect(m_flyTimer,&QTimer::timeout,this,&VolumeRenderWindow::flyStep);
    m_tools = new Viewport3DTools(m_vtkWidget, m_renderer, this);
    m_tools->wheelZooms = true;
    m_tools->hooks.windowLevel = [this](double dx, double dy) { windowLevelDrag(dx, dy); };
    m_tools->hooks.lasso = [this](const QPolygonF &polygon, bool inside) { performScissorCut(polygon, inside); };
    m_tools->hooks.cutMenu = [this](const QPoint &globalPos) { showCutMenu(globalPos); };
    m_tools->setOutlineColor(QSettings().value(QStringLiteral("vr/outlineColor"), m_tools->outlineColor()).value<QColor>());
    m_tools->hooks.click = [this](const QPointF &position) { removeBoneAt(position); };
    m_tools->hooks.dragStarted = [this]() {
        if (m_tools->tool() != Viewport3DTools::Cut)
            setDragging(true);
    };
    m_tools->hooks.dragFinished = [this]() {
        if (m_interacting)
            setDragging(false);
    };
    // Crop cube handles stay draggable with any tool but the scissor.
    m_tools->hooks.passThrough = [this](const QPointF &position) {
        if (!m_boxWidget || !m_boxWidget->GetEnabled())
            return false;
        const qreal dpr = m_vtkWidget->devicePixelRatioF();
        const int state = m_boxRep->ComputeInteractionState(
            qRound(position.x() * dpr), qRound((m_vtkWidget->height() - position.y()) * dpr) - 1);
        return state >= vtkBoxRepresentation::MoveF0 && state <= vtkBoxRepresentation::Translating;
    };
    m_tools->setTool(Viewport3DTools::Orbit);
    m_tools->keepAnnotations(m_record.seriesKey, QStringLiteral("vr"));
    syncOverlayGeometry();updateTransferFunctions();
    applyHorosCamera();
}

void VolumeRenderWindow::applyHorosCamera(bool frameVolume)
{
    if (!m_renderer)
        return;
    vtkCamera *camera = m_renderer->GetActiveCamera();
    if (!camera)
        return;
    // Horos VRViewVPRO: parallel projection, roll 180, Dolly 1.5, then ResetCamera.
    const int projection = m_projectionCombo ? m_projectionCombo->currentIndex() : 1;
    camera->SetParallelProjection(projection == 1);
    camera->SetViewAngle(projection == 2 ? 60.0 : 30.0);
    if (m_vtkWidget && m_vtkWidget->renderWindow() && m_vtkWidget->width() > 40 && m_vtkWidget->height() > 40) {
        const qreal dpr = m_vtkWidget->devicePixelRatioF();
        m_vtkWidget->renderWindow()->SetSize(std::max(1, int(std::lround(m_vtkWidget->width() * dpr))),
                                             std::max(1, int(std::lround(m_vtkWidget->height() * dpr))));
    }
    if (frameVolume) {
        camera->SetViewUp(0.0, 1.0, 0.0);
        camera->SetRoll(180.0);
        m_renderer->ResetCamera();
        // Horos VRViewVPRO finishes the default view with saView: sagittal,
        // then restores the fitted distance and parallel scale.
        const double distance = camera->GetDistance();
        const double parallelScale = camera->GetParallelScale();
        camera->SetFocalPoint(0.0, 0.0, 0.0);
        camera->SetPosition(1.0, 0.0, 0.0);
        camera->ComputeViewPlaneNormal();
        camera->SetViewUp(0.0, 0.0, 1.0);
        camera->OrthogonalizeViewUp();
        camera->Dolly(1.5);
        m_renderer->ResetCamera();
        double center[3], normal[3];
        camera->GetFocalPoint(center);
        camera->GetViewPlaneNormal(normal);
        camera->SetPosition(center[0] + distance * normal[0],
                            center[1] + distance * normal[1],
                            center[2] + distance * normal[2]);
        camera->SetParallelScale(parallelScale);
        fitParallelCamera(m_renderer, m_actor, 0.90);
        m_renderer->ResetCameraClippingRange();
    }
}

void VolumeRenderWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    syncOverlayGeometry();
    if (!m_cameraFramed && !m_interacting && m_vtkWidget && m_vtkWidget->width() > 40 && m_vtkWidget->height() > 40)
        applyHorosCamera();
}
void VolumeRenderWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    syncOverlayGeometry();
    if (m_vtkWidget && m_vtkWidget->renderWindow()) {
        m_vtkWidget->renderWindow()->Render();
        if (m_orientationWidget && m_orientationCubeVisible && !m_orientationWidget->GetEnabled())
            m_orientationWidget->On();
        m_vtkWidget->update();
        QTimer::singleShot(180, this, [this]() {
            syncOverlayGeometry();
            if (!m_interacting && m_vtkWidget && m_vtkWidget->width() > 40 && m_vtkWidget->height() > 40) {
                applyHorosCamera();
                m_cameraFramed = true;
            }
            if (m_orientationWidget && m_orientationCubeVisible)
                m_orientationWidget->On();
            if (m_vtkWidget && m_vtkWidget->renderWindow()) {
                m_vtkWidget->renderWindow()->Render();
                m_vtkWidget->update();
            }
        });
    }
}
void VolumeRenderWindow::syncOverlayGeometry(){if(!m_glContainer)return;m_vtkWidget->setGeometry(m_glContainer->rect());refreshCornerOverlay();}

void VolumeRenderWindow::refreshCornerOverlay()
{
    if(!m_vtkWidget)return;
    // OsiriX 3D reconstruction keeps the orientation cube, not the 2D study metadata.
    ViewerCornerText text;
    text.enabled=false;
    m_corners.setText(text,{},m_vtkWidget->width(),m_vtkWidget->height());
    if(m_vtkWidget->renderWindow())m_vtkWidget->renderWindow()->Render();
}

bool VolumeRenderWindow::saveScissorEditing()
{
    if (m_sculpt.isEmpty())
        return false;
    QJsonArray steps;
    for (const SculptStep &step : std::as_const(m_sculpt)) {
        QJsonArray lasso, projection;
        for (const QPointF &point : step.lasso)
            lasso << QJsonArray{point.x(), point.y()};
        for (const double value : step.projection)
            projection << value;
        steps << QJsonObject{{QStringLiteral("bone"), step.bone}, {QStringLiteral("inside"), step.inside},
                             {QStringLiteral("seed"), QJsonArray{step.seed[0], step.seed[1], step.seed[2]}},
                             {QStringLiteral("lasso"), lasso},
                             {QStringLiteral("view"), QJsonArray{step.view.width(), step.view.height()}},
                             {QStringLiteral("projection"), projection}};
    }
    return SeriesState::save(m_record.seriesKey, QStringLiteral("scissor"), steps);
}

bool VolumeRenderWindow::loadScissorEditing()
{
    const QJsonArray steps = SeriesState::load(m_record.seriesKey, QStringLiteral("scissor")).toArray();
    if (steps.isEmpty() || !m_imageData)
        return false;
    m_tools->clearOutline();
    // Start from the untouched volume so loading twice gives the same result.
    std::memcpy(m_imageData->GetScalarPointer(), m_originalVoxels.data(), m_originalVoxels.size() * sizeof(int16_t));
    m_renderVolume.voxels = m_originalVoxels;
    m_undoStack.clear();
    m_sculpt.clear();
    for (const QJsonValue &value : steps) {
        const QJsonObject object = value.toObject();
        SculptStep step;
        step.bone = object.value(QStringLiteral("bone")).toBool();
        step.inside = object.value(QStringLiteral("inside")).toBool();
        const QJsonArray seed = object.value(QStringLiteral("seed")).toArray();
        for (int i = 0; i < 3; ++i)
            step.seed[i] = seed.at(i).toDouble();
        for (const QJsonValue &point : object.value(QStringLiteral("lasso")).toArray())
            step.lasso << QPointF(point.toArray().at(0).toDouble(), point.toArray().at(1).toDouble());
        const QJsonArray view = object.value(QStringLiteral("view")).toArray();
        step.view = QSize(view.at(0).toInt(), view.at(1).toInt());
        const QJsonArray projection = object.value(QStringLiteral("projection")).toArray();
        for (int i = 0; i < 16; ++i)
            step.projection[i] = projection.at(i).toDouble();
        addSculpt(step);
    }
    m_imageData->Modified();
    m_vtkWidget->renderWindow()->Render();
    return true;
}

QJsonObject VolumeRenderWindow::presetState() const
{
    return QJsonObject{
        {QStringLiteral("base"), m_presetIndex},
        {QStringLiteral("shift"), m_shift},
        {QStringLiteral("ww"), m_ww},
        {QStringLiteral("clutChosen"), m_clutChosen},
        {QStringLiteral("clut"), m_clutIndex},
        {QStringLiteral("opacityChosen"), m_opacityChosen},
        {QStringLiteral("linear"), m_linearOpacity},
        {QStringLiteral("userShading"), m_userShading},
        {QStringLiteral("shading"), QJsonArray{m_shading[0], m_shading[1], m_shading[2], m_shading[3]}},
        {QStringLiteral("shade"), m_shadingEnabled},
        {QStringLiteral("shadows"), m_shadows}};
}

void VolumeRenderWindow::applyPresetState(const QJsonObject &state)
{
    if (!m_property || state.isEmpty())
        return;
    m_presetIndex = state.value(QStringLiteral("base")).toInt();
    m_shift = state.value(QStringLiteral("shift")).toInt();
    m_ww = state.value(QStringLiteral("ww")).toInt();
    m_clutChosen = state.value(QStringLiteral("clutChosen")).toBool();
    m_clutIndex = state.value(QStringLiteral("clut")).toInt(1);
    m_opacityChosen = state.value(QStringLiteral("opacityChosen")).toBool();
    m_linearOpacity = state.value(QStringLiteral("linear")).toBool();
    m_userShading = state.value(QStringLiteral("userShading")).toBool();
    const QJsonArray shading = state.value(QStringLiteral("shading")).toArray();
    for (int i = 0; i < 4; ++i)
        m_shading[i] = shading.at(i).toDouble();
    m_clutPopup->setCurrentIndex(m_clutChosen ? m_clutIndex : 1);
    m_opacityPopup->setCurrentIndex(m_opacityChosen && m_linearOpacity ? 0 : 1);
    m_wlPopup->setCurrentIndex(m_shift != 0 || m_ww != 0 ? 0 : 1);
    m_shadowSlider->setValue(state.value(QStringLiteral("shadows")).toInt());
    updateTransferFunctions();
    const bool shade = state.value(QStringLiteral("shade")).toBool(true);
    m_shadeBox->setChecked(shade);
    m_property->SetShade(shade ? 1 : 0);
    m_vtkWidget->renderWindow()->Render();
}

void VolumeRenderWindow::refreshPresetList()
{
    const QSignalBlocker blocker(m_presetCombo);
    const QString current = m_presetCombo->currentText();
    while (m_presetCombo->count() > kBuiltInPresets)
        m_presetCombo->removeItem(kBuiltInPresets);
    for (const QString &json : QSettings().value(QStringLiteral("vr/presets")).toStringList()) {
        const QJsonObject state = QJsonDocument::fromJson(json.toUtf8()).object();
        m_presetCombo->addItem(state.value(QStringLiteral("name")).toString(), json.toUtf8());
    }
    const int index = m_presetCombo->findText(current);
    if (index >= 0)
        m_presetCombo->setCurrentIndex(index);
}

// Horos keeps stereo out of its standard 3D toolbar; it is in the 3D menu.
void VolumeRenderWindow::setStereo(Stereo mode)
{
    if (!m_vtkWidget || !m_vtkWidget->renderWindow())
        return;
    vtkRenderWindow *window = m_vtkWidget->renderWindow();
    if (mode == Stereo::RedCyan)
        window->SetStereoTypeToAnaglyph();
    else if (mode == Stereo::RedBlue)
        window->SetStereoTypeToRedBlue();
    else if (mode == Stereo::SideBySide)
        window->SetStereoTypeToSplitViewportHorizontal();
    window->SetStereoRender(mode != Stereo::Off);
    window->Render();
}

void VolumeRenderWindow::savePreset()
{
    if (!m_property)
        return;
    const QString name = QInputDialog::getText(this, QStringLiteral("Save Current State as 3D Preset"),
                                               QStringLiteral("Preset name:")).trimmed();
    if (!name.isEmpty())
        savePresetAs(name);
}

void VolumeRenderWindow::savePresetAs(const QString &name)
{
    QJsonObject state = presetState();
    state.insert(QStringLiteral("name"), name);
    QSettings settings;
    QStringList presets = settings.value(QStringLiteral("vr/presets")).toStringList();
    presets.removeIf([&name](const QString &json) {
        return QJsonDocument::fromJson(json.toUtf8()).object().value(QStringLiteral("name")).toString() == name;
    });
    presets << QString::fromUtf8(QJsonDocument(state).toJson(QJsonDocument::Compact));
    settings.setValue(QStringLiteral("vr/presets"), presets);
    refreshPresetList();
    const QSignalBlocker blocker(m_presetCombo);
    m_presetCombo->setCurrentIndex(m_presetCombo->findText(name, Qt::MatchExactly));
}

void VolumeRenderWindow::selectPreset()
{
    if (!m_property)
        return;
    refreshPresetList();
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("3D Presets"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *list = new QListWidget(&dialog);
    for (int i = 0; i < m_presetCombo->count(); ++i)
        list->addItem(m_presetCombo->itemText(i));
    list->setCurrentRow(std::max(0, m_presetCombo->currentIndex()));
    layout->addWidget(list);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    auto *apply = buttons->addButton(QStringLiteral("Apply"), QDialogButtonBox::AcceptRole);
    auto *remove = buttons->addButton(QStringLiteral("Delete"), QDialogButtonBox::DestructiveRole);
    apply->setDefault(true);
    layout->addWidget(buttons);
    // Only presets saved by the user can be deleted.
    auto updateRemove = [list, remove] { remove->setEnabled(list->currentRow() >= kBuiltInPresets); };
    updateRemove();
    connect(list, &QListWidget::currentRowChanged, &dialog, updateRemove);
    connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(remove, &QPushButton::clicked, &dialog, [this, list] {
        const int row = list->currentRow();
        if (row < kBuiltInPresets)
            return;
        QSettings settings;
        QStringList presets = settings.value(QStringLiteral("vr/presets")).toStringList();
        presets.removeAt(row - kBuiltInPresets);
        settings.setValue(QStringLiteral("vr/presets"), presets);
        refreshPresetList();
        delete list->takeItem(row);
    });
    if (dialog.exec() != QDialog::Accepted)
        return;
    const int row = list->currentRow();
    if (row >= kBuiltInPresets)
        applyPresetState(QJsonDocument::fromJson(m_presetCombo->itemData(row).toByteArray()).object());
    // A built-in preset applies through the combo, even when it is already chosen.
    if (m_presetCombo->currentIndex() == row && row < kBuiltInPresets) {
        const QSignalBlocker blocker(m_presetCombo);
        m_presetCombo->setCurrentIndex(-1);
    }
    m_presetCombo->setCurrentIndex(row);
}

void VolumeRenderWindow::setMouseTool(int tool)
{
    if (m_tools)
        m_tools->setTool(tool);
}

void VolumeRenderWindow::windowLevelDrag(double dx, double dy)
{
    m_ww = std::clamp(m_ww + int(std::lround(dx * 2.0)), -int(m_baseWW) + 1, 8000);
    m_shift = std::clamp(m_shift - int(std::lround(dy * 2.0)), -4000, 4000);
    m_wlPopup->setCurrentIndex(0);
    updateTransferFunctions();
}

void VolumeRenderWindow::setWindow(double level, double width)
{
    m_shift = int(std::lround(level - m_baseWL));
    m_ww = int(std::lround(width - m_baseWW));
    updateTransferFunctions();
}

void VolumeRenderWindow::chooseWindow(int item)
{
    if (item == 1) {
        m_shift = m_ww = 0;
        updateTransferFunctions();
    } else if (item == 2) {
        int low = 32767;
        int high = -32768;
        for (const int16_t value : m_originalVoxels) {
            if (value <= -3024) // padding and sculpted voxels
                continue;
            low = std::min(low, int(value));
            high = std::max(high, int(value));
        }
        if (high > low)
            setWindow((low + high) / 2.0, high - low);
    } else if (item == 3) {
        const double level = m_baseWL + m_shift;
        const double width = std::max(1.0, m_baseWW + m_ww);
        const QString name = QInputDialog::getText(this, QStringLiteral("Add Current WL/WW"), QStringLiteral("Name:"),
            QLineEdit::Normal, QStringLiteral("WL %1 WW %2").arg(level, 0, 'f', 0).arg(width, 0, 'f', 0)).trimmed();
        if (name.isEmpty()) {
            m_wlPopup->setCurrentIndex(0);
            return;
        }
        const QString saved = QStringLiteral("%1\t%2\t%3").arg(name).arg(level).arg(width);
        QSettings settings;
        QStringList presets = settings.value(QStringLiteral("vr/windowPresets")).toStringList();
        presets << saved;
        settings.setValue(QStringLiteral("vr/windowPresets"), presets);
        m_wlPopup->addItem(name, saved);
        m_wlPopup->setCurrentIndex(m_wlPopup->count() - 1);
    } else if (item == 4) {
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("Set WL/WW Manually"));
        auto *form = new QFormLayout(&dialog);
        auto *level = new QSpinBox(&dialog);
        level->setRange(-4000, 8000);
        level->setValue(int(std::lround(m_baseWL + m_shift)));
        auto *width = new QSpinBox(&dialog);
        width->setRange(1, 12000);
        width->setValue(int(std::lround(std::max(1.0, m_baseWW + m_ww))));
        form->addRow(QStringLiteral("WL:"), level);
        form->addRow(QStringLiteral("WW:"), width);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted)
            setWindow(level->value(), width->value());
        m_wlPopup->setCurrentIndex(0);
    } else if (item > 4) {
        const QStringList saved = m_wlPopup->itemData(item).toString().split(QLatin1Char('\t'));
        if (saved.size() == 3)
            setWindow(saved[1].toDouble(), saved[2].toDouble());
    }
}

// Ctrl+Z belongs to the scissor here; the viewer window has its own Undo
// shortcut, and two window shortcuts on one key fire neither.
bool VolumeRenderWindow::takeUndoKey(QEvent *event)
{
    if ((event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress)
        || !static_cast<QKeyEvent *>(event)->matches(QKeySequence::Undo))
        return false;
    if (event->type() == QEvent::KeyPress)
        undoCut();
    event->accept();
    return true;
}

bool VolumeRenderWindow::event(QEvent *event)
{
    return takeUndoKey(event) || QMainWindow::event(event);
}

bool VolumeRenderWindow::eventFilter(QObject *obj, QEvent *event)
{
    if (!m_vtkWidget || (obj != m_vtkWidget && obj != m_vtkWidget->embeddedOpenGLWindow()))
        return QMainWindow::eventFilter(obj, event);
    // The VTK widget can consume keys before window shortcuts see them.
    if (takeUndoKey(event))
        return true;
    if (obj != m_vtkWidget)
        return QMainWindow::eventFilter(obj, event);
    if (event->type() == QEvent::Resize)
        refreshCornerOverlay();
    return QMainWindow::eventFilter(obj, event);
}

void VolumeRenderWindow::applyQualitySettings()
{
    if(!m_mapper)return;
    m_mapper->SetAutoAdjustSampleDistances(0);m_mapper->SetInteractiveAdjustSampleDistances(0);m_mapper->SetUseJittering(0);
    m_mapper->SetSampleDistance(m_qualityIndex==0?1.2f:-1.0f);
}

void VolumeRenderWindow::interactionStateChanged(vtkObject *,unsigned long event,void *clientData,void *)
{
    auto*self=static_cast<VolumeRenderWindow*>(clientData);if(!self||!self->m_mapper||!self->m_property)return;
    if(event==vtkCommand::StartInteractionEvent)
        self->setDragging(true);
    else if(event==vtkCommand::EndInteractionEvent)
        self->setDragging(false);
}

// A moving volume is sampled once per voxel along each ray instead of twice,
// which saves over a third of the GPU time. Screen resolution stays the same.
void VolumeRenderWindow::setDragging(bool dragging)
{
    m_interacting = dragging;
    auto *mapper = static_cast<RayStepVolumeMapper *>(m_mapper.Get());
    mapper->lockRayStep(!dragging);
    if (dragging) {
        m_mapper->SetSampleDistance(float((m_renderVolume.spacingX + m_renderVolume.spacingY + m_renderVolume.spacingZ) / 3.0));
    } else {
        applyQualitySettings();
        m_vtkWidget->renderWindow()->Render();
    }
}

void VolumeRenderWindow::rebuildRenderVolume()
{
    vtkCamera *camera = m_renderer->GetActiveCamera();
    double position[3], focal[3], up[3];
    camera->GetPosition(position);
    camera->GetFocalPoint(focal);
    camera->GetViewUp(up);
    const double scale = camera->GetParallelScale();
    if(m_tools)m_tools->clearOutline();
    m_renderVolume=makeRenderVolume(m_qualityIndex);m_originalVoxels=m_renderVolume.voxels;m_undoStack.clear();
    m_imageData=vtkSmartPointer<vtkImageData>::New();m_imageData->SetDimensions(m_renderVolume.width,m_renderVolume.height,m_renderVolume.depth);m_imageData->SetSpacing(m_renderVolume.spacingX,m_renderVolume.spacingY,m_renderVolume.spacingZ);m_imageData->AllocateScalars(VTK_SHORT,1);
    std::memcpy(m_imageData->GetScalarPointer(),m_renderVolume.voxels.data(),m_renderVolume.voxels.size()*sizeof(int16_t));
    m_mapper->SetInputData(m_imageData);m_boxRep->PlaceWidget(m_imageData->GetBounds());m_mapper->RemoveAllClippingPlanes();
    for (const SculptStep &step : std::as_const(m_sculpt))
        m_undoStack << applySculpt(step);
    camera->SetPosition(position);
    camera->SetFocalPoint(focal);
    camera->SetViewUp(up);
    camera->SetParallelScale(scale);
    m_renderer->ResetCameraClippingRange();
    m_imageData->Modified();
    m_vtkWidget->renderWindow()->Render();
}

void VolumeRenderWindow::boxInteraction(vtkObject *,unsigned long,void *clientData,void *)
{
    auto*self=static_cast<VolumeRenderWindow*>(clientData);if(!self||!self->m_boxRep)return;
    self->m_boxRep->GetPlanes(self->m_clipPlanes);self->m_mapper->SetClippingPlanes(self->m_clipPlanes);self->m_vtkWidget->renderWindow()->Render();
}

void VolumeRenderWindow::resetCrop()
{
    if(!m_mapper)return;m_mapper->RemoveAllClippingPlanes();if(m_boxRep&&m_imageData)m_boxRep->PlaceWidget(m_imageData->GetBounds());if(m_vtkWidget)m_vtkWidget->renderWindow()->Render();
}

void VolumeRenderWindow::showCutMenu(const QPoint &globalPos)
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const bool outline = m_tools->hasOutline();
    menu->addAction(QStringLiteral("Cut Inside (remove inside)\tDelete"), this, [this]() { m_tools->applyOutline(true); })->setEnabled(outline);
    menu->addAction(QStringLiteral("Cut Outside (keep inside)\tReturn"), this, [this]() { m_tools->applyOutline(false); })->setEnabled(outline);
    menu->addAction(QStringLiteral("Cancel Outline\tEsc"), this, [this]() { m_tools->clearOutline(); })->setEnabled(outline);
    menu->addAction(QStringLiteral("Undo Last Cut\tCtrl+Z"), this, &VolumeRenderWindow::undoCut)->setEnabled(!m_undoStack.isEmpty());
    menu->addSeparator();
    QMenu *lines = menu->addMenu(QStringLiteral("Outline Color"));
    const std::pair<const char *, QColor> choices[] = {{"Green", QColor(77, 255, 0)}, {"Yellow", QColor(255, 235, 64)},
        {"Red", QColor(255, 70, 70)}, {"Blue", QColor(70, 170, 255)}, {"White", QColor(255, 255, 255)}};
    for (const auto &[name, color] : choices) {
        QAction *action = lines->addAction(QString::fromLatin1(name), this, [this, color = color]() {
            m_tools->setOutlineColor(color);
            QSettings().setValue(QStringLiteral("vr/outlineColor"), color);
        });
        action->setCheckable(true);
        action->setChecked(color == m_tools->outlineColor());
    }
    menu->popup(globalPos);
}

void VolumeRenderWindow::performScissorCut(const QPolygonF &polygon, bool inside)
{
    if (!m_imageData || polygon.size() < 3)
        return;
    vtkMatrix4x4 *matrix = m_renderer->GetActiveCamera()->GetCompositeProjectionTransformMatrix(
        m_renderer->GetTiledAspectRatio(), -1, 1);
    SculptStep step;
    step.lasso = polygon;
    vtkMatrix4x4::DeepCopy(step.projection.data(), matrix);
    step.view = m_vtkWidget->size();
    step.inside = inside;
    addSculpt(step);
}

// Horos bone removal: the connected bone under the cursor disappears.
void VolumeRenderWindow::removeBoneAt(const QPointF &position)
{
    if (!m_imageData)
        return;
    const qreal dpr = m_vtkWidget->devicePixelRatioF();
    double ends[2][3];
    for (int end = 0; end < 2; ++end) {
        m_renderer->SetDisplayPoint(position.x() * dpr, (m_vtkWidget->height() - position.y()) * dpr, end);
        m_renderer->DisplayToWorld();
        double world[4];
        m_renderer->GetWorldPoint(world);
        for (int i = 0; i < 3; ++i)
            ends[end][i] = world[i] / (world[3] != 0.0 ? world[3] : 1.0);
    }
    const double spacing[3] = {m_renderVolume.spacingX, m_renderVolume.spacingY, m_renderVolume.spacingZ};
    const int size[3] = {m_renderVolume.width, m_renderVolume.height, m_renderVolume.depth};
    const double length = std::sqrt(vtkMath::Distance2BetweenPoints(ends[0], ends[1]));
    const double stride = 0.5 * std::min({spacing[0], spacing[1], spacing[2]});
    const int16_t *voxels = static_cast<const int16_t *>(m_imageData->GetScalarPointer());
    for (double t = 0.0; t <= length; t += stride) {
        int index[3];
        bool inside = true;
        for (int i = 0; i < 3; ++i) {
            const double at = ends[0][i] + (ends[1][i] - ends[0][i]) * (t / length);
            index[i] = int(std::lround(at / spacing[i]));
            inside = inside && index[i] >= 0 && index[i] < size[i];
        }
        if (!inside)
            continue;
        const size_t voxel = size_t(index[2]) * size[0] * size[1] + size_t(index[1]) * size[0] + index[0];
        if (voxels[voxel] >= kBoneSeedHu) {
            SculptStep step;
            step.bone = true;
            // World position, so the step survives a change of resolution.
            for (int i = 0; i < 3; ++i)
                step.seed[i] = index[i] * spacing[i];
            addSculpt(step);
            return;
        }
    }
}

void VolumeRenderWindow::addSculpt(const SculptStep &step)
{
    const auto edits = applySculpt(step);
    if (edits.isEmpty())
        return;
    m_sculpt << step;
    m_undoStack << edits;
    m_tools->thaw();
    m_imageData->Modified();
    m_vtkWidget->renderWindow()->Render();
}

VolumeRenderWindow::Edits VolumeRenderWindow::applySculpt(const SculptStep &step)
{
    int16_t *ptr = static_cast<int16_t *>(m_imageData->GetScalarPointer());
    int16_t *copy = m_renderVolume.voxels.data();
    const double sx = m_renderVolume.spacingX, sy = m_renderVolume.spacingY, sz = m_renderVolume.spacingZ;
    const int w = m_renderVolume.width, h = m_renderVolume.height, d = m_renderVolume.depth;
    auto remove = [ptr, copy](Edits &edits, size_t index) {
        ptr[index] = -3024;
        copy[index] = -3024;
        if (!edits.isEmpty() && edits.last().first + edits.last().second == index)
            ++edits.last().second;
        else
            edits.append({index, 1u});
    };
    if (step.bone) {
        Edits edits;
        std::vector<size_t> pending;
        auto visit = [&](int x, int y, int z) {
            if (x < 0 || y < 0 || z < 0 || x >= w || y >= h || z >= d)
                return;
            const size_t index = size_t(z) * w * h + size_t(y) * w + x;
            if (ptr[index] < kBoneGrowHu)
                return;
            remove(edits, index);
            pending.push_back(index);
        };
        visit(std::min(w - 1, int(std::lround(step.seed[0] / sx))), std::min(h - 1, int(std::lround(step.seed[1] / sy))),
              std::min(d - 1, int(std::lround(step.seed[2] / sz))));
        while (!pending.empty()) {
            const size_t index = pending.back();
            pending.pop_back();
            const int x = int(index % w), y = int(index / w % h), z = int(index / w / h);
            visit(x - 1, y, z); visit(x + 1, y, z);
            visit(x, y - 1, z); visit(x, y + 1, z);
            visit(x, y, z - 1); visit(x, y, z + 1);
        }
        return edits;
    }

    // The outline drawn once, at four cells per screen pixel, then looked up per voxel.
    constexpr int kCells = 4;
    const QRectF bounds = step.lasso.boundingRect();
    QImage mask(std::max(1, int(std::ceil(bounds.width() * kCells))), std::max(1, int(std::ceil(bounds.height() * kCells))),
                QImage::Format_Grayscale8);
    mask.fill(0);
    {
        QPainter painter(&mask);
        painter.scale(kCells, kCells);
        painter.translate(-bounds.topLeft());
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawPolygon(step.lasso, Qt::OddEvenFill);
    }
    const uchar *cells = mask.constBits();
    const int maskWidth = mask.width(), maskHeight = mask.height();
    const qsizetype stride = mask.bytesPerLine();
    const int vw = step.view.width(), vh = step.view.height();
    const auto &m = step.projection;

    auto cutSlices = [&](const std::pair<int, int> &slices) {
        Edits edits;
        for (int z = slices.first; z < slices.second; ++z) for (int y = 0; y < h; ++y) {
            const size_t row = size_t(z) * w * h + size_t(y) * w;
            const double wy = y * sy, wz = z * sz;
            const double cx = m[1] * wy + m[2] * wz + m[3];
            const double cy = m[5] * wy + m[6] * wz + m[7];
            const double cw = m[13] * wy + m[14] * wz + m[15];
            for (int x = 0; x < w; ++x) {
                const size_t index = row + x;
                if (ptr[index] <= -3024)
                    continue;
                const double wx = x * sx;
                const double depth = cw + m[12] * wx;
                if (depth <= 0.0)
                    continue;
                const double qx = ((cx + m[0] * wx) / depth * 0.5 + 0.5) * vw;
                const double qy = (0.5 - (cy + m[4] * wx) / depth * 0.5) * vh;
                const double u = (qx - bounds.left()) * kCells, v = (qy - bounds.top()) * kCells;
                const bool inside = u >= 0.0 && v >= 0.0 && u < maskWidth && v < maskHeight
                    && cells[qsizetype(v) * stride + qsizetype(u)] > 127;
                if (inside == step.inside)
                    remove(edits, index);
            }
        }
        return edits;
    };
    const int pieces = std::clamp(QThread::idealThreadCount() * 4, 1, d);
    QVector<std::pair<int, int>> slabs;
    for (int i = 0; i < pieces; ++i)
        slabs << std::make_pair(int(qint64(d) * i / pieces), int(qint64(d) * (i + 1) / pieces));
    Edits edits;
    for (const Edits &part : QtConcurrent::blockingMapped<QList<Edits>>(slabs, cutSlices))
        edits += part;
    return edits;
}

void VolumeRenderWindow::undoCut()
{
    if(m_undoStack.isEmpty()||!m_imageData)return;const auto edits=m_undoStack.takeLast();if(!m_sculpt.isEmpty())m_sculpt.removeLast();int16_t*ptr=static_cast<int16_t*>(m_imageData->GetScalarPointer());
    for(const auto &[start,length]:edits){std::copy_n(m_originalVoxels.data()+start,length,ptr+start);std::copy_n(m_originalVoxels.data()+start,length,m_renderVolume.voxels.data()+start);}
    if(m_tools)m_tools->thaw();
    m_imageData->Modified();m_vtkWidget->renderWindow()->Render();
}

void VolumeRenderWindow::restoreVolume()
{
    if(!m_imageData||m_originalVoxels.empty())return;if(m_tools)m_tools->thaw();std::memcpy(m_imageData->GetScalarPointer(),m_originalVoxels.data(),m_originalVoxels.size()*sizeof(int16_t));m_renderVolume.voxels=m_originalVoxels;m_undoStack.clear();m_sculpt.clear();resetCrop();m_imageData->Modified();m_vtkWidget->renderWindow()->Render();
}

void VolumeRenderWindow::setFlyThrough(bool on)
{
    if(!m_renderer)return;
    vtkCamera*camera=m_renderer->GetActiveCamera();if(!camera)return;
    if(on){
        camera->GetPosition(m_flySavedPos);camera->GetFocalPoint(m_flySavedFocal);camera->GetViewUp(m_flySavedUp);
        m_flying=true;m_flyEntered=false;m_flyTimer->start();
    }else{
        m_flyTimer->stop();
        if(m_flying){camera->SetPosition(m_flySavedPos);camera->SetFocalPoint(m_flySavedFocal);camera->SetViewUp(m_flySavedUp);m_renderer->ResetCameraClippingRange();}
        m_flying=false;m_vtkWidget->renderWindow()->Render();
    }
}

void VolumeRenderWindow::flyStep()
{
    if(!m_renderer||!m_imageData)return;
    vtkCamera*camera=m_renderer->GetActiveCamera();if(!camera)return;
    double pos[3],foc[3];camera->GetPosition(pos);camera->GetFocalPoint(foc);
    double dir[3]={foc[0]-pos[0],foc[1]-pos[1],foc[2]-pos[2]};
    const double len=std::sqrt(dir[0]*dir[0]+dir[1]*dir[1]+dir[2]*dir[2]);
    if(len<1e-6)return;
    for(double &d:dir)d/=len;
    const double spacing=(m_renderVolume.spacingX+m_renderVolume.spacingY+m_renderVolume.spacingZ)/3.0;
    const double step=(m_flySpeed?m_flySpeed->value():3)*spacing;
    const double np[3]={pos[0]+dir[0]*step,pos[1]+dir[1]*step,pos[2]+dir[2]*step};
    camera->SetPosition(np);
    camera->SetFocalPoint(foc[0]+dir[0]*step,foc[1]+dir[1]*step,foc[2]+dir[2]*step);
    m_renderer->ResetCameraClippingRange();m_vtkWidget->renderWindow()->Render();
    const double*b=m_imageData->GetBounds();
    const bool inside=np[0]>=b[0]&&np[0]<=b[1]&&np[1]>=b[2]&&np[1]<=b[3]&&np[2]>=b[4]&&np[2]<=b[5];
    if(inside)m_flyEntered=true;
    else if(m_flyEntered&&m_flyAction)m_flyAction->setChecked(false); // exited the far side: stop, restoring the orbit camera
}

namespace {
struct CurvePoint { double x; double y; };
struct CurveColor { double r; double g; double b; };

double sampleCurve(const CurvePoint *points, int count, double x)
{
    if (count <= 0)
        return 0.0;
    if (x <= points[0].x)
        return x < points[0].x ? 0.0 : points[0].y;
    if (x >= points[count - 1].x)
        return x > points[count - 1].x ? 0.0 : points[count - 1].y;
    for (int i = 1; i < count; ++i) {
        if (x <= points[i].x) {
            const double span = points[i].x - points[i - 1].x;
            const double t = span > 0.0 ? (x - points[i - 1].x) / span : 0.0;
            return points[i - 1].y + (points[i].y - points[i - 1].y) * t;
        }
    }
    return 0.0;
}

CurveColor sampleColor(const CurvePoint *points, const CurveColor *colors, int count, double x)
{
    if (count <= 0)
        return {1, 1, 1};
    if (x <= points[0].x)
        return colors[0];
    if (x >= points[count - 1].x)
        return colors[count - 1];
    for (int i = 1; i < count; ++i) {
        if (x <= points[i].x) {
            const double span = points[i].x - points[i - 1].x;
            const double t = span > 0.0 ? (x - points[i - 1].x) / span : 0.0;
            return {colors[i - 1].r + (colors[i].r - colors[i - 1].r) * t,
                    colors[i - 1].g + (colors[i].g - colors[i - 1].g) * t,
                    colors[i - 1].b + (colors[i].b - colors[i - 1].b) * t};
        }
    }
    return colors[count - 1];
}

double logInverseOpacity(int index)
{
    const double t = std::clamp(index, 0, 255) / 255.0;
    return 1.0 - std::log10(1.0 + (1.0 - t) * 9.0);
}

void applyWindowClut(vtkColorTransferFunction *color, vtkPiecewiseFunction *opacity,
                     double wl, double ww, int shift,
                     const unsigned char *red, const unsigned char *green, const unsigned char *blue,
                     bool linearOpacity)
{
    const double low = wl - ww / 2.0 + shift;
    const double width = std::max(1.0, ww);
    for (int i = 0; i < 256; ++i) {
        const double hu = low + width * (i / 255.0);
        if (red)
            color->AddRGBPoint(hu, red[i] / 255.0, green[i] / 255.0, blue[i] / 255.0);
        else
            color->AddRGBPoint(hu, i / 255.0, i / 255.0, i / 255.0);
        opacity->AddPoint(hu, linearOpacity ? i / 255.0 : logInverseOpacity(i));
    }
}

void applyCurves(vtkColorTransferFunction *color, vtkPiecewiseFunction *opacity, int shift,
                 const CurvePoint *const *curves, const CurveColor *const *colors, const int *counts, int curveCount,
                 double start, double end)
{
    for (int hu = int(start); hu <= int(end); hu += 2) {
        double opacitySum = 0.0;
        double r = 0.0, g = 0.0, b = 0.0;
        for (int c = 0; c < curveCount; ++c) {
            const double sample = hu - shift;
            const double a = sampleCurve(curves[c], counts[c], sample);
            if (a <= 0.0)
                continue;
            const CurveColor col = sampleColor(curves[c], colors[c], counts[c], sample);
            opacitySum += a;
            r += col.r * a;
            g += col.g * a;
            b += col.b * a;
        }
        opacitySum = std::clamp(opacitySum, 0.0, 1.0);
        if (opacitySum > 0.0) {
            r /= opacitySum;
            g /= opacitySum;
            b /= opacitySum;
        }
        color->AddRGBPoint(hu, r, g, b);
        opacity->AddPoint(hu, opacitySum);
    }
}
}

void VolumeRenderWindow::updateTransferFunctions()
{
    if(!m_mapper)return;
    if(m_tools)m_tools->thaw();
    m_color->RemoveAllPoints();m_opacity->RemoveAllPoints();
    const bool mip=m_presetIndex==4,minip=m_presetIndex==5;m_mapper->SetBlendModeToComposite();m_property->ShadeOn();
    m_property->SetAmbient(0.2);m_property->SetDiffuse(0.8);m_property->SetSpecular(0.3);m_property->SetSpecularPower(15.0);
    if (m_shadeValues)
        m_shadeValues->setText(QStringLiteral("Ambient: 0.2\nDiffuse: 0.8\nSpecular: 0.3-15"));
    // MIP is a plain grey window (WL 700, WW 1900) wide enough to keep detail in bone. Opacity is
    // full from just above the window floor, so the grey levels are not dimmed a second time.
    if(mip){m_mapper->SetBlendModeToMaximumIntensity();m_property->ShadeOff();m_color->AddRGBPoint(-250,0,0,0);m_color->AddRGBPoint(1650,1,1,1);m_opacity->AddPoint(-250,0);m_opacity->AddPoint(-240,1);m_opacity->AddPoint(1650,1);}
    else if(minip){m_mapper->SetBlendModeToMinimumIntensity();m_property->ShadeOff();m_color->AddRGBPoint(-1000,1,1,1);m_color->AddRGBPoint(200,0,0,0);m_opacity->AddPoint(-1000,1);m_opacity->AddPoint(200,0.05);}
    else if(m_presetIndex==1){
        static const CurvePoint skin[]={{-713.84,0},{-653.98,0.209},{-640.25,0.290},{-590.33,0.209},{-544.65,0.209}};
        static const CurveColor skinColor[]={{0,0.428,0},{0,0.428,0},{0,0.428,0},{0,0.428,0},{0,0.428,0}};
        static const CurvePoint bone[]={{72.29,0},{164.57,0.334},{262.68,0.334},{333.10,0.334}};
        static const CurveColor boneColor[]={{0,0,0},{1,0,0},{1,0.999,0},{1,1,1}};
        const CurvePoint *curves[]={skin,bone}; const CurveColor *cols[]={skinColor,boneColor}; const int counts[]={5,4};
        applyCurves(m_color,m_opacity,0,curves,cols,counts,2,-900,500);
        m_property->ShadeOff();
    } else if(m_presetIndex==2){
        static const CurvePoint tissue[]={{50.74,0},{123.52,0.260},{214.04,0.530}};
        static const CurveColor tissueColor[]={{0,0,0},{1,0.999,0},{1,0.999,0}};
        static const CurvePoint bone[]={{-812.05,0},{-622.05,0.164},{-420.05,0.365},{-262.85,0}};
        static const CurveColor boneColor[]={{1,1,0},{1,1,0},{1,1,0},{1,1,0}};
        const CurvePoint *curves[]={tissue,bone}; const CurveColor *cols[]={tissueColor,boneColor}; const int counts[]={3,4};
        applyCurves(m_color,m_opacity,0,curves,cols,counts,2,-900,400);
    } else if(m_presetIndex==6){
        static const CurvePoint airway[]={{-643.78,0},{-584.66,0.269},{-382.66,0.470},{-235.16,0}};
        static const CurveColor airwayColor[]={{0,0.605,0.706},{0,0.605,0.706},{0,0.605,0.706},{0,0.605,0.706}};
        const CurvePoint *curves[]={airway}; const CurveColor *cols[]={airwayColor}; const int counts[]={4};
        applyCurves(m_color,m_opacity,0,curves,cols,counts,1,-800,0);
        m_property->ShadeOff();
    } else if(m_presetIndex==7){
        static const CurvePoint skin[]={{-643.78,0},{-584.66,0.269},{-382.66,0.470},{-237.66,0.519}};
        static const CurveColor skinColor[]={{0,0,0},{1,0,0},{1,0.999,0},{1,1,1}};
        static const CurvePoint soft[]={{-75.41,0},{114.59,0.279},{316.59,0.289},{461.59,0.289}};
        static const CurveColor softColor[]={{0,0,0},{1,0,0},{1,0.999,0},{1,1,1}};
        const CurvePoint *curves[]={skin,soft}; const CurveColor *cols[]={skinColor,softColor}; const int counts[]={4,4};
        applyCurves(m_color,m_opacity,0,curves,cols,counts,2,-800,600);
        m_property->SetAmbient(0.12);m_property->SetDiffuse(0.64);m_property->SetSpecular(0.73);m_property->SetSpecularPower(50.0);
    } else if(m_presetIndex==3){
        applyWindowClut(m_color,m_opacity,362.95,388.81,0,kHorosSternRed,kHorosSternGreen,kHorosSternBlue,m_linearOpacity);
        m_property->SetAmbient(0.12);m_property->SetDiffuse(0.64);m_property->SetSpecular(0.73);m_property->SetSpecularPower(50.0);
    } else if(m_presetIndex==8){
        applyWindowClut(m_color,m_opacity,163.48,133.55,0,kHorosBonesRed,kHorosBonesGreen,kHorosBonesBlue,m_linearOpacity);
        m_property->SetAmbient(0.12);m_property->SetDiffuse(0.64);m_property->SetSpecular(0.73);m_property->SetSpecularPower(50.0);
    } else {
        const unsigned char *red = kHorosMusclesBonesRed, *green = kHorosMusclesBonesGreen, *blue = kHorosMusclesBonesBlue;
        static unsigned char inverse[256];
        if (m_clutIndex == 0) {
            red = green = blue = nullptr;
        } else if (m_clutIndex == 2) {
            red = kHorosBonesRed; green = kHorosBonesGreen; blue = kHorosBonesBlue;
        } else if (m_clutIndex == 3) {
            for (int i = 0; i < 256; ++i) inverse[i] = static_cast<unsigned char>(255 - i);
            red = green = blue = inverse;
        }
        applyWindowClut(m_color,m_opacity,199.64,243.73,0,red,green,blue,m_linearOpacity);
    }
    double range[2];
    m_opacity->GetRange(range);
    m_baseWL = (range[0] + range[1]) / 2.0;
    m_baseWW = std::max(1.0, range[1] - range[0]);
    // A CLUT or opacity table picked by hand replaces the preset's own.
    if (m_presetIndex != 0 && (m_clutChosen || m_opacityChosen)) {
        vtkNew<vtkColorTransferFunction> color;
        vtkNew<vtkPiecewiseFunction> opacity;
        static unsigned char inverse[256];
        for (int k = 0; k < 256; ++k)
            inverse[k] = static_cast<unsigned char>(255 - k);
        const unsigned char *red = m_clutIndex == 1 ? kHorosMusclesBonesRed : m_clutIndex == 2 ? kHorosBonesRed : m_clutIndex == 3 ? inverse : nullptr;
        const unsigned char *green = m_clutIndex == 1 ? kHorosMusclesBonesGreen : m_clutIndex == 2 ? kHorosBonesGreen : red;
        const unsigned char *blue = m_clutIndex == 1 ? kHorosMusclesBonesBlue : m_clutIndex == 2 ? kHorosBonesBlue : red;
        applyWindowClut(color, opacity, m_baseWL, m_baseWW, 0, red, green, blue, m_linearOpacity);
        if (m_clutChosen)
            m_color->DeepCopy(color);
        if (m_opacityChosen)
            m_opacity->DeepCopy(opacity);
    }
    if (m_shift != 0 || m_ww != 0) {
        const double scale = std::max(1.0, m_baseWW + m_ww) / m_baseWW;
        auto moved = [&](double x) { return m_baseWL + m_shift + (x - m_baseWL) * scale; };
        std::vector<std::array<double, 6>> colors(m_color->GetSize());
        for (size_t k = 0; k < colors.size(); ++k)
            m_color->GetNodeValue(int(k), colors[k].data());
        std::vector<std::array<double, 4>> alphas(m_opacity->GetSize());
        for (size_t k = 0; k < alphas.size(); ++k)
            m_opacity->GetNodeValue(int(k), alphas[k].data());
        m_color->RemoveAllPoints();
        m_opacity->RemoveAllPoints();
        for (const auto &node : colors)
            m_color->AddRGBPoint(moved(node[0]), node[1], node[2], node[3]);
        for (const auto &node : alphas)
            m_opacity->AddPoint(moved(node[0]), node[1]);
    }
    if (m_userShading) {
        m_property->SetAmbient(m_shading[0]);
        m_property->SetDiffuse(m_shading[1]);
        m_property->SetSpecular(m_shading[2]);
        m_property->SetSpecularPower(m_shading[3]);
    }
    if (m_shadows > 0) {
        const double amount = m_shadows / 100.0;
        m_property->SetAmbient(m_property->GetAmbient() * (1.0 - 0.9 * amount));
        m_property->SetDiffuse(std::min(1.0, m_property->GetDiffuse() + 0.3 * amount));
    }
    if (!m_shadingEnabled)
        m_property->ShadeOff();
    if (m_shadeValues && m_property) {
        m_shadeValues->setText(QStringLiteral("Ambient: %1\nDiffuse: %2\nSpecular: %3-%4")
            .arg(m_property->GetAmbient(), 0, 'f', 1)
            .arg(m_property->GetDiffuse(), 0, 'f', 1)
            .arg(m_property->GetSpecular(), 0, 'f', 1)
            .arg(m_property->GetSpecularPower(), 0, 'f', 0));
    }
    // Transfer functions live on the volume property — a Render() is enough;
    // mapper->Modified() can force a full GPU texture re-upload per slider tick.
    m_vtkWidget->renderWindow()->Render();
}

void VolumeRenderWindow::setOrientation(int orientation)
{
    if(!m_renderer)return;vtkCamera*camera=m_renderer->GetActiveCamera();m_renderer->ResetCamera();
    const double cx=m_renderVolume.width*m_renderVolume.spacingX/2.0,cy=m_renderVolume.height*m_renderVolume.spacingY/2.0,cz=m_renderVolume.depth*m_renderVolume.spacingZ/2.0;
    const double dist=std::max({m_renderVolume.width*m_renderVolume.spacingX,m_renderVolume.height*m_renderVolume.spacingY,m_renderVolume.depth*m_renderVolume.spacingZ})*2.5;
    camera->SetFocalPoint(cx,cy,cz);
    if(orientation==0||orientation==4){camera->SetPosition(cx,cy,cz+dist);camera->SetViewUp(0,-1,0);}
    else if(orientation==1){camera->SetPosition(cx,cy-dist,cz);camera->SetViewUp(0,0,1);}
    else if(orientation==2){camera->SetPosition(cx-dist,cy,cz);camera->SetViewUp(0,0,1);}
    else if(orientation==3){camera->SetPosition(cx+dist,cy,cz);camera->SetViewUp(0,0,1);}
    applyHorosCamera(false);
    m_renderer->ResetCamera();
    m_vtkWidget->renderWindow()->Render();
}

void VolumeRenderWindow::setPresetIndex(int index)
{
    if(m_presetCombo)m_presetCombo->setCurrentIndex(std::clamp(index,0,8)+2);
}
