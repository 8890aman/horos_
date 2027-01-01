#include "ScreenCapture.h"
#include "Viewport3DTools.h"

#include <QVTKOpenGLStereoWidget.h>
#include <QVTKOpenGLWindow.h>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QCursor>
#include <QDate>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QRubberBand>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTime>
#include <QUrl>
#include <QVBoxLayout>

#include <dcmtk/dcmdata/dcdeftag.h>
#include <dcmtk/dcmdata/dcfilefo.h>
#include <dcmtk/dcmdata/dcuid.h>

#include <algorithm>
#include <cstring>
#include <functional>

namespace {

QCursor cameraCursor()
{
    QPixmap pixmap(QStringLiteral(":/icons/ScreenCapture.png"));
    if (pixmap.isNull())
        return QCursor(Qt::CrossCursor);
    pixmap = pixmap.scaled(32, 32, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return QCursor(pixmap, 8, 8);
}

QImage withBlackFrame(const QImage &image)
{
    QImage framed(image.width() + 16, image.height() + 16, QImage::Format_ARGB32);
    framed.fill(Qt::black);
    QPainter painter(&framed);
    painter.drawImage(8, 8, image);
    painter.end();
    return framed;
}

QImage resizedToHeight(const QImage &image, int height)
{
    if (height < 1 || image.isNull())
        return image;
    return image.scaledToHeight(height, Qt::SmoothTransformation);
}

bool saveDicomCapture(const QImage &source, const StudyRecord &record, const QString &seriesName,
                      const QString &seriesId, bool sixteenBit, const QString &path)
{
    DcmFileFormat fileFormat;
    DcmDataset *dataset = fileFormat.getDataset();
    char uid[100] = {0};
    dcmGenerateUniqueIdentifier(uid);
    const QString sopInstanceUid = QString::fromLatin1(uid);
    uid[0] = '\0';
    dcmGenerateUniqueIdentifier(uid);
    const QString seriesInstanceUid = QString::fromLatin1(uid);
    const QString today = QDate::currentDate().toString(QStringLiteral("yyyyMMdd"));
    const QString now = QTime::currentTime().toString(QStringLiteral("HHmmss"));
    auto put = [dataset](const DcmTagKey &key, const QString &value) {
        if (!value.isEmpty())
            dataset->putAndInsertString(key, value.toUtf8().constData());
    };
    put(DCM_SOPClassUID, QStringLiteral("1.2.840.10008.5.1.4.1.1.7"));
    put(DCM_SOPInstanceUID, sopInstanceUid);
    put(DCM_StudyInstanceUID, record.studyInstanceUid.isEmpty() ? seriesInstanceUid : record.studyInstanceUid);
    put(DCM_SeriesInstanceUID, seriesInstanceUid);
    put(DCM_Modality, QStringLiteral("OT"));
    put(DCM_ImageType, QStringLiteral("DERIVED\\SECONDARY\\SCREEN"));
    put(DCM_PatientName, record.patientName);
    put(DCM_PatientID, record.patientId);
    put(DCM_PatientBirthDate, record.patientBirthDate);
    put(DCM_StudyDate, record.studyDate.size() == 8 ? record.studyDate : today);
    put(DCM_StudyTime, record.studyTime.isEmpty() ? now : record.studyTime.left(6));
    put(DCM_SeriesDate, today);
    put(DCM_SeriesTime, now);
    put(DCM_StudyDescription, record.studyDescription);
    put(DCM_SeriesDescription, seriesName.isEmpty() ? QStringLiteral("Screen Capture") : seriesName);
    put(DCM_AccessionNumber, record.accessionNumber);
    put(DCM_ReferringPhysicianName, record.referringPhysician);
    put(DCM_InstitutionName, record.institutionName);
    put(DCM_ConversionType, QStringLiteral("WSD"));
    dataset->putAndInsertString(DCM_SeriesNumber, seriesId.isEmpty() ? "900" : seriesId.toUtf8().constData());
    dataset->putAndInsertString(DCM_InstanceNumber, "1");

    if (sixteenBit) {
        const QImage gray = source.convertToFormat(QImage::Format_Grayscale16);
        const int width = gray.width();
        const int height = gray.height();
        QByteArray pixels;
        pixels.resize(width * height * 2);
        auto *out = reinterpret_cast<quint16 *>(pixels.data());
        for (int y = 0; y < height; ++y) {
            const auto *line = reinterpret_cast<const quint16 *>(gray.constScanLine(y));
            for (int x = 0; x < width; ++x)
                out[y * width + x] = line[x];
        }
        dataset->putAndInsertUint16(DCM_Rows, Uint16(height));
        dataset->putAndInsertUint16(DCM_Columns, Uint16(width));
        dataset->putAndInsertUint16(DCM_SamplesPerPixel, 1);
        dataset->putAndInsertString(DCM_PhotometricInterpretation, "MONOCHROME2");
        dataset->putAndInsertUint16(DCM_BitsAllocated, 16);
        dataset->putAndInsertUint16(DCM_BitsStored, 16);
        dataset->putAndInsertUint16(DCM_HighBit, 15);
        dataset->putAndInsertUint16(DCM_PixelRepresentation, 0);
        dataset->putAndInsertUint16Array(DCM_PixelData, reinterpret_cast<const Uint16 *>(pixels.constData()),
                                         static_cast<unsigned long>(width * height));
    } else {
        const QImage rgb = source.convertToFormat(QImage::Format_RGB888);
        const int width = rgb.width();
        const int height = rgb.height();
        QByteArray pixels(width * height * 3, '\0');
        for (int y = 0; y < height; ++y)
            std::memcpy(pixels.data() + y * width * 3, rgb.constScanLine(y), size_t(width) * 3);
        if (pixels.size() & 1)
            pixels.append('\0');
        dataset->putAndInsertUint16(DCM_Rows, Uint16(height));
        dataset->putAndInsertUint16(DCM_Columns, Uint16(width));
        dataset->putAndInsertUint16(DCM_SamplesPerPixel, 3);
        dataset->putAndInsertString(DCM_PhotometricInterpretation, "RGB");
        dataset->putAndInsertUint16(DCM_BitsAllocated, 8);
        dataset->putAndInsertUint16(DCM_BitsStored, 8);
        dataset->putAndInsertUint16(DCM_HighBit, 7);
        dataset->putAndInsertUint16(DCM_PixelRepresentation, 0);
        dataset->putAndInsertUint16(DCM_PlanarConfiguration, 0);
        dataset->putAndInsertUint8Array(DCM_PixelData, reinterpret_cast<const Uint8 *>(pixels.constData()),
                                        static_cast<unsigned long>(pixels.size()));
    }
    return fileFormat.saveFile(path.toLocal8Bit().constData(), EXS_LittleEndianExplicit).good();
}

class ExportPanel : public QFrame
{
public:
    ExportPanel(QWidget *parent, const QImage &image, const StudyRecord &record,
                std::function<void(bool)> annotationsChanged)
        : QFrame(parent, Qt::Tool | Qt::FramelessWindowHint)
        , m_image(image)
        , m_record(record)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName(QStringLiteral("screenCapturePanel"));
        setStyleSheet(QStringLiteral(
            "QFrame#screenCapturePanel { background: #d8d8d8; border: 1px solid #b0b0b0; border-radius: 8px; }"
            "QLabel { color: #222; font-size: 12px; }"
            "QPushButton { background: #ececec; border: 1px solid #b5b5b5; border-radius: 6px; padding: 4px 10px; }"
            "QPushButton#dicomButton { background: #2f6fed; color: white; border: 0; font-weight: 600; }"
            "QLineEdit, QSpinBox { background: white; border: 1px solid #b5b5b5; min-height: 20px; }"));
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 14, 16, 14);
        layout->setSpacing(8);
        auto *title = new QLabel(QStringLiteral("Export selection to:"), this);
        title->setAlignment(Qt::AlignHCenter);
        title->setStyleSheet(QStringLiteral("font-size:14px; font-weight:600;"));
        layout->addWidget(title);

        auto *dicom = new QPushButton(QStringLiteral("DICOM file"), this);
        dicom->setObjectName(QStringLiteral("dicomButton"));
        layout->addWidget(dicom, 0, Qt::AlignHCenter);

        auto addField = [&](const QString &caption, QLineEdit *edit) {
            auto *row = new QHBoxLayout;
            auto *label = new QLabel(caption, this);
            label->setFixedWidth(84);
            label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            row->addWidget(label);
            row->addWidget(edit, 1);
            layout->addLayout(row);
        };
        m_seriesName = new QLineEdit(record.displaySeries(), this);
        m_seriesId = new QLineEdit(record.seriesNumber.isEmpty() ? QStringLiteral("900") : record.seriesNumber, this);
        addField(QStringLiteral("Series name:"), m_seriesName);
        addField(QStringLiteral("Series ID:"), m_seriesId);

        m_rgb = new QRadioButton(QStringLiteral("As displayed in 8-bit RGB with ROIs"), this);
        m_bw = new QRadioButton(QStringLiteral("As displayed in 16-bit BW"), this);
        m_bw->setChecked(true);
        layout->addWidget(m_rgb);
        layout->addWidget(m_bw);

        auto addButton = [&](const QString &text) {
            auto *button = new QPushButton(text, this);
            layout->addWidget(button);
            return button;
        };
        auto *copy = addButton(QStringLiteral("Copy to clipboard"));
        auto *desktop = addButton(QStringLiteral("Save as file on Desktop"));
        auto *save = addButton(QStringLiteral("Save as file..."));
        auto *preview = addButton(QStringLiteral("Open with Preview"));

        m_annotations = new QCheckBox(QStringLiteral("Add annotations"), this);
        m_annotations->setChecked(true);
        m_frame = new QCheckBox(QStringLiteral("Add black frame"), this);
        layout->addWidget(m_annotations);
        layout->addWidget(m_frame);
        m_size = new QLabel(this);
        m_size->setAlignment(Qt::AlignHCenter);
        layout->addWidget(m_size);

        auto *resizeRow = new QHBoxLayout;
        m_resize = new QCheckBox(QStringLiteral("Resize to:"), this);
        m_resize->setChecked(true);
        m_height = new QSpinBox(this);
        m_height->setRange(16, 8192);
        m_height->setValue(512);
        m_height->setSuffix(QStringLiteral(" pixels"));
        resizeRow->addWidget(m_resize);
        resizeRow->addWidget(m_height, 1);
        layout->addLayout(resizeRow);
        refreshSize();

        connect(m_annotations, &QCheckBox::toggled, this, [annotationsChanged](bool on) {
            if (annotationsChanged)
                annotationsChanged(on);
        });
        connect(m_frame, &QCheckBox::toggled, this, [this]() { refreshSize(); });
        connect(m_resize, &QCheckBox::toggled, this, [this]() { refreshSize(); });
        connect(m_height, &QSpinBox::valueChanged, this, [this]() { refreshSize(); });
        connect(dicom, &QPushButton::clicked, this, [this]() { exportDicom(); });
        connect(copy, &QPushButton::clicked, this, [this]() {
            QApplication::clipboard()->setImage(prepared());
            close();
        });
        connect(desktop, &QPushButton::clicked, this, [this]() {
            const QString folder = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
            const QString path = QDir(folder.isEmpty() ? QDir::homePath() : folder)
                                     .filePath(sixteenBit() ? QStringLiteral("Screenshot.tif") : QStringLiteral("Screenshot.jpg"));
            if (!writeImage(path))
                QMessageBox::warning(this, QStringLiteral("Screenshot"), QStringLiteral("Could not save %1").arg(path));
            close();
        });
        connect(save, &QPushButton::clicked, this, [this]() {
            const QString filter = sixteenBit() ? QStringLiteral("TIFF image (*.tif *.tiff)")
                                                : QStringLiteral("JPEG image (*.jpg);;PNG image (*.png)");
            const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save Screenshot"),
                                                              sixteenBit() ? QStringLiteral("Screenshot.tif") : QStringLiteral("Screenshot.jpg"),
                                                              filter);
            if (!path.isEmpty() && !writeImage(path))
                QMessageBox::warning(this, QStringLiteral("Screenshot"), QStringLiteral("Could not save %1").arg(path));
            if (!path.isEmpty())
                close();
        });
        connect(preview, &QPushButton::clicked, this, [this]() {
            const QString path = QDir::temp().filePath(QStringLiteral("radiova-screenshot.png"));
            prepared().save(path, "PNG");
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            close();
        });
        resize(280, 420);
    }

    bool annotationsWanted() const { return m_annotations && m_annotations->isChecked(); }

    void setImage(const QImage &image)
    {
        m_image = image;
        refreshSize();
    }

private:
    bool sixteenBit() const { return m_bw && m_bw->isChecked(); }

    QImage prepared() const
    {
        QImage image = m_image;
        if (m_resize && m_resize->isChecked())
            image = resizedToHeight(image, m_height->value());
        if (m_frame && m_frame->isChecked())
            image = withBlackFrame(image);
        return image;
    }

    void refreshSize()
    {
        const QImage image = prepared();
        m_size->setText(QStringLiteral("Size:  %1 x %2 pixels").arg(image.width()).arg(image.height()));
    }

    bool writeImage(const QString &path) const
    {
        const QImage image = prepared();
        if (sixteenBit())
            return image.convertToFormat(QImage::Format_Grayscale16).save(path, "TIFF");
        return image.save(path);
    }

    void exportDicom()
    {
        QString path = QFileDialog::getSaveFileName(this, QStringLiteral("DICOM file"),
                                                    QStringLiteral("screenshot.dcm"),
                                                    QStringLiteral("DICOM file (*.dcm)"));
        if (path.isEmpty())
            return;
        if (!path.endsWith(QStringLiteral(".dcm"), Qt::CaseInsensitive))
            path += QStringLiteral(".dcm");
        if (!saveDicomCapture(prepared(), m_record, m_seriesName->text(), m_seriesId->text(), sixteenBit(), path))
            QMessageBox::warning(this, QStringLiteral("Screenshot"), QStringLiteral("Could not save %1").arg(path));
        else
            close();
    }

    QImage m_image;
    StudyRecord m_record;
    QLineEdit *m_seriesName = nullptr;
    QLineEdit *m_seriesId = nullptr;
    QRadioButton *m_rgb = nullptr;
    QRadioButton *m_bw = nullptr;
    QCheckBox *m_annotations = nullptr;
    QCheckBox *m_frame = nullptr;
    QCheckBox *m_resize = nullptr;
    QSpinBox *m_height = nullptr;
    QLabel *m_size = nullptr;
};

} // namespace

ScreenCaptureSession::ScreenCaptureSession(QWidget *host, const StudyRecord &record)
    : QObject(host)
    , m_host(host)
    , m_record(record)
{
    if (m_host)
        m_host->installEventFilter(this);
}

void ScreenCaptureSession::watch(QWidget *target)
{
    if (!target)
        return;
    if (!m_targets.contains(target))
        m_targets.append(target);
    installOn(target);
    if (m_armed)
        target->setCursor(cameraCursor());
}

void ScreenCaptureSession::installOn(QWidget *widget)
{
    if (!widget)
        return;
    widget->installEventFilter(this);
    const auto children = widget->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
    for (QWidget *child : children)
        installOn(child);
}

void ScreenCaptureSession::setGrabber(std::function<QImage(QWidget *, const QRect &, bool)> grabber)
{
    m_grabber = std::move(grabber);
}

void ScreenCaptureSession::setArmed(bool armed)
{
    if (m_armed == armed)
        return;
    m_armed = armed;
    m_dragging = false;
    if (m_band)
        m_band->hide();
    // VTK views take their mouse input on an embedded native window. Filtering
    // it while armed, ahead of the 3D tools, keeps the model still.
    for (const QPointer<QWidget> &target : m_targets) {
        if (!target)
            continue;
        for (QVTKOpenGLStereoWidget *view : target->findChildren<QVTKOpenGLStereoWidget *>()) {
            if (armed)
                view->embeddedOpenGLWindow()->installEventFilter(this);
            else
                view->embeddedOpenGLWindow()->removeEventFilter(this);
        }
    }
    applyCursor(armed);
    emit armedChanged(armed);
}

void ScreenCaptureSession::applyCursor(bool armed)
{
    const QCursor cursor = armed ? cameraCursor() : QCursor(Qt::ArrowCursor);
    for (const QPointer<QWidget> &target : m_targets) {
        if (!target)
            continue;
        if (armed)
            target->setCursor(cursor);
        else
            target->unsetCursor();
        const auto children = target->findChildren<QWidget *>();
        for (QWidget *child : children) {
            if (armed)
                child->setCursor(cursor);
            else
                child->unsetCursor();
        }
    }
    if (!armed && m_host)
        m_host->unsetCursor();
    if (!armed) {
        while (QApplication::overrideCursor())
            QApplication::restoreOverrideCursor();
    }
    if (armed)
        return;
    // The image pane keeps its own tool cursor. Clearing the screenshot cursor
    // is not enough if a later mouse move leaves the camera bitmap in place.
    for (const QPointer<QWidget> &target : m_targets) {
        if (target)
            target->unsetCursor();
    }
}

bool ScreenCaptureSession::eventFilter(QObject *watched, QEvent *event)
{
    if (m_panel && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::NonClientAreaMouseButtonPress)) {
        if (!QApplication::activeModalWidget() && !QApplication::activePopupWidget()) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            const QPoint global = mouse->globalPosition().toPoint();
            if (!m_panel->frameGeometry().contains(global))
                m_panel->close();
        }
    }
    if (m_panel && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            m_panel->close();
            return true;
        }
    }
    if (event->type() == QEvent::KeyPress && m_armed) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            setArmed(false);
            return true;
        }
    }
    if (!m_armed)
        return QObject::eventFilter(watched, event);

    auto *widget = qobject_cast<QWidget *>(watched);
    if (auto *window = qobject_cast<QWindow *>(watched)) {
        for (const QPointer<QWidget> &target : m_targets) {
            if (!target)
                continue;
            for (QVTKOpenGLStereoWidget *view : target->findChildren<QVTKOpenGLStereoWidget *>()) {
                if (view->embeddedOpenGLWindow() == window)
                    widget = view;
            }
        }
    }
    if (!widget)
        return QObject::eventFilter(watched, event);

    QWidget *target = nullptr;
    for (const QPointer<QWidget> &candidate : m_targets) {
        if (candidate && (candidate == widget || candidate->isAncestorOf(widget))) {
            target = candidate;
            break;
        }
    }
    if (!target)
        return QObject::eventFilter(watched, event);

    if (event->type() == QEvent::MouseButtonPress) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::LeftButton)
            return true;
        m_dragging = true;
        m_dragTarget = target;
        m_origin = target->mapFromGlobal(mouse->globalPosition().toPoint());
        if (!m_band)
            m_band = new QRubberBand(QRubberBand::Rectangle, target);
        // A native child stacks above the VTK window; a plain child would hide behind it.
        m_band->setAttribute(Qt::WA_NativeWindow);
        m_band->setGeometry(QRect(m_origin, QSize()));
        m_band->show();
        m_band->raise();
        return true;
    }
    if (event->type() == QEvent::MouseMove && m_dragging && m_dragTarget) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const QPoint now = m_dragTarget->mapFromGlobal(mouse->globalPosition().toPoint());
        if (m_band)
            m_band->setGeometry(QRect(m_origin, now).normalized());
        return true;
    }
    if (event->type() == QEvent::MouseButtonRelease && m_dragging && m_dragTarget) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const QPoint now = m_dragTarget->mapFromGlobal(mouse->globalPosition().toPoint());
        const QRect rect = QRect(m_origin, now).normalized().intersected(m_dragTarget->rect());
        m_dragging = false;
        if (m_band)
            m_band->hide();
        if (rect.width() >= 4 && rect.height() >= 4)
            finishSelection(m_dragTarget, rect);
        return true;
    }
    if (event->type() == QEvent::MouseButtonDblClick)
        return true;
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove
        || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::Wheel)
        return true;
    return QObject::eventFilter(watched, event);
}

QImage ScreenCaptureSession::grabSelection(QWidget *target, const QRect &rect, bool annotations) const
{
    if (m_grabber)
        return m_grabber(target, rect, annotations);
    if (!target)
        return {};
    return Viewport3DTools::grabWithVtk(target, rect);
}

void ScreenCaptureSession::setRecord(const StudyRecord &record)
{
    m_record = record;
}

void ScreenCaptureSession::captureWidget(QWidget *target)
{
    if (!target)
        return;
    finishSelection(target, target->rect());
}

void ScreenCaptureSession::finishSelection(QWidget *target, const QRect &rect)
{
    m_lastTarget = target;
    m_lastRect = rect;
    const QImage image = grabSelection(target, rect, true);
    if (image.isNull())
        return;
    const QPoint global = target->mapToGlobal(rect.bottomRight());
    showExportPanel(image, global);
    setArmed(false);
}

void ScreenCaptureSession::showExportPanel(const QImage &image, const QPoint &globalPos)
{
    if (m_panel)
        m_panel->close();
    auto *panel = new ExportPanel(m_host, image, m_record, [this](bool annotations) {
        refreshPanelImage(annotations);
    });
    m_panel = panel;
    panel->move(globalPos + QPoint(12, 12));
    panel->show();
    panel->raise();
    qApp->installEventFilter(this);
}

void ScreenCaptureSession::refreshPanelImage(bool annotations)
{
    if (!m_panel || !m_lastTarget)
        return;
    const QImage image = grabSelection(m_lastTarget, m_lastRect, annotations);
    if (image.isNull())
        return;
    static_cast<ExportPanel *>(m_panel.data())->setImage(image);
}
