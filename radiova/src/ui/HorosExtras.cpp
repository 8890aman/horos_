#include "HorosExtras.h"
#include "../core/CalciumScore.h"

#include "../core/DatabaseStore.h"
#include "../core/PatientVolume.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QUrl>

#include <dcmtk/dcmdata/dctk.h>
#include <dcmtk/dcmdata/dcuid.h>
#include <dcmtk/dcmdata/dcdeftag.h>
#include <QButtonGroup>
#include <QClipboard>
#include <QGuiApplication>
#include <QRadioButton>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTableWidgetItem>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>

namespace {

QImage windowVolumeSlice(const DicomImageReader::VolumeData &volume, int plane, int index, double wl, double ww)
{
    if (!volume.valid())
        return {};
    const int width = plane == 2 ? volume.height : volume.width;
    const int height = plane == 0 ? volume.height : volume.depth;
    QImage image(width, height, QImage::Format_Grayscale8);
    const double low = wl - ww / 2.0;
    const double scale = 255.0 / std::max(1.0, ww);
    for (int y = 0; y < height; ++y) {
        uchar *line = image.scanLine(y);
        for (int x = 0; x < width; ++x) {
            int vx = x;
            int vy = y;
            int vz = index;
            if (plane == 1) {
                vy = index;
                vz = volume.depth - 1 - y;
            } else if (plane == 2) {
                vx = index;
                vy = x;
                vz = volume.depth - 1 - y;
            }
            vx = std::clamp(vx, 0, volume.width - 1);
            vy = std::clamp(vy, 0, volume.height - 1);
            vz = std::clamp(vz, 0, volume.depth - 1);
            const double value = volume.voxels[size_t(vz) * volume.width * volume.height + size_t(vy) * volume.width + size_t(vx)];
            line[x] = static_cast<uchar>(std::clamp((value - low) * scale, 0.0, 255.0));
        }
    }
    return image;
}

// Horos window/level drag: sideways for contrast, up and down for brightness.
struct WindowLevel
{
    double center = 0.0;
    double width = 1.0;
    void drag(const QPointF &by)
    {
        const double step = std::max(width, 1.0) / 300.0;
        width = std::max(1.0, width + by.x() * step);
        center -= by.y() * step;
    }
};

class SliceCanvas : public QWidget
{
public:
    std::function<void(const QPointF &)> windowDragged;
    std::function<void(const QPoint &)> clicked; // image pixel
    explicit SliceCanvas(QWidget *parent = nullptr) : QWidget(parent) { setMinimumSize(220, 220); }
    void setImages(const QImage &base, const QImage &overlay = {}, double opacity = 0.0)
    {
        m_base = base;
        m_overlay = overlay;
        m_opacity = opacity;
        update();
    }
protected:
    void mousePressEvent(QMouseEvent *event) override { m_last = m_pressed = event->position(); }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (windowDragged)
            windowDragged(event->position() - m_last);
        m_last = event->position();
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (!clicked || m_base.isNull() || event->button() != Qt::LeftButton || (event->position() - m_pressed).manhattanLength() > 4)
            return;
        const QSize fitted = m_base.size().scaled(size(), Qt::KeepAspectRatio);
        const QPointF at = event->position() - QPointF((width() - fitted.width()) / 2, (height() - fitted.height()) / 2);
        const QPoint pixel(int(std::floor(at.x() * m_base.width() / fitted.width())), int(std::floor(at.y() * m_base.height() / fitted.height())));
        if (m_base.rect().contains(pixel))
            clicked(pixel);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), Qt::black);
        if (m_base.isNull())
            return;
        const QSize fitted = m_base.size().scaled(size(), Qt::KeepAspectRatio);
        const QRect target((width() - fitted.width()) / 2, (height() - fitted.height()) / 2, fitted.width(), fitted.height());
        painter.drawImage(target, m_base);
        if (!m_overlay.isNull() && m_opacity > 0.0) {
            painter.setOpacity(m_opacity);
            painter.drawImage(target, m_overlay);
        }
    }
private:
    QImage m_base;
    QImage m_overlay;
    double m_opacity = 0.0;
    QPointF m_last;
    QPointF m_pressed;
};

// One plane with a crosshair; clicking or dragging reports the image point,
// dragging with the right button changes window and level.
class PlaneCanvas : public QWidget
{
public:
    explicit PlaneCanvas(QWidget *parent = nullptr) : QWidget(parent) { setMinimumSize(220, 220); }
    std::function<void(const QPointF &)> picked;
    std::function<void(const QPointF &)> windowDragged;
    void setPlane(const QImage &base, const QImage &overlay, double opacity, const QPointF &cross)
    {
        m_base = base;
        m_overlay = overlay;
        m_opacity = opacity;
        m_cross = cross;
        update();
    }

protected:
    QRectF target() const
    {
        const QSizeF fitted = QSizeF(m_base.size()).scaled(size(), Qt::KeepAspectRatio);
        return QRectF(QPointF((width() - fitted.width()) / 2, (height() - fitted.height()) / 2), fitted);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), Qt::black);
        if (m_base.isNull())
            return;
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF area = target();
        painter.drawImage(area, m_base);
        if (!m_overlay.isNull()) {
            painter.setOpacity(m_opacity);
            painter.drawImage(area, m_overlay);
            painter.setOpacity(1.0);
        }
        const double x = area.x() + (m_cross.x() + 0.5) * area.width() / m_base.width();
        const double y = area.y() + (m_cross.y() + 0.5) * area.height() / m_base.height();
        painter.setPen(QColor(80, 200, 120, 160));
        painter.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        painter.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        m_last = event->position();
        pick(event);
    }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if ((event->buttons() & Qt::RightButton) && windowDragged)
            windowDragged(event->position() - m_last);
        m_last = event->position();
        pick(event);
    }

private:
    void pick(QMouseEvent *event)
    {
        if (!(event->buttons() & Qt::LeftButton) || m_base.isNull() || !picked)
            return;
        const QRectF area = target();
        picked(QPointF(std::clamp((event->position().x() - area.x()) * m_base.width() / area.width() - 0.5, 0.0, m_base.width() - 1.0),
                       std::clamp((event->position().y() - area.y()) * m_base.height() / area.height() - 0.5, 0.0, m_base.height() - 1.0)));
    }
    QImage m_base;
    QImage m_overlay;
    double m_opacity = 0.0;
    QPointF m_cross;
    QPointF m_last;
};

} // namespace

HistogramWindow::HistogramWindow(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Histogram"));
    resize(520, 320);
    auto *layout = new QVBoxLayout(this);
    m_plot = new QLabel(this);
    m_plot->setMinimumHeight(240);
    m_plot->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_plot, 1);
    m_caption = new QLabel(this);
    layout->addWidget(m_caption);
}

void HistogramWindow::setHistogram(const QVector<int> &bins, double minValue, double maxValue, const QString &title)
{
    setWindowTitle(title);
    QImage plot(480, 220, QImage::Format_RGB32);
    plot.fill(QColor(248, 248, 248));
    QPainter painter(&plot);
    painter.setPen(QColor(40, 40, 40));
    painter.drawRect(36, 8, 430, 180);
    int peak = 1;
    for (int bin : bins)
        peak = std::max(peak, bin);
    if (!bins.isEmpty()) {
        const double barWidth = 430.0 / bins.size();
        painter.setBrush(QColor(70, 130, 180));
        painter.setPen(Qt::NoPen);
        for (int i = 0; i < bins.size(); ++i) {
            const int h = qRound(176.0 * bins[i] / peak);
            painter.drawRect(QRectF(37 + i * barWidth, 187 - h, std::max(1.0, barWidth - 0.5), h));
        }
    }
    painter.setPen(QColor(30, 30, 30));
    painter.drawText(QRect(36, 192, 200, 20), Qt::AlignLeft, QString::number(minValue, 'f', 1));
    painter.drawText(QRect(266, 192, 200, 20), Qt::AlignRight, QString::number(maxValue, 'f', 1));
    m_plot->setPixmap(QPixmap::fromImage(plot));
    int pixels = 0;
    for (int bin : bins)
        pixels += bin;
    m_caption->setText(QStringLiteral("%1 pixels    min %2    max %3").arg(pixels).arg(minValue, 0, 'f', 1).arg(maxValue, 0, 'f', 1));
}

RoiVolumeWindow::RoiVolumeWindow(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("ROI Volume"));
    resize(420, 180);
    auto *layout = new QVBoxLayout(this);
    m_text = new QLabel(this);
    m_text->setWordWrap(true);
    layout->addWidget(m_text, 1);
}

void RoiVolumeWindow::setVolumeText(const QString &text)
{
    m_text->setText(text.isEmpty() ? QStringLiteral("Select a closed ROI first.") : text);
}

ThreeDPositionPanel::ThreeDPositionPanel(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("3D Position"));
    auto *layout = new QFormLayout(this);
    m_position = new QLabel(this);
    m_slice = new QSpinBox(this);
    m_slice->setRange(1, 1);
    layout->addRow(QStringLiteral("Image position:"), m_position);
    layout->addRow(QStringLiteral("Slice:"), m_slice);
    connect(m_slice, &QSpinBox::valueChanged, this, [this](int value) { emit sliceRequested(value - 1); });
}

void ThreeDPositionPanel::setPosition(const double position[3], int slice, int count)
{
    m_position->setText(QStringLiteral("%1, %2, %3 mm").arg(position[0], 0, 'f', 2).arg(position[1], 0, 'f', 2).arg(position[2], 0, 'f', 2));
    const QSignalBlocker blocker(m_slice);
    m_slice->setRange(1, std::max(1, count));
    m_slice->setValue(slice + 1);
}

LoupeWidget::LoupeWidget(QWidget *parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
{
    setFixedSize(148, 148);
    setAttribute(Qt::WA_ShowWithoutActivating);
}

void LoupeWidget::showAt(const QImage &image, const QPointF &imagePos, const QPoint &globalPos)
{
    m_image = image;
    m_center = imagePos;
    move(globalPos + QPoint(18, 18));
    show();
    update();
}

void LoupeWidget::hideLoupe()
{
    hide();
}

void LoupeWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), Qt::black);
    if (m_image.isNull())
        return;
    const int side = 36;
    const QRect source(qRound(m_center.x()) - side / 2, qRound(m_center.y()) - side / 2, side, side);
    painter.drawImage(rect().adjusted(2, 2, -2, -2), m_image, source);
    painter.setPen(QPen(QColor(80, 200, 120), 2));
    painter.drawRect(rect().adjusted(1, 1, -2, -2));
}

FlyThruDialog::FlyThruDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Fly Thru"));
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(QStringLiteral("Play the current 3D camera path."), this));
    auto *row = new QHBoxLayout;
    auto *play = new QPushButton(QStringLiteral("Play"), this);
    auto *stop = new QPushButton(QStringLiteral("Stop"), this);
    row->addWidget(play);
    row->addWidget(stop);
    layout->addLayout(row);
    connect(play, &QPushButton::clicked, this, &FlyThruDialog::playRequested);
    connect(stop, &QPushButton::clicked, this, &FlyThruDialog::stopRequested);
}

ThickSlabPanel::ThickSlabPanel(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Thick Slab"));
    auto *layout = new QFormLayout(this);
    m_slider = new QSlider(Qt::Horizontal, this);
    m_slider->setRange(1, 128);
    m_label = new QLabel(this);
    layout->addRow(QStringLiteral("Thickness:"), m_slider);
    layout->addRow(QString(), m_label);
    connect(m_slider, &QSlider::valueChanged, this, [this](int value) { emit thicknessChanged(value); });
}

void ThickSlabPanel::setThickness(int samples, double mm)
{
    const QSignalBlocker blocker(m_slider);
    m_slider->setValue(samples);
    m_label->setText(QStringLiteral("%1 samples    %2 mm").arg(samples).arg(mm, 0, 'f', 1));
}

FourDViewerWindow::FourDViewerWindow(const StudyRecord &record, const QVector<TimePhase> &phases, QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("4D Viewer: %1").arg(record.displaySeries()));
    resize(720, 640);
    auto *central = new QWidget(this);
    auto *layout = new QVBoxLayout(central);
    auto *canvas = new SliceCanvas(central);
    auto *phaseLabel = new QLabel(central);
    auto *phaseSlider = new QSlider(Qt::Horizontal, central);
    auto *sliceLabel = new QLabel(central);
    auto *slider = new QSlider(Qt::Horizontal, central);
    auto *rate = new QSpinBox(central);
    auto *play = new QPushButton(QStringLiteral("Play"), central);
    rate->setRange(1, 30);
    rate->setValue(10);
    rate->setSuffix(QStringLiteral(" phases/s"));
    auto *row = new QHBoxLayout;
    row->addWidget(play);
    row->addWidget(rate);
    row->addStretch(1);
    layout->addWidget(canvas, 1);
    layout->addWidget(phaseLabel);
    layout->addWidget(phaseSlider);
    layout->addWidget(sliceLabel);
    layout->addWidget(slider);
    layout->addLayout(row);
    setCentralWidget(central);
    if (phases.isEmpty())
        return;

    // Each phase is opened when it is first shown.
    const auto readers = std::make_shared<QVector<std::shared_ptr<DicomImageReader>>>(phases.size());
    const auto reader = [readers, phases](int phase) {
        auto &slot = (*readers)[phase];
        if (!slot) {
            slot = std::make_shared<DicomImageReader>();
            slot->loadSeries(phases[phase].files);
        }
        return slot;
    };
    // One window for all phases, so a change in brightness is a real change.
    const auto window = std::make_shared<WindowLevel>(WindowLevel{reader(0)->defaultWindowCenter(), reader(0)->defaultWindowWidth()});
    std::vector<float> values;
    if (!reader(0)->windowInHeader() && reader(0)->frameValues(int(phases.first().files.size() - 1) / 2, values) && !values.empty()) {
        // The end slices often miss the organ, so judge by the middle one.
        const auto [low, high] = std::minmax_element(values.begin(), values.end());
        *window = {(double(*low) + *high) / 2.0, std::max(1.0, double(*high) - *low)};
    }
    phaseSlider->setRange(0, int(phases.size()) - 1);
    slider->setRange(0, int(phases.first().files.size()) - 1);
    slider->setValue(slider->maximum() / 2);
    const auto show = [=]() {
        const int phase = phaseSlider->value();
        canvas->setImages(reader(phase)->frameAt(slider->value(), window->center, window->width));
        phaseLabel->setText(QStringLiteral("%1    (%2 of %3)").arg(phases[phase].label).arg(phase + 1).arg(phases.size()));
        sliceLabel->setText(QStringLiteral("Slice %1 of %2").arg(slider->value() + 1).arg(slider->maximum() + 1));
    };
    show();
    canvas->windowDragged = [window, show](const QPointF &by) {
        window->drag(by);
        show();
    };
    connect(slider, &QSlider::valueChanged, this, show);
    connect(phaseSlider, &QSlider::valueChanged, this, show);
    // Playing runs through time at the chosen slice.
    auto *timer = new QTimer(this);
    timer->setInterval(1000 / rate->value());
    connect(rate, &QSpinBox::valueChanged, timer, [timer](int value) { timer->setInterval(1000 / value); });
    connect(timer, &QTimer::timeout, this, [phaseSlider]() {
        phaseSlider->setValue(phaseSlider->value() >= phaseSlider->maximum() ? 0 : phaseSlider->value() + 1);
    });
    connect(play, &QPushButton::clicked, this, [timer, play]() {
        const bool playing = timer->isActive();
        playing ? timer->stop() : timer->start();
        play->setText(playing ? QStringLiteral("Play") : QStringLiteral("Stop"));
    });
}

CalciumScoringWindow::CalciumScoringWindow(const StudyRecord &record, QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("Calcium Scoring: %1").arg(record.displaySeries()));
    resize(980, 680);
    auto *central = new QWidget(this);
    auto *layout = new QHBoxLayout(central);
    auto *left = new QVBoxLayout;
    auto *canvas = new SliceCanvas(central);
    auto *sliceLabel = new QLabel(central);
    auto *slider = new QSlider(Qt::Horizontal, central);
    left->addWidget(canvas, 1);
    left->addWidget(sliceLabel);
    left->addWidget(slider);
    auto *side = new QWidget(central);
    side->setFixedWidth(400);
    auto *sideLayout = new QVBoxLayout(side);
    layout->addLayout(left, 1);
    layout->addWidget(side);
    setCentralWidget(central);

    const auto label = [side, sideLayout](const QString &text) {
        auto *one = new QLabel(text, side);
        one->setWordWrap(true);
        sideLayout->addWidget(one);
        return one;
    };
    label(QStringLiteral("Choose the artery, then click each plaque in it. Click a plaque again to remove it. "
                         "Everything above 130 HU is tinted, but only what you click counts."));
    static const QColor colours[] = {QColor(255, 214, 10), QColor(255, 69, 58), QColor(48, 209, 88), QColor(10, 132, 255)};
    auto *arteries = new QButtonGroup(side);
    for (int i = 0; i < CalciumScore::ArteryCount; ++i) {
        auto *button = new QRadioButton(CalciumScore::arteryName(i), side);
        QPixmap swatch(12, 12);
        swatch.fill(colours[i]);
        button->setIcon(QIcon(swatch));
        button->setChecked(i == 0);
        arteries->addButton(button, i);
        sideLayout->addWidget(button);
    }
    auto *table = new QTableWidget(CalciumScore::ArteryCount + 1, 3, side);
    table->setHorizontalHeaderLabels({QStringLiteral("Plaques"), QStringLiteral("Agatston"), QStringLiteral("mm³")});
    QStringList rows;
    for (int i = 0; i < CalciumScore::ArteryCount; ++i)
        rows << CalciumScore::arteryName(i);
    table->setVerticalHeaderLabels(rows << QStringLiteral("Total"));
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setFixedHeight(table->verticalHeader()->length() + table->horizontalHeader()->sizeHint().height() + 6);
    sideLayout->addWidget(table);
    auto *total = label({});
    auto *note = label({});
    auto *warning = label({});
    sideLayout->addStretch(1);
    auto *buttons = new QHBoxLayout;
    auto *clear = new QPushButton(QStringLiteral("Clear"), side);
    auto *copy = new QPushButton(QStringLiteral("Copy Result"), side);
    buttons->addWidget(clear);
    buttons->addWidget(copy);
    sideLayout->addLayout(buttons);

    DicomImageReader reader;
    reader.loadSeries(record.filePaths);
    const auto score = std::make_shared<CalciumScore>(reader.buildVolume(record.rowSpacing, record.columnSpacing));
    if (!score->volume().valid()) {
        note->setText(QStringLiteral("Calcium scoring needs a CT series with at least two slices."));
        side->setEnabled(false);
        note->setEnabled(true);
        return;
    }
    const DicomImageReader::VolumeData &volume = score->volume();
    const QStringList warnings = CalciumScore::warnings(reader, volume.spacingZ);
    warning->setText(warnings.join(QLatin1Char('\n')));
    slider->setRange(0, volume.depth - 1);
    slider->setValue(volume.depth / 2);

    const auto window = std::make_shared<WindowLevel>(WindowLevel{50.0, 500.0});
    const auto show = [=]() {
        const DicomImageReader::VolumeData &data = score->volume();
        const int z = slider->value();
        QImage tint(data.width, data.height, QImage::Format_ARGB32);
        tint.fill(Qt::transparent);
        const int16_t *values = data.voxels.data() + size_t(z) * data.width * data.height;
        for (int y = 0; y < data.height; ++y) {
            QRgb *line = reinterpret_cast<QRgb *>(tint.scanLine(y));
            for (int x = 0; x < data.width; ++x) {
                if (values[size_t(y) * data.width + x] >= CalciumScore::kThreshold)
                    line[x] = qRgba(255, 120, 200, 90);
            }
        }
        for (const CalciumScore::Plaque &plaque : score->plaques()) {
            for (const CalciumScore::Region &region : plaque.regions) {
                if (region.slice != z)
                    continue;
                for (const int pixel : region.pixels)
                    tint.setPixel(pixel % data.width, pixel / data.width, colours[plaque.artery].rgba());
            }
        }
        canvas->setImages(windowVolumeSlice(data, 0, z, window->center, window->width), tint, 1.0);
        sliceLabel->setText(QStringLiteral("Slice %1 of %2").arg(z + 1).arg(data.depth));
        for (int i = 0; i <= CalciumScore::ArteryCount; ++i) {
            const CalciumScore::Totals sum = score->totals(i < CalciumScore::ArteryCount ? i : -1);
            table->setItem(i, 0, new QTableWidgetItem(QString::number(sum.plaques)));
            table->setItem(i, 1, new QTableWidgetItem(QString::number(sum.agatston, 'f', 1)));
            table->setItem(i, 2, new QTableWidgetItem(QString::number(sum.volume, 'f', 1)));
        }
        const CalciumScore::Totals all = score->totals();
        total->setText(all.plaques ? QStringLiteral("<b>Agatston score %1</b> (%2)").arg(all.agatston, 0, 'f', 1).arg(CalciumScore::category(all.agatston))
                                   : QStringLiteral("No plaques marked yet."));
    };
    show();
    connect(slider, &QSlider::valueChanged, this, show);
    canvas->windowDragged = [window, show](const QPointF &by) {
        window->drag(by);
        show();
    };
    canvas->clicked = [=](const QPoint &at) {
        QString text;
        score->toggle(slider->value(), at.x(), at.y(), arteries->checkedId(), &text);
        note->setText(text);
        show();
    };
    connect(clear, &QPushButton::clicked, this, [=]() {
        score->clear();
        note->clear();
        show();
    });
    const QString heading = QStringLiteral("%1, %2, %3").arg(record.displayPatient(), record.displayDate(), record.displaySeries());
    connect(copy, &QPushButton::clicked, this, [=]() {
        QStringList lines{heading};
        for (int i = 0; i < CalciumScore::ArteryCount; ++i) {
            const CalciumScore::Totals sum = score->totals(i);
            lines << QStringLiteral("%1: %2 plaques, Agatston %3, volume %4 mm³").arg(CalciumScore::arteryName(i)).arg(sum.plaques).arg(sum.agatston, 0, 'f', 1).arg(sum.volume, 0, 'f', 1);
        }
        const CalciumScore::Totals all = score->totals();
        lines << QStringLiteral("Total: Agatston %1 (%2), volume %3 mm³").arg(all.agatston, 0, 'f', 1).arg(CalciumScore::category(all.agatston)).arg(all.volume, 0, 'f', 1);
        QGuiApplication::clipboard()->setText((lines + warnings).join(QLatin1Char('\n')));
        note->setText(QStringLiteral("Result copied."));
    });
}

PetCtOrthogonalWindow::PetCtOrthogonalWindow(const StudyRecord &ct, const StudyRecord &pet, QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("PET/CT Orthogonal MPR"));
    resize(980, 720);
    auto *central = new QWidget(this);
    auto *grid = new QGridLayout(central);
    auto *note = new QLabel(central);
    note->setWordWrap(true);
    auto *opacity = new QSlider(Qt::Horizontal, central);
    opacity->setRange(0, 100);
    opacity->setValue(50);
    std::array<PlaneCanvas *, 3> canvas{};
    std::array<QSlider *, 3> slider{};
    // Moves along z, y and x of the patient.
    const char *names[] = {"Axial", "Coronal", "Sagittal"};
    for (int i = 0; i < 3; ++i) {
        auto *cell = new QVBoxLayout;
        canvas[i] = new PlaneCanvas(central);
        slider[i] = new QSlider(Qt::Horizontal, central);
        cell->addWidget(new QLabel(QLatin1String(names[i]), central));
        cell->addWidget(canvas[i], 1);
        cell->addWidget(slider[i]);
        grid->addLayout(cell, i / 2, i % 2);
    }
    auto *side = new QVBoxLayout;
    side->addWidget(new QLabel(QStringLiteral("PET opacity"), central));
    side->addWidget(opacity);
    side->addWidget(note);
    side->addStretch(1);
    grid->addLayout(side, 1, 1);
    setCentralWidget(central);

    DicomImageReader ctReader;
    DicomImageReader petReader;
    QString ctError, petError;
    const auto ctVolume = std::make_shared<PatientVolume>();
    const auto petVolume = std::make_shared<PatientVolume>();
    if (ctReader.loadSeries(ct.filePaths))
        *ctVolume = PatientVolume::fromReader(ctReader, &ctError);
    else
        ctError = ctReader.errorString();
    if (petReader.loadSeries(pet.filePaths))
        *petVolume = PatientVolume::fromReader(petReader, &petError);
    else
        petError = petReader.errorString();
    if (!ctVolume->valid()) {
        note->setText(QStringLiteral("The CT cannot be shown: %1").arg(ctError));
        return;
    }
    if (!petVolume->valid())
        note->setText(QStringLiteral("The PET cannot be shown: %1").arg(petError));
    else if (!PatientVolume::sameSpace(ctVolume->frameOfReference(), petVolume->frameOfReference()))
        note->setText(QStringLiteral("NOT ALIGNED: these series were not scanned in the same position, so the PET may be in the wrong place."));

    Vec3 low, high;
    ctVolume->bounds(low, high);
    const double step = ctVolume->smallestSpacing();
    const std::array<int, 3> axis{2, 1, 0};
    for (int i = 0; i < 3; ++i) {
        slider[i]->setRange(0, std::max(1, int(std::lround((high[axis[i]] - low[axis[i]]) / step))));
        slider[i]->setValue(slider[i]->maximum() / 2);
    }
    const auto window = std::make_shared<WindowLevel>(WindowLevel{ctReader.defaultWindowCenter(), ctReader.defaultWindowWidth()});
    double petCenter = 0.0, petWidth = 1.0;
    if (petVolume->valid())
        petVolume->petWindow(petReader, petCenter, petWidth);

    const auto show = [=](int plane) {
        PlaneGrid view;
        view.origin = {low[0], low[1], low[2]};
        view.origin[axis[plane]] += slider[plane]->value() * step;
        // Right of the patient on the left of the picture; head or front up.
        const int across = plane == 2 ? 1 : 0;
        const int down = plane == 0 ? 1 : 2;
        view.du[across] = step;
        view.dv[down] = plane == 0 ? step : -step;
        if (plane != 0)
            view.origin[2] = high[2];
        view.width = int(std::lround((high[across] - low[across]) / step)) + 1;
        view.height = int(std::lround((high[down] - low[down]) / step)) + 1;
        const int h = plane == 2 ? slider[1]->value() : slider[2]->value();
        const int v = plane == 0 ? slider[1]->value() : slider[0]->maximum() - slider[0]->value();
        canvas[plane]->setPlane(ctVolume->renderGray(view, window->center, window->width),
                                petVolume->renderOverlay(view, petCenter, petWidth), opacity->value() / 100.0,
                                QPointF(h, v));
    };
    const auto showAll = [show]() {
        for (int plane = 0; plane < 3; ++plane)
            show(plane);
    };
    for (int i = 0; i < 3; ++i) {
        connect(slider[i], &QSlider::valueChanged, this, showAll);
        canvas[i]->windowDragged = [window, showAll](const QPointF &by) {
            window->drag(by);
            showAll();
        };
        // Clicking a point moves the other two planes to it.
        canvas[i]->picked = [=](const QPointF &at) {
            QSlider *h = i == 2 ? slider[1] : slider[2];
            QSlider *v = i == 0 ? slider[1] : slider[0];
            {
                const QSignalBlocker blockH(h), blockV(v);
                h->setValue(qRound(at.x()));
                v->setValue(i == 0 ? qRound(at.y()) : v->maximum() - qRound(at.y()));
            }
            showAll();
        };
    }
    connect(opacity, &QSlider::valueChanged, this, showAll);
    showAll();
}

void showSubtractionPanel(QWidget *parent, DicomImageReader &reader, int frameCount,
                          const std::function<int(int)> &physicalIndex, const std::function<void()> &refresh)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Subtraction"));
    auto *form = new QFormLayout(&dialog);
    auto *mask = new QComboBox(&dialog);
    mask->addItem(QStringLiteral("Off"), -1);
    for (int i = 0; i < frameCount; ++i)
        mask->addItem(QStringLiteral("Frame %1").arg(i + 1), physicalIndex(i));
    auto *shiftX = new QSpinBox(&dialog);
    auto *shiftY = new QSpinBox(&dialog);
    shiftX->setRange(-20, 20);
    shiftY->setRange(-20, 20);
    form->addRow(QStringLiteral("Mask:"), mask);
    form->addRow(QStringLiteral("Pixel shift X:"), shiftX);
    form->addRow(QStringLiteral("Pixel shift Y:"), shiftY);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    reader.setSubtractionMask(mask->currentData().toInt());
    reader.setSubtractionShift(shiftX->value(), shiftY->value());
    refresh();
}

QString workspacePath(const QString &seriesKey)
{
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/workspaces");
    QDir().mkpath(folder);
    QString safe = seriesKey;
    safe.replace(QLatin1Char('/'), QLatin1Char('_'));
    return folder + QLatin1Char('/') + safe + QStringLiteral(".dcm");
}

bool saveWorkspaceFile(const StudyRecord &record, const QJsonObject &state)
{
    DcmFileFormat file;
    DcmDataset *dataset = file.getDataset();
    char uid[100];
    dataset->putAndInsertString(DCM_SOPClassUID, UID_BasicTextSRStorage);
    dataset->putAndInsertString(DCM_SOPInstanceUID, dcmGenerateUniqueIdentifier(uid, SITE_INSTANCE_UID_ROOT));
    dataset->putAndInsertString(DCM_StudyInstanceUID, record.studyInstanceUid.toUtf8().constData());
    dataset->putAndInsertString(DCM_SeriesInstanceUID, dcmGenerateUniqueIdentifier(uid, SITE_SERIES_UID_ROOT));
    dataset->putAndInsertString(DCM_Modality, "SR");
    dataset->putAndInsertString(DCM_PatientName, record.patientName.toUtf8().constData());
    dataset->putAndInsertString(DCM_PatientID, record.patientId.toUtf8().constData());
    dataset->putAndInsertString(DCM_StudyDate, record.studyDate.toUtf8().constData());
    dataset->putAndInsertString(DCM_SeriesDescription, "Radiova Workspace");
    dataset->putAndInsertString(DCM_ValueType, "TEXT");
    dataset->putAndInsertString(DCM_TextValue, QJsonDocument(state).toJson(QJsonDocument::Compact).constData());
    const QString path = workspacePath(record.seriesKey);
    return file.saveFile(path.toUtf8().constData(), EXS_LittleEndianExplicit).good();
}

QJsonObject loadWorkspaceFile(const QString &seriesKey)
{
    DcmFileFormat file;
    if (file.loadFile(workspacePath(seriesKey).toUtf8().constData()).bad())
        return {};
    OFString text;
    if (file.getDataset()->findAndGetOFString(DCM_TextValue, text).bad())
        return {};
    return QJsonDocument::fromJson(QByteArray(text.c_str())).object();
}
