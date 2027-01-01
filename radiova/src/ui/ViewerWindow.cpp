#include "ViewerWindow.h"

#include "../core/BatchExporter.h"
#include "../core/RoiStore.h"
#include "EndoscopyWindow.h"
#include "Horos3DChrome.h"
#include "ImageViewport.h"
#include "ScreenCapture.h"
#include "MprWindow.h"
#include "NavigatorWidget.h"
#include "SurfaceRenderWindow.h"
#include "DicomMetadataDialog.h"
#include "ViewerViewport.h"
#include "VolumeRenderWindow.h"
#include "SeriesState.h"
#include "HorosExtras.h"
#include "PluginRunner.h"

#include <QJsonObject>

#include <QAbstractItemView>
#include <QAction>
#include <QActionGroup>
#include <QButtonGroup>
#include <QApplication>
#include <QFont>
#include <QFontMetrics>
#include <QIcon>
#include <QPen>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDate>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QLocale>
#include <QTime>
#include <QDoubleSpinBox>
#include <QDockWidget>
#include <QEnterEvent>
#include <QEvent>
#include <QEventLoop>
#include <QWindow>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QInputDialog>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QSize>
#include <QMenuBar>
#include <QMouseEvent>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QScreen>
#include <QShowEvent>
#include <QTimer>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QMetaObject>
#include <QSettings>
#include <QTableWidget>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{

QString horosAgeAt(const QDate &birth, const QDate &when)
{
    if (!birth.isValid() || !when.isValid() || when < birth)
        return {};
    int years = when.year() - birth.year();
    if (when < birth.addYears(years))
        --years;
    if (years >= 2)
        return QStringLiteral("%1 y").arg(years);
    int months = (when.year() - birth.year()) * 12 + when.month() - birth.month();
    if (when.day() < birth.day())
        --months;
    if (years >= 1)
        return QStringLiteral("%1 y %2 m").arg(years).arg(std::max(0, months - 12));
    if (months >= 1)
        return QStringLiteral("%1 m").arg(months);
    return QStringLiteral("%1 d").arg(birth.daysTo(when));
}

QString compressionName(const QString &uid)
{
    if (uid == QLatin1String("1.2.840.10008.1.2") || uid == QLatin1String("1.2.840.10008.1.2.1"))
        return QStringLiteral("Uncompressed");
    if (uid == QLatin1String("1.2.840.10008.1.2.2"))
        return QStringLiteral("Uncompressed BigEndian");
    if (uid == QLatin1String("1.2.840.10008.1.2.4.50") || uid == QLatin1String("1.2.840.10008.1.2.4.51"))
        return QStringLiteral("JPEG");
    if (uid == QLatin1String("1.2.840.10008.1.2.4.57") || uid == QLatin1String("1.2.840.10008.1.2.4.70"))
        return QStringLiteral("JPEG Lossless");
    if (uid == QLatin1String("1.2.840.10008.1.2.4.80"))
        return QStringLiteral("JPEGLSLossless");
    if (uid == QLatin1String("1.2.840.10008.1.2.4.81"))
        return QStringLiteral("JPEG-LS");
    if (uid == QLatin1String("1.2.840.10008.1.2.4.90") || uid == QLatin1String("1.2.840.10008.1.2.4.91"))
        return QStringLiteral("JPEG2000");
    if (uid == QLatin1String("1.2.840.10008.1.2.5"))
        return QStringLiteral("RLE");
    return uid;
}

QString horosSeriesDateTime(const StudyRecord &series)
{
    const QString date = series.seriesDate.isEmpty() ? series.studyDate : series.seriesDate;
    const QString time = series.seriesTime.isEmpty() ? series.studyTime : series.seriesTime;
    const QDate day = QDate::fromString(date, QStringLiteral("yyyyMMdd"));
    if (!day.isValid())
        return {};
    const QTime clock = QTime::fromString(time.left(6), QStringLiteral("HHmmss"));
    if (!clock.isValid())
        return day.toString(QStringLiteral("dd/MM/yy"));
    return day.toString(QStringLiteral("dd/MM/yy")) + QStringLiteral(", ") + clock.toString(QStringLiteral("h:mm AP"));
}

QString seriesBadgeText(const StudyRecord &series)
{
    const QString text = series.seriesDescription.toUpper();
    const QStringList tokens = {QStringLiteral("STIR"), QStringLiteral("FLAIR"), QStringLiteral("DWI"),
                                QStringLiteral("PD"), QStringLiteral("T2"), QStringLiteral("T1")};
    for (const QString &token : tokens) {
        if (text.contains(token))
            return token;
    }
    return series.modality.left(4);
}

QString horosSeriesCountText(const StudyRecord &series)
{
    const int count = series.imageCount();
    const bool objects = series.modality.compare(QStringLiteral("SR"), Qt::CaseInsensitive) == 0
        || series.displaySeries().contains(QStringLiteral("Dose"), Qt::CaseInsensitive);
    if (objects)
        return count == 1 ? QStringLiteral("1 Object") : QStringLiteral("%1 Objects").arg(count);
    return count == 1 ? QStringLiteral("1 image") : QStringLiteral("%1 images").arg(count);
}

QChar horosAxisLetter(double x, double y, double z)
{
    const double ax = std::abs(x);
    const double ay = std::abs(y);
    const double az = std::abs(z);
    if (az >= ax && az >= ay)
        return z < 0.0 ? QLatin1Char('I') : QLatin1Char('S');
    if (ax >= ay)
        return x < 0.0 ? QLatin1Char('R') : QLatin1Char('L');
    return y < 0.0 ? QLatin1Char('A') : QLatin1Char('P');
}

QString dicomDateTimeText(const QString &date, const QString &time)
{
    const QDate day = QDate::fromString(date, QStringLiteral("yyyyMMdd"));
    if (!day.isValid())
        return {};
    const QTime clock = QTime::fromString(time.left(6), QStringLiteral("HHmmss"));
    if (!clock.isValid())
        return QLocale::system().toString(day, QLocale::ShortFormat);
    const bool twelveHour = QLocale::system().timeFormat(QLocale::ShortFormat).contains(QLatin1String("AP"), Qt::CaseInsensitive);
    return QLocale::system().toString(day, QLocale::ShortFormat) + QLatin1Char(' ')
        + clock.toString(twelveHour ? QStringLiteral("h:mm:ss AP") : QStringLiteral("HH:mm:ss"));
}

// Horos viewer series strip: 114 px column, image above a compact caption,
// cells packed from the top with almost no gap.
class SeriesThumbDelegate : public QStyledItemDelegate
{
public:
    explicit SeriesThumbDelegate(QListWidget *list)
        : QStyledItemDelegate(list)
        , m_list(list)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        const int width = m_list && m_list->viewport() ? m_list->viewport()->width() : 114;
        return QSize(std::max(96, width), 128);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        painter->save();
        const bool selected = option.state & QStyle::State_Selected;
        painter->fillRect(option.rect, QColor(236, 236, 236));
        const QRect cell = option.rect.adjusted(4, 2, -4, -3);
        const QString seriesName = index.data(Qt::UserRole).toString();
        const QString countText = index.data(Qt::UserRole + 1).toString();
        const QString badge = index.data(Qt::UserRole + 2).toString();
        const QString modality = index.data(Qt::UserRole + 3).toString();
        QFont font = option.font;
        font.setPixelSize(10);
        painter->setFont(font);
        painter->setPen(QColor(30, 30, 30));
        const QRect nameRect(cell.left(), cell.top(), cell.width(), 16);
        painter->drawText(nameRect, Qt::AlignCenter, painter->fontMetrics().elidedText(seriesName, Qt::ElideRight, nameRect.width()));
        const QRect imageRect(cell.left(), nameRect.bottom() + 1, cell.width(), cell.bottom() - nameRect.bottom() - 1);
        painter->fillRect(imageRect, Qt::black);
        const QIcon icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
        if (!icon.isNull()) {
            const QPixmap pixmap = icon.pixmap(imageRect.size());
            const QPoint pos(imageRect.center().x() - pixmap.width() / 2,
                             imageRect.center().y() - pixmap.height() / 2);
            painter->drawPixmap(pos, pixmap);
        }
        const QRect numberBox(imageRect.left() + 2, imageRect.top() + 2, 14, 14);
        painter->fillRect(numberBox, QColor(255, 214, 64));
        painter->setPen(QColor(40, 40, 40));
        painter->drawText(numberBox, Qt::AlignCenter, QString::number(index.row() + 1));
        if (!modality.isEmpty()) {
            const QRect modalityBox(numberBox.right() + 1, imageRect.top() + 2, 22, 14);
            painter->fillRect(modalityBox, QColor(132, 72, 176));
            painter->setPen(Qt::white);
            painter->drawText(modalityBox, Qt::AlignCenter, modality.left(2));
        }
        if (!badge.isEmpty()) {
            font.setBold(true);
            font.setPixelSize(11);
            painter->setFont(font);
            painter->setPen(QColor(255, 220, 70));
            painter->drawText(imageRect.adjusted(4, 18, -4, -16), Qt::AlignHCenter | Qt::AlignTop, badge);
        }
        if (!countText.isEmpty()) {
            font.setBold(false);
            font.setPixelSize(10);
            painter->setFont(font);
            painter->setPen(Qt::white);
            painter->drawText(imageRect.adjusted(2, 0, -3, -2), Qt::AlignRight | Qt::AlignBottom, countText);
        }
        // Series from another study of this patient carry its date.
        const QString otherDate = index.data(Qt::UserRole + 4).toString();
        if (!otherDate.isEmpty()) {
            font.setBold(true);
            font.setPixelSize(10);
            painter->setFont(font);
            const QRect strip(imageRect.left(), imageRect.bottom() - 27, imageRect.width(), 14);
            painter->fillRect(strip, QColor(224, 122, 20));
            painter->setPen(Qt::black);
            painter->drawText(strip, Qt::AlignCenter, otherDate);
        }
        if (selected) {
            painter->setPen(QPen(QColor(220, 40, 40), 2));
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(option.rect.adjusted(1, 1, -2, -2));
        }
        painter->restore();
    }

private:
    QListWidget *m_list = nullptr;
};

class HorosToolRow : public QWidget
{
public:
    HorosToolRow(const QIcon &icon, const QString &text, const QString &shortcut, bool checked, QAction *action, QMenu *menu, QWidget *parent)
        : QWidget(parent)
        , m_icon(icon)
        , m_text(text)
        , m_shortcut(shortcut)
        , m_checked(checked)
        , m_action(action)
        , m_menu(menu)
    {
        setFixedHeight(26);
        setMinimumWidth(240);
        setMouseTracking(true);
    }

    void setHover(bool hover)
    {
        if (m_hover == hover)
            return;
        m_hover = hover;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), m_hover ? QColor(47, 102, 196) : QColor(244, 244, 244));
        const QColor textColor = m_hover ? Qt::white : QColor(17, 17, 17);
        if (m_checked) {
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(QPen(textColor, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const int midY = height() / 2;
            painter.drawLine(QPointF(8, midY), QPointF(12, midY + 4));
            painter.drawLine(QPointF(12, midY + 4), QPointF(19, midY - 4));
        }
        m_icon.paint(&painter, QRect(26, (height() - 18) / 2, 18, 18));
        painter.setPen(textColor);
        painter.drawText(QRect(50, 0, width() - 78, height()), Qt::AlignVCenter | Qt::AlignLeft, m_text);
        if (!m_shortcut.isEmpty())
            painter.drawText(QRect(width() - 28, 0, 20, height()), Qt::AlignVCenter | Qt::AlignRight, m_shortcut);
    }

    void enterEvent(QEnterEvent *) override { setHover(true); }
    void leaveEvent(QEvent *) override { setHover(false); }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && m_action)
            m_action->trigger();
        if (m_menu)
            m_menu->close();
        event->accept();
    }

private:
    QIcon m_icon;
    QString m_text;
    QString m_shortcut;
    bool m_checked = false;
    bool m_hover = false;
    QAction *m_action = nullptr;
    QMenu *m_menu = nullptr;
};

// Per-frame position projected onto the series' slice axis (ImagePositionPatient).
QVector<double> slicePositions(const DicomImageReader &reader)
{
    const int count = reader.frameCount();
    QVector<double> scalars(count, std::numeric_limits<double>::quiet_NaN());
    if (count < 2)
        return scalars;

    QVector<double> px(count), py(count), pz(count);
    QVector<char> valid(count, 0);
    int first = -1, last = -1;
    for (int i = 0; i < count; ++i) {
        double pos[3] = {0.0, 0.0, 0.0};
        if (reader.framePositionAt(i, pos)) {
            px[i] = pos[0]; py[i] = pos[1]; pz[i] = pos[2];
            valid[i] = 1;
            if (first < 0) first = i;
            last = i;
        }
    }
    if (first < 0 || last <= first)
        return scalars;
    const double ax = px[last] - px[first];
    const double ay = py[last] - py[first];
    const double az = pz[last] - pz[first];
    const double len = std::sqrt(ax * ax + ay * ay + az * az);
    if (!(len > 1e-6))
        return scalars;
    for (int i = 0; i < count; ++i) {
        if (valid[i])
            scalars[i] = ((px[i] - px[first]) * ax + (py[i] - py[first]) * ay + (pz[i] - pz[first]) * az) / len;
    }
    return scalars;
}

QIcon viewerGlyphIcon(const QString &kind)
{
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);

    if (kind == QStringLiteral("wl")) {
        painter.setPen(QPen(QColor(80, 80, 80), 1));
        painter.setBrush(QColor(35, 35, 35));
        painter.drawRect(4, 4, 16, 16);
        painter.setBrush(QColor(235, 235, 235));
        painter.drawRect(12, 4, 8, 16);
    } else if (kind == QStringLiteral("move")) {
        painter.setPen(QPen(QColor(38, 96, 170), 2));
        painter.drawLine(12, 3, 12, 21);
        painter.drawLine(3, 12, 21, 12);
        painter.drawLine(12, 3, 9, 7);
        painter.drawLine(12, 3, 15, 7);
        painter.drawLine(12, 21, 9, 17);
        painter.drawLine(12, 21, 15, 17);
        painter.drawLine(3, 12, 7, 9);
        painter.drawLine(3, 12, 7, 15);
        painter.drawLine(21, 12, 17, 9);
        painter.drawLine(21, 12, 17, 15);
    } else if (kind == QStringLiteral("zoom")) {
        painter.setPen(QPen(QColor(70, 70, 70), 2));
        painter.setBrush(QColor(210, 230, 245, 130));
        painter.drawEllipse(4, 4, 12, 12);
        painter.drawLine(14, 14, 21, 21);
    } else if (kind == QStringLiteral("rotate")) {
        painter.setPen(QPen(QColor(80, 80, 80), 2));
        painter.drawArc(4, 4, 16, 16, 20 * 16, 285 * 16);
        painter.setBrush(QColor(80, 80, 80));
        painter.drawEllipse(17, 4, 5, 5);
    } else if (kind == QStringLiteral("length")) {
        painter.setPen(QPen(QColor(30, 150, 80), 2));
        painter.drawLine(5, 19, 19, 5);
        painter.drawLine(5, 19, 9, 19);
        painter.drawLine(5, 19, 5, 15);
        painter.drawLine(19, 5, 15, 5);
        painter.drawLine(19, 5, 19, 9);
    } else if (kind == QStringLiteral("cine")) {
        painter.setPen(QPen(QColor(70, 100, 150), 1));
        painter.setBrush(QColor(220, 235, 250));
        painter.drawRect(5, 7, 12, 13);
        painter.drawRect(8, 4, 12, 13);
        painter.setPen(QPen(QColor(70, 100, 150), 2));
        painter.drawLine(11, 8, 17, 8);
        painter.drawLine(11, 12, 17, 12);
    } else if (kind == QStringLiteral("reset")) {
        painter.setPen(QPen(QColor(120, 60, 60), 2));
        painter.drawLine(6, 6, 18, 18);
        painter.drawLine(18, 6, 6, 18);
    } else if (kind == QStringLiteral("export")) {
        painter.setPen(QPen(QColor(70, 100, 150), 2));
        painter.drawRect(5, 5, 14, 14);
        painter.drawLine(12, 10, 12, 20);
        painter.drawLine(8, 15, 12, 19);
        painter.drawLine(16, 15, 12, 19);
    } else if (kind == QStringLiteral("tiling")) {
        painter.setPen(QPen(QColor(70, 100, 150), 2));
        painter.drawRect(3, 3, 18, 18);
        painter.drawLine(12, 3, 12, 21);
        painter.drawLine(3, 12, 21, 12);
    }

    return QIcon(pixmap);
}

QIcon viewerToolbarIcon(const QString &resource)
{
    QImage image(resource);
    if (image.isNull())
        return QIcon(resource);
    image = image.convertToFormat(QImage::Format_ARGB32);
    const QRgb corner = image.pixel(0, 0);
    const bool knockWhite = qAlpha(corner) > 200 && qRed(corner) > 235 && qGreen(corner) > 235 && qBlue(corner) > 235;
    const bool knockBlack = qAlpha(corner) > 200 && qRed(corner) < 18 && qGreen(corner) < 18 && qBlue(corner) < 18;
    if (knockWhite || knockBlack) {
        for (int y = 0; y < image.height(); ++y) {
            auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                const QRgb pixel = line[x];
                const int r = qRed(pixel);
                const int g = qGreen(pixel);
                const int b = qBlue(pixel);
                if (knockWhite && r > 242 && g > 242 && b > 242)
                    line[x] = qRgba(r, g, b, 0);
                else if (knockBlack && r < 22 && g < 22 && b < 22)
                    line[x] = qRgba(r, g, b, 0);
            }
        }
    }
    return QIcon(QPixmap::fromImage(image));
}

QIcon sharpToolbarIcon(const QString &resource, int height)
{
    QImage image(resource);
    if (image.isNull())
        return QIcon(resource);
    const QPixmap pixmap = QPixmap::fromImage(image).scaledToHeight(height, Qt::SmoothTransformation);
    return QIcon(pixmap);
}

QIcon popupToolbarIcon(const QString &resource, int height)
{
    QImage image(resource);
    if (image.isNull())
        return QIcon(resource);
    const QPixmap source = QPixmap::fromImage(image).scaledToHeight(height, Qt::SmoothTransformation);
    QPixmap composed(source.width() + 10, source.height());
    composed.fill(Qt::transparent);
    QPainter painter(&composed);
    painter.drawPixmap(0, 0, source);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(40, 40, 40));
    const int ax = source.width() + 2;
    const int ay = source.height() / 2 - 1;
    const QPoint points[3] = {QPoint(ax, ay), QPoint(ax + 7, ay), QPoint(ax + 3, ay + 4)};
    painter.drawPolygon(points, 3);
    painter.end();
    return QIcon(composed);
}

QWidget *labeledViewerItem(QWidget *parent, QWidget *control, const QString &caption)
{
    auto *item = new QWidget(parent);
    item->setFixedHeight(78);
    auto *layout = new QVBoxLayout(item);
    layout->setContentsMargins(1, 2, 1, 0);
    layout->setSpacing(1);
    layout->addWidget(control, 1, Qt::AlignHCenter);
    auto *label = new QLabel(caption, item);
    label->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    label->setFixedHeight(14);
    label->setStyleSheet(QStringLiteral("color:#222; font-size:10px;"));
    layout->addWidget(label);
    item->setMinimumWidth(std::max(control->minimumWidth(), control->sizeHint().width()) + 4);
    return item;
}

QImage applyConvolution(const QImage &input, const QVector<double> &kernel, double divisor, double bias)
{
    const int size = kernel.size() == 25 ? 5 : kernel.size() == 9 ? 3 : 0;
    if (input.isNull() || size == 0)
        return input;
    const int radius = size / 2;
    QImage src = input.convertToFormat(QImage::Format_ARGB32);
    QImage out(src.size(), QImage::Format_ARGB32);
    const double d = std::abs(divisor) < 1e-9 ? 1.0 : divisor;
    for (int y = 0; y < src.height(); ++y) {
        for (int x = 0; x < src.width(); ++x) {
            double r = 0.0, g = 0.0, b = 0.0;
            for (int ky = -radius; ky <= radius; ++ky) {
                const int yy = std::clamp(y + ky, 0, src.height() - 1);
                for (int kx = -radius; kx <= radius; ++kx) {
                    const int xx = std::clamp(x + kx, 0, src.width() - 1);
                    const QRgb p = src.pixel(xx, yy);
                    const double k = kernel[(ky + radius) * size + (kx + radius)];
                    r += qRed(p) * k;
                    g += qGreen(p) * k;
                    b += qBlue(p) * k;
                }
            }
            out.setPixel(x, y, qRgba(std::clamp(int(r / d + bias), 0, 255),
                                     std::clamp(int(g / d + bias), 0, 255),
                                     std::clamp(int(b / d + bias), 0, 255), 255));
        }
    }
    return out;
}

} // namespace

QVector<ViewerWindow *> ViewerWindow::s_instances;
bool ViewerWindow::s_syncEnabled = false;
bool ViewerWindow::s_propagateEnabled = true;

ViewerWindow::ViewerWindow(const StudyRecord &record, QWidget *parent)
    : ViewerWindow(record, QVector<StudyRecord>(), parent)
{
}

ViewerWindow::ViewerWindow(const StudyRecord &record, const QVector<StudyRecord> &relatedSeries, QWidget *parent)
    : QMainWindow(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    s_instances << this;
    resize(1120, 760);

    const QSettings settings;
    m_annotationLevel = std::clamp(settings.value(QStringLiteral("viewer/defaultAnnotationLevel"), 0).toInt(), 0, 3);
    m_loopCine = settings.value(QStringLiteral("viewer/loopCine"), true).toBool();
    m_cineFramesPerSecond = std::clamp(settings.value(QStringLiteral("viewer/cineRate"), 12).toInt(), 1, 60);
    m_clutMode = static_cast<DicomImageReader::ClutMode>(
        std::clamp(settings.value(QStringLiteral("viewer/defaultClut"), 0).toInt(), 0, 5));
    m_displayCobb = settings.value(QStringLiteral("viewer/displayCobbAngle"), true).toBool();
    m_crossLines = settings.value(QStringLiteral("annotations/crossLines"), true).toBool();
    m_fusionOpacity = std::clamp(settings.value(QStringLiteral("pet/opacity"), 50).toInt(), 0, 100) / 100.0;

    buildUi();
    buildActions();
    loadRecord(record, relatedSeries);
    m_readyToPropagate = true;
}

ViewerWindow::~ViewerWindow()
{
    const QVector<QPointer<QWidget>> windows = m_reconstructions;
    m_reconstructions.clear();
    for (const QPointer<QWidget> &window : windows) {
        if (window) {
            window->disconnect(this);
            window->close();
        }
    }
    s_instances.removeAll(this);
}

const QVector<ViewerWindow *> &ViewerWindow::displayedViewers()
{
    return s_instances;
}

const StudyRecord &ViewerWindow::record() const
{
    return m_record;
}

const QVector<StudyRecord> &ViewerWindow::relatedSeries() const
{
    return m_relatedSeries;
}

bool ViewerWindow::loadRecord(const StudyRecord &record)
{
    return loadRecord(record, QVector<StudyRecord>());
}

bool ViewerWindow::loadRecord(const StudyRecord &record, const QVector<StudyRecord> &relatedSeries)
{
    if (!m_reconstructions.isEmpty() && record.seriesKey != m_record.seriesKey)
        discardReconstructions();
    m_cineTimer.stop();
    if (m_cineAction)
        m_cineAction->setChecked(false);

    m_relatedSeries = relatedSeries;
    m_studyUid = record.studyInstanceUid;
    if (m_relatedSeries.isEmpty())
        m_relatedSeries << record;
    m_currentSeriesIndex = -1;
    for (int i = 0; i < m_relatedSeries.size(); ++i) {
        if (m_relatedSeries[i].seriesKey == record.seriesKey) {
            m_currentSeriesIndex = i;
            break;
        }
    }
    if (m_currentSeriesIndex < 0) {
        m_relatedSeries.prepend(record);
        m_currentSeriesIndex = 0;
    }
    m_record = m_relatedSeries[m_currentSeriesIndex];
    updateWindowTitle();

    {
        const QSignalBlocker blocker(m_fusionCombo);
        m_fusionCombo->clear();
        m_fusionCombo->addItem(QStringLiteral("Off"));
        for (int i = 0; i < m_relatedSeries.size(); ++i) {
            if (i == m_currentSeriesIndex)
                continue;
            m_fusionCombo->addItem(QStringLiteral("%1 · %2%3").arg(m_relatedSeries[i].modality, m_relatedSeries[i].displaySeries(),
                m_relatedSeries[i].studyInstanceUid == m_studyUid ? QString() : QStringLiteral(" (other study)")), i);
        }
    }
    clearFusion();
    m_fusionOpacitySlider->setEnabled(false);
    if (m_opacityCombo)
        m_opacityCombo->setEnabled(false);

    const bool loaded = loadCurrentSeries();
    if (!loaded)
        QMessageBox::warning(this, QStringLiteral("Unable to open series"), m_reader.errorString());
    return loaded;
}

bool ViewerWindow::loadCurrentSeries()
{
    if (!m_reader.loadSeries(m_record.filePaths))
        return false;

    m_roiPath = m_record.filePaths.isEmpty()
        ? QString()
        : RoiStore::defaultPathForSeries(m_record.filePaths.first());

    m_windowCenter = m_reader.defaultWindowCenter();
    m_windowWidth = m_reader.defaultWindowWidth();
    const int wlPreset = QSettings().value(QStringLiteral("viewer/defaultWlPreset"), 0).toInt();
    static const double presets[][2] = {{0, 0}, {500, 2000}, {40, 400}, {300, 1500}, {40, 80},
                                        {-600, 1500}, {300, 600}, {50, 350}, {60, 160}, {40, 350}};
    if (wlPreset >= 2 && wlPreset <= 9) {
        m_windowCenter = presets[wlPreset][0];
        m_windowWidth = presets[wlPreset][1];
    }
    m_changedBy.clear();
    m_keyFrames.clear();
    m_keyImagesOnly = false;
    m_viewerOrientation = 0;
    m_orientationVolume = {};
    m_paneOrientations.fill(0);
    for (QToolButton *button : m_orientButtons) {
        if (button)
            button->setChecked(button == m_orientButtons[0]);
    }
    resetFrameOrder();
    m_suvEnabled = m_suvEnabled && m_reader.suvBwFactor() > 0.0;

    if (!m_tilingChosenByUser)
        applyHangingProtocol();
    rebuildTiling();
    populateSeriesPanel();
    updateMetadataPanel();
    setStackBase(0);
    if (auto *thicknessLabel = findChild<QLabel *>(QStringLiteral("slabThicknessLabel")))
        thicknessLabel->setText(QString::number(m_fusionOpacitySlider ? m_fusionOpacitySlider->value() : 20));
    if (auto *mmLabel = findChild<QLabel *>(QStringLiteral("slabMmLabel"))) {
        const int thickness = m_fusionOpacitySlider ? m_fusionOpacitySlider->value() : 20;
        mmLabel->setText(QStringLiteral("%1 mm").arg(thickness * sliceSpacingMm(), 0, 'f', 1));
    }
    if (m_screenCapture)
        m_screenCapture->setRecord(m_record);
    return true;
}

void ViewerWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    if (m_windowPlaced)
        return;
    m_windowPlaced = true;
    // Horos WINDOWSIZEVIEWER default fills the useful screen, with the title bar still visible.
    // Horos opens the viewer to the useful screen. Maximized keeps the title bar on screen.
    if (m_keepFloating) {
        const QRect area = screen() ? screen()->availableGeometry() : QRect(80, 80, 1100, 760);
        setWindowState(Qt::WindowNoState);
        setGeometry(area.x() + 90, area.y() + 48, std::max(760, area.width() - 200), std::max(540, area.height() - 140));
        return;
    }
    showMaximized();
}

void ViewerWindow::closeEvent(QCloseEvent *event)
{
    if (m_viewStack && m_viewerPage && m_viewStack->currentWidget() != m_viewerPage) {
        event->ignore();
        closeReconstructionWindow();
        return;
    }
    QMainWindow::closeEvent(event);
}

void ViewerWindow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && isFullScreen()) {
        toggleFullScreen();
        event->accept();
        return;
    }
    if (event->modifiers() == Qt::NoModifier) {
        switch (event->key()) {
        case Qt::Key_W:
            applyToolMode(ImageViewport::ToolMode::WindowLevel);
            event->accept();
            return;
        case Qt::Key_M:
            applyToolMode(ImageViewport::ToolMode::Pan);
            event->accept();
            return;
        case Qt::Key_Z:
            applyToolMode(ImageViewport::ToolMode::Zoom);
            event->accept();
            return;
        case Qt::Key_I:
            applyToolMode(ImageViewport::ToolMode::Rotate);
            event->accept();
            return;
        default:
            break;
        }
    }
    QMainWindow::keyPressEvent(event);
}

void ViewerWindow::toggleFullScreen()
{
    if (isFullScreen()) {
        showMaximized();
        if (QScreen *scr = screen())
            setGeometry(scr->availableGeometry());
    } else {
        showFullScreen();
    }
}

void ViewerWindow::buildUi()
{
    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);

    auto *thumbnailPanel = new QWidget(splitter);
    thumbnailPanel->setObjectName(QStringLiteral("thumbnailPanel"));
    thumbnailPanel->setFixedWidth(168);
    auto *thumbnailLayout = new QVBoxLayout(thumbnailPanel);
    thumbnailLayout->setContentsMargins(0, 0, 0, 0);
    thumbnailLayout->setSpacing(0);

    auto *eyeRow = new QWidget(thumbnailPanel);
    eyeRow->setFixedHeight(22);
    auto *eyeLayout = new QHBoxLayout(eyeRow);
    eyeLayout->setContentsMargins(0, 2, 0, 0);
    m_sidebarEye = new QToolButton(eyeRow);
    m_sidebarEye->setText(QStringLiteral("◉"));
    m_sidebarEye->setToolTip(QStringLiteral("Show or hide the series list"));
    m_sidebarEye->setCheckable(true);
    m_sidebarEye->setChecked(true);
    m_sidebarEye->setAutoRaise(true);
    m_sidebarEye->setFixedSize(28, 18);
    eyeLayout->addStretch();
    eyeLayout->addWidget(m_sidebarEye);
    eyeLayout->addStretch();
    thumbnailLayout->addWidget(eyeRow);

    auto *header = new QWidget(thumbnailPanel);
    header->setObjectName(QStringLiteral("seriesHeader"));
    header->setMinimumHeight(108);
    header->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto *headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(6, 4, 6, 4);
    headerLayout->setSpacing(1);
    auto *headerTop = new QHBoxLayout;
    headerTop->setContentsMargins(0, 0, 0, 0);
    headerTop->setSpacing(4);
    m_sidebarThumb = new QLabel(header);
    m_sidebarThumb->setFixedSize(36, 36);
    m_sidebarThumb->setStyleSheet(QStringLiteral("background:#111;"));
    m_sidebarThumb->setAlignment(Qt::AlignCenter);
    m_sidebarBadge = new QLabel(header);
    m_sidebarBadge->setObjectName(QStringLiteral("seriesBadge"));
    m_sidebarBadge->setAlignment(Qt::AlignCenter);
    m_sidebarBadge->setFixedHeight(18);
    headerTop->addWidget(m_sidebarThumb);
    headerTop->addWidget(m_sidebarBadge, 1);
    headerLayout->addLayout(headerTop);
    m_studyTitleLabel = new QLabel(header);
    m_studyTitleLabel->setObjectName(QStringLiteral("studyTitle"));
    m_studyTitleLabel->setWordWrap(true);
    m_studyTitleLabel->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_studyMetaLabel = new QLabel(header);
    m_studyMetaLabel->setObjectName(QStringLiteral("studyMeta"));
    m_studyMetaLabel->setWordWrap(true);
    m_studyMetaLabel->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    headerLayout->addWidget(m_studyTitleLabel);
    headerLayout->addWidget(m_studyMetaLabel);
    thumbnailLayout->addWidget(header);
    connect(m_sidebarEye, &QToolButton::toggled, this, [this](bool on) {
        if (m_seriesList)
            m_seriesList->setVisible(on);
    });

    m_seriesList = new QListWidget(thumbnailPanel);
    m_seriesList->setObjectName(QStringLiteral("viewerThumbnails"));
    m_seriesList->setViewMode(QListView::ListMode);
    m_seriesList->setFlow(QListView::TopToBottom);
    m_seriesList->setWrapping(false);
    m_seriesList->setMovement(QListView::Static);
    m_seriesList->setResizeMode(QListView::Fixed);
    m_seriesList->setSpacing(0);
    m_seriesList->setUniformItemSizes(true);
    m_seriesList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_seriesList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_seriesList->setItemDelegate(new SeriesThumbDelegate(m_seriesList));
    thumbnailLayout->addWidget(m_seriesList, 1);
    splitter->addWidget(thumbnailPanel);

    auto *imagePanel = new QWidget(splitter);
    auto *imageLayout = new QVBoxLayout(imagePanel);
    imageLayout->setContentsMargins(0, 0, 0, 0);
    imageLayout->setSpacing(0);

    m_sliceSlider = new QSlider(Qt::Horizontal, imagePanel);
    m_sliceSlider->setObjectName(QStringLiteral("sliceSlider"));
    m_sliceSlider->setFixedHeight(22);
    m_sliceSlider->setMinimum(0);
    m_sliceSlider->setMaximum(0);
    imageLayout->addWidget(m_sliceSlider);

    auto *gridHost = new QWidget(imagePanel);
    m_tileLayout = new QGridLayout(gridHost);
    m_tileLayout->setContentsMargins(0, 0, 0, 0);
    m_tileLayout->setSpacing(1);
    imageLayout->addWidget(gridHost, 1);
    splitter->addWidget(imagePanel);
    splitter->setSizes({168, 940});
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    m_viewerPage = splitter;
    m_viewStack = new QStackedWidget(this);
    m_viewStack->addWidget(m_viewerPage);
    setCentralWidget(m_viewStack);

    m_navigator = new NavigatorWidget(this);
    m_navigatorDock = new QDockWidget(QStringLiteral("Navigator"), this);
    m_navigatorDock->setObjectName(QStringLiteral("navigatorDock"));
    m_navigatorDock->setWidget(m_navigator);
    addDockWidget(Qt::RightDockWidgetArea, m_navigatorDock);
    m_navigatorDock->hide();

    m_metadataTable = new QTableWidget(0, 2, this);
    m_metadataTable->setHorizontalHeaderLabels({QStringLiteral("Tag"), QStringLiteral("Value")});
    m_metadataTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_metadataTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_metadataTable->verticalHeader()->hide();
    m_metadataTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_metadataTable->setAlternatingRowColors(true);
    m_metadataDock = new QDockWidget(QStringLiteral("Metadata"), this);
    m_metadataDock->setObjectName(QStringLiteral("metadataDock"));
    m_metadataDock->setWidget(m_metadataTable);
    addDockWidget(Qt::RightDockWidgetArea, m_metadataDock);
    m_metadataDock->hide();
    connect(m_metadataDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible)
            updateMetadataPanel();
    });
    connect(m_navigatorDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible) {
            m_navigator->setSource(activeViewport());
            m_navigator->update();
        }
    });

    m_seriesList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_seriesList, &QListWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        const int row = m_seriesList->indexAt(at).row();
        if (row < 0 || row >= m_relatedSeries.size())
            return;
        const StudyRecord chosen = m_relatedSeries[row];
        QMenu menu(this);
        menu.addAction(QStringLiteral("Open Beside Current"), this, [this, chosen]() { emit compareRequested(chosen); });
        menu.exec(m_seriesList->viewport()->mapToGlobal(at));
    });
    connect(m_seriesList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0)
            activateSeries(row);
    });
    connect(m_sliceSlider, &QSlider::valueChanged, this, &ViewerWindow::showFrame);
    connect(&m_cineTimer, &QTimer::timeout, this, [this]() {
        const int count = displayFrameCount();
        if (count <= 0)
            return;
        if (!panesShareOrientation()) {
            bool advanced = false;
            for (int pane = 0; pane < m_panes.size(); ++pane) {
                const int paneCountFrames = frameCountForPane(pane);
                if (paneCountFrames <= 1)
                    continue;
                int next = m_paneFrames[pane] + 1;
                if (next >= paneCountFrames) {
                    if (!m_loopCine) {
                        m_cineTimer.stop();
                        if (m_cineAction)
                            m_cineAction->setChecked(false);
                        return;
                    }
                    next = 0;
                }
                m_paneFrames[pane] = next;
                advanced = true;
            }
            if (!advanced)
                return;
            m_currentFrame = m_paneFrames.value(m_activePane, m_currentFrame);
            {
                const QSignalBlocker blocker(m_sliceSlider);
                m_sliceSlider->setMaximum(std::max(0, displayFrameCount() - 1));
                m_sliceSlider->setValue(m_currentFrame);
            }
            refreshAllPanes();
            return;
        }
        const int base = m_paneFrames.isEmpty() ? 0 : m_paneFrames.first();
        int next = base + 1;
        if (m_keyImagesOnly && !m_keyFrames.isEmpty()) {
            next = -1;
            for (int i = base + 1; i < count; ++i) {
                if (m_keyFrames.contains(physicalIndex(i))) {
                    next = i;
                    break;
                }
            }
            if (next < 0) {
                if (!m_loopCine) {
                    m_cineTimer.stop();
                    if (m_cineAction)
                        m_cineAction->setChecked(false);
                    return;
                }
                for (int i = 0; i < count; ++i) {
                    if (m_keyFrames.contains(physicalIndex(i))) {
                        next = i;
                        break;
                    }
                }
                if (next < 0)
                    return;
            }
            setStackBase(next);
            return;
        }
        if (next + std::max(0, paneCount() - 1) >= count) {
            if (!m_loopCine) {
                m_cineTimer.stop();
                if (m_cineAction)
                    m_cineAction->setChecked(false);
                return;
            }
            next = 0;
        }
        setStackBase(next);
    });
    connect(&m_navigatorTimer, &QTimer::timeout, this, [this]() {
        if (m_navigatorDock->isVisible()) {
            m_navigator->setSource(activeViewport());
            m_navigator->update();
        }
    });
    m_navigatorTimer.start(250);

    setStyleSheet(QStringLiteral(R"(
        QMainWindow { background: #f3f3f3; }
        QMenuBar { background: #f7f7f7; color: #1a1a1a; border-bottom: 1px solid #d0d0d0; }
        QMenuBar::item { padding: 5px 10px; }
        QMenuBar::item:selected { background: #e4eefb; }
        QMenu { background: #fbfbfb; color: #1a1a1a; border: 1px solid #bdbdbd; }
        QMenu::item { padding: 5px 24px 5px 22px; }
        QMenu::item:selected { background: #2f66c4; color: white; }
        QMenu::item:disabled { color: #8a8a8a; }
        QToolBar { background: #f4f4f4; border: 0; border-bottom: 1px solid #c8c8c8; padding: 0px; spacing: 0px; }
        QToolBar#viewerToolbar QToolButton { padding: 1px 2px; font-size: 10px; background: transparent; border: 0; color: #1a1a1a; }
        QToolBar#viewerToolbar QToolButton:checked { background: #d5e4f7; border: 1px solid #8eadd4; }
        QToolBar#viewerToolbar QToolButton#mouseTool { border: 1px solid #b5b5b5; border-radius: 0; background: #f7f7f7; padding: 1px; }
        QToolBar#viewerToolbar QToolButton#mouseTool:checked { background: #d6e6fb; border-color: #6d8eb8; }
        QToolBar#viewerToolbar QToolButton#seriesPopup { background: #111111; border: 1px solid #8d8d8d; padding: 1px; }
        QToolBar#viewerToolbar QToolButton#seriesPopup::menu-indicator { image: none; width: 0px; }
        QToolBar#viewerToolbar QToolButton#roiArrow { border: 1px solid #b5b5b5; border-left: 0; border-radius: 0; background: #f7f7f7; padding: 0; }
        QToolBar#viewerToolbar QToolButton#roiArrow:hover { background: #e7eef8; }
        QToolBar#viewerToolbar QToolButton#roiArrow::menu-indicator { image: none; width: 0px; }
        QToolBar#viewerToolbar QRadioButton { color: #1a1a1a; font-size: 10px; spacing: 2px; }
        QToolBar#viewerToolbar QRadioButton::indicator { width: 12px; height: 12px; }
        QToolBar#viewerToolbar QCheckBox { color: #1a1a1a; font-size: 10px; spacing: 2px; }
        QToolBar#viewerToolbar QComboBox { font-size: 10px; color: #1a1a1a; background: #ffffff; border: 1px solid #b7b7b7; border-radius: 3px; min-height: 16px; max-height: 17px; padding: 0 16px 0 4px; }
        QToolBar#viewerToolbar QComboBox:disabled { color: #8a8a8a; background: #f3f3f3; }
        QToolBar#viewerToolbar QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: center right; width: 14px; border: 0; }
        QToolBar#viewerToolbar QComboBox::down-arrow { width: 0; height: 0; border-left: 3px solid transparent; border-right: 3px solid transparent; border-top: 4px solid #444444; }
        QToolBar#viewerToolbar QComboBox QAbstractItemView { background: #ffffff; color: #1a1a1a; border: 1px solid #b7b7b7; selection-background-color: #2f66c4; selection-color: #ffffff; font-size: 11px; }
        QToolBar#viewerToolbar QLabel { color: #1a1a1a; font-size: 10px; }
        QToolButton { color: #1a1a1a; background: transparent; border: 1px solid transparent; border-radius: 4px; padding: 4px; }
        QToolButton:hover { background: #e2e8f0; border-color: #c5d0de; }
        QToolButton:pressed, QToolButton:checked { background: #d5e4f7; border-color: #8eadd4; }
        QToolButton:disabled { color: #909090; }
        QToolButton::menu-button { border: 0; background: transparent; width: 12px; }
        QToolButton::menu-arrow { width: 8px; height: 8px; }
        QToolButton::menu-indicator { subcontrol-origin: padding; subcontrol-position: bottom right; width: 8px; height: 8px; }
        QWidget#thumbnailPanel { background: #ececec; border-right: 1px solid #d0d0d0; }
        QWidget#seriesHeader { background: #f4e7a2; }
        QLabel#seriesBadge { background: #8a4fbe; color: white; font-size: 11px; font-weight: 700; border-radius: 2px; padding: 0 4px; }
        QLabel#studyTitle { color: #222222; font-size: 10px; font-weight: 600; padding: 2px 2px 0 2px; }
        QLabel#studyMeta { color: #333333; font-size: 9px; padding: 0 2px 2px 2px; }
        QWidget#seriesHeader { background: #f4e7a2; min-height: 108px; }
        QListWidget#viewerThumbnails { background: #ececec; border: 0; color: #222222; font-size: 10px; outline: 0; padding: 0; }
        QListWidget#viewerThumbnails::item { background: transparent; border: 0; margin: 0; padding: 0; }
        QListWidget#viewerThumbnails::item:selected { background: transparent; border: 0; color: #222222; }
        QSlider#sliceSlider { background: #e4e4e4; border-top: 1px solid #cfcfcf; border-bottom: 1px solid #bdbdbd; padding: 3px 10px; margin: 0; min-height: 18px; }
        QSlider#sliceSlider::groove:horizontal { height: 6px; background: #9f9f9f; border: 0; border-radius: 3px; }
        QSlider#sliceSlider::handle:horizontal { width: 14px; margin: -5px 0; border-radius: 7px; background: #ffffff; border: 1px solid #4f4f4f; }
        QSlider#sliceSlider::sub-page:horizontal { background: #3f6fb5; border-radius: 3px; }
        QSplitter::handle { background: #d4d4d4; width: 1px; }
        QStatusBar { background: #ececec; color: #444444; border-top: 1px solid #d0d0d0; font-size: 10px; }
    )"));
}

void ViewerWindow::rebuildTiling()
{
    const int wanted = std::max(1, m_tileRows * m_tileColumns);
    while (m_panes.size() > wanted) {
        delete m_panes.takeLast();
        m_paneFrames.removeLast();
        if (!m_paneOrientations.isEmpty())
            m_paneOrientations.removeLast();
    }
    while (m_panes.size() < wanted) {
        const int index = m_panes.size();
        int inherited = m_viewerOrientation;
        if (!m_paneOrientations.isEmpty())
            inherited = m_paneOrientations.value(std::clamp(m_activePane, 0, int(m_paneOrientations.size()) - 1), m_viewerOrientation);
        if (inherited != 0 && !m_orientationVolume.valid())
            inherited = 0;
        auto *pane = new ViewerViewport(m_tileLayout->parentWidget());
        pane->setToolMode(m_toolMode);
        pane->setRightToolMode(m_rightToolMode);
        pane->setAnnotationLevel(static_cast<ImageViewport::AnnotationLevel>(m_annotationLevel));
        pane->setPixelSpacing(m_record.rowSpacing, m_record.columnSpacing);
        pane->setPixelValueProvider([this, index](int x, int y, double &value) {
            if (index >= m_paneFrames.size())
                return false;
            const int orientation = paneOrientation(index);
            const int logical = m_paneFrames[index];
            const bool ok = orientation == 0
                ? orientedPixel(0, physicalIndex(logical), x, y, value)
                : orientedPixel(orientation, logical, x, y, value);
            if (!ok)
                return false;
            if (m_suvEnabled && m_reader.suvBwFactor() > 0.0)
                value *= m_reader.suvBwFactor();
            return true;
        });
        connect(pane, &ImageViewport::activated, this, [this, index]() { setActivePane(index); });
        connect(pane, &ImageViewport::sliceDelta, this, [this, index](int delta) {
            setActivePane(index);
            paneStepSlice(index, delta);
        });
        connect(pane, &ImageViewport::windowLevelDelta, this, [this](int dx, int dy) { adjustWindowLevel(dx, dy); });
        connect(pane, &ImageViewport::fusionWindowDelta, this, [this](int dx, int dy) { adjustFusionWindowLevel(dx, dy); });
        // ROI subsystem: slices are stored as physical frame indices (see refreshPane).
        pane->setSliceCount(displayFrameCount());
        pane->setSliceSpacing(sliceSpacingMm());
        pane->setVolumeProvider([this](int slice, int x, int y, double &value) {
            return m_reader.pixelValueAt(slice, x, y, value);
        });
        pane->setPixelWriter([this](int slice, int x, int y, double value) {
            return m_reader.setPixelValueAt(slice, x, y, value);
        });
        connect(pane, &ImageViewport::annotationsChanged, this, [this, index]() {
            if (index < m_panes.size())
                syncRoisFrom(m_panes[index]);
        });
        connect(pane, &ImageViewport::growSeedClicked, this, &ViewerWindow::runGrowRegion);
        connect(pane, &ImageViewport::contextMenuRequested, this, [this, index](const QPoint &globalPos, const QPoint &viewPos) {
            setActivePane(index);
            showPaneContextMenu(globalPos, viewPos);
        });
        connect(pane, &ImageViewport::detachRequested, this, [this, index]() { detachPane(index); });
        connect(pane, &ImageViewport::viewAdjusted, this, [this, index]() {
            if (index < 0 || index >= m_panes.size())
                return;
            m_panes[index]->syncViewTrack();
            if (m_activePane != index)
                setActivePane(index);
            propagateLive();
        });
        connect(pane, &ImageViewport::expandToggleRequested, this, [this, index]() { togglePaneExpand(index); });
        connect(pane, &ImageViewport::orientationMenuRequested, this, [this, index](const QPoint &globalPos) {
            setActivePane(index);
            QMenu menu(this);
            QString plane = QStringLiteral("Axial");
            const int panePlane = paneOrientation(index);
            if (panePlane == 1)
                plane = QStringLiteral("Coronal");
            else if (panePlane == 2)
                plane = QStringLiteral("Sagittal");
            else {
                double row[3] = {1.0, 0.0, 0.0};
                double column[3] = {0.0, 1.0, 0.0};
                if (m_reader.frameOrientationAt(physicalIndex(m_paneFrames.value(index, m_currentFrame)), row, column)) {
                    const double nx = row[1] * column[2] - row[2] * column[1];
                    const double ny = row[2] * column[0] - row[0] * column[2];
                    const double nz = row[0] * column[1] - row[1] * column[0];
                    const double ax = std::abs(nx);
                    const double ay = std::abs(ny);
                    const double az = std::abs(nz);
                    if (ay >= ax && ay >= az)
                        plane = QStringLiteral("Coronal");
                    else if (ax >= ay && ax >= az)
                        plane = QStringLiteral("Sagittal");
                }
            }
            const QStringList planes{QStringLiteral("Axial"), QStringLiteral("Coronal"), QStringLiteral("Sagittal")};
            for (int i = 0; i < planes.size(); ++i) {
                QAction *action = menu.addAction(planes.at(i));
                action->setCheckable(true);
                action->setChecked(planes.at(i) == plane);
                connect(action, &QAction::triggered, this, [this, index, i]() { setPaneOrientation(index, i); });
            }
            menu.addSeparator();
            const int currentAngle = (qRound(m_panes.value(index)->rotationDegrees()) % 360 + 360) % 360;
            for (int degrees : {0, 90, 180, 270}) {
                QAction *action = menu.addAction(QStringLiteral("Angle %1").arg(degrees));
                action->setCheckable(true);
                action->setChecked(currentAngle == degrees);
                connect(action, &QAction::triggered, this, [this, index, degrees]() {
                    setActivePane(index);
                    setImageRotation(degrees);
                });
            }
            menu.exec(globalPos);
        });
        m_panes << pane;
        m_paneFrames << 0;
        m_paneOrientations << inherited;
    }
    // Reposition in the grid.
    for (int r = 0; r < 4; ++r)
        m_tileLayout->setRowStretch(r, r < m_tileRows ? 1 : 0);
    for (int c = 0; c < 4; ++c)
        m_tileLayout->setColumnStretch(c, c < m_tileColumns ? 1 : 0);
    for (int i = 0; i < m_panes.size(); ++i) {
        m_tileLayout->removeWidget(m_panes[i]);
        m_tileLayout->addWidget(m_panes[i], i / m_tileColumns, i % m_tileColumns);
        applyPaneOrientationGeometry(i);
        m_panes[i]->setDetachOverlayVisible(m_panes.size() > 1);
        m_panes[i]->show();
    }
    syncTilingButtons();
    if (m_activePane >= m_panes.size())
        m_activePane = 0;
    const int base = m_paneFrames.isEmpty() ? 0 : m_paneFrames.first();
    if (panesShareOrientation()) {
        setStackBase(base);
    } else {
        for (int i = 0; i < m_panes.size(); ++i)
            m_paneFrames[i] = std::clamp(m_paneFrames[i], 0, std::max(0, frameCountForPane(i) - 1));
        refreshAllPanes();
    }
    setActivePane(m_activePane);
    distributeRoisFromDisk();
    refreshAllPanes();
    if (m_screenCapture) {
        for (ViewerViewport *pane : m_panes)
            m_screenCapture->watch(pane);
    }
}

void ViewerWindow::setTiling(int rows, int columns)
{
    m_paneExpanded = false;
    m_tileRows = std::clamp(rows, 1, 4);
    m_tileColumns = std::clamp(columns, 1, 4);
    m_tilingChosenByUser = true;
    const QString key = QStringLiteral("%1x%2").arg(m_tileRows).arg(m_tileColumns);
    for (QActionGroup *group : m_tilingGroups) {
        const QSignalBlocker blocker(group);
        for (QAction *a : group->actions())
            a->setChecked(a->data().toString() == key);
    }
    rebuildTiling();
}

void ViewerWindow::syncTilingButtons()
{
    for (QToolButton *button : m_tilingButtons) {
        if (!button)
            continue;
        const QStringList parts = button->objectName().mid(5).split(QLatin1Char('x'));
        const bool checked = parts.size() == 2 && parts[0].toInt() == m_tileRows && parts[1].toInt() == m_tileColumns;
        const QSignalBlocker blocker(button);
        button->setChecked(checked);
    }
}

QIcon ViewerWindow::tilingIcon(int rows, int columns) const
{
    QPixmap pixmap(46, 34);
    pixmap.fill(QColor(12, 12, 12));
    QPainter painter(&pixmap);
    painter.setPen(QPen(QColor(168, 168, 168), 1));
    const int gap = 2;
    const int cellW = std::max(2, (pixmap.width() - gap * (columns + 1)) / columns);
    const int cellH = std::max(2, (pixmap.height() - gap * (rows + 1)) / rows);
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const QRect cell(gap + column * (cellW + gap), gap + row * (cellH + gap), cellW, cellH);
            painter.fillRect(cell, QColor(48, 48, 48));
            painter.drawRect(cell);
        }
    }
    painter.end();
    return QIcon(pixmap);
}

void ViewerWindow::togglePaneExpand(int pane)
{
    if (m_paneExpanded) {
        const int rows = m_savedTileRows;
        const int columns = m_savedTileColumns;
        const int active = m_savedActivePane;
        const QVector<int> frames = m_savedPaneFrames;
        const QVector<int> orientations = m_savedPaneOrientations;
        m_paneExpanded = false;
        m_tileRows = std::clamp(rows, 1, 4);
        m_tileColumns = std::clamp(columns, 1, 4);
        m_tilingChosenByUser = true;
        rebuildTiling();
        if (m_paneOrientations.size() == orientations.size())
            m_paneOrientations = orientations;
        if (m_paneFrames.size() == frames.size())
            m_paneFrames = frames;
        for (int i = 0; i < m_panes.size(); ++i)
            applyPaneOrientationGeometry(i);
        setActivePane(std::clamp(active, 0, std::max(0, paneCount() - 1)));
        refreshAllPanes();
        syncTilingButtons();
        return;
    }

    if (pane < 0 || pane >= m_panes.size())
        return;

    if (m_tileRows * m_tileColumns > 1) {
        m_savedTileRows = m_tileRows;
        m_savedTileColumns = m_tileColumns;
        m_savedActivePane = pane;
        m_savedPaneFrames = m_paneFrames;
        m_savedPaneOrientations = m_paneOrientations;
        const int slice = m_paneFrames.value(pane, m_currentFrame);
        const int orientation = paneOrientation(pane);
        m_tileRows = 1;
        m_tileColumns = 1;
        rebuildTiling();
        m_paneExpanded = true;
        setPaneOrientation(0, orientation);
        showFrame(slice);
        syncTilingButtons();
        return;
    }

    toggleFullScreen();
}

void ViewerWindow::detachPane(int pane)
{
    if (pane < 0 || pane >= m_panes.size())
        return;
    const int slice = m_paneFrames.value(pane, m_currentFrame);
    auto *viewer = new ViewerWindow(m_record, m_relatedSeries, parentWidget());
    viewer->showDetached(slice, m_windowCenter, m_windowWidth, paneOrientation(pane));
    if (ViewerViewport *source = m_panes.value(pane)) {
        if (ViewerViewport *target = viewer->activeViewport()) {
            target->applyViewState(source->userZoom(), source->rotationDegrees(), source->panOffset(),
                                   source->flippedHorizontally(), source->flippedVertically());
        }
    }
    if (s_propagateEnabled)
        viewer->receivePropagatedSettings(*this);
    if (s_syncEnabled)
        broadcastSliceSync();
}

void ViewerWindow::showDetached(int logicalSlice, double windowCenter, double windowWidth, int orientation)
{
    m_readyToPropagate = false;
    m_keepFloating = true;
    m_windowPlaced = false;
    m_windowCenter = windowCenter;
    m_windowWidth = windowWidth;
    m_syncEnabled = s_syncEnabled;
    if (m_syncAction) {
        const QSignalBlocker blocker(m_syncAction);
        m_syncAction->setChecked(s_syncEnabled);
    }
    setTiling(1, 1);
    setViewerOrientation(orientation);
    showFrame(logicalSlice);
    refreshAllPanes();
    show();
    const QRect area = screen() ? screen()->availableGeometry() : QRect(80, 80, 1100, 760);
    const QRect floating(area.x() + 90, area.y() + 48, std::max(760, area.width() - 200), std::max(540, area.height() - 140));
    setWindowState(Qt::WindowNoState);
    setGeometry(floating);
    QTimer::singleShot(250, this, [this, floating]() {
        setWindowState(Qt::WindowNoState);
        setGeometry(floating);
        raise();
        activateWindow();
    });
    m_readyToPropagate = true;
}

void ViewerWindow::applyHangingProtocol()
{
    const QSettings settings;
    QString protocol = settings.value(QStringLiteral("hanging/") + m_record.modality.toUpper()).toString();
    if (protocol.isEmpty())
        protocol = settings.value(QStringLiteral("viewer/hangingProtocol"), QStringLiteral("1x1")).toString();
    m_tileRows = std::clamp(protocol.section(QLatin1Char('x'), 0, 0).toInt(), 1, 4);
    m_tileColumns = std::clamp(protocol.section(QLatin1Char('x'), 1, 1).toInt(), 1, 4);
}

int ViewerWindow::paneCount() const
{
    return static_cast<int>(m_panes.size());
}

int ViewerWindow::paneSegmentSize(int) const
{
    return std::max(0, displayFrameCount());
}

int ViewerWindow::paneSegmentStart(int) const
{
    return 0;
}

void ViewerWindow::setActivePane(int pane)
{
    if (pane < 0 || pane >= m_panes.size())
        return;
    m_activePane = pane;
    m_viewport = m_panes[pane];
    m_currentFrame = m_paneFrames[pane];
    m_viewerOrientation = paneOrientation(pane);
    for (int i = 0; i < 3; ++i) {
        if (m_orientButtons[i])
            m_orientButtons[i]->setChecked(i == m_viewerOrientation);
    }
    m_viewport->setFocus();
    {
        // Shrinking the range emits valueChanged, which would jump this pane to the
        // previous pane's slice number.
        const QSignalBlocker blocker(m_sliceSlider);
        m_sliceSlider->setMaximum(std::max(0, displayFrameCount() - 1));
        const int sliderValue = panesShareOrientation()
            ? (m_paneFrames.isEmpty() ? 0 : m_paneFrames.first())
            : m_paneFrames[pane];
        m_sliceSlider->setValue(sliderValue);
    }
    if (m_navigatorDock->isVisible())
        m_navigator->setSource(m_viewport);
    updateOverlay();
}

void ViewerWindow::setStackBase(int base)
{
    if (m_panes.isEmpty())
        return;
    if (!panesShareOrientation()) {
        const int pane = std::clamp(m_activePane, 0, int(m_panes.size()) - 1);
        const int count = frameCountForPane(pane);
        if (count <= 0)
            return;
        const int previous = m_paneFrames[pane];
        m_paneFrames[pane] = std::clamp(base, 0, count - 1);
        m_currentFrame = m_paneFrames[pane];
        if (s_syncEnabled && m_currentFrame != previous)
            syncOtherPanes(pane, m_currentFrame - previous);
        {
            const QSignalBlocker blocker(m_sliceSlider);
            m_sliceSlider->setMaximum(std::max(0, count - 1));
            m_sliceSlider->setValue(m_currentFrame);
        }
        refreshAllPanes();
        if (m_navigatorDock->isVisible())
            m_navigator->update();
        broadcastSliceSync();
        if (!m_applyingSync)
            propagateLive();
        return;
    }
    const int count = displayFrameCount();
    if (count <= 0)
        return;
    const int tiles = paneCount();
    const int maxBase = std::max(0, count - 1);
    base = std::clamp(base, 0, maxBase);
    if (base + tiles - 1 >= count)
        base = std::max(0, count - tiles);
    for (int i = 0; i < tiles; ++i)
        m_paneFrames[i] = std::clamp(base + i, 0, count - 1);
    m_currentFrame = m_paneFrames[std::clamp(m_activePane, 0, tiles - 1)];
    {
        const QSignalBlocker blocker(m_sliceSlider);
        m_sliceSlider->setMaximum(std::max(0, count - 1));
        m_sliceSlider->setValue(m_paneFrames.first());
    }
    refreshAllPanes();
    if (m_navigatorDock->isVisible())
        m_navigator->update();
    broadcastSliceSync();
    if (!m_applyingSync)
        propagateLive();
}

// Panes in different planes have no common slice position, so Sync moves the
// others the same distance in millimetres as the scrolled one.
void ViewerWindow::syncOtherPanes(int source, int delta)
{
    auto spacing = [this](int pane) {
        const int orientation = paneOrientation(pane);
        const double mm = orientation == 0 ? m_orientationVolume.spacingZ
            : orientation == 1 ? m_orientationVolume.spacingY : m_orientationVolume.spacingX;
        return mm > 0.0 ? mm : 1.0;
    };
    const int sourceCount = frameCountForPane(source);
    m_paneSyncPos.resize(m_paneFrames.size());
    for (int pane = 0; pane < m_panes.size(); ++pane) {
        const int count = frameCountForPane(pane);
        if (pane == source || count <= 0)
            continue;
        // Keep the fraction between wheel steps: thin planes add up to a thick slice.
        double &position = m_paneSyncPos[pane];
        if (qRound(position) != m_paneFrames[pane])
            position = m_paneFrames[pane];
        position += delta * spacing(source) / spacing(pane);
        if (m_syncMode == 1)
            position = m_paneFrames[source];
        else if (m_syncMode == 4 && sourceCount > 1)
            position = double(m_paneFrames[source]) * (count - 1) / (sourceCount - 1);
        position = std::clamp(position, 0.0, double(count - 1));
        m_paneFrames[pane] = qRound(position);
    }
}

void ViewerWindow::setPaneFrame(int pane, int logicalIndex)
{
    if (pane < 0 || pane >= m_panes.size())
        return;
    setActivePane(pane);
    if (!panesShareOrientation())
        setStackBase(logicalIndex);
    else
        setStackBase(logicalIndex - pane);
}

void ViewerWindow::paneStepSlice(int pane, int delta)
{
    if (!panesShareOrientation()) {
        setActivePane(pane);
        setStackBase(m_paneFrames.value(pane, 0) + delta);
        return;
    }
    const int base = m_paneFrames.isEmpty() ? 0 : m_paneFrames.first();
    setStackBase(base + delta);
}

ViewerViewport *ViewerWindow::activeViewport() const
{
    return m_panes.isEmpty() ? nullptr : m_panes[m_activePane];
}

int ViewerWindow::physicalIndex(int logicalIndex) const
{
    if (logicalIndex >= 0 && logicalIndex < m_frameOrder.size())
        return m_frameOrder[logicalIndex];
    return std::clamp(logicalIndex, 0, std::max(0, m_reader.frameCount() - 1));
}

int ViewerWindow::logicalIndexForPhysical(int physical) const
{
    for (int i = 0; i < m_frameOrder.size(); ++i) {
        if (m_frameOrder[i] == physical)
            return i;
    }
    return physical;
}

double ViewerWindow::sliceSpacingMm() const
{
    double p0[3] = {0.0, 0.0, 0.0};
    double p1[3] = {0.0, 0.0, 0.0};
    if (m_reader.frameCount() >= 2 && m_reader.framePositionAt(0, p0) && m_reader.framePositionAt(1, p1)) {
        const double dx = p1[0] - p0[0], dy = p1[1] - p0[1], dz = p1[2] - p0[2];
        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > 1e-6)
            return d;
    }
    return 1.0;
}

void ViewerWindow::syncRoisFrom(ViewerViewport *source)
{
    if (m_syncingRois || !source)
        return;
    m_syncingRois = true;
    const QVector<RoiStore::RoiEntry> rois = source->roiEntries();
    const QVector<RoiStore::Measurement> measurements = source->measurementEntries();
    // Source pane is authoritative; panes that share its plane keep the series-level ROI set.
    const int sourcePane = m_panes.indexOf(source);
    const int sourceOrientation = paneOrientation(sourcePane);
    for (int pane = 0; pane < m_panes.size(); ++pane) {
        if (m_panes[pane] == source)
            continue;
        if (paneOrientation(pane) == sourceOrientation)
            m_panes[pane]->replaceAnnotations(rois, measurements);
    }
    if (!m_roiPath.isEmpty())
        RoiStore::save(m_roiPath, rois, measurements);
    m_syncingRois = false;
}

void ViewerWindow::distributeRoisFromDisk()
{
    if (m_syncingRois || m_panes.isEmpty())
        return;
    QVector<RoiStore::RoiEntry> rois;
    QVector<RoiStore::Measurement> measurements;
    if (!m_roiPath.isEmpty())
        RoiStore::load(m_roiPath, rois, measurements);
    m_syncingRois = true;
    for (int pane = 0; pane < m_panes.size(); ++pane) {
        if (paneOrientation(pane) == 0)
            m_panes[pane]->replaceAnnotations(rois, measurements);
        else
            m_panes[pane]->replaceAnnotations({}, {});
    }
    m_syncingRois = false;
}

void ViewerWindow::resetFrameOrder()
{
    const int count = m_reader.frameCount();
    m_frameOrder.resize(count);
    for (int i = 0; i < count; ++i)
        m_frameOrder[i] = i;
}

QImage ViewerWindow::postProcessFrame(const QImage &image) const
{
    if (image.isNull())
        return image;
    QImage out = image;
    if (m_shutter.active()) {
        out = out.convertToFormat(QImage::Format_ARGB32);
        const double cx = m_shutter.circleCenter.x();
        const double cy = m_shutter.circleCenter.y();
        const double r2 = m_shutter.circleRadius * m_shutter.circleRadius;
        for (int y = 0; y < out.height(); ++y) {
            QRgb *line = reinterpret_cast<QRgb *>(out.scanLine(y));
            for (int x = 0; x < out.width(); ++x) {
                bool visible = true;
                if (m_shutter.circleEnabled) {
                    const double dx = x - cx, dy = y - cy;
                    visible = visible && (dx * dx + dy * dy <= r2);
                }
                if (m_shutter.rectEnabled)
                    visible = visible && m_shutter.rect.contains(x, y);
                if (!visible)
                    line[x] = qRgb(0, 0, 0);
            }
        }
    }
    if (!m_filterKernel.isEmpty())
        out = applyConvolution(out, m_filterKernel, m_filterDivisor, m_filterBias);
    if (m_colorConvert != 0) {
        out = out.convertToFormat(QImage::Format_ARGB32);
        for (int y = 0; y < out.height(); ++y) {
            QRgb *line = reinterpret_cast<QRgb *>(out.scanLine(y));
            for (int x = 0; x < out.width(); ++x) {
                const QRgb pixel = line[x];
                if (m_colorConvert == 1)
                    line[x] = qRgb(qRed(pixel), qRed(pixel), qRed(pixel));
                else if (m_colorConvert == 2)
                    line[x] = qRgb(qGreen(pixel), qGreen(pixel), qGreen(pixel));
                else if (m_colorConvert == 3)
                    line[x] = qRgb(qBlue(pixel), qBlue(pixel), qBlue(pixel));
                else if (m_colorConvert == 4) {
                    const int gray = qGray(pixel);
                    line[x] = qRgb(gray, gray, gray);
                } else if (m_colorConvert == 5)
                    line[x] = qRgb(qGray(pixel), 0, 0);
                else if (m_colorConvert == 6)
                    line[x] = qRgb(0, qGray(pixel), 0);
                else if (m_colorConvert == 7)
                    line[x] = qRgb(0, 0, qGray(pixel));
            }
        }
    }
    return out;
}

void ViewerWindow::refreshPane(int pane)
{
    if (pane < 0 || pane >= m_panes.size() || frameCountForPane(pane) <= 0)
        return;
    ViewerViewport *vp = m_panes[pane];
    const int orientation = paneOrientation(pane);
    const int logical = std::clamp(m_paneFrames[pane], 0, frameCountForPane(pane) - 1);
    m_paneFrames[pane] = logical;
    const int physical = orientation == 0 ? physicalIndex(logical) : logical;
    const QImage source = orientation == 0
        ? m_reader.frameAt(physical, m_windowCenter, m_windowWidth, m_clutMode, m_slabMode, m_slabThickness)
        : orientedFrame(orientation, logical);
    const QImage image = postProcessFrame(source);
    applyPaneOrientationGeometry(pane);
    vp->setCurrentSlice(physical);
    vp->setImage(image);
    vp->setRoiDisplay(m_roiNameOnly, m_roiInfoIfSelected, m_displayCobb);
    vp->setRoiStroke(m_roiThickness, m_roiFontSize);
    updateFusionForPane(pane);
    updateCrossReferences();
}

void ViewerWindow::refreshAllPanes()
{
    for (int pane = 0; pane < paneCount(); ++pane)
        refreshPane(pane);
    updateOverlay();
    updateMetadataPanel();
    if (m_navigatorDock->isVisible())
        m_navigator->update();
}

void ViewerWindow::setAnnotationLevel(int level)
{
    m_annotationLevel = std::clamp(level, 0, 3);
    for (ViewerViewport *pane : m_panes)
        pane->setAnnotationLevel(static_cast<ImageViewport::AnnotationLevel>(m_annotationLevel));
    if (m_annotationCombo) {
        const QSignalBlocker blocker(m_annotationCombo);
        m_annotationCombo->setCurrentIndex(m_annotationLevel);
    }
    if (m_annotationRadios[m_annotationLevel])
        m_annotationRadios[m_annotationLevel]->setChecked(true);
    updateWindowTitle();
    updateOverlay();
}

void ViewerWindow::buildActions()
{
    // Horos 2D Viewer default toolbar order (ViewerController.m).
    QToolBar *toolbar = addToolBar(QStringLiteral("Viewer"));
    m_viewerToolbar = toolbar;
    toolbar->setObjectName(QStringLiteral("viewerToolbar"));
    toolbar->setMovable(false);
    toolbar->setFloatable(false);
    toolbar->setIconSize(QSize(32, 32));
    toolbar->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    toolbar->setFixedHeight(86);
    toolbar->setContentsMargins(0, 0, 0, 0);

    QAction *databaseAction = toolbar->addAction(viewerToolbarIcon(QStringLiteral(":/icons/DatabaseWindow.png")), QStringLiteral("Database"));
    databaseAction->setToolTip(QStringLiteral("Close viewers and open Database window"));
    connect(databaseAction, &QAction::triggered, this, [this]() {
        QWidget *database = parentWidget();
        const bool keepViewers = QApplication::keyboardModifiers() & Qt::ShiftModifier;
        if (!keepViewers) {
            const QVector<ViewerWindow *> viewers = s_instances;
            for (ViewerWindow *viewer : viewers) {
                if (viewer)
                    viewer->close();
            }
        }
        if (database) {
            database->show();
            database->raise();
            database->activateWindow();
        }
    });

    auto *windowsButton = new QToolButton(toolbar);
    {
        QPixmap source(28, 28);
        source.fill(Qt::transparent);
        QPainter iconPainter(&source);
        iconPainter.setRenderHint(QPainter::Antialiasing, false);
        iconPainter.setPen(QPen(QColor(70, 70, 70), 2));
        iconPainter.setBrush(QColor(236, 236, 236));
        iconPainter.drawRect(3, 3, 21, 21);
        iconPainter.end();
        QPixmap composed(source.width() + 10, source.height());
        composed.fill(Qt::transparent);
        QPainter painter(&composed);
        painter.drawPixmap(0, 0, source);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(40, 40, 40));
        const int ax = source.width() + 2;
        const int ay = source.height() / 2 - 1;
        const QPoint points[3] = {QPoint(ax, ay), QPoint(ax + 7, ay), QPoint(ax + 3, ay + 4)};
        painter.drawPolygon(points, 3);
        painter.end();
        windowsButton->setIcon(QIcon(composed));
    }
    windowsButton->setIconSize(QSize(42, 28));
    windowsButton->setText(QStringLiteral("Windows"));
    windowsButton->setToolTip(QStringLiteral("Split the viewer"));
    windowsButton->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    windowsButton->setPopupMode(QToolButton::InstantPopup);
    windowsButton->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; width: 0px; }"));
    auto *windowsMenu = new QMenu(windowsButton);
    windowsMenu->setStyleSheet(QStringLiteral("QMenu { padding: 3px; }"));
    const struct WinTile { const char *icon; int rows; int columns; } winTiles[] = {
        {":/icons/tiling/Tiling1x1.png", 1, 1}, {":/icons/tiling/Tiling1x2.png", 1, 2},
        {":/icons/tiling/Tiling2x1.png", 2, 1}, {":/icons/tiling/Tiling2x2.png", 2, 2},
        {":/icons/tiling/Tiling1x3.png", 1, 3}, {":/icons/tiling/Tiling2x3.png", 2, 3},
        {":/icons/tiling/Tiling3x3.png", 3, 3}, {":/icons/tiling/Tiling3x1.png", 3, 1},
        {":/icons/tiling/Tiling3x2.png", 3, 2}, {":/icons/tiling/Tiling1x4.png", 1, 4},
        {":/icons/tiling/Tiling2x4.png", 2, 4}
    };
    for (const WinTile &tile : winTiles) {
        // Qt 6 QMenu paints action icons at 16 px. Horos tiling icons are 59 to 61 pt.
        auto *action = new QWidgetAction(windowsMenu);
        auto *tileButton = new QToolButton(windowsMenu);
        tileButton->setIcon(QIcon(QString::fromLatin1(tile.icon)));
        tileButton->setIconSize(QSize(59, 59));
        tileButton->setFixedSize(67, 63);
        tileButton->setAutoRaise(true);
        tileButton->setStyleSheet(QStringLiteral(
            "QToolButton { border: 0; background: transparent; padding: 2px; }"
            "QToolButton:hover { background: #2f66c4; }"));
        connect(tileButton, &QToolButton::clicked, this, [this, windowsMenu, tile]() {
            windowsMenu->close();
            setTiling(tile.rows, tile.columns);
        });
        action->setDefaultWidget(tileButton);
        windowsMenu->addAction(action);
    }
    windowsButton->setMenu(windowsMenu);
    toolbar->addWidget(windowsButton);

    m_seriesPopup = new QToolButton;
    m_seriesPopup->setObjectName(QStringLiteral("seriesPopup"));
    m_seriesPopup->setToolTip(QStringLiteral("Series Selection"));
    m_seriesPopup->setIconSize(QSize(64, 36));
    m_seriesPopup->setFixedSize(70, 42);
    m_seriesPopup->setPopupMode(QToolButton::InstantPopup);
    m_seriesPopup->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_seriesPopup->setMenu(new QMenu(m_seriesPopup));
    toolbar->addWidget(labeledViewerItem(toolbar, m_seriesPopup, QStringLiteral("Series")));

    m_fusionCombo = new QComboBox(toolbar);
    m_fusionCombo->setToolTip(QStringLiteral("Choose a series to fuse onto this image"));
    m_fusionCombo->setFixedSize(140, 22);
    m_fusionCombo->addItem(QStringLiteral("Off"));
    toolbar->addWidget(labeledViewerItem(toolbar, m_fusionCombo, QStringLiteral("Fusion")));

    auto *annotView = new QWidget;
    annotView->setFixedWidth(124);
    auto *annotGrid = new QGridLayout(annotView);
    annotGrid->setContentsMargins(2, 0, 2, 0);
    annotGrid->setHorizontalSpacing(6);
    annotGrid->setVerticalSpacing(0);
    const QString annotLabels[4] = {QStringLiteral("None"), QStringLiteral("Graphic"), QStringLiteral("Basic"), QStringLiteral("Full")};
    const int annotLevels[4] = {3, 2, 1, 0};
    auto *annotGroup = new QButtonGroup(annotView);
    for (int i = 0; i < 4; ++i) {
        auto *radio = new QRadioButton(annotLabels[i], annotView);
        radio->setStyleSheet(QStringLiteral("QRadioButton { color: #1a1a1a; font-size: 10px; spacing: 2px; }"));
        radio->setChecked(annotLevels[i] == m_annotationLevel);
        annotGroup->addButton(radio);
        annotGrid->addWidget(radio, i % 2, i / 2);
        m_annotationRadios[annotLevels[i]] = radio;
        connect(radio, &QRadioButton::toggled, this, [this, level = annotLevels[i]](bool on) {
            if (on)
                setAnnotationLevel(level);
        });
    }
    m_annotationCombo = new QComboBox(annotView);
    m_annotationCombo->hide();
    m_annotationCombo->addItems({QStringLiteral("Full"), QStringLiteral("Basic"), QStringLiteral("Graphics"), QStringLiteral("None")});
    toolbar->addWidget(labeledViewerItem(toolbar, annotView, QStringLiteral("Annotations")));

    auto *patientView = new QWidget;
    auto *patientLayout = new QHBoxLayout(patientView);
    patientLayout->setContentsMargins(0, 0, 0, 0);
    patientLayout->setSpacing(1);
    auto *prevPatient = new QToolButton(patientView);
    prevPatient->setIcon(viewerToolbarIcon(QStringLiteral(":/icons/Prev.png")));
    prevPatient->setToolTip(QStringLiteral("Previous Patient"));
    prevPatient->setFixedSize(28, 30);
    auto *nextPatient = new QToolButton(patientView);
    nextPatient->setIcon(viewerToolbarIcon(QStringLiteral(":/icons/Next.png")));
    nextPatient->setToolTip(QStringLiteral("Next Patient"));
    nextPatient->setFixedSize(28, 30);
    patientLayout->addWidget(prevPatient);
    patientLayout->addWidget(nextPatient);
    connect(prevPatient, &QToolButton::clicked, this, [this]() { emit patientDeltaRequested(-1); });
    connect(nextPatient, &QToolButton::clicked, this, [this]() { emit patientDeltaRequested(1); });
    toolbar->addWidget(labeledViewerItem(toolbar, patientView, QStringLiteral("Patient")));

    auto *toolsView = new QWidget;
    toolsView->setFixedWidth(214);
    auto *toolsLayout = new QVBoxLayout(toolsView);
    toolsLayout->setContentsMargins(1, 0, 1, 0);
    toolsLayout->setSpacing(1);
    auto *toolRow = new QHBoxLayout;
    toolRow->setContentsMargins(0, 0, 0, 0);
    toolRow->setSpacing(0);
    const struct MouseTool { const char *tip; const char *icon; ImageViewport::ToolMode mode; } mouseTools[] = {
        {"Window Level (Alt + click)", ":/icons/WLWW.png", ImageViewport::ToolMode::WindowLevel},
        {"Move (Ctrl + click)", ":/icons/Move.png", ImageViewport::ToolMode::Pan},
        {"Zoom (Shift + click)", ":/icons/Zoom.png", ImageViewport::ToolMode::Zoom},
        {"Rotate (Ctrl + Alt + click)", ":/icons/Rotate.png", ImageViewport::ToolMode::Rotate},
        {"Animate", ":/icons/Stack.png", ImageViewport::ToolMode::Scroll},
        {"ROI Tool - Click on small arrow to see others", ":/icons/Length.png", ImageViewport::ToolMode::Measure}
    };
    auto *toolGroup = new QButtonGroup(toolsView);
    toolGroup->setExclusive(false);
    for (int i = 0; i < 6; ++i) {
        auto *button = new QToolButton(toolsView);
        button->setObjectName(QStringLiteral("mouseTool"));
        button->setIcon(viewerToolbarIcon(QString::fromLatin1(mouseTools[i].icon)));
        button->setIconSize(QSize(24, 24));
        button->setCheckable(true);
        button->setChecked(i == 0);
        toolGroup->addButton(button);
        button->setToolTip(QString::fromLatin1(mouseTools[i].tip));
        button->setFixedSize(32, 32);
        m_mouseToolButtons[i] = button;
        m_mouseToolModes[i] = mouseTools[i].mode;
        toolRow->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, mode = mouseTools[i].mode]() { applyToolMode(mode); });
        if (i == 5)
            m_roiToolButton = button;
    }
    auto *roiArrow = new QToolButton(toolsView);
    roiArrow->setObjectName(QStringLiteral("roiArrow"));
    roiArrow->setPopupMode(QToolButton::InstantPopup);
    roiArrow->setFixedSize(16, 32);
    roiArrow->setToolTip(QStringLiteral("ROI Tool - Click on small arrow to see others"));
    {
        QPixmap arrowIcon(10, 10);
        arrowIcon.fill(Qt::transparent);
        QPainter arrowPainter(&arrowIcon);
        arrowPainter.setRenderHint(QPainter::Antialiasing, true);
        arrowPainter.setPen(Qt::NoPen);
        arrowPainter.setBrush(QColor(45, 45, 45));
        const QPoint arrow[3] = {QPoint(1, 3), QPoint(9, 3), QPoint(5, 8)};
        arrowPainter.drawPolygon(arrow, 3);
        arrowPainter.end();
        roiArrow->setIcon(QIcon(arrowIcon));
        roiArrow->setIconSize(QSize(10, 10));
    }
    toolRow->addWidget(roiArrow);
    toolsLayout->addLayout(toolRow);
    auto *buttonRow = new QHBoxLayout;
    buttonRow->setContentsMargins(0, 0, 0, 0);
    m_leftToolRadio = new QRadioButton(QStringLiteral("Left Button"), toolsView);
    m_rightToolRadio = new QRadioButton(QStringLiteral("Right Button"), toolsView);
    m_leftToolRadio->setStyleSheet(QStringLiteral("QRadioButton { color: #1a1a1a; font-size: 10px; spacing: 2px; }"));
    m_rightToolRadio->setStyleSheet(QStringLiteral("QRadioButton { color: #1a1a1a; font-size: 10px; spacing: 2px; }"));
    m_leftToolRadio->setChecked(true);
    buttonRow->addWidget(m_leftToolRadio);
    buttonRow->addWidget(m_rightToolRadio);
    toolsLayout->addLayout(buttonRow);
    connect(m_leftToolRadio, &QRadioButton::toggled, this, [this](bool on) {
        if (!on)
            return;
        m_editRightTool = false;
        applyToolMode(m_toolMode);
    });
    connect(m_rightToolRadio, &QRadioButton::toggled, this, [this](bool on) {
        if (!on)
            return;
        m_editRightTool = true;
        applyToolMode(m_rightToolMode);
    });
    toolbar->addWidget(labeledViewerItem(toolbar, toolsView, QStringLiteral("Mouse button function")));

    QPixmap cobbIcon(28, 28);
    cobbIcon.fill(Qt::transparent);
    {
        QPainter cobbPainter(&cobbIcon);
        cobbPainter.setRenderHint(QPainter::Antialiasing, true);
        cobbPainter.setPen(QPen(QColor(40, 40, 40), 2.0));
        cobbPainter.drawLine(QPointF(4, 18), QPointF(24, 8));
        cobbPainter.drawLine(QPointF(5, 8), QPointF(23, 20));
        cobbPainter.setPen(QPen(QColor(40, 90, 180), 1.4));
        cobbPainter.drawArc(QRectF(8, 8, 12, 12), 20 * 16, 70 * 16);
        cobbPainter.end();
    }
    m_cobbAction = toolbar->addAction(QIcon(cobbIcon), QStringLiteral("Cobb"));
    m_cobbAction->setCheckable(true);
    m_cobbAction->setChecked(false);
    m_cobbAction->setToolTip(QStringLiteral("Cobb's Angle"));
    connect(m_cobbAction, &QAction::triggered, this, [this]() {
        setDisplayCobb(true);
        applyToolMode(ImageViewport::ToolMode::Cobb);
    });

    auto *roiButton = m_roiToolButton;
    auto *roiToolMenu = new QMenu(roiArrow);
    roiArrow->setMenu(roiToolMenu);
    auto addRoi = [this, roiButton, roiToolMenu](const QString &name, const QString &icon, ImageViewport::ToolMode mode) {
        QAction *action = roiToolMenu->addAction(QIcon(icon), name);
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, roiButton, icon, mode]() {
            applyToolMode(mode);
            if (roiButton)
                roiButton->setIcon(viewerToolbarIcon(icon));
        });
        return action;
    };
    addRoi(QStringLiteral("Length"), QStringLiteral(":/icons/Length.png"), ImageViewport::ToolMode::Measure);
    addRoi(QStringLiteral("Angle"), QStringLiteral(":/icons/Angle.png"), ImageViewport::ToolMode::Angle);
    addRoi(QStringLiteral("Cobb Angle"), QStringLiteral(":/icons/Angle.png"), ImageViewport::ToolMode::Cobb);
    addRoi(QStringLiteral("Rectangle"), QStringLiteral(":/icons/Rectangle.png"), ImageViewport::ToolMode::Rectangle);
    addRoi(QStringLiteral("Oval"), QStringLiteral(":/icons/Oval.png"), ImageViewport::ToolMode::Oval);
    addRoi(QStringLiteral("Text"), QStringLiteral(":/icons/Text.png"), ImageViewport::ToolMode::Text);
    addRoi(QStringLiteral("Arrow"), QStringLiteral(":/icons/Arrow.png"), ImageViewport::ToolMode::Arrow);
    addRoi(QStringLiteral("Opened Polygon"), QStringLiteral(":/icons/OpenedPolygon.png"), ImageViewport::ToolMode::OpenPolygon);
    addRoi(QStringLiteral("Closed Polygon"), QStringLiteral(":/icons/ClosedPolygon.png"), ImageViewport::ToolMode::Polygon);
    addRoi(QStringLiteral("Pencil"), QStringLiteral(":/icons/Brush.png"), ImageViewport::ToolMode::Brush);
    addRoi(QStringLiteral("Point"), QStringLiteral(":/icons/Point.png"), ImageViewport::ToolMode::Point);
    addRoi(QStringLiteral("Brush"), QStringLiteral(":/icons/Brush.png"), ImageViewport::ToolMode::Brush);
    addRoi(QStringLiteral("Axis"), QStringLiteral(":/icons/PerpendicularLines.png"), ImageViewport::ToolMode::PerpendicularAxis);
    addRoi(QStringLiteral("Dynamic Angle"), QStringLiteral(":/icons/DynamicAngle.png"), ImageViewport::ToolMode::DynamicAngle);
    addRoi(QStringLiteral("Perpendicular Lines"), QStringLiteral(":/icons/PerpendicularLines.png"), ImageViewport::ToolMode::PerpendicularAxis);
    roiToolMenu->addSeparator();
    addRoi(QStringLiteral("Repulsor"), QStringLiteral(":/icons/Shutter.png"), ImageViewport::ToolMode::Repulsor);
    addRoi(QStringLiteral("Selector"), QStringLiteral(":/icons/ROISelector.png"), ImageViewport::ToolMode::Select);
    addRoi(QStringLiteral("Loupe"), QStringLiteral(":/icons/Zoom.png"), ImageViewport::ToolMode::Loupe);
    connect(roiButton, &QToolButton::clicked, this, [this]() { applyToolMode(ImageViewport::ToolMode::Measure); });

    auto *wlView = new QWidget;
    wlView->setFixedWidth(148);
    wlView->setFixedHeight(56);
    auto *wlForm = new QGridLayout(wlView);
    wlForm->setContentsMargins(0, 0, 0, 0);
    wlForm->setHorizontalSpacing(4);
    wlForm->setVerticalSpacing(1);
    auto addWlRow = [&](int row, const QString &label, QComboBox *combo) {
        auto *caption = new QLabel(label, wlView);
        caption->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        caption->setStyleSheet(QStringLiteral("font-size:10px;"));
        combo->setFixedSize(100, 17);
        wlForm->addWidget(caption, row, 0);
        wlForm->addWidget(combo, row, 1);
    };
    m_wlwwCombo = new QComboBox(wlView);
    m_wlwwCombo->addItems({QStringLiteral("Default WL & WW"), QStringLiteral("Full dynamic"), QStringLiteral("CT Abdomen (40/400)"),
                           QStringLiteral("CT Bone (300/1500)"), QStringLiteral("CT Brain (40/80)"),
                           QStringLiteral("CT Lung (-600/1500)"), QStringLiteral("CT Angio (300/600)"),
                           QStringLiteral("CT Mediastinum (50/350)"), QStringLiteral("CT Liver (60/160)"),
                           QStringLiteral("CT Soft Tissue (40/350)")});
    m_clutCombo = new QComboBox(wlView);
    m_clutCombo->addItems({QStringLiteral("No CLUT"), QStringLiteral("Inverted"), QStringLiteral("PET / Hot"),
                           QStringLiteral("Rainbow"), QStringLiteral("NIH"), QStringLiteral("Fire")});
    m_opacityCombo = new QComboBox(wlView);
    m_opacityCombo->addItems({QStringLiteral("100%"), QStringLiteral("75%"), QStringLiteral("50%"), QStringLiteral("25%")});
    m_opacityCombo->setCurrentIndex(2);
    m_opacityCombo->setEnabled(false);
    addWlRow(0, QStringLiteral("WL/WW:"), m_wlwwCombo);
    addWlRow(1, QStringLiteral("CLUT:"), m_clutCombo);
    addWlRow(2, QStringLiteral("Opacity:"), m_opacityCombo);
    toolbar->addWidget(labeledViewerItem(toolbar, wlView, QStringLiteral("WL/WW & CLUT")));

    m_screenCaptureButton = new QToolButton(toolbar);
    m_screenCaptureButton->setIcon(viewerToolbarIcon(QStringLiteral(":/icons/ScreenCapture.png")));
    m_screenCaptureButton->setIconSize(QSize(36, 36));
    m_screenCaptureButton->setFixedSize(48, 40);
    m_screenCaptureButton->setCheckable(true);
    m_screenCaptureButton->setToolTip(QStringLiteral("Capture selected portion"));
    m_screenCaptureButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    toolbar->addWidget(labeledViewerItem(toolbar, m_screenCaptureButton, QStringLiteral("Screenshot")));
    m_screenCapture = new ScreenCaptureSession(this, m_record);
    m_screenCapture->setGrabber([this](QWidget *target, const QRect &rect, bool annotations) {
        auto *pane = dynamic_cast<ViewerViewport *>(target);
        const auto previous = pane ? static_cast<ImageViewport::AnnotationLevel>(m_annotationLevel)
                                   : ImageViewport::AnnotationLevel::Full;
        if (pane && !annotations) {
            pane->setAnnotationLevel(ImageViewport::AnnotationLevel::None);
            pane->repaint();
        }
        const QImage image = target ? target->grab(rect).toImage() : QImage();
        if (pane && !annotations)
            pane->setAnnotationLevel(previous);
        return image;
    });
    connect(m_screenCaptureButton, &QToolButton::toggled, this, [this](bool on) {
        if (m_screenCapture)
            m_screenCapture->setArmed(on);
        m_screenCaptureButton->setIcon(viewerToolbarIcon(on ? QStringLiteral(":/icons/ScreenCaptureActivated.png")
                                                            : QStringLiteral(":/icons/ScreenCapture.png")));
    });
    connect(m_screenCapture, &ScreenCaptureSession::armedChanged, this, [this](bool on) {
        if (m_screenCaptureButton && m_screenCaptureButton->isChecked() != on)
            m_screenCaptureButton->setChecked(on);
        if (!on) {
            for (ViewerViewport *pane : m_panes) {
                if (!pane)
                    continue;
                pane->setToolMode(m_toolMode);
                pane->setRightToolMode(m_rightToolMode);
            }
            unsetCursor();
        }
    });
    for (ViewerViewport *pane : m_panes)
        m_screenCapture->watch(pane);
    connect(m_wlwwCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        static const double presets[][2] = {{0,0},{500,2000},{40,400},{300,1500},{40,80},{-600,1500},{300,600},{50,350},{60,160},{40,350}};
        if (index == 0) {
            m_windowCenter = m_reader.defaultWindowCenter();
            m_windowWidth = m_reader.defaultWindowWidth();
        } else if (index >= 1 && index <= 9) {
            m_windowCenter = presets[index][0];
            m_windowWidth = presets[index][1];
        }
        refreshAllPanes();
        propagateLive();
    });
    connect(m_clutCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_clutMode = static_cast<DicomImageReader::ClutMode>(std::clamp(index, 0, 5));
        refreshAllPanes();
        propagateLive();
    });

    auto *reconButton = new QToolButton(toolbar);
    reconButton->setIcon(popupToolbarIcon(QStringLiteral(":/icons/3D.png"), 28));
    reconButton->setIconSize(QSize(44, 30));
    reconButton->setFixedSize(50, 36);
    reconButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    reconButton->setToolTip(QStringLiteral("2D/3D Reconstruction Tools"));
    reconButton->setPopupMode(QToolButton::InstantPopup);
    reconButton->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; width: 0px; }"));
    auto *reconMenu = new QMenu(reconButton);
    reconMenu->addAction(QIcon(QStringLiteral(":/icons/MPR.png")), QStringLiteral("3D MPR"), this, [this]() {
        openMpr(int(MprWindow::Mode::Volume));
    });
    reconMenu->addAction(QIcon(QStringLiteral(":/icons/MPR.png")), QStringLiteral("3D Curved-MPR"), this, [this]() {
        openMpr(int(MprWindow::Mode::Curved));
    });
    reconMenu->addAction(QIcon(QStringLiteral(":/icons/orthogonalReslice.png")), QStringLiteral("2D Orthogonal MPR"), this, [this]() {
        openMpr(int(MprWindow::Mode::Orthogonal));
    });
    reconMenu->addSeparator();
    reconMenu->addAction(QIcon(QStringLiteral(":/icons/MIP.png")), QStringLiteral("3D MIP"), this, [this]() {
        openVolumeRendering(4);
    });
    reconMenu->addAction(QIcon(QStringLiteral(":/icons/VolumeRendering.png")), QStringLiteral("3D Volume Rendering"), this, [this]() {
        openVolumeRendering();
    });
    reconMenu->addAction(QIcon(QStringLiteral(":/icons/Surface.png")), QStringLiteral("3D Surface Rendering"), this, [this]() {
        openSurfaceRendering();
    });
    reconMenu->addAction(QIcon(QStringLiteral(":/icons/Endoscopy.png")), QStringLiteral("3D Endoscopy"), this, [this]() {
        openEndoscopy();
    });
    reconButton->setMenu(reconMenu);
    toolbar->addWidget(labeledViewerItem(toolbar, reconButton, QStringLiteral("2D/3D")));

    auto *orientView = new QWidget;
    orientView->setFixedWidth(104);
    auto *orientLayout = new QHBoxLayout(orientView);
    orientLayout->setContentsMargins(0, 0, 0, 0);
    orientLayout->setSpacing(0);
    const char *orientIcons[] = {":/icons/AxialSmall.png", ":/icons/CorSmall.png", ":/icons/SagSmall.png"};
    const char *orientTips[] = {"Axial", "Coronal", "Sagittal"};
    for (int i = 0; i < 3; ++i) {
        auto *button = new QToolButton(orientView);
        button->setIcon(viewerToolbarIcon(QString::fromLatin1(orientIcons[i])));
        button->setIconSize(QSize(30, 36));
        button->setToolTip(QString::fromLatin1(orientTips[i]));
        button->setCheckable(true);
        button->setChecked(i == 0);
        button->setFixedSize(34, 42);
        m_orientButtons[i] = button;
        orientLayout->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, i]() { setViewerOrientation(i); });
    }
    toolbar->addWidget(labeledViewerItem(toolbar, orientView, QStringLiteral("Orientation")));

    auto *fusionView = new QWidget;
    fusionView->setFixedHeight(42);
    auto *fusionLayout = new QVBoxLayout(fusionView);
    fusionLayout->setContentsMargins(2, 0, 2, 0);
    fusionLayout->setSpacing(1);
    auto *fusionTop = new QHBoxLayout;
    fusionTop->setContentsMargins(0, 0, 0, 0);
    fusionTop->setSpacing(4);
    auto *fusionMode = new QCheckBox(QStringLiteral("Mode:"), fusionView);
    fusionMode->setToolTip(QStringLiteral("Turn thick slab on or off"));
    auto *slabPopup = new QComboBox(fusionView);
    slabPopup->setToolTip(QStringLiteral("Change Thick Slab mode"));
    slabPopup->addItem(QStringLiteral("Mean"), 1);
    slabPopup->addItem(QStringLiteral("MIP - Max Intensity Projection"), 2);
    slabPopup->addItem(QStringLiteral("MinIP - Min Intensity Projection"), 3);
    slabPopup->insertSeparator(3);
    slabPopup->addItem(QStringLiteral("Volume Rendering - Up"), 4);
    slabPopup->addItem(QStringLiteral("Volume Rendering - Down"), 5);
    slabPopup->setCurrentIndex(1);
    // Horos shows the full mode title. Size the closed popup and its list to the longest name.
    QFont slabFont = slabPopup->font();
    slabFont.setPixelSize(10);
    const QFontMetrics slabMetrics(slabFont);
    int modeTextWidth = 0;
    for (int i = 0; i < slabPopup->count(); ++i)
        modeTextWidth = std::max(modeTextWidth, slabMetrics.horizontalAdvance(slabPopup->itemText(i)));
    // The toolbar combo draws at 10 px, and the drop-down arrow needs room after the title.
    const int slabPopupWidth = modeTextWidth + 48;
    slabPopup->setFixedWidth(slabPopupWidth);
    slabPopup->view()->setMinimumWidth(slabPopupWidth);
    slabPopup->view()->setTextElideMode(Qt::ElideNone);
    fusionMode->setFixedWidth(std::max(54, fusionMode->sizeHint().width()));
    fusionTop->addWidget(fusionMode);
    fusionTop->addWidget(slabPopup);
    fusionLayout->addLayout(fusionTop);
    auto *fusionBottom = new QHBoxLayout;
    fusionBottom->setContentsMargins(0, 0, 0, 0);
    fusionBottom->setSpacing(2);
    auto *thicknessLabel = new QLabel(QStringLiteral("20"), fusionView);
    thicknessLabel->setObjectName(QStringLiteral("slabThicknessLabel"));
    thicknessLabel->setFixedSize(28, 16);
    thicknessLabel->setAlignment(Qt::AlignCenter);
    thicknessLabel->setStyleSheet(QStringLiteral("font-size:10px;"));
    auto *mmLabel = new QLabel(QStringLiteral("0.0 mm"), fusionView);
    mmLabel->setObjectName(QStringLiteral("slabMmLabel"));
    mmLabel->setFixedSize(58, 16);
    mmLabel->setStyleSheet(QStringLiteral("font-size:10px;"));
    mmLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_fusionOpacitySlider = new QSlider(Qt::Horizontal, fusionView);
    m_fusionOpacitySlider->setRange(2, 128);
    m_fusionOpacitySlider->setValue(20);
    m_fusionOpacitySlider->setEnabled(false);
    m_fusionOpacitySlider->setMinimumWidth(129);
    m_fusionOpacitySlider->setToolTip(QStringLiteral("Thick slab thickness"));
    fusionBottom->addWidget(thicknessLabel);
    fusionBottom->addWidget(m_fusionOpacitySlider, 1);
    fusionBottom->addWidget(mmLabel);
    fusionLayout->addLayout(fusionBottom);
    const int modeRowWidth = fusionMode->minimumWidth() + 4 + slabPopupWidth;
    const int thicknessRowWidth = thicknessLabel->width() + 2 + 129 + 2 + mmLabel->width();
    fusionView->setFixedWidth(std::max(230, std::max(modeRowWidth, thicknessRowWidth) + 4));
    m_slabCombo = new QComboBox(fusionView);
    m_slabCombo->hide();
    m_slabCombo->addItems({QStringLiteral("Off"), QStringLiteral("MIP 3"), QStringLiteral("MIP 5"), QStringLiteral("MIP 10"),
                           QStringLiteral("MinIP 5"), QStringLiteral("Mean 5")});
    toolbar->addWidget(labeledViewerItem(toolbar, fusionView, QStringLiteral("Thick Slab")));
    auto applySlabMode = [this, fusionMode, slabPopup]() {
        if (!fusionMode->isChecked()) {
            m_slabMode = DicomImageReader::SlabMode::None;
            m_slabThickness = 1;
            refreshAllPanes();
            return;
        }
        const int tag = slabPopup->currentData().toInt();
        m_slabThickness = std::max(2, m_fusionOpacitySlider->value());
        if (tag == 1)
            m_slabMode = DicomImageReader::SlabMode::Mean;
        else if (tag == 3)
            m_slabMode = DicomImageReader::SlabMode::MinIp;
        else
            m_slabMode = DicomImageReader::SlabMode::Mip;
        if (tag == 4 || tag == 5)
            openVolumeRendering();
        refreshAllPanes();
    };
    auto refreshThicknessLabels = [this, thicknessLabel, mmLabel]() {
        const int thickness = m_fusionOpacitySlider->value();
        thicknessLabel->setText(QString::number(thickness));
        mmLabel->setText(QStringLiteral("%1 mm").arg(thickness * sliceSpacingMm(), 0, 'f', 1));
    };
    connect(fusionMode, &QCheckBox::toggled, this, [this, applySlabMode](bool on) {
        m_fusionOpacitySlider->setEnabled(on);
        applySlabMode();
    });
    connect(slabPopup, &QComboBox::currentIndexChanged, this, [fusionMode, applySlabMode](int) {
        if (!fusionMode->isChecked())
            fusionMode->setChecked(true);
        else
            applySlabMode();
    });
    connect(m_fusionOpacitySlider, &QSlider::valueChanged, this, [this, fusionMode, refreshThicknessLabels, applySlabMode](int) {
        refreshThicknessLabels();
        if (fusionMode->isChecked())
            applySlabMode();
    });
    connect(m_opacityCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        static const double opacities[] = {1.0, 0.75, 0.5, 0.25};
        m_fusionOpacity = opacities[std::clamp(index, 0, 3)];
        updateFusionFrame();
    });
    refreshThicknessLabels();
    connect(m_fusionCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (m_fusionLoading)
            return;
        const int seriesIndex = index <= 0 ? -1 : m_fusionCombo->itemData(index).toInt();
        if (seriesIndex < 0 || seriesIndex >= m_relatedSeries.size()) {
            clearFusion();
            updateOverlay();
            releaseFusionDropdown();
            return;
        }
        if (!loadFusionSeries(seriesIndex)) {
            const QSignalBlocker blocker(m_fusionCombo);
            m_fusionCombo->setCurrentIndex(0);
            clearFusion();
            updateOverlay();
            releaseFusionDropdown();
            return;
        }
        if (m_opacityCombo)
            m_opacityCombo->setEnabled(true);
        showFusionProgress(1, 1);
        updateFusionFrame();
        updateOverlay();
        hideFusionProgress();
        releaseFusionDropdown();
    });
    auto *spacer = new QWidget(toolbar);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(spacer);

    QAction *exportAction = toolbar->addAction(viewerToolbarIcon(QStringLiteral(":/icons/QTExport.png")), QStringLiteral("Movie Export"));
    exportAction->setToolTip(QStringLiteral("Movie Export"));
    connect(exportAction, &QAction::triggered, this, &ViewerWindow::exportMovie);

    m_syncAction = toolbar->addAction(viewerToolbarIcon(QStringLiteral(":/icons/Sync.png")), QStringLiteral("Sync"));
    m_syncAction->setCheckable(true);
    m_syncAction->setToolTip(QStringLiteral("Synchronize slice position across open viewers"));
    m_syncAction->setChecked(s_syncEnabled);
    m_syncEnabled = s_syncEnabled;
    connect(m_syncAction, &QAction::toggled, this, &ViewerWindow::setSliceSyncEnabled);

    QAction *propagateToolbarAction = toolbar->addAction(viewerToolbarIcon(s_propagateEnabled ? QStringLiteral(":/icons/PropagateOn.png") : QStringLiteral(":/icons/Propagate.png")), QStringLiteral("Propagate"));
    propagateToolbarAction->setCheckable(true);
    propagateToolbarAction->setChecked(s_propagateEnabled);
    propagateToolbarAction->setToolTip(QStringLiteral("Propagate WL/WW, zoom, pan between series"));
    connect(propagateToolbarAction, &QAction::toggled, this, &ViewerWindow::setPropagateEnabled);
    m_propagateAction = propagateToolbarAction;

    m_playAction = toolbar->addAction(viewerToolbarIcon(QStringLiteral(":/icons/Play.png")), QStringLiteral("Browse"));
    m_cineAction = m_playAction;
    m_playAction->setCheckable(true);
    m_playAction->setToolTip(QStringLiteral("Browse this series"));
    connect(m_playAction, &QAction::triggered, this, &ViewerWindow::toggleCine);

    auto *speedWrap = new QWidget;
    speedWrap->setFixedWidth(84);
    auto *speedLayout = new QVBoxLayout(speedWrap);
    speedLayout->setContentsMargins(2, 0, 2, 0);
    speedLayout->setSpacing(0);
    auto *speedTop = new QHBoxLayout;
    speedTop->setContentsMargins(0, 0, 0, 0);
    auto *loopCheck = new QCheckBox(QStringLiteral("Loop"), speedWrap);
    loopCheck->setChecked(m_loopCine);
    auto *speedLabel = new QLabel(QStringLiteral("%1 im/s").arg(static_cast<double>(m_cineFramesPerSecond), 0, 'f', 1), speedWrap);
    speedLabel->setFixedHeight(14);
    speedLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    speedLabel->setStyleSheet(QStringLiteral("font-size:10px;"));
    speedTop->addWidget(loopCheck);
    speedTop->addWidget(speedLabel, 1);
    speedLayout->addLayout(speedTop);
    auto *speedSlider = new QSlider(Qt::Horizontal, speedWrap);
    speedSlider->setRange(1, 60);
    speedSlider->setValue(m_cineFramesPerSecond);
    speedSlider->setFixedWidth(80);
    speedSlider->setToolTip(QStringLiteral("Cine speed"));
    speedLayout->addWidget(speedSlider);
    toolbar->addWidget(labeledViewerItem(toolbar, speedWrap, QStringLiteral("Rate")));
    connect(loopCheck, &QCheckBox::toggled, this, [this](bool checked) { m_loopCine = checked; });
    connect(speedSlider, &QSlider::valueChanged, this, [this, speedLabel](int value) {
        m_cineFramesPerSecond = value;
        speedLabel->setText(QStringLiteral("%1 im/s").arg(static_cast<double>(value), 0, 'f', 1));
        if (m_cineTimer.isActive())
            m_cineTimer.start(std::max(16, 1000 / std::max(1, value)));
    });

    connect(m_slabCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index == 0) { m_slabMode = DicomImageReader::SlabMode::None; m_slabThickness = 1; }
        else if (index == 1) { m_slabMode = DicomImageReader::SlabMode::Mip; m_slabThickness = 3; }
        else if (index == 2) { m_slabMode = DicomImageReader::SlabMode::Mip; m_slabThickness = 5; }
        else if (index == 3) { m_slabMode = DicomImageReader::SlabMode::Mip; m_slabThickness = 10; }
        else if (index == 4) { m_slabMode = DicomImageReader::SlabMode::MinIp; m_slabThickness = 5; }
        else { m_slabMode = DicomImageReader::SlabMode::Mean; m_slabThickness = 5; }
        refreshAllPanes();
    });
    refreshThicknessLabels();

    QAction *panelAction = toolbar->addAction(viewerToolbarIcon(QStringLiteral(":/icons/MIP.png")), QStringLiteral("3D Panel"));
    panelAction->setToolTip(QStringLiteral("3D Panel"));
    connect(panelAction, &QAction::triggered, this, [this]() {
        openVolumeRendering(4);
    });

    QAction *tagsAction = toolbar->addAction(viewerToolbarIcon(QStringLiteral(":/icons/XML.png")), QStringLiteral("Meta-Data"));
    tagsAction->setToolTip(QStringLiteral("Meta-Data"));
    connect(tagsAction, &QAction::triggered, this, &ViewerWindow::showDicomTags);

    QAction *undoAction = new QAction(QStringLiteral("Undo"), this);
    undoAction->setShortcut(QKeySequence::Undo);
    undoAction->setShortcutContext(Qt::WindowShortcut);
    connect(undoAction, &QAction::triggered, this, [this]() {
        if (m_viewport)
            m_viewport->undoLastRoi();
    });
    addAction(undoAction);

    QAction *suvAction = new QAction(QIcon(QStringLiteral(":/icons/SUV.png")), QStringLiteral("SUV"), this);
    suvAction->setCheckable(true);
    connect(suvAction, &QAction::triggered, this, [this, suvAction](bool checked) {
        m_suvEnabled = checked && m_reader.suvBwFactor() > 0.0;
        if (checked && m_reader.suvBwFactor() <= 0.0) {
            suvAction->setChecked(false);
            QMessageBox::information(this, QStringLiteral("SUV unavailable"),
                                     QStringLiteral("This series has no usable SUVbw parameters (PT modality, weight, injected dose)."));
        }
        updateOverlay();
    });
    addAction(suvAction);

    m_keyImageAction = new QAction(QStringLiteral("Key Image"), this);
    m_keyImageAction->setCheckable(true);
    connect(m_keyImageAction, &QAction::triggered, this, [this](bool checked) {
        const int physical = physicalIndex(m_currentFrame);
        if (checked)
            m_keyFrames.insert(physical);
        else
            m_keyFrames.remove(physical);
        updateOverlay();
    });
    addAction(m_keyImageAction);

    // ---- Menus ----
    // Horos keeps one application menu bar, including 2D Viewer, while a 3D window is front.
    QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("&File"));
    fileMenu->addAction(QStringLiteral("Close"), this, [this]() {
        if (m_viewStack && m_viewerPage && m_viewStack->currentWidget() != m_viewerPage)
            closeReconstructionWindow();
        else
            close();
    });
    QAction *databaseMenuAction = fileMenu->addAction(QStringLiteral("Show Database Window"));
    databaseMenuAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
    connect(databaseMenuAction, &QAction::triggered, this, [this]() {
        if (QWidget *database = parentWidget()) {
            database->show();
            database->raise();
            database->activateWindow();
        }
    });
    QMenu *viewerMenu = menuBar()->addMenu(QStringLiteral("2D Viewer"));
    viewerMenu->addAction(QStringLiteral("2D Viewer"), this, [this]() { closeReconstructionWindow(); });
    viewerMenu->addAction(QStringLiteral("Next Series"), this, [this]() { navigateSeries(1); });
    viewerMenu->addAction(QStringLiteral("Previous Series"), this, [this]() { navigateSeries(-1); });
    viewerMenu->addAction(QStringLiteral("Next Patient"), this, [this]() { emit patientDeltaRequested(1); });
    viewerMenu->addAction(QStringLiteral("Previous Patient"), this, [this]() { emit patientDeltaRequested(-1); });
    QAction *seriesListAction = viewerMenu->addAction(QStringLiteral("Series List"));
    seriesListAction->setCheckable(true);
    seriesListAction->setChecked(true);
    connect(seriesListAction, &QAction::toggled, this, [this](bool on) {
        if (m_seriesList && m_seriesList->parentWidget())
            m_seriesList->parentWidget()->setVisible(on);
    });
    viewerMenu->addSeparator();
    QMenu *bwMenu = viewerMenu->addMenu(QStringLiteral("Convert between BW / RGB"));
    bwMenu->addAction(QStringLiteral("Red ->BW"), this, [this]() { applyColorConvert(1); });
    bwMenu->addAction(QStringLiteral("Green ->BW"), this, [this]() { applyColorConvert(2); });
    bwMenu->addAction(QStringLiteral("Blue ->BW"), this, [this]() { applyColorConvert(3); });
    bwMenu->addAction(QStringLiteral("RGB ->BW"), this, [this]() { applyColorConvert(4); });
    bwMenu->addSeparator();
    bwMenu->addAction(QStringLiteral("BW -> Red"), this, [this]() { applyColorConvert(5); });
    bwMenu->addAction(QStringLiteral("BW -> Green"), this, [this]() { applyColorConvert(6); });
    bwMenu->addAction(QStringLiteral("BW -> Blue"), this, [this]() { applyColorConvert(7); });
    bwMenu->addAction(QStringLiteral("BW -> RGB"), this, [this]() { applyColorConvert(0); });
    viewerMenu->addSeparator();
    viewerMenu->addAction(QStringLiteral("Reset Image View"), this, &ViewerWindow::resetView);
    viewerMenu->addAction(QStringLiteral("Revert series"), this, &ViewerWindow::revertSeries);
    QMenu *scaleMenu = viewerMenu->addMenu(QStringLiteral("Scale"));
    scaleMenu->addAction(QStringLiteral("No Rescale Size (100%)"), this, [this]() { if (m_viewport) m_viewport->setActualSize(); });
    scaleMenu->addAction(QStringLiteral("Actual Size"), this, [this]() { if (m_viewport) m_viewport->setActualSize(); });
    scaleMenu->addAction(QStringLiteral("Scale To Fit"), this, &ViewerWindow::resetView);
    QMenu *sortByMenu = viewerMenu->addMenu(QStringLiteral("Sort By"));
    sortByMenu->addAction(QStringLiteral("Instance Number - Ascending"), this, [this]() { applySortMode(1); });
    sortByMenu->addAction(QStringLiteral("Instance Number - Descending"), this, [this]() { applySortMode(3); });
    sortByMenu->addSeparator();
    sortByMenu->addAction(QStringLiteral("Slice Location - Ascending"), this, [this]() { applySortMode(2); });
    sortByMenu->addAction(QStringLiteral("Slice Location - Descending"), this, [this]() { applySortMode(4); });
    QMenu *viewerOrientMenu = viewerMenu->addMenu(QStringLiteral("Orientation"));
    viewerOrientMenu->addAction(QStringLiteral("Flip Image Horizontal"), this, [this]() { flipImage(true); });
    viewerOrientMenu->addAction(QStringLiteral("Flip Image Vertical"), this, [this]() { flipImage(false); });
    viewerOrientMenu->addSeparator();
    viewerOrientMenu->addAction(QStringLiteral("Rotation 0 Degrees"), this, [this]() { setImageRotation(0.0); });
    viewerOrientMenu->addAction(QStringLiteral("Rotation 90 Degrees"), this, [this]() { setImageRotation(90.0); });
    viewerOrientMenu->addAction(QStringLiteral("Rotation 180 Degrees"), this, [this]() { setImageRotation(180.0); });
    viewerMenu->addAction(QStringLiteral("Calibrate Resolution"), this, &ViewerWindow::calibrateResolution);
    viewerMenu->addAction(QStringLiteral("3D Position Panel"), this, &ViewerWindow::showThreeDPosition);
    viewerMenu->addAction(QStringLiteral("Navigator Panel"), this, [this]() { if (m_navigatorDock) m_navigatorDock->show(); });
    viewerMenu->addAction(QStringLiteral("Flip Series"), this, &ViewerWindow::flipSeriesOrder);
    QAction *voiAction = viewerMenu->addAction(QStringLiteral("Use VOI LUT"));
    voiAction->setCheckable(true);
    voiAction->setChecked(true);
    connect(voiAction, &QAction::toggled, this, [this](bool on) {
        m_useVoiLut = on;
        m_reader.setUseVoiLut(on);
        refreshAllPanes();
    });
    QAction *overlayAction = viewerMenu->addAction(QStringLiteral("Display DICOM Overlays"));
    overlayAction->setCheckable(true);
    overlayAction->setChecked(true);
    connect(overlayAction, &QAction::toggled, this, [this](bool on) {
        m_displayOverlays = on;
        m_reader.setDisplayOverlays(on);
        refreshAllPanes();
    });
    QAction *crossAction = viewerMenu->addAction(QStringLiteral("Display Cross Reference Lines"));
    crossAction->setCheckable(true);
    crossAction->setChecked(true);
    connect(crossAction, &QAction::toggled, this, [this](bool on) {
        m_crossLines = on;
        updateCrossReferences();
    });
    viewerMenu->addAction(QStringLiteral("DICOM Meta-Data"), this, &ViewerWindow::showDicomTags);
    suvAction->setText(QStringLiteral("Convert from/to SUV"));
    viewerMenu->addAction(suvAction);
    QAction *fusionAction = viewerMenu->addAction(QStringLiteral("Fuse/De-Fuse PET/SPECT - CT"));
    fusionAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
    connect(fusionAction, &QAction::triggered, this, &ViewerWindow::toggleFusion);
    viewerMenu->addAction(QStringLiteral("Flatten Fused Image"), this, [this]() {
        if (m_fusionSeriesIndex < 0) {
            statusBar()->showMessage(QStringLiteral("No fused image to flatten"), 3000);
            return;
        }
        statusBar()->showMessage(QStringLiteral("Fused image flattened into the current view"), 3000);
        refreshAllPanes();
    });
    viewerMenu->addSeparator();
    QAction *propagateMenuAction = viewerMenu->addAction(QStringLiteral("Propagate Settings Between Series"));
    propagateMenuAction->setCheckable(true);
    connect(propagateMenuAction, &QAction::toggled, this, &ViewerWindow::setPropagateEnabled);
    QAction *skipWlAction = viewerMenu->addAction(QStringLiteral("Don't Propagate WL&&WW Between Series"));
    skipWlAction->setCheckable(true);
    connect(skipWlAction, &QAction::toggled, this, [this](bool on) { m_propagateWl = !on; });
    viewerMenu->addAction(QStringLiteral("Propagate Settings in Current Series"), this, &ViewerWindow::propagateSettings);
    QAction *parallelZoom = viewerMenu->addAction(QStringLiteral("Propagate Zoom Level Only if Planes are Parallel"));
    parallelZoom->setCheckable(true);
    parallelZoom->setChecked(true);
    QMenu *syncMenu = viewerMenu->addMenu(QStringLiteral("Sync Series (Same Study)"));
    auto *syncGroup = new QActionGroup(this);
    syncGroup->setExclusive(true);
    auto addSync = [this, syncMenu, syncGroup](const QString &label, int mode) {
        QAction *action = syncMenu->addAction(label);
        action->setCheckable(true);
        action->setChecked(mode == 0);
        syncGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, mode]() {
            m_syncMode = mode;
            setSliceSyncEnabled(mode != 0);
        });
    };
    addSync(QStringLiteral("Off"), 0);
    addSync(QStringLiteral("Slice Position - Absolute"), 3);
    syncMenu->addSeparator();
    addSync(QStringLiteral("Slice ID - Absolute"), 1);
    addSync(QStringLiteral("Slice ID - Absolute Ratio"), 4);
    addSync(QStringLiteral("Slice ID - Relative"), 2);
    syncMenu->addSeparator();
    QAction *sameStudyAction = syncMenu->addAction(QStringLiteral("Limit to Same Study"));
    sameStudyAction->setCheckable(true);
    sameStudyAction->setChecked(true);
    connect(sameStudyAction, &QAction::toggled, this, [this](bool on) { m_syncSameStudy = on; });
    viewerMenu->addAction(QStringLiteral("Sync Series (Different Studies) at Current Position"), this, [this]() {
        m_syncSameStudy = false;
        m_syncMode = 3;
        setSliceSyncEnabled(true);
    });
    viewerMenu->addSeparator();
    viewerMenu->addAction(m_keyImageAction);
    viewerMenu->addAction(QStringLiteral("Mark All Images as Key Images"), this, [this]() {
        for (int i = 0; i < m_reader.frameCount(); ++i)
            m_keyFrames.insert(i);
        updateOverlay();
    });
    viewerMenu->addAction(QStringLiteral("Unmark All Images as Key Images"), this, [this]() {
        m_keyFrames.clear();
        updateOverlay();
    });
    viewerMenu->addAction(QStringLiteral("Mark All ROIs Images as Key Images"), this, [this]() {
        if (!m_viewport)
            return;
        for (int i = 0; i < m_viewport->annotationCount(); ++i)
            m_keyFrames.insert(m_viewport->annotationSlice(i));
        updateOverlay();
    });
    viewerMenu->addAction(QStringLiteral("Save as DICOM SC and mark as Key Image"), this, [this]() {
        m_keyFrames.insert(physicalIndex(m_currentFrame));
        exportCurrentFrame();
    });
    viewerMenu->addAction(QStringLiteral("Find Next Key Image"), this, [this]() { findKeyImage(1); });
    viewerMenu->addAction(QStringLiteral("Find Previous Key Image"), this, [this]() { findKeyImage(-1); });
    viewerMenu->addSeparator();
    QMenu *subMenu = viewerMenu->addMenu(QStringLiteral("Subtraction"));
    subMenu->addAction(QStringLiteral("Subtract"), this, [this]() {
        if (m_reader.subtractionActive())
            m_reader.setSubtractionMask(-1);
        else if (m_currentFrame > 0)
            m_reader.setSubtractionMask(physicalIndex(0));
        refreshAllPanes();
    });
    subMenu->addAction(QStringLiteral("New Mask"), this, &ViewerWindow::openSubtractionDialog);
    subMenu->addAction(QStringLiteral("Sharpen"), this, [this]() {
        m_filterKernel = {0, -1, 0, -1, 5, -1, 0, -1, 0};
        m_filterDivisor = 1.0;
        m_filterBias = 0.0;
        refreshAllPanes();
    });
    subMenu->addSeparator();
    subMenu->addAction(QStringLiteral("Pixel Shift NE"), this, [this]() { shiftSubtraction(1, -1); });
    subMenu->addAction(QStringLiteral("Pixel Shift N"), this, [this]() { shiftSubtraction(0, -1); });
    subMenu->addAction(QStringLiteral("Pixel Shift NW"), this, [this]() { shiftSubtraction(-1, -1); });
    subMenu->addAction(QStringLiteral("Pixel Shift W"), this, [this]() { shiftSubtraction(-1, 0); });
    subMenu->addAction(QStringLiteral("No Pixel Shift"), this, [this]() { m_subShiftX = m_subShiftY = 0; shiftSubtraction(0, 0); });
    subMenu->addAction(QStringLiteral("Pixel Shift E"), this, [this]() { shiftSubtraction(1, 0); });
    subMenu->addAction(QStringLiteral("Pixel Shift SW"), this, [this]() { shiftSubtraction(-1, 1); });
    subMenu->addAction(QStringLiteral("Pixel Shift S"), this, [this]() { shiftSubtraction(0, 1); });
    subMenu->addAction(QStringLiteral("Pixel Shift SE"), this, [this]() { shiftSubtraction(1, 1); });
    subMenu->addSeparator();
    subMenu->addAction(QStringLiteral("Contrast Up"), this, [this]() { m_windowWidth = std::max(1.0, m_windowWidth * 0.9); refreshAllPanes(); });
    subMenu->addAction(QStringLiteral("Contrast Default"), this, [this]() { m_windowWidth = m_reader.defaultWindowWidth(); refreshAllPanes(); });
    subMenu->addAction(QStringLiteral("Contrast Down"), this, [this]() { m_windowWidth *= 1.1; refreshAllPanes(); });
    subMenu->addAction(QStringLiteral("Brightness Up"), this, [this]() { m_windowCenter += 10.0; refreshAllPanes(); });
    subMenu->addAction(QStringLiteral("Brightness Default"), this, [this]() { m_windowCenter = m_reader.defaultWindowCenter(); refreshAllPanes(); });
    subMenu->addAction(QStringLiteral("Brightness Down"), this, [this]() { m_windowCenter -= 10.0; refreshAllPanes(); });
    QMenu *annotMenu = viewerMenu->addMenu(QStringLiteral("Annotations"));
    annotMenu->addAction(QStringLiteral("None"), this, [this]() { setAnnotationLevel(3); });
    annotMenu->addAction(QStringLiteral("Graphics Only"), this, [this]() { setAnnotationLevel(2); });
    annotMenu->addAction(QStringLiteral("Basic"), this, [this]() { setAnnotationLevel(1); });
    annotMenu->addAction(QStringLiteral("Full"), this, [this]() { setAnnotationLevel(0); });
    viewerMenu->addAction(QStringLiteral("Thick Slab"), this, &ViewerWindow::showThickSlabPanel);
    viewerMenu->addAction(QStringLiteral("Loupe"), this, [this]() { applyToolMode(ImageViewport::ToolMode::Loupe); });
    viewerMenu->addAction(QStringLiteral("4D Viewer"), this, &ViewerWindow::openFourDViewer);
    viewerMenu->addAction(QStringLiteral("Calcium Scoring"), this, &ViewerWindow::openCalciumScoring);
    viewerMenu->addAction(QStringLiteral("PET/CT Orthogonal Viewer"), this, &ViewerWindow::openPetCtOrthogonal);
    QMenu *hangingMenu = viewerMenu->addMenu(QStringLiteral("Hanging Protocol"));
    hangingMenu->addAction(QStringLiteral("1 x 1"), this, [this]() { QSettings().setValue(QStringLiteral("viewer/hangingProtocol"), QStringLiteral("1x1")); setTiling(1, 1); });
    hangingMenu->addAction(QStringLiteral("1 x 2"), this, [this]() { QSettings().setValue(QStringLiteral("viewer/hangingProtocol"), QStringLiteral("1x2")); setTiling(1, 2); });
    hangingMenu->addAction(QStringLiteral("2 x 1"), this, [this]() { QSettings().setValue(QStringLiteral("viewer/hangingProtocol"), QStringLiteral("2x1")); setTiling(2, 1); });
    hangingMenu->addAction(QStringLiteral("2 x 2"), this, [this]() { QSettings().setValue(QStringLiteral("viewer/hangingProtocol"), QStringLiteral("2x2")); setTiling(2, 2); });
    viewerMenu->addSeparator();
    QMenu *viewerTilingMenu = viewerMenu->addMenu(QStringLiteral("Image Tiling"));
    auto *viewerTilingGroup = new QActionGroup(this);
    viewerTilingGroup->setExclusive(true);
    appendTilingActions(viewerTilingMenu, viewerTilingGroup, this);
    m_tilingGroups << viewerTilingGroup;
    viewerMenu->addAction(QStringLiteral("Customize Toolbar..."), this, &ViewerWindow::customizeViewerToolbar);

    QMenu *viewMenu = menuBar()->addMenu(QStringLiteral("&View"));
    QMenu *tilingMenu = viewMenu->addMenu(viewerGlyphIcon(QStringLiteral("tiling")), QStringLiteral("Image Tiling"));
    auto *tilingGroup2 = new QActionGroup(this);
    tilingGroup2->setExclusive(true);
    appendTilingActions(tilingMenu, tilingGroup2, this);
    m_tilingGroups << tilingGroup2;

    viewMenu->addSeparator();
    QAction *fullScreenAction = viewMenu->addAction(QStringLiteral("Full Screen"));
    fullScreenAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+F")));
    connect(fullScreenAction, &QAction::triggered, this, &ViewerWindow::toggleFullScreen);
    viewMenu->addSeparator();
    QAction *actualSizeAction = viewMenu->addAction(QStringLiteral("Actual Size (1:1)"));
    actualSizeAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+0")));
    connect(actualSizeAction, &QAction::triggered, this, [this]() { if (m_viewport) m_viewport->setActualSize(); });
    QAction *zoomInAction = viewMenu->addAction(QStringLiteral("Zoom In"));
    zoomInAction->setShortcut(QKeySequence::ZoomIn);
    connect(zoomInAction, &QAction::triggered, this, [this]() { if (m_viewport) m_viewport->zoomIn(); });
    QAction *zoomOutAction = viewMenu->addAction(QStringLiteral("Zoom Out"));
    zoomOutAction->setShortcut(QKeySequence::ZoomOut);
    connect(zoomOutAction, &QAction::triggered, this, [this]() { if (m_viewport) m_viewport->zoomOut(); });

    QMenu *annotationMenu = viewMenu->addMenu(QStringLiteral("Annotation Level"));
    auto *annotationGroup = new QActionGroup(this);
    annotationGroup->setExclusive(true);
    const QStringList annotationNames{QStringLiteral("Full"), QStringLiteral("Basic"), QStringLiteral("Graphics only"), QStringLiteral("None")};
    for (int i = 0; i < annotationNames.size(); ++i) {
        QAction *a = annotationMenu->addAction(annotationNames[i]);
        a->setCheckable(true);
        a->setChecked(i == m_annotationLevel);
        annotationGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, i]() { setAnnotationLevel(i); });
    }

    viewMenu->addSeparator();
    QAction *navigatorAction = m_navigatorDock->toggleViewAction();
    navigatorAction->setText(QStringLiteral("Navigator"));
    viewMenu->addAction(navigatorAction);
    QAction *metadataAction = m_metadataDock->toggleViewAction();
    metadataAction->setText(QStringLiteral("Metadata Panel"));
    viewMenu->addAction(metadataAction);

    QMenu *seriesMenu = menuBar()->addMenu(QStringLiteral("&Series"));
    QMenu *sortMenu = seriesMenu->addMenu(QStringLiteral("Sort"));
    auto *sortGroup = new QActionGroup(this);
    sortGroup->setExclusive(true);
    const QStringList sortNames{QStringLiteral("Original order"), QStringLiteral("Sort by Instance Number"), QStringLiteral("Sort by Slice Location")};
    for (int i = 0; i < sortNames.size(); ++i) {
        QAction *a = sortMenu->addAction(sortNames[i]);
        a->setCheckable(true);
        a->setChecked(i == 0);
        sortGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, i]() { applySortMode(i); });
    }

    QMenu *orientationMenu = seriesMenu->addMenu(QStringLiteral("Orientation"));
    orientationMenu->addAction(QStringLiteral("Axial View"), this, [this]() { setViewerOrientation(0); });
    orientationMenu->addAction(QStringLiteral("Coronal View"), this, [this]() { setViewerOrientation(1); });
    orientationMenu->addAction(QStringLiteral("Left Sagittal View"), this, [this]() { setViewerOrientation(2); });
    orientationMenu->addSeparator();
    orientationMenu->addAction(QStringLiteral("Flip Image Horizontal"), this, [this]() { flipImage(true); });
    orientationMenu->addAction(QStringLiteral("Flip Image Vertical"), this, [this]() { flipImage(false); });
    orientationMenu->addSeparator();
    orientationMenu->addAction(QStringLiteral("Rotation 0 Degrees"), this, [this]() { setImageRotation(0.0); });
    orientationMenu->addAction(QStringLiteral("Rotation 90 Degrees"), this, [this]() { setImageRotation(90.0); });
    orientationMenu->addAction(QStringLiteral("Rotation 180 Degrees"), this, [this]() { setImageRotation(180.0); });

    seriesMenu->addSeparator();
    QAction *prevSeries = seriesMenu->addAction(QStringLiteral("Previous Series"));
    prevSeries->setShortcut(QKeySequence(Qt::Key_PageUp));
    connect(prevSeries, &QAction::triggered, this, [this]() { navigateSeries(-1); });
    QAction *nextSeries = seriesMenu->addAction(QStringLiteral("Next Series"));
    nextSeries->setShortcut(QKeySequence(Qt::Key_PageDown));
    connect(nextSeries, &QAction::triggered, this, [this]() { navigateSeries(1); });
    QAction *prevPatientAction = seriesMenu->addAction(QStringLiteral("Previous Patient"));
    prevPatientAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageUp));
    connect(prevPatientAction, &QAction::triggered, this, [this]() { emit patientDeltaRequested(-1); });
    QAction *nextPatientAction = seriesMenu->addAction(QStringLiteral("Next Patient"));
    nextPatientAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_PageDown));
    connect(nextPatientAction, &QAction::triggered, this, [this]() { emit patientDeltaRequested(1); });

    seriesMenu->addSeparator();
    QAction *propagateAction = seriesMenu->addAction(QIcon(QStringLiteral(":/icons/Propagate.png")), QStringLiteral("Propagate Settings"));
    propagateAction->setToolTip(QStringLiteral("Copy WL/WW, zoom, position, flips and CLUT to other open viewers"));
    connect(propagateAction, &QAction::triggered, this, &ViewerWindow::propagateSettings);

    QMenu *imageMenu = menuBar()->addMenu(QStringLiteral("&Image"));
    QMenu *filtersMenu = imageMenu->addMenu(QStringLiteral("Filters"));
    m_filterGroup = new QActionGroup(this);
    m_filterGroup->setExclusive(true);
    auto addFilter = [this, filtersMenu](const QString &name, const QVector<double> &kernel, double divisor, double bias) {
        QAction *a = filtersMenu->addAction(name);
        a->setCheckable(true);
        a->setChecked(kernel.isEmpty());
        m_filterGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, kernel, divisor, bias]() {
            m_filterKernel = kernel;
            m_filterDivisor = divisor;
            m_filterBias = bias;
            refreshAllPanes();
        });
        return a;
    };
    addFilter(QStringLiteral("None"), {}, 1.0, 0.0);
    addFilter(QStringLiteral("Blur 3x3"), {1, 1, 1, 1, 1, 1, 1, 1, 1}, 9.0, 0.0);
    addFilter(QStringLiteral("Sharpen 3x3"), {0, -1, 0, -1, 5, -1, 0, -1, 0}, 1.0, 0.0);
    addFilter(QStringLiteral("Edge detect"), {-1, -1, -1, -1, 8, -1, -1, -1, -1}, 1.0, 0.0);
    addFilter(QStringLiteral("Emboss"), {-2, -1, 0, -1, 1, 1, 0, 1, 2}, 1.0, 128.0);
    addFilter(QStringLiteral("Gaussian 3x3"), {1, 2, 1, 2, 4, 2, 1, 2, 1}, 16.0, 0.0);
    addFilter(QStringLiteral("Unsharp"), {0, -1, 0, -1, 6, -1, 0, -1, 0}, 2.0, 0.0);
    addFilter(QStringLiteral("Blur 5x5"), QVector<double>(25, 1.0), 25.0, 0.0);
    addFilter(QStringLiteral("Gaussian 5x5"), {1, 4, 6, 4, 1, 4, 16, 24, 16, 4, 6, 24, 36, 24, 6, 4, 16, 24, 16, 4, 1, 4, 6, 4, 1}, 256.0, 0.0);
    addFilter(QStringLiteral("Sharpen 5x5"), {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 25, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}, 1.0, 0.0);
    QAction *customFilter = filtersMenu->addAction(QStringLiteral("Custom 3x3…"));
    connect(customFilter, &QAction::triggered, this, &ViewerWindow::openCustomFilterDialog);

    imageMenu->addSeparator();
    QAction *shutterAction = imageMenu->addAction(QIcon(QStringLiteral(":/icons/Shutter.png")), QStringLiteral("Shutter…"));
    connect(shutterAction, &QAction::triggered, this, &ViewerWindow::openShutterPanel);
    QAction *subtractionAction = imageMenu->addAction(QStringLiteral("Subtraction…"));
    subtractionAction->setToolTip(QStringLiteral("XA mask subtraction"));
    connect(subtractionAction, &QAction::triggered, this, &ViewerWindow::openSubtractionDialog);
    QAction *revertAction = imageMenu->addAction(QStringLiteral("Revert Series"));
    connect(revertAction, &QAction::triggered, this, &ViewerWindow::revertSeries);

    QMenu *threeDMenu = menuBar()->addMenu(QStringLiteral("3D Viewer"));
    threeDMenu->addAction(QStringLiteral("3D MPR"), this, [this]() { openMpr(int(MprWindow::Mode::Volume)); });
    threeDMenu->addAction(QStringLiteral("3D Curved-MPR"), this, [this]() { openMpr(int(MprWindow::Mode::Curved)); });
    threeDMenu->addAction(QStringLiteral("2D Orthogonal MPR"), this, [this]() { openMpr(int(MprWindow::Mode::Orthogonal)); });
    threeDMenu->addSeparator();
    threeDMenu->addAction(QStringLiteral("3D MIP"), this, [this]() { openVolumeRendering(4); });
    threeDMenu->addAction(QStringLiteral("3D Volume Rendering"), this, [this]() { openVolumeRendering(); });
    threeDMenu->addAction(QStringLiteral("3D Surface Rendering"), this, [this]() { openSurfaceRendering(); });
    threeDMenu->addAction(QStringLiteral("3D Endoscopy"), this, [this]() { openEndoscopy(); });
    threeDMenu->addSeparator();
    threeDMenu->addAction(QStringLiteral("Reset to Initial View"), this, [this]() { closeReconstructionWindow(); resetView(); });
    threeDMenu->addAction(QStringLiteral("Revert Series"), this, &ViewerWindow::revertSeries);
    threeDMenu->addSeparator();
    threeDMenu->addAction(QStringLiteral("Coronal View"), this, [this]() { setViewerOrientation(1); });
    threeDMenu->addAction(QStringLiteral("Left Sagittal View"), this, [this]() { setViewerOrientation(2); });
    threeDMenu->addAction(QStringLiteral("Right Sagittal View"), this, [this]() { setViewerOrientation(2); flipImage(true); });
    threeDMenu->addAction(QStringLiteral("Axial View"), this, [this]() { setViewerOrientation(0); });
    threeDMenu->addSeparator();
    threeDMenu->addAction(QStringLiteral("Add FlyThru Point"), this, &ViewerWindow::showFlyThruEditor);
    threeDMenu->addAction(QStringLiteral("Remove FlyThru Point"), this, &ViewerWindow::showFlyThruEditor);
    threeDMenu->addAction(QStringLiteral("Reset FlyThru Path"), this, &ViewerWindow::showFlyThruEditor);
    threeDMenu->addSeparator();
    QMenu *curvedPathMenu = threeDMenu->addMenu(QStringLiteral("3D Curved Path"));
    curvedPathMenu->addAction(QStringLiteral("Load from file..."), this, &ViewerWindow::loadCurvedPathFile);
    curvedPathMenu->addAction(QStringLiteral("Save to file..."), this, &ViewerWindow::saveCurvedPathFile);
    threeDMenu->addSeparator();
    QMenu *scissorMenu = threeDMenu->addMenu(QStringLiteral("Scissor Editing"));
    scissorMenu->addAction(QStringLiteral("Save"), this, [this]() {
        auto *volume = openVolumeRenderingWindow();
        const bool saved = volume && volume->saveScissorEditing();
        QMessageBox::information(this, QStringLiteral("Scissor Editing"),
            saved ? QStringLiteral("Scissor editing saved for this series.")
                  : QStringLiteral("Nothing to save. Cut with the sculpt or bone removal tool in 3D Volume Rendering first."));
    });
    scissorMenu->addAction(QStringLiteral("Load"), this, [this]() {
        if (SeriesState::load(m_record.seriesKey, QStringLiteral("scissor")).isUndefined()) {
            QMessageBox::information(this, QStringLiteral("Scissor Editing"), QStringLiteral("No scissor editing is saved for this series."));
            return;
        }
        openVolumeRendering();
        if (auto *volume = openVolumeRenderingWindow())
            volume->loadScissorEditing();
    });
    scissorMenu->addAction(QStringLiteral("Delete"), this, [this]() {
        if (SeriesState::load(m_record.seriesKey, QStringLiteral("scissor")).isUndefined()) {
            QMessageBox::information(this, QStringLiteral("Scissor Editing"), QStringLiteral("No scissor editing is saved for this series."));
            return;
        }
        if (QMessageBox::question(this, QStringLiteral("Scissor Editing"), QStringLiteral("Delete the saved scissor editing for this series?")) == QMessageBox::Yes)
            SeriesState::save(m_record.seriesKey, QStringLiteral("scissor"), QJsonValue(QJsonValue::Undefined));
    });
    threeDMenu->addSeparator();
    threeDMenu->addAction(QStringLiteral("Select 3D Preset..."), this, [this]() {
        openVolumeRendering();
        if (auto *volume = openVolumeRenderingWindow())
            volume->selectPreset();
    });
    threeDMenu->addAction(QStringLiteral("Save Current State as 3D Preset..."), this, [this]() {
        if (auto *volume = openVolumeRenderingWindow()) {
            showReconstructionWindow(volume);
            volume->savePreset();
        } else {
            QMessageBox::information(this, QStringLiteral("3D Preset"), QStringLiteral("Open 3D Volume Rendering and set it up first."));
        }
    });
    QMenu *stereoMenu = threeDMenu->addMenu(QStringLiteral("Stereo"));
    const std::pair<const char *, VolumeRenderWindow::Stereo> stereoModes[] = {
        {"Off", VolumeRenderWindow::Stereo::Off},
        {"Red/Cyan Glasses", VolumeRenderWindow::Stereo::RedCyan},
        {"Red/Blue Glasses", VolumeRenderWindow::Stereo::RedBlue},
        {"Side by Side", VolumeRenderWindow::Stereo::SideBySide}};
    for (const auto &[name, mode] : stereoModes) {
        stereoMenu->addAction(QString::fromLatin1(name), this, [this, mode = mode]() {
            VolumeRenderWindow *volume = openVolumeRenderingWindow();
            if (!volume && mode != VolumeRenderWindow::Stereo::Off) {
                openVolumeRendering();
                volume = openVolumeRenderingWindow();
            }
            if (volume) {
                showReconstructionWindow(volume);
                volume->setStereo(mode);
            }
        });
    }
    threeDMenu->addAction(QStringLiteral("PET/CT Orthogonal Viewer"), this, &ViewerWindow::openPetCtOrthogonal);
    threeDMenu->addAction(QStringLiteral("Calcium Scoring"), this, &ViewerWindow::openCalciumScoring);

    QMenu *roiMenu = menuBar()->addMenu(QStringLiteral("&ROI"));
    roiMenu->addAction(QStringLiteral("Import ROI(s)..."), this, [this]() { runCommand(QStringLiteral("roi.import")); });
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Save Selected ROI(s)..."), this, [this]() { runCommand(QStringLiteral("roi.export")); });
    roiMenu->addAction(QStringLiteral("Save All ROIs of this Series..."), this, [this]() { runCommand(QStringLiteral("roi.save")); });
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Delete All ROIs in this Series"), this, [this]() { runCommand(QStringLiteral("roi.deleteAll")); });
    roiMenu->addAction(QStringLiteral("Delete All ROIs with Same Name as Selected ROI"), this, [this]() { runCommand(QStringLiteral("roi.deleteSameName")); });
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Select All ROIs in this Series"), this, [this]() { runCommand(QStringLiteral("roi.selectAll")); });
    roiMenu->addAction(QStringLiteral("Deselect All ROIs in this Series"), this, [this]() { runCommand(QStringLiteral("roi.deselectAll")); });
    roiMenu->addSeparator();
    roiMenu->addAction(QIcon(QStringLiteral(":/icons/ROIManager.png")), QStringLiteral("ROI Manager..."), this, &ViewerWindow::openRoiManager);
    roiMenu->addAction(QStringLiteral("ROI Info..."), this, [this]() { runCommand(QStringLiteral("roi.info")); });
    roiMenu->addAction(QStringLiteral("ROI Rename..."), this, [this]() { runCommand(QStringLiteral("roi.rename")); });
    roiMenu->addAction(QStringLiteral("Set Default ROI Name..."), this, [this]() { runCommand(QStringLiteral("roi.defaultName")); });
    roiMenu->addSeparator();
    QAction *infoSelected = roiMenu->addAction(QStringLiteral("Display Info Only when ROI Selected"));
    infoSelected->setCheckable(true);
    connect(infoSelected, &QAction::toggled, this, [this](bool on) { m_roiInfoIfSelected = on; refreshAllPanes(); });
    QAction *nameOnly = roiMenu->addAction(QStringLiteral("Display Name Only"));
    nameOnly->setCheckable(true);
    connect(nameOnly, &QAction::toggled, this, [this](bool on) { m_roiNameOnly = on; refreshAllPanes(); });
    m_cobbDisplayAction = roiMenu->addAction(QStringLiteral("Display Cobb angle"));
    m_cobbDisplayAction->setCheckable(true);
    m_cobbDisplayAction->setChecked(m_displayCobb);
    connect(m_cobbDisplayAction, &QAction::toggled, this, &ViewerWindow::setDisplayCobb);
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Increase Thickness"), this, [this]() { runCommand(QStringLiteral("roi.thicker")); });
    roiMenu->addAction(QStringLiteral("Decrease Thickness"), this, [this]() { runCommand(QStringLiteral("roi.thinner")); });
    roiMenu->addAction(QStringLiteral("Increase Font Size"), this, [this]() { m_roiFontSize = std::min(28, m_roiFontSize + 1); refreshAllPanes(); });
    roiMenu->addAction(QStringLiteral("Decrease Font Size"), this, [this]() { m_roiFontSize = std::max(8, m_roiFontSize - 1); refreshAllPanes(); });
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Flip Horizontally"), this, [this]() { runCommand(QStringLiteral("roi.flipH")); });
    roiMenu->addAction(QStringLiteral("Flip Vertically"), this, [this]() { runCommand(QStringLiteral("roi.flipV")); });
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Histogram of Selected ROI..."), this, &ViewerWindow::showRoiHistogram);
    roiMenu->addAction(QStringLiteral("Create Layer from Selected ROI"), this, [this]() { applyToolMode(ImageViewport::ToolMode::LayerRoi); });
    QMenu *roiVolumeMenu = roiMenu->addMenu(QStringLiteral("ROI Volume"));
    roiVolumeMenu->addAction(QStringLiteral("Compute Volume..."), this, &ViewerWindow::showRoiVolumeWindow);
    roiVolumeMenu->addSeparator();
    roiVolumeMenu->addAction(QStringLiteral("Generate Missing ROIs"), this, [this]() { runCommand(QStringLiteral("roi.generate")); });
    roiVolumeMenu->addAction(QStringLiteral("Delete Generated ROIs"), this, [this]() { runCommand(QStringLiteral("roi.deleteGenerated")); });
    roiVolumeMenu->addSeparator();
    roiVolumeMenu->addAction(QStringLiteral("Erase Content"), this, [this]() { runCommand(QStringLiteral("roi.erase")); });
    roiVolumeMenu->addAction(QStringLiteral("Restore Content"), this, [this]() { runCommand(QStringLiteral("roi.restore")); });
    roiMenu->addSeparator();
    QMenu *propagateRoiMenu = roiMenu->addMenu(QIcon(QStringLiteral(":/icons/Propagate.png")), QStringLiteral("Propagate Selected ROI..."));
    propagateRoiMenu->addAction(QStringLiteral("To All Slices"), this, [this]() {
        if (m_viewport) {
            const int created = m_viewport->propagateRoi(m_viewport->selectedAnnotationIndex(), ImageViewport::PropagateMode::AllSlices);
            statusBar()->showMessage(QStringLiteral("Propagated ROI to %1 slices").arg(created), 4000);
        }
    });
    propagateRoiMenu->addAction(QStringLiteral("Forward"), this, [this]() {
        if (m_viewport)
            m_viewport->propagateRoi(m_viewport->selectedAnnotationIndex(), ImageViewport::PropagateMode::Forward);
    });
    propagateRoiMenu->addAction(QStringLiteral("Backward"), this, [this]() {
        if (m_viewport)
            m_viewport->propagateRoi(m_viewport->selectedAnnotationIndex(), ImageViewport::PropagateMode::Backward);
    });
    roiMenu->addAction(QStringLiteral("Propagate Selected ROI to Current Thick Slab"), this, [this]() {
        if (m_viewport)
            m_viewport->propagateRoi(m_viewport->selectedAnnotationIndex(), ImageViewport::PropagateMode::AllSlices);
    });
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Group Selected ROIs"), this, [this]() { runCommand(QStringLiteral("roi.group")); });
    roiMenu->addAction(QStringLiteral("Ungroup Selected ROIs"), this, [this]() { runCommand(QStringLiteral("roi.ungroup")); });
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Lock Selected ROIs"), this, [this]() { runCommand(QStringLiteral("roi.lock")); });
    roiMenu->addAction(QStringLiteral("Unlock Selected ROIs"), this, [this]() { runCommand(QStringLiteral("roi.unlock")); });
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Make Selected ROIs Unselectable"), this, [this]() { runCommand(QStringLiteral("roi.unselectable")); });
    roiMenu->addAction(QStringLiteral("Make All ROIs Selectable"), this, [this]() { runCommand(QStringLiteral("roi.selectable")); });
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("Set Pixel Values to..."), this, [this]() { runCommand(QStringLiteral("roi.setPixels")); });
    roiMenu->addAction(QIcon(QStringLiteral(":/icons/PropagateOn.png")), QStringLiteral("Grow Region (2D/3D Segmentation)..."), this, [this]() { armGrowRegion(false); });
    QMenu *brushMenu = roiMenu->addMenu(QStringLiteral("Brush ROIs"));
    brushMenu->addAction(QStringLiteral("Erosion"), this, [this]() { runCommand(QStringLiteral("roi.erode")); });
    brushMenu->addAction(QStringLiteral("Dilatation"), this, [this]() { runCommand(QStringLiteral("roi.dilate")); });
    brushMenu->addAction(QStringLiteral("Closing"), this, [this]() { runCommand(QStringLiteral("roi.close")); });
    brushMenu->addAction(QStringLiteral("Opening"), this, [this]() { runCommand(QStringLiteral("roi.open")); });
    brushMenu->addSeparator();
    brushMenu->addAction(QStringLiteral("Convert Between Polygon / Brush ROIs"), this, [this]() { runCommand(QStringLiteral("roi.convert")); });
    brushMenu->addAction(QStringLiteral("Merge Selected Brush ROIs"), this, [this]() { runCommand(QStringLiteral("roi.merge")); });
    roiMenu->addAction(QStringLiteral("Cobb Angle"), this, [this]() { applyToolMode(ImageViewport::ToolMode::Cobb); });
    roiMenu->addAction(QStringLiteral("Brush ROIs tool"), this, [this]() { applyToolMode(ImageViewport::ToolMode::Brush); });

    QMenu *pluginsMenu = menuBar()->addMenu(QStringLiteral("Plugins"));
    connect(pluginsMenu, &QMenu::aboutToShow, this, [this, pluginsMenu]() {
        PluginRunner::fillMenu(pluginsMenu, this, [this](const QString &path) { runPlugin(path); });
    });
    PluginRunner::fillMenu(pluginsMenu, this, {});

    QMenu *windowMenu = menuBar()->addMenu(QStringLiteral("&Window"));
    windowMenu->addAction(QStringLiteral("Minimize"), this, &QWidget::showMinimized);
    windowMenu->addAction(QStringLiteral("2D Viewer"), this, [this]() { closeReconstructionWindow(); });

    QAction *previousAction = new QAction(QStringLiteral("Previous slice"), this);
    previousAction->setShortcut(QKeySequence(Qt::Key_Left));
    connect(previousAction, &QAction::triggered, this, [this]() { stepSlice(-1); });
    addAction(previousAction);

    QAction *nextAction = new QAction(QStringLiteral("Next slice"), this);
    nextAction->setShortcut(QKeySequence(Qt::Key_Right));
    connect(nextAction, &QAction::triggered, this, [this]() { stepSlice(1); });
    addAction(nextAction);
}

void ViewerWindow::appendTilingActions(QMenu *menu, QActionGroup *group, ViewerWindow *viewer)
{
    static const int layouts[][2] = {
        {1, 1}, {1, 2}, {1, 3}, {1, 4}, {0, 0},
        {2, 1}, {2, 2}, {2, 3}, {2, 4}, {0, 0},
        {3, 1}, {3, 2}, {3, 3}, {3, 4}, {0, 0},
        {4, 1}, {4, 2}, {4, 3}, {4, 4}
    };
    for (const auto &layout : layouts) {
        if (layout[0] == 0) {
            menu->addSeparator();
            continue;
        }
        const QString name = QStringLiteral("%1 X %2").arg(layout[0]).arg(layout[1]);
        QAction *a = menu->addAction(name);
        a->setCheckable(true);
        a->setData(QStringLiteral("%1x%2").arg(layout[0]).arg(layout[1]));
        a->setChecked(layout[0] == viewer->m_tileRows && layout[1] == viewer->m_tileColumns);
        group->addAction(a);
        connect(a, &QAction::triggered, viewer, [viewer, layout]() { viewer->setTiling(layout[0], layout[1]); });
    }
}

void ViewerWindow::showDatabaseDrawer()
{
    if (m_drawerDatabase)
        m_drawerDatabase->setChecked(true);
    populateSeriesPanel();
}

void ViewerWindow::populateSeriesPanel()
{
    if (m_studyTitleLabel)
        m_studyTitleLabel->setText(m_record.displayPatient());
    if (m_sidebarBadge)
        m_sidebarBadge->setText(m_record.modality);
    if (m_studyMetaLabel) {
        const QString study = m_record.studyDescription.trimmed();
        const QString when = horosSeriesDateTime(m_record);
        const int own = int(std::count_if(m_relatedSeries.cbegin(), m_relatedSeries.cend(),
                                          [this](const StudyRecord &s) { return s.studyInstanceUid == m_studyUid; }));
        QString count = QStringLiteral("%1 series").arg(own);
        if (own < m_relatedSeries.size())
            count += QStringLiteral(" + %1 other").arg(m_relatedSeries.size() - own);
        m_studyMetaLabel->setText(QStringLiteral("%1\n%2\n%3").arg(study, when, count));
    }
    if (m_sidebarThumb) {
        const StudyRecord &thumbSeries = (m_currentSeriesIndex >= 0 && m_currentSeriesIndex < m_relatedSeries.size())
            ? m_relatedSeries[m_currentSeriesIndex]
            : m_record;
        const QImage header = DicomImageReader::seriesThumbnail(thumbSeries.seriesKey, thumbSeries.filePaths, QSize(36, 36));
        m_sidebarThumb->setPixmap(header.isNull() ? QPixmap() : QPixmap::fromImage(header).scaled(36, 36, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    m_seriesList->clear();
    for (int i = 0; i < m_relatedSeries.size(); ++i) {
        const StudyRecord &series = m_relatedSeries[i];
        const QImage image = DicomImageReader::seriesThumbnail(series.seriesKey, series.filePaths, QSize(120, 90));

        auto *item = new QListWidgetItem(series.displaySeries());
        item->setData(Qt::UserRole, series.displaySeries());
        item->setData(Qt::UserRole + 1, QString::number(series.imageCount()));
        item->setData(Qt::UserRole + 2, seriesBadgeText(series));
        item->setData(Qt::UserRole + 3, series.modality);
        item->setToolTip(series.displaySeries());
        if (series.studyInstanceUid != m_studyUid) {
            // On the same day the date says nothing, so show the time (HHMMSS).
            QString when = series.studyDate.isEmpty() ? QStringLiteral("Other study") : series.displayDate();
            if (series.studyDate == m_record.studyDate && series.studyTime.size() >= 4)
                when = QStringLiteral("Same day %1:%2").arg(series.studyTime.left(2), series.studyTime.mid(2, 2));
            item->setData(Qt::UserRole + 4, when);
            item->setToolTip(QStringLiteral("%1 — %2 — %3").arg(series.displayDate(), series.displayStudy(), series.displaySeries()));
        }
        if (!image.isNull())
            item->setIcon(QIcon(QPixmap::fromImage(image)));
        m_seriesList->addItem(item);
    }
    if (m_currentSeriesIndex >= 0 && m_currentSeriesIndex < m_seriesList->count()) {
        const QSignalBlocker blocker(m_seriesList);
        m_seriesList->setCurrentRow(m_currentSeriesIndex);
    }
    if (m_seriesPopup) {
        QMenu *menu = m_seriesPopup->menu();
        if (!menu) {
            menu = new QMenu(m_seriesPopup);
            m_seriesPopup->setMenu(menu);
        }
        menu->clear();
        for (int i = 0; i < m_relatedSeries.size(); ++i) {
            const StudyRecord &series = m_relatedSeries[i];
            const QImage image = DicomImageReader::seriesThumbnail(series.seriesKey, series.filePaths, QSize(48, 36));
            QAction *action = menu->addAction(QIcon(QPixmap::fromImage(image)), series.displaySeries());
            connect(action, &QAction::triggered, this, [this, i]() { activateSeries(i); });
        }
        if (m_currentSeriesIndex >= 0 && m_currentSeriesIndex < m_relatedSeries.size()) {
            const StudyRecord &series = m_relatedSeries[m_currentSeriesIndex];
            const QImage image = DicomImageReader::seriesThumbnail(series.seriesKey, series.filePaths, QSize(52, 36));
            if (!image.isNull()) {
                QPixmap thumb(64, 36);
                thumb.fill(Qt::black);
                QPainter painter(&thumb);
                painter.drawImage((52 - image.width()) / 2, (36 - image.height()) / 2, image);
                painter.setPen(QColor(70, 70, 70));
                painter.drawLine(53, 2, 53, 33);
                painter.setRenderHint(QPainter::Antialiasing, true);
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(230, 230, 230));
                const QPoint arrow[3] = {QPoint(56, 15), QPoint(62, 15), QPoint(59, 20)};
                painter.drawPolygon(arrow, 3);
                painter.end();
                m_seriesPopup->setIcon(QIcon(thumb));
            }
        }
    }
}

void ViewerWindow::activateSeries(int index)
{
    if (index < 0 || index >= m_relatedSeries.size() || index == m_currentSeriesIndex)
        return;

    if (!m_reconstructions.isEmpty())
        discardReconstructions();
    m_cineTimer.stop();
    if (m_cineAction)
        m_cineAction->setChecked(false);
    m_currentSeriesIndex = index;
    m_record = m_relatedSeries[index];
    updateWindowTitle();

    if (loadCurrentSeries())
        emit switchToRecord(m_record);
    else
        QMessageBox::warning(this, QStringLiteral("Unable to open series"), m_reader.errorString());
}

void ViewerWindow::navigateSeries(int delta)
{
    emit seriesDeltaRequested(delta);
    const int next = m_currentSeriesIndex + delta;
    // Stepping stays within one study; other studies are picked by clicking.
    if (next >= 0 && next < m_relatedSeries.size() && m_relatedSeries[next].studyInstanceUid == m_record.studyInstanceUid)
        activateSeries(next);
}

void ViewerWindow::runPlugin(const QString &path)
{
    PluginInput input;
    input.width = m_reader.imageSize().width();
    input.height = m_reader.imageSize().height();
    input.count = m_reader.frameCount();
    input.index = physicalIndex(m_paneFrames.value(m_activePane));
    input.modality = m_record.modality;
    input.spacing[0] = m_record.columnSpacing;
    input.spacing[1] = m_record.rowSpacing;
    input.spacing[2] = sliceSpacingMm();
    input.pixels = [this](int index, std::vector<float> &values) { return m_reader.frameValues(index, values); };
    for (int pane = 0; pane < m_panes.size(); ++pane) {
        if (paneOrientation(pane) != 0)
            continue;
        for (const RoiStore::RoiEntry &roi : m_panes[pane]->roiEntries()) {
            QVariantList points;
            for (const QPointF &point : roi.points)
                points << QVariant(QVariantList{point.x(), point.y()});
            input.rois << QVariantMap{{QStringLiteral("name"), roi.text}, {QStringLiteral("type"), roi.type},
                                      {QStringLiteral("slice"), roi.slice}, {QStringLiteral("points"), points}};
        }
        break; // panes of one plane share their ROIs
    }
    QString name;
    const QMap<int, std::vector<float>> changed = PluginRunner::run(path, input, this, &name);
    if (changed.isEmpty())
        return;
    for (auto it = changed.cbegin(); it != changed.cend(); ++it)
        m_reader.setFrameValues(it.key(), it.value());
    m_changedBy = name;
    m_orientationVolume = {};
    for (int pane = 0; pane < paneCount(); ++pane) {
        if (paneOrientation(pane) != 0) {
            ensureOrientationVolume();
            break;
        }
    }
    refreshAllPanes();
    updateOverlay();
}

void ViewerWindow::revertSeries()
{
    m_cineTimer.stop();
    if (m_cineAction)
        m_cineAction->setChecked(false);
    m_reader.setSubtractionMask(-1);
    m_shutter = ShutterMask();
    m_filterKernel.clear();
    if (loadCurrentSeries()) {
        for (ViewerViewport *pane : m_panes)
            pane->resetView();
        refreshAllPanes();
    } else {
        QMessageBox::warning(this, QStringLiteral("Unable to open series"), m_reader.errorString());
    }
}

void ViewerWindow::setOrientationPreset(int quarterTurns, bool flipH, bool flipV)
{
    for (ViewerViewport *pane : m_panes)
        pane->applyViewState(pane->zoomFactor(), quarterTurns * 90.0, pane->panOffset(), flipH, flipV);
    if (m_navigatorDock->isVisible())
        m_navigator->update();
}

void ViewerWindow::setImageRotation(double degrees)
{
    if (ViewerViewport *pane = activeViewport())
        pane->setRotationDegrees(degrees);
    if (m_navigatorDock->isVisible())
        m_navigator->update();
}

void ViewerWindow::flipImage(bool horizontal)
{
    for (ViewerViewport *pane : m_panes) {
        if (horizontal)
            pane->flipHorizontal();
        else
            pane->flipVertical();
    }
    if (m_navigatorDock->isVisible())
        m_navigator->update();
    propagateLive();
}

void ViewerWindow::fillRotationMenu(QMenu *menu)
{
    menu->addAction(QStringLiteral("Flip Image Horizontal"), this, [this]() { flipImage(true); });
    menu->addAction(QStringLiteral("Flip Image Vertical"), this, [this]() { flipImage(false); });
    menu->addSeparator();
    menu->addAction(QStringLiteral("Rotation 0 Degrees"), this, [this]() { setImageRotation(0.0); });
    menu->addAction(QStringLiteral("Rotation 90 Degrees"), this, [this]() { setImageRotation(90.0); });
    menu->addAction(QStringLiteral("Rotation 180 Degrees"), this, [this]() { setImageRotation(180.0); });
}

void ViewerWindow::applySortMode(int mode)
{
    bool anyAxial = m_panes.isEmpty();
    for (int pane = 0; pane < m_panes.size(); ++pane) {
        if (paneOrientation(pane) == 0) {
            anyAxial = true;
            break;
        }
    }
    if (!anyAxial) {
        refreshAllPanes();
        return;
    }
    const int count = m_reader.frameCount();
    if (count <= 0)
        return;
    resetFrameOrder();
    if (mode == 0) {
        refreshAllPanes();
        return;
    }

    QVector<int> order(count);
    for (int i = 0; i < count; ++i)
        order[i] = i;
    if (mode == 1) {
        std::stable_sort(order.begin(), order.end(), [this](int a, int b) {
            return m_reader.instanceNumberAt(a) < m_reader.instanceNumberAt(b);
        });
    } else if (mode == 2 || mode == 4) {
        QVector<double> positions = slicePositions(m_reader);
        auto keyOf = [this, &positions](int i) {
            double key = m_reader.sliceLocationAt(i);
            if (!std::isfinite(key) && i < positions.size())
                key = positions[i];
            if (!std::isfinite(key))
                key = static_cast<double>(m_reader.instanceNumberAt(i));
            return key;
        };
        std::stable_sort(order.begin(), order.end(), [&keyOf, mode](int a, int b) {
            return mode == 4 ? keyOf(a) > keyOf(b) : keyOf(a) < keyOf(b);
        });
    } else if (mode == 3) {
        std::stable_sort(order.begin(), order.end(), [this](int a, int b) {
            return m_reader.instanceNumberAt(a) > m_reader.instanceNumberAt(b);
        });
    }
    m_frameOrder = order;
    refreshAllPanes();
}

void ViewerWindow::setSliceSyncEnabled(bool enabled)
{
    s_syncEnabled = enabled;
    int others = 0;
    for (ViewerWindow *viewer : s_instances) {
        if (!viewer)
            continue;
        viewer->m_syncEnabled = enabled;
        if (viewer->m_syncAction) {
            const QSignalBlocker blocker(viewer->m_syncAction);
            viewer->m_syncAction->setChecked(enabled);
        }
        if (viewer != this)
            ++others;
    }
    if (!enabled) {
        statusBar()->showMessage(QStringLiteral("Slice sync off"), 3000);
        return;
    }
    broadcastSliceSync();
    if (others == 0 && paneCount() <= 1)
        statusBar()->showMessage(QStringLiteral("Slice sync on. Detach a pane or open another series."), 5000);
    else
        statusBar()->showMessage(QStringLiteral("Slice sync on"), 3000);
}

void ViewerWindow::setPropagateEnabled(bool enabled)
{
    s_propagateEnabled = enabled;
    for (ViewerWindow *viewer : s_instances) {
        if (!viewer || !viewer->m_propagateAction)
            continue;
        const QSignalBlocker blocker(viewer->m_propagateAction);
        viewer->m_propagateAction->setChecked(enabled);
        viewer->m_propagateAction->setIcon(viewerToolbarIcon(enabled ? QStringLiteral(":/icons/PropagateOn.png") : QStringLiteral(":/icons/Propagate.png")));
    }
    if (!enabled) {
        statusBar()->showMessage(QStringLiteral("Propagate off"), 3000);
        return;
    }
    propagateSettings();
}

double ViewerWindow::syncLocationAt(int logicalIndex) const
{
    const int physical = physicalIndex(logicalIndex);
    const double location = m_reader.sliceLocationAt(physical);
    if (std::isfinite(location))
        return location;
    double position[3] = {0.0, 0.0, 0.0};
    if (m_reader.framePositionAt(physical, position) && std::isfinite(position[2]))
        return position[2];
    return std::numeric_limits<double>::quiet_NaN();
}

int ViewerWindow::nearestLogicalSlice(double location, int fallback) const
{
    const int count = displayFrameCount();
    if (count <= 0)
        return 0;
    fallback = std::clamp(fallback, 0, count - 1);
    if (!std::isfinite(location))
        return fallback;
    int best = fallback;
    double bestDistance = std::numeric_limits<double>::infinity();
    for (int i = 0; i < count; ++i) {
        const double candidate = syncLocationAt(i);
        if (!std::isfinite(candidate))
            continue;
        const double distance = std::abs(candidate - location);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = i;
        }
    }
    return best;
}

void ViewerWindow::applyPaneView(ViewerViewport *pane, const ViewerViewport *source)
{
    if (!pane || !source)
        return;
    // Angle stays on the pane that was rotated. Propagate still copies zoom, pan, and flips.
    pane->applyViewState(source->userZoom(), pane->rotationDegrees(), source->panOffset(),
                         source->flippedHorizontally(), source->flippedVertically());
}

void ViewerWindow::propagateLive()
{
    if (!m_readyToPropagate || !s_propagateEnabled || m_applyingPropagate || m_applyingSync)
        return;
    m_applyingPropagate = true;
    const ViewerViewport *sourcePane = activeViewport();
    for (int pane = 0; pane < m_panes.size(); ++pane) {
        if (pane == m_activePane || !sourcePane)
            continue;
        applyPaneView(m_panes[pane], sourcePane);
    }
    for (ViewerWindow *other : s_instances) {
        if (other && other != this)
            other->receivePropagatedSettings(*this);
    }
    m_applyingPropagate = false;
}

void ViewerWindow::propagateSettings()
{
    int copied = std::max(0, paneCount() - 1);
    propagateLive();
    for (ViewerWindow *other : s_instances) {
        if (other && other != this)
            ++copied;
    }
    if (copied == 0)
        statusBar()->showMessage(QStringLiteral("Propagate is on for this viewer."), 4000);
    else
        statusBar()->showMessage(QStringLiteral("Propagated settings to %1 view(s)").arg(copied), 3000);
}

void ViewerWindow::receivePropagatedSettings(const ViewerWindow &source)
{
    const bool nested = m_applyingPropagate;
    m_applyingPropagate = true;
    if (m_propagateWl) {
        m_windowCenter = source.m_windowCenter;
        m_windowWidth = source.m_windowWidth;
    }
    m_clutMode = source.m_clutMode;
    m_slabMode = source.m_slabMode;
    m_slabThickness = source.m_slabThickness;
    m_toolMode = source.m_toolMode;
    setAnnotationLevel(source.m_annotationLevel);
    syncDisplayCombos();

    const ViewerViewport *sourcePane = source.m_panes.isEmpty() ? nullptr : source.m_panes[source.m_activePane];
    for (int pane = 0; pane < m_panes.size(); ++pane) {
        applyPaneView(m_panes[pane], sourcePane);
        m_panes[pane]->setToolMode(m_toolMode);
    }
    refreshAllPanes();
    m_applyingPropagate = nested;
}

void ViewerWindow::syncDisplayCombos()
{
    {
        const QSignalBlocker blocker(m_clutCombo);
        m_clutCombo->setCurrentIndex(static_cast<int>(m_clutMode));
    }
    {
        const QSignalBlocker blocker(m_slabCombo);
        int index = 0;
        if (m_slabMode == DicomImageReader::SlabMode::Mip)
            index = m_slabThickness <= 3 ? 1 : m_slabThickness <= 5 ? 2 : 3;
        else if (m_slabMode == DicomImageReader::SlabMode::MinIp)
            index = 4;
        else if (m_slabMode == DicomImageReader::SlabMode::Mean)
            index = 5;
        m_slabCombo->setCurrentIndex(index);
    }
}

void ViewerWindow::showFrame(int index)
{
    if (displayFrameCount() <= 0 || m_panes.isEmpty())
        return;
    setStackBase(index);
}

void ViewerWindow::adjustWindowLevel(int dx, int dy)
{
    const double referenceWidth = std::max(1.0, m_windowWidth);
    m_windowWidth = std::max(1.0, m_windowWidth + dx * referenceWidth * 0.012);
    m_windowCenter += -dy * referenceWidth * 0.006;
    refreshAllPanes();
    propagateLive();
}

void ViewerWindow::updateFusionFrame()
{
    for (int pane = 0; pane < paneCount(); ++pane)
        updateFusionForPane(pane);
}

// Where the pixels of a pane lie in the patient.
PlaneGrid ViewerWindow::paneGrid(int pane) const
{
    const int orientation = paneOrientation(pane);
    const int index = m_paneFrames.value(pane);
    if (orientation == 0)
        return PlaneGrid::ofFrame(m_reader, physicalIndex(index));
    const auto &volume = m_orientationVolume;
    const double inPlane = orientation == 1 ? volume.spacingX : volume.spacingY;
    const double slice = volume.spacingZ > 0.0 ? volume.spacingZ : inPlane;
    const int rows = std::max(1, int(std::lround(volume.depth * slice / std::max(0.01, inPlane))));
    return PlaneGrid::ofReformat(m_reader, volume, orientation, index, rows);
}

void ViewerWindow::updateFusionForPane(int pane)
{
    ViewerViewport *vp = m_panes.value(pane);
    if (!vp)
        return;
    if (m_fusionSeriesIndex < 0 || !m_fusionVolume.valid()) {
        vp->setFusionImage(QImage(), 0.0);
        return;
    }
    vp->setFusionImage(m_fusionVolume.renderOverlay(paneGrid(pane), m_fusionWindowCenter, m_fusionWindowWidth),
                       m_fusionOpacity);
}

void ViewerWindow::clearFusion()
{
    m_fusionSeriesIndex = -1;
    m_fusionVolume = PatientVolume();
    m_fusionUnregistered = false;
    for (ViewerViewport *pane : m_panes)
        pane->setFusionImage(QImage(), 0.0);
    if (m_fusionCombo) {
        const QSignalBlocker blocker(m_fusionCombo);
        m_fusionCombo->setCurrentIndex(0);
    }
    if (m_opacityCombo)
        m_opacityCombo->setEnabled(false);
}

void ViewerWindow::showFusionProgress(int done, int total)
{
    if (!m_fusionProgress) {
        m_fusionProgress = new QWidget(this);
        m_fusionProgress->setObjectName(QStringLiteral("fusionProgress"));
        m_fusionProgress->setFixedSize(280, 78);
        m_fusionProgress->setStyleSheet(QStringLiteral(
            "QWidget#fusionProgress { background: #ffffff; border: 1px solid #c5d0de; border-radius: 12px; }"
            "QLabel { color: #1a1a1a; font-size: 12px; font-weight: 600; }"
            "QProgressBar { background: #e7eef8; border: 0; border-radius: 6px; min-height: 12px; max-height: 12px; text-align: center; color: #1a1a1a; font-size: 10px; }"
            "QProgressBar::chunk { background: #2f66c4; border-radius: 6px; }"));
        auto *layout = new QVBoxLayout(m_fusionProgress);
        layout->setContentsMargins(16, 12, 16, 12);
        layout->setSpacing(8);
        m_fusionProgressLabel = new QLabel(QStringLiteral("Fusing series"), m_fusionProgress);
        m_fusionProgressLabel->setAlignment(Qt::AlignCenter);
        m_fusionProgressBar = new QProgressBar(m_fusionProgress);
        m_fusionProgressBar->setRange(0, 100);
        m_fusionProgressBar->setTextVisible(true);
        m_fusionProgressBar->setFormat(QStringLiteral("%p%"));
        layout->addWidget(m_fusionProgressLabel);
        layout->addWidget(m_fusionProgressBar);
    }
    const int safeTotal = std::max(1, total);
    m_fusionProgressBar->setValue(std::clamp(int(std::lround(100.0 * done / safeTotal)), 0, 100));
    m_fusionProgressLabel->setText(QStringLiteral("Fusing series  %1 / %2").arg(done).arg(safeTotal));
    m_fusionProgress->move((width() - m_fusionProgress->width()) / 2, (height() - m_fusionProgress->height()) / 2);
    m_fusionProgress->show();
    m_fusionProgress->raise();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
}

void ViewerWindow::hideFusionProgress()
{
    if (m_fusionProgress)
        m_fusionProgress->hide();
}

void ViewerWindow::releaseFusionDropdown()
{
    if (!m_fusionCombo)
        return;
    m_fusionCombo->hidePopup();
    m_fusionCombo->clearFocus();
}

bool ViewerWindow::loadFusionSeries(int seriesIndex)
{
    const auto refuse = [this](const QString &reason) {
        hideFusionProgress();
        m_fusionLoading = false;
        QMessageBox::warning(this, QStringLiteral("Unable to fuse series"), reason);
        return false;
    };
    if (m_fusionLoading)
        return false;
    m_fusionLoading = true;
    const int frames = std::max(1, int(m_relatedSeries[seriesIndex].filePaths.size()));
    showFusionProgress(0, frames);

    DicomImageReader reader;
    if (!reader.loadSeries(m_relatedSeries[seriesIndex].filePaths))
        return refuse(reader.errorString());
    if (!PlaneGrid::ofFrame(m_reader, 0).valid())
        return refuse(QStringLiteral("The open series has no position in the patient, so nothing can be placed on it."));
    QString error;
    PatientVolume volume = PatientVolume::fromReader(reader, &error, [this](int done, int total) {
        showFusionProgress(done, total);
    });
    if (!volume.valid())
        return refuse(error);
    const bool sameSpace = PatientVolume::sameSpace(m_reader.tagValueAt(0, 0x0020, 0x0052), volume.frameOfReference());
    hideFusionProgress();
    if (!sameSpace
        && QMessageBox::question(this, QStringLiteral("Series may not line up"),
                                 QStringLiteral("These two series were not scanned in the same position, so the overlay may be in the wrong place.\n\nShow it anyway?"),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
        m_fusionLoading = false;
        return false;
    }
    m_fusionVolume = std::move(volume);
    m_fusionUnregistered = !sameSpace;
    m_fusionSeriesIndex = seriesIndex;
    const bool pet = reader.modality().startsWith(QLatin1String("PT")) || reader.modality() == QLatin1String("NM");
    m_fusionSuvFactor = pet ? reader.suvBwFactor() : 0.0;
    if (pet) {
        m_fusionVolume.petWindow(reader, m_fusionWindowCenter, m_fusionWindowWidth);
    } else {
        m_fusionWindowCenter = reader.defaultWindowCenter();
        m_fusionWindowWidth = reader.defaultWindowWidth();
    }
    m_fusionLoading = false;
    return true;
}

void ViewerWindow::adjustFusionWindowLevel(int dx, int dy)
{
    if (m_fusionSeriesIndex < 0 || !m_fusionVolume.valid())
        return;
    const double referenceWidth = std::max(1.0, m_fusionWindowWidth);
    m_fusionWindowWidth = std::max(1.0, m_fusionWindowWidth + dx * referenceWidth * 0.012);
    m_fusionWindowCenter += -dy * referenceWidth * 0.006;
    updateFusionFrame();
}

void ViewerWindow::restoreViewerChrome()
{
    if (m_viewerToolbar)
        m_viewerToolbar->show();
    menuBar()->show();
    if (m_viewStack && m_viewerPage)
        m_viewStack->setCurrentWidget(m_viewerPage);
    updateWindowTitle();
}

void ViewerWindow::closeReconstructionWindow()
{
    for (const QPointer<QWidget> &window : m_reconstructions) {
        if (window) {
            window->hide();
        }
    }
    restoreViewerChrome();
}

void ViewerWindow::discardReconstructions()
{
    const QVector<QPointer<QWidget>> windows = m_reconstructions;
    m_reconstructions.clear();
    for (const QPointer<QWidget> &window : windows) {
        if (!window)
            continue;
        window->removeEventFilter(this);
        window->disconnect(this);
        if (m_viewStack)
            m_viewStack->removeWidget(window);
        window->setAttribute(Qt::WA_DeleteOnClose);
        window->close();
    }
    restoreViewerChrome();
}

bool ViewerWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Close) {
        for (const QPointer<QWidget> &window : m_reconstructions) {
            if (window && window == watched) {
                event->ignore();
                window->hide();
                restoreViewerChrome();
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void ViewerWindow::showReconstructionWindow(QWidget *window)
{
    if (!window || !m_viewStack)
        return;
    if (!m_reconstructions.contains(window)) {
        for (const QPointer<QWidget> &existing : m_reconstructions) {
            if (existing)
                existing->hide();
        }
        window->hide();
        window->setParent(m_viewStack);
        window->setWindowFlags(Qt::Widget);
        window->setAttribute(Qt::WA_DeleteOnClose, false);
        window->setAutoFillBackground(true);
        window->installEventFilter(this);
        m_reconstructions << window;
        connect(window, &QObject::destroyed, this, [this, window]() {
            m_reconstructions.removeAll(window);
            if (m_reconstructions.isEmpty())
                restoreViewerChrome();
        });
        m_viewStack->addWidget(window);
    } else {
        for (const QPointer<QWidget> &existing : m_reconstructions) {
            if (existing && existing != window)
                existing->hide();
        }
    }
    if (m_viewerToolbar)
        m_viewerToolbar->hide();
    menuBar()->show();
    if (auto *reconstruction = qobject_cast<QMainWindow *>(window))
        reconstruction->menuBar()->hide();
    if (m_navigatorDock)
        m_navigatorDock->hide();
    if (m_metadataDock)
        m_metadataDock->hide();
    m_viewStack->setCurrentWidget(window);
    window->setGeometry(m_viewStack->contentsRect());
    window->show();
    window->raise();
    setWindowTitle(window->windowTitle());
    raise();
    activateWindow();
}

void ViewerWindow::openMpr(int mode)
{
    const auto mprMode = static_cast<MprWindow::Mode>(mode);
    for (const QPointer<QWidget> &candidate : m_reconstructions) {
        auto *existing = qobject_cast<MprWindow *>(candidate.data());
        if (existing && existing->mode() == mprMode && existing->record().seriesKey == m_record.seriesKey) {
            showReconstructionWindow(existing);
            return;
        }
    }
    showReconstructionWindow(new MprWindow(m_record, this, mprMode));
}

VolumeRenderWindow *ViewerWindow::openVolumeRenderingWindow() const
{
    for (const QPointer<QWidget> &candidate : m_reconstructions) {
        if (auto *volume = qobject_cast<VolumeRenderWindow *>(candidate.data()))
            return volume;
    }
    return nullptr;
}

void ViewerWindow::saveCurvedPathFile()
{
    // The path on screen first, else any MPR of this series that has one.
    MprWindow *source = m_viewStack ? qobject_cast<MprWindow *>(m_viewStack->currentWidget()) : nullptr;
    if (!source || !source->hasCurvedPath()) {
        for (const QPointer<QWidget> &candidate : m_reconstructions) {
            auto *mpr = qobject_cast<MprWindow *>(candidate.data());
            if (mpr && mpr->hasCurvedPath())
                source = mpr;
        }
    }
    if (!source || !source->hasCurvedPath()) {
        QMessageBox::information(this, QStringLiteral("3D Curved Path"), QStringLiteral("Draw a path in 3D Curved-MPR first."));
        return;
    }
    QString file = QFileDialog::getSaveFileName(this, QStringLiteral("Save Curved Path"),
        QStringLiteral("curved-path.json"), QStringLiteral("Curved path (*.json)"));
    if (file.isEmpty())
        return;
    if (!file.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive))
        file += QStringLiteral(".json");
    if (!source->saveCurvedPath(file))
        QMessageBox::warning(this, QStringLiteral("3D Curved Path"), QStringLiteral("Could not write %1").arg(file));
}

void ViewerWindow::loadCurvedPathFile()
{
    const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Load Curved Path"), QString(),
        QStringLiteral("Curved path (*.json)"));
    if (file.isEmpty())
        return;
    openMpr(int(MprWindow::Mode::Curved));
    auto *mpr = m_viewStack ? qobject_cast<MprWindow *>(m_viewStack->currentWidget()) : nullptr;
    if (!mpr || !mpr->loadCurvedPath(file))
        QMessageBox::warning(this, QStringLiteral("3D Curved Path"), QStringLiteral("Could not load a curved path from %1").arg(file));
}

void ViewerWindow::openVolumeRendering(int presetIndex)
{
    for (const QPointer<QWidget> &candidate : m_reconstructions) {
        auto *existing = qobject_cast<VolumeRenderWindow *>(candidate.data());
        if (existing) {
            if (presetIndex >= 0)
                existing->setPresetIndex(presetIndex);
            showReconstructionWindow(existing);
            return;
        }
    }
    auto *window = new VolumeRenderWindow(m_record, this);
    if (presetIndex >= 0)
        window->setPresetIndex(presetIndex);
    showReconstructionWindow(window);
}

void ViewerWindow::openSurfaceRendering()
{
    for (const QPointer<QWidget> &candidate : m_reconstructions) {
        if (qobject_cast<SurfaceRenderWindow *>(candidate.data())) {
            showReconstructionWindow(candidate);
            return;
        }
    }
    showReconstructionWindow(new SurfaceRenderWindow(m_record, this));
}

void ViewerWindow::openEndoscopy()
{
    for (const QPointer<QWidget> &candidate : m_reconstructions) {
        if (qobject_cast<EndoscopyWindow *>(candidate.data())) {
            showReconstructionWindow(candidate);
            return;
        }
    }
    showReconstructionWindow(new EndoscopyWindow(m_record, this));
}

int ViewerWindow::paneOrientation(int pane) const
{
    if (pane < 0 || pane >= m_paneOrientations.size())
        return 0;
    return std::clamp(m_paneOrientations[pane], 0, 2);
}

int ViewerWindow::frameCountForOrientation(int orientation) const
{
    if (orientation == 1 && m_orientationVolume.valid())
        return m_orientationVolume.height;
    if (orientation == 2 && m_orientationVolume.valid())
        return m_orientationVolume.width;
    return m_reader.frameCount();
}

int ViewerWindow::frameCountForPane(int pane) const
{
    return frameCountForOrientation(paneOrientation(pane));
}

bool ViewerWindow::panesShareOrientation() const
{
    if (m_paneOrientations.size() <= 1)
        return true;
    const int first = paneOrientation(0);
    for (int pane = 1; pane < m_paneOrientations.size(); ++pane) {
        if (paneOrientation(pane) != first)
            return false;
    }
    return true;
}

void ViewerWindow::applyPaneOrientationGeometry(int pane)
{
    if (pane < 0 || pane >= m_panes.size())
        return;
    ViewerViewport *vp = m_panes[pane];
    const int orientation = paneOrientation(pane);
    vp->setSliceCount(frameCountForPane(pane));
    // Coronal columns run toward the patient's left, sagittal columns toward the
    // back; both put the head at the top.
    vp->setEdgeLetters(orientation == 2 ? QStringLiteral("P") : QStringLiteral("L"),
                       orientation == 0 ? QStringLiteral("P") : QStringLiteral("I"));
    if (orientation == 1 && m_orientationVolume.valid()) {
        vp->setPixelSpacing(m_orientationVolume.spacingX, m_orientationVolume.spacingX);
        vp->setSliceSpacing(m_orientationVolume.spacingY > 0.0 ? m_orientationVolume.spacingY : 1.0);
    } else if (orientation == 2 && m_orientationVolume.valid()) {
        vp->setPixelSpacing(m_orientationVolume.spacingY, m_orientationVolume.spacingY);
        vp->setSliceSpacing(m_orientationVolume.spacingX > 0.0 ? m_orientationVolume.spacingX : 1.0);
    } else {
        vp->setPixelSpacing(m_record.rowSpacing, m_record.columnSpacing);
        vp->setSliceSpacing(sliceSpacingMm());
    }
}

int ViewerWindow::displayFrameCount() const
{
    return frameCountForPane(m_activePane);
}

bool ViewerWindow::ensureOrientationVolume()
{
    if (m_orientationVolume.valid())
        return true;
    if (m_reader.frameCount() < 2)
        return false;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    m_orientationVolume = m_reader.buildVolume(m_record.rowSpacing, m_record.columnSpacing);
    QApplication::restoreOverrideCursor();
    return m_orientationVolume.valid();
}

QImage ViewerWindow::orientedFrame(int orientation, int index) const
{
    if (!m_orientationVolume.valid() || (orientation != 1 && orientation != 2))
        return {};
    const auto &volume = m_orientationVolume;
    const int width = orientation == 1 ? volume.width : volume.height;
    const int height = volume.depth;
    if (index < 0 || (orientation == 1 && index >= volume.height) || (orientation == 2 && index >= volume.width))
        return {};
    const double inPlane = orientation == 1 ? volume.spacingX : volume.spacingY;
    const double slice = volume.spacingZ > 0.0 ? volume.spacingZ : inPlane;
    const int outHeight = std::max(1, int(std::lround(height * slice / std::max(0.01, inPlane))));
    QImage image(width, outHeight, QImage::Format_Grayscale8);
    const double low = m_windowCenter - m_windowWidth / 2.0;
    const double span = std::max(1.0, m_windowWidth);
    const size_t slicePixels = static_cast<size_t>(volume.width) * volume.height;

    // Thick slab covers the same millimetres as on the axial stack, measured
    // across this plane.
    const bool slab = m_slabMode != DicomImageReader::SlabMode::None && m_slabThickness > 1;
    const int planes = orientation == 1 ? volume.height : volume.width;
    const double across = std::max(0.01, orientation == 1 ? volume.spacingY : volume.spacingX);
    const int half = slab ? int(std::lround(m_slabThickness * slice / across / 2.0)) : 0;
    const int first = std::max(0, index - half);
    const int last = std::min(planes - 1, index + half);

    std::vector<float> row(width), acc(width);
    auto readPlane = [&](int plane, int z0, int z1, float t) {
        const int16_t *lower = volume.voxels.data() + static_cast<size_t>(z0) * slicePixels;
        const int16_t *upper = volume.voxels.data() + static_cast<size_t>(z1) * slicePixels;
        const size_t start = orientation == 1 ? static_cast<size_t>(plane) * volume.width : static_cast<size_t>(plane);
        const size_t step = orientation == 1 ? 1 : volume.width;
        for (int x = 0; x < width; ++x) {
            const size_t i = start + x * step;
            row[x] = lower[i] + (upper[i] - lower[i]) * t;
        }
    };
    for (int y = 0; y < outHeight; ++y) {
        // Blend the two nearest slices; repeating the nearest one looks stair-stepped.
        const double zf = std::clamp((height - 1) - double(y) * (height - 1) / std::max(1, outHeight - 1),
                                     0.0, double(height - 1));
        const int z0 = int(zf);
        const int z1 = std::min(height - 1, z0 + 1);
        const float t = float(zf - z0);
        readPlane(first, z0, z1, t);
        acc = row;
        for (int plane = first + 1; plane <= last; ++plane) {
            readPlane(plane, z0, z1, t);
            for (int x = 0; x < width; ++x) {
                if (m_slabMode == DicomImageReader::SlabMode::Mip)
                    acc[x] = std::max(acc[x], row[x]);
                else if (m_slabMode == DicomImageReader::SlabMode::MinIp)
                    acc[x] = std::min(acc[x], row[x]);
                else
                    acc[x] += row[x];
            }
        }
        const float scale = m_slabMode == DicomImageReader::SlabMode::Mean && slab ? 1.0f / (last - first + 1) : 1.0f;
        auto *line = image.scanLine(y);
        for (int x = 0; x < width; ++x)
            line[x] = static_cast<uchar>(std::clamp(int(std::lround((acc[x] * scale - low) / span * 255.0)), 0, 255));
    }
    return DicomImageReader::colorize(image, m_clutMode);
}

bool ViewerWindow::orientedPixel(int orientation, int index, int x, int y, double &value) const
{
    if (orientation == 0)
        return m_reader.pixelValueAt(index, x, y, value);
    if (!m_orientationVolume.valid() || (orientation != 1 && orientation != 2))
        return false;
    const auto &volume = m_orientationVolume;
    const double inPlane = orientation == 1 ? volume.spacingX : volume.spacingY;
    const double slice = volume.spacingZ > 0.0 ? volume.spacingZ : inPlane;
    const int outHeight = std::max(1, int(std::lround(volume.depth * slice / std::max(0.01, inPlane))));
    const int z = std::clamp(volume.depth - 1 - int(std::lround(double(y) * (volume.depth - 1) / std::max(1, outHeight - 1))), 0, volume.depth - 1);
    const int vx = orientation == 1 ? x : index;
    const int vy = orientation == 1 ? index : x;
    if (y < 0 || y >= outHeight || vx < 0 || vy < 0 || vx >= volume.width || vy >= volume.height)
        return false;
    value = volume.voxels[static_cast<size_t>(z) * volume.width * volume.height + static_cast<size_t>(vy) * volume.width + vx];
    return true;
}

void ViewerWindow::setViewerOrientation(int orientation)
{
    setPaneOrientation(m_activePane, orientation);
}

void ViewerWindow::setPaneOrientation(int pane, int orientation)
{
    if (m_panes.isEmpty())
        return;
    pane = std::clamp(pane, 0, int(m_panes.size()) - 1);
    orientation = std::clamp(orientation, 0, 2);
    if (orientation != 0 && !ensureOrientationVolume()) {
        QMessageBox::information(this, QStringLiteral("Data Error"), QStringLiteral("This tool works only with 3D data series."));
        for (int i = 0; i < 3; ++i) {
            if (m_orientButtons[i])
                m_orientButtons[i]->setChecked(i == paneOrientation(m_activePane));
        }
        return;
    }
    if (m_paneOrientations.size() != m_panes.size())
        m_paneOrientations.resize(m_panes.size());
    const int previous = paneOrientation(pane);
    m_paneOrientations[pane] = orientation;
    if (previous != orientation) {
        if (orientation == 0) {
            QVector<RoiStore::RoiEntry> rois;
            QVector<RoiStore::Measurement> measurements;
            if (!m_roiPath.isEmpty())
                RoiStore::load(m_roiPath, rois, measurements);
            m_panes[pane]->replaceAnnotations(rois, measurements);
        } else {
            m_panes[pane]->replaceAnnotations({}, {});
        }
    }
    if (pane == m_activePane) {
        m_viewerOrientation = orientation;
        for (int i = 0; i < 3; ++i) {
            if (m_orientButtons[i])
                m_orientButtons[i]->setChecked(i == orientation);
        }
    }
    applyPaneOrientationGeometry(pane);
    const int count = frameCountForPane(pane);
    if (previous != orientation)
        m_paneFrames[pane] = std::max(0, count / 2);
    else
        m_paneFrames[pane] = std::clamp(m_paneFrames.value(pane, 0), 0, std::max(0, count - 1));
    if (panesShareOrientation()) {
        setStackBase(std::max(0, m_paneFrames[pane] - pane));
        return;
    }
    if (pane == m_activePane)
        m_currentFrame = m_paneFrames[pane];
    {
        const QSignalBlocker blocker(m_sliceSlider);
        m_sliceSlider->setMaximum(std::max(0, displayFrameCount() - 1));
        m_sliceSlider->setValue(panesShareOrientation() ? m_paneFrames.value(0, 0) : m_paneFrames.value(m_activePane, 0));
    }
    refreshAllPanes();
}

void ViewerWindow::toggleFusion()
{
    if (m_fusionSeriesIndex >= 0) {
        clearFusion();
        if (m_opacityCombo)
            m_opacityCombo->setEnabled(false);
        updateOverlay();
        return;
    }
    for (ViewerWindow *viewer : s_instances) {
        if (viewer && viewer != this && viewer->m_fusionSeriesIndex >= 0) {
            viewer->toggleFusion();
            return;
        }
    }

    ViewerWindow *ctViewer = nullptr;
    ViewerWindow *petViewer = nullptr;
    for (ViewerWindow *viewer : s_instances) {
        if (!viewer)
            continue;
        const QString modality = viewer->record().modality;
        if (modality == QLatin1String("CT") && !ctViewer)
            ctViewer = viewer;
        if ((modality == QLatin1String("PT") || modality == QLatin1String("NM")) && !petViewer)
            petViewer = viewer;
    }

    const bool sameStudy = ctViewer && petViewer && ctViewer != petViewer
        && !ctViewer->record().studyInstanceUid.isEmpty()
        && ctViewer->record().studyInstanceUid == petViewer->record().studyInstanceUid;
    // One window is enough when it shows the CT and the study has a PET.
    int seriesIndex = -1;
    if (!sameStudy && m_record.modality == QLatin1String("CT")) {
        ctViewer = this;
        petViewer = nullptr;
        for (int i = 0; i < m_relatedSeries.size() && seriesIndex < 0; ++i) {
            const StudyRecord &other = m_relatedSeries[i];
            if ((other.modality == QLatin1String("PT") || other.modality == QLatin1String("NM"))
                && other.studyInstanceUid == m_record.studyInstanceUid)
                seriesIndex = i;
        }
    }
    if (!sameStudy && seriesIndex < 0) {
        QMessageBox::critical(this, QStringLiteral("PET-CT Fusion"),
                              QStringLiteral("This function requires two parallel series: a PT/NM series and a CT series in the same study."));
        return;
    }

    for (int i = 0; petViewer && i < ctViewer->m_relatedSeries.size(); ++i) {
        if (ctViewer->m_relatedSeries[i].seriesKey == petViewer->record().seriesKey) {
            seriesIndex = i;
            break;
        }
    }
    if (seriesIndex < 0) {
        ctViewer->m_relatedSeries << petViewer->record();
        seriesIndex = ctViewer->m_relatedSeries.size() - 1;
    }
    if (!ctViewer->loadFusionSeries(seriesIndex))
        return;
    if (ctViewer->m_fusionCombo) {
        const QSignalBlocker blocker(ctViewer->m_fusionCombo);
        for (int i = 1; i < ctViewer->m_fusionCombo->count(); ++i) {
            if (ctViewer->m_fusionCombo->itemData(i).toInt() == seriesIndex) {
                ctViewer->m_fusionCombo->setCurrentIndex(i);
                break;
            }
        }
    }
    ctViewer->m_fusionOpacity = 0.5;
    if (ctViewer->m_opacityCombo) {
        const QSignalBlocker blocker(ctViewer->m_opacityCombo);
        ctViewer->m_opacityCombo->setCurrentIndex(2);
        ctViewer->m_opacityCombo->setEnabled(true);
    }
    if (petViewer && petViewer->m_clutCombo && petViewer->m_clutCombo->currentIndex() == 0)
        petViewer->m_clutCombo->setCurrentIndex(2);
    ctViewer->showFusionProgress(1, 1);
    ctViewer->updateFusionFrame();
    ctViewer->updateOverlay();
    ctViewer->hideFusionProgress();
    ctViewer->releaseFusionDropdown();
    ctViewer->raise();
    ctViewer->activateWindow();
}

void ViewerWindow::stepSlice(int delta)
{
    if (displayFrameCount() <= 0)
        return;
    if (m_keyImagesOnly && !m_keyFrames.isEmpty() && delta != 0) {
        const int count = displayFrameCount();
        int logical = m_currentFrame;
        const int step = delta > 0 ? 1 : -1;
        for (int n = 0; n < count; ++n) {
            logical += step;
            if (logical < 0 || logical >= count)
                return;
            if (m_keyFrames.contains(physicalIndex(logical))) {
                setStackBase(logical);
                return;
            }
        }
        return;
    }
    paneStepSlice(m_activePane, delta);
}

void ViewerWindow::toggleCine(bool enabled)
{
    if (enabled)
        m_cineTimer.start(std::max(16, 1000 / std::max(1, m_cineFramesPerSecond)));
    else
        m_cineTimer.stop();
    if (m_playAction) {
        m_playAction->setChecked(enabled);
        m_playAction->setIcon(QIcon(enabled ? QStringLiteral(":/icons/Pause.png") : QStringLiteral(":/icons/Play.png")));
    }
}

void ViewerWindow::playCine()
{
    toggleCine(true);
}

void ViewerWindow::exportMovie()
{
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Movie Export"),
                                                      QStringLiteral("%1.avi").arg(m_record.displaySeries()),
                                                      QStringLiteral("AVI movie (*.avi)"));
    if (path.isEmpty())
        return;
    BatchExporter exporter;
    const QString error = exporter.exportMovie(m_record, path, m_cineFramesPerSecond);
    if (!error.isEmpty())
        QMessageBox::warning(this, QStringLiteral("Movie Export"), error);
    else
        statusBar()->showMessage(QStringLiteral("Movie exported to %1").arg(path), 6000);
}

void ViewerWindow::applyToolMode(ImageViewport::ToolMode mode)
{
    if (mode == ImageViewport::ToolMode::Cobb)
        setDisplayCobb(true);
    if (m_editRightTool)
        m_rightToolMode = mode;
    else
        m_toolMode = mode;
    for (ViewerViewport *pane : m_panes) {
        pane->setToolMode(m_toolMode);
        pane->setRightToolMode(m_rightToolMode);
    }
    propagateLive();
    const ImageViewport::ToolMode shown = m_editRightTool ? m_rightToolMode : m_toolMode;
    for (int i = 0; i < 6; ++i) {
        if (m_mouseToolButtons[i])
            m_mouseToolButtons[i]->setChecked(m_mouseToolModes[i] == shown);
    }
    if (m_cobbAction) {
        const QSignalBlocker blocker(m_cobbAction);
        m_cobbAction->setChecked(shown == ImageViewport::ToolMode::Cobb);
    }
}

void ViewerWindow::broadcastSliceSync()
{
    if (!s_syncEnabled || m_applyingSync)
        return;
    m_syncEnabled = true;
    const int sourceFrame = m_paneFrames.value(m_activePane, m_currentFrame);
    const double location = syncLocationAt(sourceFrame);
    for (ViewerWindow *other : s_instances) {
        if (!other || other == this)
            continue;
        const bool sameStudy = !m_record.studyInstanceUid.isEmpty()
            && other->m_record.studyInstanceUid == m_record.studyInstanceUid;
        const bool sameSeries = !m_record.seriesKey.isEmpty()
            && other->m_record.seriesKey == m_record.seriesKey;
        if (m_syncSameStudy && !sameStudy && !sameSeries)
            continue;
        int target = other->nearestLogicalSlice(location, sourceFrame);
        if (m_syncMode == 1)
            target = std::clamp(sourceFrame, 0, std::max(0, other->displayFrameCount() - 1));
        else if (m_syncMode == 2)
            target = sourceFrame - m_currentFrame + other->m_currentFrame;
        else if (m_syncMode == 4 && displayFrameCount() > 1 && other->displayFrameCount() > 1)
            target = qRound(double(sourceFrame) * (other->displayFrameCount() - 1) / (displayFrameCount() - 1));
        other->applySyncedSlice(target);
    }
}

void ViewerWindow::applySyncedSlice(int logicalIndex)
{
    if (displayFrameCount() <= 0)
        return;
    m_applyingSync = true;
    const int mapped = std::clamp(logicalIndex, 0, displayFrameCount() - 1);
    setPaneFrame(m_activePane, mapped);
    m_applyingSync = false;
}

void ViewerWindow::exportCurrentFrame()
{
    const QImage image = m_viewport ? m_viewport->currentImage() : QImage();
    if (image.isNull()) {
        QMessageBox::information(this, QStringLiteral("Nothing to export"), QStringLiteral("There is no decodable frame to export."));
        return;
    }

    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export current frame"),
                                                      QStringLiteral("radiova-frame.png"),
                                                      QStringLiteral("PNG image (*.png);;JPEG image (*.jpg)"));
    if (path.isEmpty())
        return;
    if (!image.save(path))
        QMessageBox::warning(this, QStringLiteral("Export failed"), QStringLiteral("Radiova could not write the image file."));
}

void ViewerWindow::resetView()
{
    m_windowCenter = m_reader.defaultWindowCenter();
    m_windowWidth = m_reader.defaultWindowWidth();
    if (m_viewport)
        m_viewport->resetView();
    refreshAllPanes();
    propagateLive();
}

void ViewerWindow::updateWindowTitle()
{
    const QString seriesId = m_record.seriesNumber;
    QString title = m_record.displaySeries();
    if (!seriesId.isEmpty())
        title = QStringLiteral("%1 - %2").arg(seriesId, m_record.displaySeries());
    if (m_annotationLevel == 0 && !m_record.displayPatient().isEmpty())
        title = m_record.displayPatient() + QStringLiteral(" — ") + title;
    setWindowTitle(title);
}

void ViewerWindow::updateOverlay()
{
    if (m_reader.frameCount() <= 0) {
        for (ViewerViewport *pane : m_panes)
            pane->setOverlayLines({});
        return;
    }

    const QDate birth = QDate::fromString(m_record.patientBirthDate, QStringLiteral("yyyyMMdd"));
    const QDate acquired = QDate::fromString(m_record.studyDate, QStringLiteral("yyyyMMdd"));
    const QString currentAge = horosAgeAt(birth, QDate::currentDate());
    const QString acquisitionAge = horosAgeAt(birth, acquired);
    QString patientDetail = m_record.patientId;
    if (!currentAge.isEmpty() || !acquisitionAge.isEmpty()) {
        if (!patientDetail.isEmpty())
            patientDetail += QLatin1Char(' ');
        patientDetail += QStringLiteral("( %1 , %2 )")
                             .arg(currentAge.isEmpty() ? QStringLiteral("-") : currentAge,
                                  acquisitionAge.isEmpty() ? QStringLiteral("-") : acquisitionAge);
    }

    for (int pane = 0; pane < paneCount(); ++pane) {
        ViewerViewport *vp = m_panes[pane];
        const int orientation = paneOrientation(pane);
        const int count = frameCountForPane(pane);
        const int logical = m_paneFrames.value(pane, 0);
        const int physical = orientation == 0 ? physicalIndex(logical) : 0;
        if (pane == m_activePane && m_keyImageAction)
            m_keyImageAction->setChecked(orientation == 0 && m_keyFrames.contains(physical));

        QString slabText;
        if (m_slabMode == DicomImageReader::SlabMode::Mip)
            slabText = QStringLiteral("  MIP %1").arg(m_slabThickness);
        else if (m_slabMode == DicomImageReader::SlabMode::MinIp)
            slabText = QStringLiteral("  MinIP %1").arg(m_slabThickness);
        else if (m_slabMode == DicomImageReader::SlabMode::Mean)
            slabText = QStringLiteral("  Mean %1").arg(m_slabThickness);

        ImageViewport::CornerOverlay overlay;
        overlay.enabled = true;
        overlay.showPatientName = m_annotationLevel == 0;
        QSize imageSize = m_reader.imageSize();
        if ((orientation == 1 || orientation == 2) && m_orientationVolume.valid()) {
            const double inPlane = orientation == 1 ? m_orientationVolume.spacingX : m_orientationVolume.spacingY;
            const double slice = m_orientationVolume.spacingZ > 0.0 ? m_orientationVolume.spacingZ : inPlane;
            const int outHeight = std::max(1, int(std::lround(m_orientationVolume.depth * slice / std::max(0.01, inPlane))));
            imageSize = QSize(orientation == 1 ? m_orientationVolume.width : m_orientationVolume.height, outHeight);
        }
        overlay.imageSize = QStringLiteral("%1 x %2").arg(imageSize.width()).arg(imageSize.height());
        overlay.studyToday = acquired == QDate::currentDate();
        overlay.windowLevel = QStringLiteral("WL: %1 WW: %2%3")
                                  .arg(QString::number(m_windowCenter, 'f', 0),
                                       QString::number(m_windowWidth, 'f', 0),
                                       slabText);
        overlay.patientName = m_record.displayPatient();
        overlay.patientDetail = patientDetail;
        overlay.studyDescription = m_record.studyDescription;
        overlay.seriesDescription = m_record.displaySeries();
        overlay.seriesId = m_record.seriesNumber;
        QString stackText;
        if (orientation == 0 && count > 2) {
            double first[3] = {}, second[3] = {}, last[3] = {};
            if (m_reader.framePositionAt(physicalIndex(0), first)
                && m_reader.framePositionAt(physicalIndex(std::min(2, count - 1)), second)
                && m_reader.framePositionAt(physicalIndex(count - 1), last)) {
                const double dx = last[0] - first[0];
                const double dy = last[1] - first[1];
                const double dz = last[2] - first[2];
                if (std::hypot(dx, std::hypot(dy, dz)) > 1e-3) {
                    const QChar start = horosAxisLetter(dx, dy, dz);
                    const QChar end = horosAxisLetter(-dx, -dy, -dz);
                    const double pos = count > 0 ? double(logical) / double(count) : 0.0;
                    if (pos < 0.4)
                        stackText = QStringLiteral(" %1 (%2 -> %3)").arg(start, start, end);
                    else if (pos > 0.6)
                        stackText = QStringLiteral(" %1 (%2 -> %3)").arg(end, start, end);
                    else
                        stackText = QStringLiteral(" (%1 -> %2)").arg(start, end);
                }
            }
        }
        overlay.imagePosition = QStringLiteral("%1 : %2 / %3%4")
                                    .arg(m_record.seriesNumber.isEmpty() ? QStringLiteral("-") : m_record.seriesNumber)
                                    .arg(logical + 1)
                                    .arg(count)
                                    .arg(stackText);
        overlay.compression = compressionName(m_reader.tagValueAt(physical, 0x0002, 0x0010));

        overlay.plane = QStringLiteral("Axial");
        if (orientation == 1)
            overlay.plane = QStringLiteral("Coronal");
        else if (orientation == 2)
            overlay.plane = QStringLiteral("Sagittal");
        else {
            double row[3] = {1.0, 0.0, 0.0};
            double column[3] = {0.0, 1.0, 0.0};
            if (m_reader.frameOrientationAt(physical, row, column)) {
                const double nx = row[1] * column[2] - row[2] * column[1];
                const double ny = row[2] * column[0] - row[0] * column[2];
                const double nz = row[0] * column[1] - row[1] * column[0];
                const double ax = std::abs(nx);
                const double ay = std::abs(ny);
                const double az = std::abs(nz);
                if (ay >= ax && ay >= az)
                    overlay.plane = QStringLiteral("Coronal");
                else if (ax >= ay && ax >= az)
                    overlay.plane = QStringLiteral("Sagittal");
            }
        }

        bool thicknessOk = false;
        bool locationOk = false;
        const double thickness = orientation == 0 ? m_reader.tagValueAt(physical, 0x0018, 0x0050).toDouble(&thicknessOk) : 0.0;
        const double location = orientation == 0 ? m_reader.sliceLocationAt(physical) : 0.0;
        locationOk = orientation == 0 && std::isfinite(location);
        if (orientation == 0 && thicknessOk && thickness != 0.0 && locationOk && location != 0.0) {
            if (thickness < 1.0) {
                overlay.thickness = QStringLiteral("%1 mm (%2 µm)")
                                        .arg(location, 0, 'f', 2)
                                        .arg(thickness * 1000.0, 0, 'f', 0);
            } else {
                overlay.thickness = QStringLiteral("%1 mm (%2 mm)")
                                        .arg(location, 0, 'f', 2)
                                        .arg(thickness, 0, 'f', 0);
            }
        }

        const QString echoTime = m_reader.tagValueAt(physical, 0x0018, 0x0081);
        const QString repetitionTime = m_reader.tagValueAt(physical, 0x0018, 0x0080);
        if (!echoTime.isEmpty() || !repetitionTime.isEmpty()) {
            overlay.lowerRight << QStringLiteral("TE: %1 TR: %2")
                                      .arg(echoTime.isEmpty() ? QStringLiteral("-") : echoTime,
                                           repetitionTime.isEmpty() ? QStringLiteral("-") : repetitionTime);
        }
        const QString fieldStrength = m_reader.tagValueAt(physical, 0x0018, 0x0087);
        if (!fieldStrength.isEmpty())
            overlay.lowerRight << QStringLiteral("FS: %1").arg(fieldStrength);

        QString acquiredDate = m_reader.tagValueAt(physical, 0x0008, 0x0022);
        QString acquiredTime = m_reader.tagValueAt(physical, 0x0008, 0x0032);
        if (acquiredDate.isEmpty()) {
            acquiredDate = m_record.seriesDate.isEmpty() ? m_record.studyDate : m_record.seriesDate;
            acquiredTime = m_record.seriesTime.isEmpty() ? m_record.studyTime : m_record.seriesTime;
        }
        const QString acquiredText = dicomDateTimeText(acquiredDate, acquiredTime);
        if (!acquiredText.isEmpty())
            overlay.lowerRight << acquiredText;

        QString institution = m_record.institutionName.trimmed();
        if (institution.isEmpty())
            institution = m_reader.tagValueAt(physical, 0x0008, 0x0080).trimmed();
        QString uhid = m_record.patientId.trimmed();
        if (uhid.isEmpty())
            uhid = m_reader.tagValueAt(physical, 0x0010, 0x0020).trimmed();
        QString accession = m_record.accessionNumber.trimmed();
        if (accession.isEmpty())
            accession = m_reader.tagValueAt(physical, 0x0008, 0x0050).trimmed();
        if (m_reader.subtractionActive())
            overlay.lowerRight << QStringLiteral("Subtraction: mask %1").arg(m_reader.subtractionMaskFrame() + 1);
        if (m_suvEnabled && m_reader.suvBwFactor() > 0.0)
            overlay.lowerRight << QStringLiteral("SUV bw · %1").arg(m_reader.rescaleUnits());
        if (!m_changedBy.isEmpty())
            overlay.lowerRight << QStringLiteral("CHANGED BY PLUGIN: %1").arg(m_changedBy);
        if (m_fusionSeriesIndex >= 0 && m_fusionVolume.valid()) {
            const double unit = m_fusionSuvFactor > 0.0 ? m_fusionSuvFactor : 1.0;
            const int digits = m_fusionSuvFactor > 0.0 ? 2 : 0;
            overlay.lowerRight << QStringLiteral("Fusion: %1 · %2%  WL: %3  WW: %4%5")
                                      .arg(m_relatedSeries[m_fusionSeriesIndex].displaySeries())
                                      .arg(qRound(m_fusionOpacity * 100.0))
                                      .arg(QString::number(m_fusionWindowCenter * unit, 'f', digits),
                                           QString::number(m_fusionWindowWidth * unit, 'f', digits),
                                           m_fusionSuvFactor > 0.0 ? QStringLiteral(" SUV") : QString());
            if (m_fusionUnregistered)
                overlay.lowerRight << QStringLiteral("FUSION NOT ALIGNED");
        }
        if (orientation == 0 && m_keyFrames.contains(physical))
            overlay.lowerRight << QStringLiteral("KEY IMAGE");

        overlay.lowerRight << (institution.isEmpty() ? QStringLiteral("Institution: -") : institution);
        overlay.lowerRight << QStringLiteral("UHID: %1").arg(uhid.isEmpty() ? QStringLiteral("-") : uhid);
        overlay.lowerRight << QStringLiteral("Accession: %1").arg(accession.isEmpty() ? QStringLiteral("-") : accession);

        double origin[3] = {0.0, 0.0, 0.0};
        double rowDirection[3] = {1.0, 0.0, 0.0};
        double columnDirection[3] = {0.0, 1.0, 0.0};
        const bool geometry = orientation == 0
            && m_reader.framePositionAt(physical, origin)
            && m_reader.frameOrientationAt(physical, rowDirection, columnDirection);
        vp->setPatientGeometry(geometry, origin, rowDirection, columnDirection);
        vp->setCornerOverlay(overlay);
    }
}

void ViewerWindow::updateMetadataPanel()
{
    if (!m_metadataDock->isVisible() || m_reader.frameCount() <= 0)
        return;
    const int physical = physicalIndex(m_currentFrame);
    struct Row { const char *label; unsigned short g; unsigned short e; };
    static const Row rows[] = {
        {"Patient Name", 0x0010, 0x0010}, {"Patient ID", 0x0010, 0x0020},
        {"Birth Date", 0x0010, 0x0030}, {"Sex", 0x0010, 0x0040}, {"Weight (kg)", 0x0010, 0x1030},
        {"Study Date", 0x0008, 0x0020}, {"Study Description", 0x0008, 0x1030},
        {"Accession Number", 0x0008, 0x0050}, {"Modality", 0x0008, 0x0060},
        {"Series Description", 0x0008, 0x103e}, {"Series Number", 0x0020, 0x0011},
        {"Instance Number", 0x0020, 0x0013}, {"Slice Location", 0x0020, 0x1041},
        {"Rows", 0x0028, 0x0010}, {"Columns", 0x0028, 0x0011},
        {"Pixel Spacing", 0x0028, 0x0030}, {"Slice Thickness", 0x0018, 0x0050},
        {"Spacing Between Slices", 0x0018, 0x0088},
        {"Image Position", 0x0020, 0x0032}, {"Image Orientation", 0x0020, 0x0037},
        {"KVP", 0x0018, 0x0060}, {"Exposure Time", 0x0018, 0x1150},
        {"Window Center", 0x0028, 0x1050}, {"Window Width", 0x0028, 0x1051},
        {"Rescale Slope", 0x0028, 0x1053}, {"Rescale Intercept", 0x0028, 0x1052},
        {"Rescale Units", 0x0054, 0x1001},
    };
    m_metadataTable->setRowCount(0);
    int row = 0;
    for (const Row &r : rows) {
        const QString value = m_reader.tagValueAt(physical, r.g, r.e);
        if (value.isEmpty())
            continue;
        m_metadataTable->insertRow(row);
        m_metadataTable->setItem(row, 0, new QTableWidgetItem(QString::fromLatin1(r.label)));
        m_metadataTable->setItem(row, 1, new QTableWidgetItem(value));
        ++row;
    }
}

void ViewerWindow::openShutterPanel()
{
    const QSize size = m_reader.imageSize();
    if (size.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Shutter"), QStringLiteral("No image loaded."));
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Shutters"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    auto *circleCheck = new QCheckBox(QStringLiteral("Circular shutter"), &dialog);
    auto *cx = new QDoubleSpinBox(&dialog); cx->setRange(-4096, 8192); cx->setValue(m_shutter.circleEnabled ? m_shutter.circleCenter.x() : size.width() / 2.0);
    auto *cy = new QDoubleSpinBox(&dialog); cy->setRange(-4096, 8192); cy->setValue(m_shutter.circleEnabled ? m_shutter.circleCenter.y() : size.height() / 2.0);
    auto *radius = new QDoubleSpinBox(&dialog); radius->setRange(1, 8192);
    radius->setValue(m_shutter.circleEnabled ? m_shutter.circleRadius : std::min(size.width(), size.height()) / 3.0);
    form->addRow(circleCheck);
    form->addRow(QStringLiteral("Center X"), cx);
    form->addRow(QStringLiteral("Center Y"), cy);
    form->addRow(QStringLiteral("Radius"), radius);
    auto *rectCheck = new QCheckBox(QStringLiteral("Rectangular shutter"), &dialog);
    auto *rx = new QDoubleSpinBox(&dialog); rx->setRange(-4096, 8192); rx->setValue(m_shutter.rectEnabled ? m_shutter.rect.x() : size.width() * 0.15);
    auto *ry = new QDoubleSpinBox(&dialog); ry->setRange(-4096, 8192); ry->setValue(m_shutter.rectEnabled ? m_shutter.rect.y() : size.height() * 0.15);
    auto *rw = new QDoubleSpinBox(&dialog); rw->setRange(1, 8192); rw->setValue(m_shutter.rectEnabled ? m_shutter.rect.width() : size.width() * 0.7);
    auto *rh = new QDoubleSpinBox(&dialog); rh->setRange(1, 8192); rh->setValue(m_shutter.rectEnabled ? m_shutter.rect.height() : size.height() * 0.7);
    form->addRow(rectCheck);
    form->addRow(QStringLiteral("X"), rx);
    form->addRow(QStringLiteral("Y"), ry);
    form->addRow(QStringLiteral("Width"), rw);
    form->addRow(QStringLiteral("Height"), rh);
    layout->addLayout(form);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto *clearButton = buttons->addButton(QStringLiteral("Clear"), QDialogButtonBox::ResetRole);
    layout->addWidget(buttons);
    connect(clearButton, &QPushButton::clicked, this, [this, &dialog]() {
        m_shutter = ShutterMask();
        refreshAllPanes();
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    circleCheck->setChecked(m_shutter.circleEnabled);
    rectCheck->setChecked(m_shutter.rectEnabled);
    if (dialog.exec() == QDialog::Accepted) {
        m_shutter.circleEnabled = circleCheck->isChecked();
        m_shutter.circleCenter = QPointF(cx->value(), cy->value());
        m_shutter.circleRadius = radius->value();
        m_shutter.rectEnabled = rectCheck->isChecked();
        m_shutter.rect = QRectF(rx->value(), ry->value(), rw->value(), rh->value());
        refreshAllPanes();
    }
}

void ViewerWindow::openCustomFilterDialog()
{
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Custom 3x3 convolution"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *grid = new QGridLayout;
    QVector<QDoubleSpinBox *> taps;
    for (int i = 0; i < 9; ++i) {
        auto *spin = new QDoubleSpinBox(&dialog);
        spin->setRange(-99.0, 99.0);
        spin->setDecimals(2);
        spin->setValue(i < m_filterKernel.size() ? m_filterKernel[i] : (i == 4 ? 1.0 : 0.0));
        grid->addWidget(spin, i / 3, i % 3);
        taps << spin;
    }
    layout->addLayout(grid);
    auto *form = new QFormLayout;
    auto *divisor = new QDoubleSpinBox(&dialog); divisor->setRange(-99, 99); divisor->setValue(m_filterDivisor);
    auto *bias = new QDoubleSpinBox(&dialog); bias->setRange(-255, 255); bias->setValue(m_filterBias);
    form->addRow(QStringLiteral("Divisor"), divisor);
    form->addRow(QStringLiteral("Bias"), bias);
    layout->addLayout(form);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted) {
        m_filterKernel.clear();
        for (QDoubleSpinBox *spin : taps)
            m_filterKernel << spin->value();
        m_filterDivisor = divisor->value();
        m_filterBias = bias->value();
        if (m_filterGroup) {
            const QList<QAction *> actions = m_filterGroup->actions();
            for (QAction *a : actions)
                a->setChecked(false);
        }
        refreshAllPanes();
    }
}

void ViewerWindow::openSubtractionDialog()
{
    const int count = displayFrameCount();
    if (count <= 1) {
        QMessageBox::information(this, QStringLiteral("Subtraction"), QStringLiteral("Series has too few frames for mask subtraction."));
        return;
    }
    showSubtractionPanel(this, m_reader, count, [this](int logical) { return physicalIndex(logical); }, [this]() { refreshAllPanes(); });
}

void ViewerWindow::showDicomTags()
{
    showDicomMetadataDialog(this, m_reader.filePathAt(physicalIndex(m_currentFrame)));
}

// ---------------------------------------------------------------------------
// ROI subsystem: grow region, ROI manager
// ---------------------------------------------------------------------------

void ViewerWindow::armGrowRegion(bool threeD)
{
    m_grow3D = threeD;
    QDialog dialog(this);
    dialog.setWindowTitle(threeD ? QStringLiteral("Grow Region (3D)") : QStringLiteral("Grow Region (2D)"));
    auto *layout = new QFormLayout(&dialog);
    auto *lower = new QDoubleSpinBox(&dialog);
    lower->setRange(1, 10000);
    lower->setValue(m_growLower);
    lower->setSuffix(QStringLiteral(" HU below seed"));
    auto *upper = new QDoubleSpinBox(&dialog);
    upper->setRange(1, 10000);
    upper->setValue(m_growUpper);
    upper->setSuffix(QStringLiteral(" HU above seed"));
    layout->addRow(QStringLiteral("Lower bound:"), lower);
    layout->addRow(QStringLiteral("Upper bound:"), upper);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_growLower = lower->value();
    m_growUpper = upper->value();
    if (m_growAction)
        m_growAction->setChecked(true);
    m_toolMode = ImageViewport::ToolMode::GrowRegion;
    for (ViewerViewport *pane : m_panes)
        pane->setToolMode(m_toolMode);
    statusBar()->showMessage(QStringLiteral("Grow Region armed — click a seed voxel"), 6000);
}

void ViewerWindow::runGrowRegion(const QPointF &imagePos)
{
    ViewerViewport *pane = activeViewport();
    if (!pane)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const int count = m_grow3D
        ? pane->growRegion3D(imagePos, m_growLower, m_growUpper)
        : pane->startGrowRegion(imagePos, m_growLower, m_growUpper);
    QApplication::restoreOverrideCursor();
    if (count <= 0) {
        statusBar()->showMessage(QStringLiteral("Grow Region found no matching voxels — adjust HU bounds"), 5000);
        return;
    }
    statusBar()->showMessage(QStringLiteral("Grow Region created ROI(s) covering %1 pixel(s)%2")
                               .arg(count).arg(m_grow3D ? QStringLiteral(" across slices") : QString()), 5000);
    refreshPane(m_activePane);
}

void ViewerWindow::openRoiManager()
{
    ViewerViewport *pane = activeViewport();
    if (!pane)
        return;

    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("ROI Manager — %1").arg(m_record.displaySeries()));
    dialog->resize(560, 420);
    auto *layout = new QVBoxLayout(dialog);

    auto *table = new QTableWidget(0, 4, dialog);
    table->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Type"), QStringLiteral("Slice"), QStringLiteral("Group")});
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(table, 1);

    auto selectedIndices = [table]() {
        QVector<int> rows;
        const QList<QTableWidgetItem *> items = table->selectedItems();
        for (QTableWidgetItem *item : items) {
            const int row = item->row();
            if (!rows.contains(row))
                rows << row;
        }
        std::sort(rows.begin(), rows.end());
        return rows;
    };
    auto refreshTable = [this, pane, table]() {
        const QSignalBlocker blocker(table);
        table->setRowCount(pane->annotationCount());
        for (int i = 0; i < pane->annotationCount(); ++i) {
            table->setItem(i, 0, new QTableWidgetItem(pane->annotationName(i)));
            table->setItem(i, 1, new QTableWidgetItem(pane->annotationTypeNameAt(i)));
            table->setItem(i, 2, new QTableWidgetItem(QString::number(pane->annotationSlice(i) + 1)));
            const int group = pane->annotationGroupId(i);
            table->setItem(i, 3, new QTableWidgetItem(group > 0 ? QString::number(group) : QString()));
        }
    };
    refreshTable();
    connect(pane, &ImageViewport::annotationsChanged, table, refreshTable);
    connect(pane, &QObject::destroyed, dialog, &QDialog::close);

    auto *buttonGrid = new QGridLayout;
    auto addButton = [dialog, buttonGrid](const QString &text, std::function<void()> fn, int row, int col) {
        auto *button = new QPushButton(text, dialog);
        buttonGrid->addWidget(button, row, col);
        QObject::connect(button, &QPushButton::clicked, dialog, std::move(fn));
        return button;
    };

    addButton(QStringLiteral("Go To / Select"), [this, pane, selectedIndices]() {
        const QVector<int> rows = selectedIndices();
        if (rows.isEmpty())
            return;
        const int index = rows.first();
        const int physical = pane->annotationSlice(index);
        pane->selectAnnotation(index);
        const int logical = logicalIndexForPhysical(physical);
        setStackBase(logical);
    }, 0, 0);
    addButton(QStringLiteral("Rename…"), [this, pane, selectedIndices, dialog]() {
        const QVector<int> rows = selectedIndices();
        if (rows.isEmpty())
            return;
        bool ok = false;
        const QString name = QInputDialog::getText(dialog, QStringLiteral("Rename ROI"), QStringLiteral("Name:"),
                                                   QLineEdit::Normal, pane->annotationName(rows.first()), &ok);
        if (ok)
            pane->renameAnnotation(rows.first(), name);
    }, 0, 1);
    addButton(QStringLiteral("Delete"), [pane, selectedIndices]() {
        const QVector<int> rows = selectedIndices();
        for (int i = rows.size() - 1; i >= 0; --i)
            pane->removeAnnotation(rows[i]);
    }, 0, 2);
    addButton(QStringLiteral("Group"), [pane, selectedIndices]() {
        const QVector<int> rows = selectedIndices();
        if (rows.size() >= 2)
            pane->groupSelected(rows);
    }, 0, 3);
    addButton(QStringLiteral("Ungroup"), [pane, selectedIndices]() {
        const QVector<int> rows = selectedIndices();
        for (int row : rows)
            pane->ungroup(row);
    }, 0, 4);
    addButton(QStringLiteral("Merge"), [pane, selectedIndices]() {
        const QVector<int> rows = selectedIndices();
        if (rows.size() >= 2)
            pane->mergeSelected(rows);
    }, 0, 5);

    addButton(QStringLiteral("Propagate ▸ All"), [pane, selectedIndices]() {
        const QVector<int> rows = selectedIndices();
        if (!rows.isEmpty())
            pane->propagateRoi(rows.first(), ImageViewport::PropagateMode::AllSlices);
    }, 1, 0);
    addButton(QStringLiteral("Generate Missing"), [pane, selectedIndices]() {
        const QVector<int> rows = selectedIndices();
        if (!rows.isEmpty())
            pane->generateMissingRois(rows.first());
    }, 1, 1);
    addButton(QStringLiteral("Volume"), [this, pane, selectedIndices, dialog]() {
        const QVector<int> rows = selectedIndices();
        if (rows.isEmpty())
            return;
        QMessageBox::information(dialog, QStringLiteral("ROI Volume"), pane->roiVolumeText(rows.first()));
    }, 1, 2);
    addButton(QStringLiteral("Histogram"), [pane, selectedIndices, dialog]() {
        const QVector<int> rows = selectedIndices();
        if (rows.isEmpty())
            return;
        double minV = 0.0, maxV = 0.0;
        const QVector<int> hist = pane->roiHistogram(rows.first(), &minV, &maxV);
        int total = 0;
        int peak = 0;
        for (int bin : hist) {
            total += bin;
            peak = std::max(peak, bin);
        }
        QStringList lines;
        lines << QStringLiteral("Pixels: %1   Min: %2   Max: %3").arg(total).arg(minV).arg(maxV);
        if (peak > 0) {
            const int step = std::max<int>(1, hist.size() / 24);
            for (int i = 0; i < hist.size(); i += step) {
                const int bar = qRound(40.0 * hist[i] / peak);
                lines << QStringLiteral("%1 |%2").arg(minV + (maxV - minV) * i / hist.size(), 8, 'f', 1)
                          .arg(QString(bar, QLatin1Char('#')));
            }
        }
        QMessageBox::information(dialog, QStringLiteral("ROI Histogram"), lines.join(QLatin1Char('\n')));
    }, 1, 3);
    addButton(QStringLiteral("Morphology…"), [this, pane, selectedIndices, dialog]() {
        const QVector<int> rows = selectedIndices();
        if (rows.isEmpty())
            return;
        const QStringList ops{QStringLiteral("Erode"), QStringLiteral("Dilate"), QStringLiteral("Open"), QStringLiteral("Close")};
        bool ok = false;
        const QString op = QInputDialog::getItem(dialog, QStringLiteral("Morphology"), QStringLiteral("Operation:"), ops, 0, false, &ok);
        if (!ok)
            return;
        const int radius = QInputDialog::getInt(dialog, QStringLiteral("Morphology"), QStringLiteral("Radius (px):"), 1, 1, 10, 1, &ok);
        if (!ok)
            return;
        const int index = ops.indexOf(op);
        const ImageViewport::MorphOp morphOp = index == 0 ? ImageViewport::MorphOp::Erode :
                                               index == 1 ? ImageViewport::MorphOp::Dilate :
                                               index == 2 ? ImageViewport::MorphOp::Open : ImageViewport::MorphOp::Close;
        pane->morphRoi(rows.first(), morphOp, radius);
    }, 1, 4);
    addButton(QStringLiteral("Set Pixels…"), [this, pane, selectedIndices, dialog]() {
        const QVector<int> rows = selectedIndices();
        if (rows.isEmpty())
            return;
        bool ok = false;
        const double hu = QInputDialog::getDouble(dialog, QStringLiteral("Set Pixels Inside ROI"),
                                                  QStringLiteral("Value (HU):"), -1024.0, -4000.0, 4000.0, 1, &ok);
        if (!ok)
            return;
        if (pane->setPixelsInside(rows.first(), hu))
            refreshPane(m_activePane);
        else
            QMessageBox::warning(dialog, QStringLiteral("Set Pixels"), QStringLiteral("Pixel write is not available for this series."));
    }, 1, 5);
    layout->addLayout(buttonGrid);

    dialog->setStyleSheet(QStringLiteral("QDialog{background:#f7f7f7;color:#111;} QTableWidget{background:white;color:#111;gridline-color:#ddd;alternate-background-color:#f1f5fa;} QHeaderView::section{background:#e8e8e8;color:#111;border:1px solid #c8c8c8;padding:3px;} QPushButton{background:#ececec;border:1px solid #bbb;border-radius:3px;padding:4px;} QPushButton:hover{background:#dde8f6;}"));
    dialog->show();
}

void ViewerWindow::showPaneContextMenu(const QPoint &globalPos, const QPoint &viewPos)
{
    ViewerViewport *pane = activeViewport();
    if (!pane)
        return;

    const ImageViewport::OverlayHit hit = pane->overlayAt(viewPos);
    if (hit.found) {
        pane->selectOverlay(hit);
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        QAction *title = menu->addAction(QStringLiteral("ROI: %1").arg(pane->overlayMenuTitle(hit)));
        title->setEnabled(false);
        menu->addSeparator();
        menu->addAction(QStringLiteral("Remove"), this, [pane, hit]() { pane->removeOverlay(hit); });
        menu->popup(globalPos);
        return;
    }

    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setStyleSheet(QStringLiteral(
        "QMenu { background: #f4f4f4; color: #111111; border: 1px solid #b5b5b5; padding: 4px 0; }"
        "QMenu::item { padding: 4px 24px 4px 8px; }"
        "QMenu::item:selected { background: #2f66c4; color: white; }"
        "QMenu::separator { height: 1px; background: #d0d0d0; margin: 4px 8px; }"
        "QMenu::indicator { width: 13px; height: 13px; margin-left: 6px; }"
        "QMenu::indicator:checked { image: url(:/icons/menu-check.png); }"
        "QMenu::indicator:unchecked { image: none; }"));

    const StudyRecord *currentSeries = (m_currentSeriesIndex >= 0 && m_currentSeriesIndex < m_relatedSeries.size())
        ? &m_relatedSeries[m_currentSeriesIndex]
        : nullptr;
    const QString seriesTitle = currentSeries ? currentSeries->displaySeries() : QStringLiteral("Unnamed");
    QMenu *seriesMenu = menu->addMenu(seriesTitle);
    if (currentSeries) {
        const QImage seriesIcon = DicomImageReader::seriesThumbnail(currentSeries->seriesKey, currentSeries->filePaths, QSize(32, 24));
        if (!seriesIcon.isNull())
            seriesMenu->menuAction()->setIcon(QIcon(QPixmap::fromImage(seriesIcon)));
    }
    for (int i = 0; i < m_relatedSeries.size(); ++i) {
        const StudyRecord &series = m_relatedSeries[i];
        const QImage image = DicomImageReader::seriesThumbnail(series.seriesKey, series.filePaths, QSize(32, 24));
        // A comparison study's series must not look like one of this study's.
        const QString name = series.studyInstanceUid == m_studyUid
            ? series.displaySeries()
            : QStringLiteral("%1  (%2)").arg(series.displaySeries(), series.displayStudy());
        QAction *action = seriesMenu->addAction(QIcon(QPixmap::fromImage(image)), name);
        action->setCheckable(true);
        action->setChecked(i == m_currentSeriesIndex);
        connect(action, &QAction::triggered, this, [this, i]() { activateSeries(i); });
    }

    menu->addSeparator();
    const struct ToolItem {
        QString title;
        QString icon;
        QString shortcut;
        ImageViewport::ToolMode mode;
    } tools[] = {
        {QStringLiteral("Contrast"), QStringLiteral(":/icons/WLWW.png"), QStringLiteral("W"), ImageViewport::ToolMode::WindowLevel},
        {QStringLiteral("Move"), QStringLiteral(":/icons/Move.png"), QStringLiteral("M"), ImageViewport::ToolMode::Pan},
        {QStringLiteral("Magnify"), QStringLiteral(":/icons/Zoom.png"), QStringLiteral("Z"), ImageViewport::ToolMode::Zoom},
        {QStringLiteral("Rotate"), QStringLiteral(":/icons/Rotate.png"), QStringLiteral("I"), ImageViewport::ToolMode::Rotate},
        {QStringLiteral("Scroll"), QStringLiteral(":/icons/Stack.png"), QString(), ImageViewport::ToolMode::Scroll},
    };
    for (const ToolItem &tool : tools) {
        auto *action = new QWidgetAction(menu);
        auto *row = new HorosToolRow(QIcon(tool.icon), tool.title, tool.shortcut, m_toolMode == tool.mode, action, menu, menu);
        action->setDefaultWidget(row);
        menu->addAction(action);
        connect(action, &QAction::triggered, this, [this, mode = tool.mode]() { applyToolMode(mode); });
    }

    QMenu *roiMenu = menu->addMenu(QIcon(QStringLiteral(":/icons/Length.png")), QStringLiteral("ROI"));
    const struct RoiItem {
        const char *title;
        const char *icon;
        ImageViewport::ToolMode mode;
        bool separatorBefore;
    } rois[] = {
        {"Length", ":/icons/Length.png", ImageViewport::ToolMode::Measure, false},
        {"Angle", ":/icons/Angle.png", ImageViewport::ToolMode::Angle, false},
        {"Rectangle", ":/icons/Rectangle.png", ImageViewport::ToolMode::Rectangle, false},
        {"Oval", ":/icons/Oval.png", ImageViewport::ToolMode::Oval, false},
        {"Text", ":/icons/Text.png", ImageViewport::ToolMode::Text, false},
        {"Arrow", ":/icons/Arrow.png", ImageViewport::ToolMode::Arrow, false},
        {"Opened Polygon", ":/icons/OpenedPolygon.png", ImageViewport::ToolMode::OpenPolygon, false},
        {"Closed Polygon", ":/icons/ClosedPolygon.png", ImageViewport::ToolMode::Polygon, false},
        {"Pencil", ":/icons/Brush.png", ImageViewport::ToolMode::Brush, false},
        {"Point", ":/icons/Point.png", ImageViewport::ToolMode::Point, false},
        {"Brush", ":/icons/Brush.png", ImageViewport::ToolMode::Brush, false},
        {"Axis", ":/icons/Axis.png", ImageViewport::ToolMode::PerpendicularAxis, false},
        {"Dynamic Angle", ":/icons/DynamicAngle.png", ImageViewport::ToolMode::DynamicAngle, false},
        {"Perpendicular Lines", ":/icons/PerpendicularLines.png", ImageViewport::ToolMode::PerpendicularAxis, false},
        {"Repulsor", ":/icons/Shutter.png", ImageViewport::ToolMode::Repulsor, true},
        {"Cobb Angle", ":/icons/Angle.png", ImageViewport::ToolMode::Cobb, false},
        {"Selector", ":/icons/ROISelector.png", ImageViewport::ToolMode::Select, false},
        {"Loupe", ":/icons/Zoom.png", ImageViewport::ToolMode::Loupe, false},
    };
    for (const RoiItem &roi : rois) {
        if (roi.separatorBefore)
            roiMenu->addSeparator();
        QAction *action = roiMenu->addAction(QIcon(QString::fromLatin1(roi.icon)), QString::fromLatin1(roi.title));
        action->setCheckable(true);
        action->setChecked(m_toolMode == roi.mode);
        connect(action, &QAction::triggered, this, [this, mode = roi.mode]() { applyToolMode(mode); });
    }

    menu->addSeparator();
    QMenu *wlMenu = menu->addMenu(QStringLiteral("Window Width && Level"));
    wlMenu->addAction(QStringLiteral("Default WL & WW"), this, [this]() {
        m_windowCenter = m_reader.defaultWindowCenter();
        m_windowWidth = m_reader.defaultWindowWidth();
        refreshAllPanes();
    });
    wlMenu->addAction(QStringLiteral("Other"), this, [this]() {
        bool ok = false;
        const double wl = QInputDialog::getDouble(this, QStringLiteral("Window Level"), QStringLiteral("WL:"), m_windowCenter, -10000, 10000, 1, &ok);
        if (!ok)
            return;
        const double ww = QInputDialog::getDouble(this, QStringLiteral("Window Width"), QStringLiteral("WW:"), m_windowWidth, 1, 20000, 1, &ok);
        if (!ok)
            return;
        m_windowCenter = wl;
        m_windowWidth = ww;
        refreshAllPanes();
    });
    wlMenu->addAction(QStringLiteral("Full dynamic"), this, [this]() {
        if (m_wlwwCombo)
            m_wlwwCombo->setCurrentIndex(1);
    });
    wlMenu->addSeparator();
    const struct Preset { const char *name; double wl; double ww; } presets[] = {
        {"CT - Abdomen", 40, 350},
        {"CT - Bone", 300, 1500},
        {"CT - Brain", 50, 100},
        {"CT - Pulmonary", -500, 1400},
        {"VR - Endoscopy", -300, 700},
    };
    int presetIndex = 1;
    for (const Preset &preset : presets) {
        wlMenu->addAction(QStringLiteral("%1 - %2").arg(presetIndex++).arg(QString::fromLatin1(preset.name)), this, [this, preset]() {
            m_windowCenter = preset.wl;
            m_windowWidth = preset.ww;
            refreshAllPanes();
        });
    }
    wlMenu->addSeparator();
    wlMenu->addAction(QStringLiteral("Add Current WL/WW"));
    wlMenu->addAction(QStringLiteral("Set WL/WW manually"), this, [this]() {
        bool ok = false;
        const double wl = QInputDialog::getDouble(this, QStringLiteral("Window Level"), QStringLiteral("WL:"), m_windowCenter, -10000, 10000, 1, &ok);
        if (!ok)
            return;
        const double ww = QInputDialog::getDouble(this, QStringLiteral("Window Width"), QStringLiteral("WW:"), m_windowWidth, 1, 20000, 1, &ok);
        if (!ok)
            return;
        m_windowCenter = wl;
        m_windowWidth = ww;
        refreshAllPanes();
    });

    menu->addSeparator();
    QMenu *resizeMenu = menu->addMenu(QStringLiteral("Resize window"));
    const struct ResizeItem { const char *title; double scale; } resizes[] = {
        {"25%", 0.25}, {"50%", 0.50}, {"100%", 1.0}, {"200%", 2.0}, {"300%", 3.0}, {"iPod Video", 0.0}
    };
    for (const ResizeItem &item : resizes) {
        resizeMenu->addAction(QString::fromLatin1(item.title), this, [this, scale = item.scale]() {
            const QSize image = m_reader.imageSize();
            if (image.isEmpty())
                return;
            double factor = scale;
            if (factor <= 0.0)
                factor = std::min(320.0 / image.width(), 320.0 / image.height());
            const int chromeW = width() - (m_viewport ? m_viewport->width() : width());
            const int chromeH = height() - (m_viewport ? m_viewport->height() : height());
            int newW = qRound(image.width() * factor) * m_tileColumns + chromeW;
            int newH = qRound(image.height() * factor) * m_tileRows + chromeH;
            if (QScreen *scr = screen()) {
                const QRect area = scr->availableGeometry();
                newW = std::min(newW, area.width());
                newH = std::min(newH, area.height());
                showNormal();
                resize(newW, newH);
                move(area.center().x() - newW / 2, area.center().y() - newH / 2);
            }
        });
    }

    menu->addSeparator();
    menu->addAction(QStringLiteral("No Rescale Size (100%)"), this, [pane]() { pane->setActualSize(); });
    menu->addAction(QStringLiteral("Actual size"), this, [this, pane]() {
        if (m_record.rowSpacing <= 0.0 || m_record.columnSpacing <= 0.0) {
            QMessageBox::information(this, QStringLiteral("Actual Size Error"), QStringLiteral("This image is not calibrated."));
            return;
        }
        QScreen *scr = screen();
        const double dpi = scr ? scr->physicalDotsPerInch() : 0.0;
        if (!(dpi > 1.0)) {
            QMessageBox::information(this, QStringLiteral("Actual Size Error"), QStringLiteral("This screen doesn't support this function."));
            return;
        }
        const double mmPerScreenPx = 25.4 / dpi;
        const double targetScale = m_record.columnSpacing / mmPerScreenPx;
        const double fit = pane->fitScaleEstimate();
        if (fit > 0.0 && targetScale > 0.0)
            pane->applyExactZoom(targetScale / (fit * pane->zoomFactor()));
    });
    menu->addAction(QStringLiteral("Scale To Fit"), this, [pane]() { pane->resetView(); });
    QMenu *keyMenu = menu->addMenu(QStringLiteral("Mark as Key image"));
    const bool isKey = m_keyFrames.contains(physicalIndex(m_currentFrame));
    QAction *keyAction = keyMenu->addAction(isKey ? QStringLiteral("Unmark Key image") : QStringLiteral("Mark as Key image"), this, [this]() {
        if (m_keyImageAction)
            m_keyImageAction->trigger();
    });
    keyAction->setCheckable(true);
    keyAction->setChecked(isKey);
    keyMenu->addSeparator();
    QAction *allImagesAction = keyMenu->addAction(QStringLiteral("All Images"), this, [this]() {
        m_keyImagesOnly = false;
    });
    allImagesAction->setCheckable(true);
    allImagesAction->setChecked(!m_keyImagesOnly);
    QAction *keyOnlyAction = keyMenu->addAction(QStringLiteral("Key Images"), this, [this]() {
        m_keyImagesOnly = true;
        if (!m_keyFrames.isEmpty() && !m_keyFrames.contains(physicalIndex(m_currentFrame))) {
            const int count = displayFrameCount();
            for (int i = 0; i < count; ++i) {
                if (m_keyFrames.contains(physicalIndex(i))) {
                    setStackBase(i);
                    break;
                }
            }
        }
    });
    keyOnlyAction->setCheckable(true);
    keyOnlyAction->setChecked(m_keyImagesOnly);

    QMenu *tilingMenu = menu->addMenu(QStringLiteral("Image Tiling"));
    auto *tilingGroup = new QActionGroup(menu);
    tilingGroup->setExclusive(true);
    appendTilingActions(tilingMenu, tilingGroup, this);

    QMenu *rowsMenu = menu->addMenu(QStringLiteral("Windows Tiling - Rows"));
    QMenu *columnsMenu = menu->addMenu(QStringLiteral("Windows Tiling - Columns"));
    for (int n = 1; n <= 9; ++n) {
        rowsMenu->addAction(QString::number(n), this, [this, n]() {
            if (parentWidget())
                QMetaObject::invokeMethod(parentWidget(), "tileViewerGrid", Qt::DirectConnection, Q_ARG(int, n), Q_ARG(int, 0));
        });
        columnsMenu->addAction(QString::number(n), this, [this, n]() {
            if (parentWidget())
                QMetaObject::invokeMethod(parentWidget(), "tileViewerGrid", Qt::DirectConnection, Q_ARG(int, 0), Q_ARG(int, n));
        });
    }

    QMenu *protocolMenu = menu->addMenu(QStringLiteral("Apply Window Protocol"));
    protocolMenu->addAction(QStringLiteral("%1 - %2").arg(m_record.modality, m_record.displayStudy()), this, [this]() {
        applyHangingProtocol();
        setTiling(m_tileRows, m_tileColumns);
    });

    QMenu *orientationMenu = menu->addMenu(QStringLiteral("Orientation"));
    orientationMenu->addAction(QStringLiteral("Flip Image Horizontal"), this, [this]() { flipImage(true); });
    orientationMenu->addAction(QStringLiteral("Flip Image Vertical"), this, [this]() { flipImage(false); });
    orientationMenu->addSeparator();
    orientationMenu->addAction(QStringLiteral("Rotation 0 Degrees"), this, [this]() { setImageRotation(0.0); });
    orientationMenu->addAction(QStringLiteral("Rotation 90 Degrees"), this, [this]() { setImageRotation(90.0); });
    orientationMenu->addAction(QStringLiteral("Rotation 180 Degrees"), this, [this]() { setImageRotation(180.0); });

    QMenu *exportMenu = menu->addMenu(QStringLiteral("Export"));
    exportMenu->addAction(QStringLiteral("Export to DICOM Network Node"), this, [this]() {
        if (parentWidget())
            QMetaObject::invokeMethod(parentWidget(), "sendSelectedToPacs", Qt::DirectConnection);
    });
    exportMenu->addAction(QStringLiteral("Export to Movie"), this, &ViewerWindow::exportMovie);
    exportMenu->addAction(QStringLiteral("Export to JPEG"), this, [this]() {
        const QImage image = m_viewport ? m_viewport->currentImage() : QImage();
        if (image.isNull())
            return;
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export to JPEG"), QStringLiteral("radiova.jpg"), QStringLiteral("JPEG image (*.jpg)"));
        if (!path.isEmpty() && !image.save(path, "JPEG"))
            QMessageBox::warning(this, QStringLiteral("Export to JPEG"), QStringLiteral("Could not save %1").arg(path));
    });
    exportMenu->addAction(QStringLiteral("Export to Raw"), this, &ViewerWindow::exportCurrentFrame);
    exportMenu->addAction(QStringLiteral("Export to TIFF"), this, [this]() {
        const QImage image = m_viewport ? m_viewport->currentImage() : QImage();
        if (image.isNull())
            return;
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export to TIFF"), QStringLiteral("radiova.tiff"), QStringLiteral("TIFF image (*.tif *.tiff)"));
        if (!path.isEmpty() && !image.save(path, "TIFF"))
            QMessageBox::warning(this, QStringLiteral("Export to TIFF"), QStringLiteral("Could not save %1").arg(path));
    });
    exportMenu->addAction(QStringLiteral("Export to DICOM file(s)"), this, [this]() {
        if (parentWidget())
            QMetaObject::invokeMethod(parentWidget(), "exportSelectedRecords", Qt::DirectConnection);
    });
    exportMenu->addAction(QStringLiteral("Export to Email"), this, [this]() {
        if (parentWidget())
            QMetaObject::invokeMethod(parentWidget(), "emailSelectedImages", Qt::DirectConnection);
    });
    exportMenu->addAction(QStringLiteral("Export to Photos"));
    exportMenu->addAction(QStringLiteral("Export Displayed Database List as..."), this, [this]() {
        if (parentWidget())
            QMetaObject::invokeMethod(parentWidget(), "exportDisplayedList", Qt::DirectConnection);
    });

    menu->addSeparator();
    menu->addAction(QStringLiteral("Save Workspace State"), this, [this]() {
        QSettings settings;
        settings.setValue(QStringLiteral("workspace/windowCenter"), m_windowCenter);
        settings.setValue(QStringLiteral("workspace/windowWidth"), m_windowWidth);
        settings.setValue(QStringLiteral("workspace/tileRows"), m_tileRows);
        settings.setValue(QStringLiteral("workspace/tileColumns"), m_tileColumns);
        settings.setValue(QStringLiteral("workspace/frame"), m_currentFrame);
        settings.setValue(QStringLiteral("workspace/saved"), true);
        statusBar()->showMessage(QStringLiteral("Workspace state saved"), 2500);
    });
    menu->addAction(QStringLiteral("Save Workspace State as DICOM SR"), this, [this]() {
        QSettings settings;
        settings.setValue(QStringLiteral("workspace/windowCenter"), m_windowCenter);
        settings.setValue(QStringLiteral("workspace/windowWidth"), m_windowWidth);
        settings.setValue(QStringLiteral("workspace/tileRows"), m_tileRows);
        settings.setValue(QStringLiteral("workspace/tileColumns"), m_tileColumns);
        settings.setValue(QStringLiteral("workspace/frame"), m_currentFrame);
        settings.setValue(QStringLiteral("workspace/saved"), true);
        saveWorkspaceSr();
    });
    QMenu *loadWorkspaceMenu = menu->addMenu(QStringLiteral("Load Workspace State DICOM SR"));
    QSettings workspaceSettings;
    if (workspaceSettings.value(QStringLiteral("workspace/saved"), false).toBool()) {
        loadWorkspaceMenu->addAction(QStringLiteral("Saved Workspace"), this, [this]() {
            QSettings settings;
            m_windowCenter = settings.value(QStringLiteral("workspace/windowCenter"), m_windowCenter).toDouble();
            m_windowWidth = settings.value(QStringLiteral("workspace/windowWidth"), m_windowWidth).toDouble();
            setTiling(settings.value(QStringLiteral("workspace/tileRows"), m_tileRows).toInt(),
                      settings.value(QStringLiteral("workspace/tileColumns"), m_tileColumns).toInt());
            showFrame(settings.value(QStringLiteral("workspace/frame"), m_currentFrame).toInt());
            refreshAllPanes();
        });
    }
    loadWorkspaceMenu->addAction(QStringLiteral("Saved DICOM SR"), this, &ViewerWindow::loadWorkspaceSr);

    menu->popup(globalPos);
}

void ViewerWindow::shiftSubtraction(int dx, int dy)
{
    if (dx == 0 && dy == 0 && m_subShiftX == 0 && m_subShiftY == 0) {
        m_reader.setSubtractionShift(0, 0);
    } else {
        m_subShiftX += dx;
        m_subShiftY += dy;
        m_reader.setSubtractionShift(m_subShiftX, m_subShiftY);
    }
    if (!m_reader.subtractionActive() && m_reader.frameCount() > 1)
        m_reader.setSubtractionMask(physicalIndex(0));
    refreshAllPanes();
}

void ViewerWindow::applyColorConvert(int mode)
{
    m_colorConvert = mode;
    refreshAllPanes();
}

void ViewerWindow::flipSeriesOrder()
{
    std::reverse(m_frameOrder.begin(), m_frameOrder.end());
    refreshAllPanes();
    statusBar()->showMessage(QStringLiteral("Series order flipped"), 2500);
}

void ViewerWindow::findKeyImage(int direction)
{
    if (m_keyFrames.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("No key images"), 2500);
        return;
    }
    const int count = displayFrameCount();
    int logical = m_currentFrame;
    for (int n = 0; n < count; ++n) {
        logical = (logical + direction + count) % count;
        if (m_keyFrames.contains(physicalIndex(logical))) {
            showFrame(logical);
            return;
        }
    }
}

void ViewerWindow::calibrateResolution()
{
    if (!m_viewport || m_viewport->measurementEntries().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Calibrate Resolution"),
                                 QStringLiteral("Draw a length ROI across a known distance first."));
        return;
    }
    const auto measurement = m_viewport->measurementEntries().last();
    const double pixels = std::hypot(measurement.end.x() - measurement.start.x(), measurement.end.y() - measurement.start.y());
    if (pixels < 1.0)
        return;
    bool ok = false;
    const double mm = QInputDialog::getDouble(this, QStringLiteral("Calibrate Resolution"),
                                              QStringLiteral("Known length (mm):"), 10.0, 0.01, 10000.0, 2, &ok);
    if (!ok)
        return;
    const double spacing = mm / pixels;
    for (ViewerViewport *pane : m_panes)
        pane->setPixelSpacing(spacing, spacing);
    statusBar()->showMessage(QStringLiteral("Resolution calibrated to %1 mm/pixel").arg(spacing, 0, 'f', 3), 3500);
}

void ViewerWindow::showThreeDPosition()
{
    auto *panel = qobject_cast<ThreeDPositionPanel *>(m_threeDPanel.data());
    if (!panel) {
        panel = new ThreeDPositionPanel(this);
        m_threeDPanel = panel;
        connect(panel, &ThreeDPositionPanel::sliceRequested, this, &ViewerWindow::showFrame);
    }
    double position[3] = {0.0, 0.0, 0.0};
    m_reader.framePositionAt(physicalIndex(m_currentFrame), position);
    panel->setPosition(position, m_currentFrame, displayFrameCount());
    panel->show();
    panel->raise();
}

void ViewerWindow::showRoiHistogram()
{
    if (!m_viewport)
        return;
    const int index = m_viewport->selectedAnnotationIndex();
    double minimum = 0.0;
    double maximum = 0.0;
    const QVector<int> bins = m_viewport->roiHistogram(index, &minimum, &maximum);
    auto *window = qobject_cast<HistogramWindow *>(m_histogramWindow.data());
    if (!window) {
        window = new HistogramWindow(this);
        m_histogramWindow = window;
    }
    window->setHistogram(bins, minimum, maximum, QStringLiteral("Histogram of Selected ROI"));
    window->show();
    window->raise();
}

void ViewerWindow::showRoiVolumeWindow()
{
    auto *window = qobject_cast<RoiVolumeWindow *>(m_roiVolumeWindow.data());
    if (!window) {
        window = new RoiVolumeWindow(this);
        m_roiVolumeWindow = window;
    }
    const int index = m_viewport ? m_viewport->selectedAnnotationIndex() : -1;
    window->setVolumeText(index >= 0 ? m_viewport->roiVolumeText(index) : QString());
    window->show();
    window->raise();
}

void ViewerWindow::showThickSlabPanel()
{
    auto *panel = qobject_cast<ThickSlabPanel *>(m_thickSlabPanel.data());
    if (!panel) {
        panel = new ThickSlabPanel(this);
        m_thickSlabPanel = panel;
        connect(panel, &ThickSlabPanel::thicknessChanged, this, [this](int samples) {
            m_slabThickness = std::max(1, samples);
            m_slabMode = m_slabThickness > 1 ? DicomImageReader::SlabMode::Mip : DicomImageReader::SlabMode::None;
            refreshAllPanes();
        });
    }
    panel->setThickness(m_slabThickness, m_slabThickness * sliceSpacingMm());
    panel->show();
    panel->raise();
}

void ViewerWindow::showFlyThruEditor()
{
    auto *dialog = qobject_cast<FlyThruDialog *>(m_flyThruDialog.data());
    if (!dialog) {
        dialog = new FlyThruDialog(this);
        m_flyThruDialog = dialog;
        connect(dialog, &FlyThruDialog::playRequested, this, [this]() { openVolumeRendering(); });
        connect(dialog, &FlyThruDialog::stopRequested, this, [this]() { closeReconstructionWindow(); });
    }
    dialog->show();
    dialog->raise();
}

void ViewerWindow::openFourDViewer()
{
    QString reason;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QVector<TimePhase> phases = PhaseGroups::find(m_record, m_relatedSeries, &reason);
    QApplication::restoreOverrideCursor();
    if (phases.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("4D Viewer"), reason);
        return;
    }
    showReconstructionWindow(new FourDViewerWindow(m_record, phases, this));
}

void ViewerWindow::openCalciumScoring()
{
    showReconstructionWindow(new CalciumScoringWindow(m_record, this));
}

void ViewerWindow::openPetCtOrthogonal()
{
    // The open series is one half of the pair; find the other in its study.
    const auto isPet = [](const StudyRecord &series) {
        return series.modality.startsWith(QLatin1String("PT"), Qt::CaseInsensitive)
            || series.modality.compare(QLatin1String("PET"), Qt::CaseInsensitive) == 0
            || series.modality.compare(QLatin1String("NM"), Qt::CaseInsensitive) == 0;
    };
    const bool openIsPet = isPet(m_record);
    const StudyRecord *other = nullptr;
    for (const StudyRecord &series : m_relatedSeries) {
        if (series.studyInstanceUid != m_record.studyInstanceUid || series.seriesKey == m_record.seriesKey)
            continue;
        const bool fits = openIsPet ? series.modality.compare(QLatin1String("CT"), Qt::CaseInsensitive) == 0 : isPet(series);
        // Prefer the series with the most images over a scout.
        if (fits && (!other || series.imageCount() > other->imageCount()))
            other = &series;
    }
    if (!other) {
        QMessageBox::information(this, QStringLiteral("PET/CT Orthogonal Viewer"),
                                 QStringLiteral("This study needs both a CT series and a PET or NM series."));
        return;
    }
    showReconstructionWindow(new PetCtOrthogonalWindow(openIsPet ? *other : m_record, openIsPet ? m_record : *other, this));
}

void ViewerWindow::setDisplayCobb(bool on)
{
    m_displayCobb = on;
    QSettings().setValue(QStringLiteral("viewer/displayCobbAngle"), on);
    if (m_cobbDisplayAction && m_cobbDisplayAction->isChecked() != on) {
        const QSignalBlocker blocker(m_cobbDisplayAction);
        m_cobbDisplayAction->setChecked(on);
    }
    refreshAllPanes();
    statusBar()->showMessage(on ? QStringLiteral("Cobb Angle: click four points for the two lines.")
                                : QStringLiteral("Cobb angle display off"), 2500);
}

void ViewerWindow::saveWorkspaceSr()
{
    QJsonObject state;
    state.insert(QStringLiteral("windowCenter"), m_windowCenter);
    state.insert(QStringLiteral("windowWidth"), m_windowWidth);
    state.insert(QStringLiteral("tileRows"), m_tileRows);
    state.insert(QStringLiteral("tileColumns"), m_tileColumns);
    state.insert(QStringLiteral("frame"), m_currentFrame);
    state.insert(QStringLiteral("clut"), int(m_clutMode));
    if (saveWorkspaceFile(m_record, state))
        statusBar()->showMessage(QStringLiteral("Workspace state saved as DICOM SR"), 2500);
    else
        statusBar()->showMessage(QStringLiteral("Could not save workspace DICOM SR"), 4000);
}

void ViewerWindow::loadWorkspaceSr()
{
    const QJsonObject state = loadWorkspaceFile(m_record.seriesKey);
    if (state.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("No saved workspace for this series"), 2500);
        return;
    }
    m_windowCenter = state.value(QStringLiteral("windowCenter")).toDouble(m_windowCenter);
    m_windowWidth = state.value(QStringLiteral("windowWidth")).toDouble(m_windowWidth);
    setTiling(state.value(QStringLiteral("tileRows")).toInt(m_tileRows), state.value(QStringLiteral("tileColumns")).toInt(m_tileColumns));
    showFrame(state.value(QStringLiteral("frame")).toInt(m_currentFrame));
    refreshAllPanes();
}

void ViewerWindow::customizeViewerToolbar()
{
    if (!m_viewerToolbar)
        return;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Customize Toolbar"));
    auto *layout = new QVBoxLayout(&dialog);
    QVector<QCheckBox *> boxes;
    for (QAction *action : m_viewerToolbar->actions()) {
        if (action->isSeparator() || action->text().isEmpty())
            continue;
        auto *box = new QCheckBox(action->text(), &dialog);
        box->setChecked(action->isVisible());
        layout->addWidget(box);
        boxes << box;
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    int boxIndex = 0;
    for (QAction *action : m_viewerToolbar->actions()) {
        if (action->isSeparator() || action->text().isEmpty())
            continue;
        action->setVisible(boxes[boxIndex++]->isChecked());
    }
}

void ViewerWindow::updateCrossReferences()
{
    if (!m_crossLines) {
        for (ViewerViewport *pane : m_panes)
            pane->setCrossReferenceLines({});
        return;
    }
    auto planeOf = [this](int logical, double origin[3], double row[3], double col[3]) {
        const int physical = physicalIndex(logical);
        return m_reader.framePositionAt(physical, origin) && m_reader.frameOrientationAt(physical, row, col);
    };
    auto cross = [](const double a[3], const double b[3], double out[3]) {
        out[0] = a[1] * b[2] - a[2] * b[1];
        out[1] = a[2] * b[0] - a[0] * b[2];
        out[2] = a[0] * b[1] - a[1] * b[0];
    };
    auto dot = [](const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    for (int pane = 0; pane < m_panes.size(); ++pane) {
        QVector<QPair<QPointF, QPointF>> lines;
        double origin[3], row[3], col[3], normal[3];
        if (paneOrientation(pane) != 0 || !planeOf(m_paneFrames.value(pane), origin, row, col)) {
            m_panes[pane]->setCrossReferenceLines({});
            continue;
        }
        cross(row, col, normal);
        const QImage image = m_panes[pane]->currentImage();
        auto addPlane = [&](const double otherOrigin[3], const double otherRow[3], const double otherCol[3]) {
            double otherNormal[3], direction[3];
            cross(otherRow, otherCol, otherNormal);
            cross(normal, otherNormal, direction);
            const double dirLen = std::sqrt(dot(direction, direction));
            auto toImage = [&](const double world[3]) {
                const double rel[3] = {world[0] - origin[0], world[1] - origin[1], world[2] - origin[2]};
                const double x = dot(rel, row) / std::max(0.001, m_record.columnSpacing);
                const double y = dot(rel, col) / std::max(0.001, m_record.rowSpacing);
                return QPointF(x, y);
            };
            if (dirLen < 1e-4) {
                const double delta[3] = {otherOrigin[0] - origin[0], otherOrigin[1] - origin[1], otherOrigin[2] - origin[2]};
                const double along = dot(delta, normal);
                if (std::abs(along) < 0.05)
                    return;
                const double y = (image.height() > 0 ? image.height() * 0.5 : 128.0);
                lines << qMakePair(QPointF(0.0, y), QPointF(image.width(), y));
                return;
            }
            direction[0] /= dirLen;
            direction[1] /= dirLen;
            direction[2] /= dirLen;
            double point[3] = {(origin[0] + otherOrigin[0]) * 0.5, (origin[1] + otherOrigin[1]) * 0.5, (origin[2] + otherOrigin[2]) * 0.5};
            const double offset[3] = {point[0] - origin[0], point[1] - origin[1], point[2] - origin[2]};
            const double planeOffset = dot(offset, normal);
            point[0] -= normal[0] * planeOffset;
            point[1] -= normal[1] * planeOffset;
            point[2] -= normal[2] * planeOffset;
            const double span = std::max(image.width(), image.height()) * std::max(m_record.rowSpacing, m_record.columnSpacing);
            double a[3] = {point[0] - direction[0] * span, point[1] - direction[1] * span, point[2] - direction[2] * span};
            double b[3] = {point[0] + direction[0] * span, point[1] + direction[1] * span, point[2] + direction[2] * span};
            lines << qMakePair(toImage(a), toImage(b));
        };
        for (int other = 0; other < m_panes.size(); ++other) {
            if (other == pane)
                continue;
            double otherOrigin[3], otherRow[3], otherCol[3];
            if (paneOrientation(other) == 0 && planeOf(m_paneFrames.value(other), otherOrigin, otherRow, otherCol))
                addPlane(otherOrigin, otherRow, otherCol);
        }
        for (ViewerWindow *viewer : s_instances) {
            if (!viewer || viewer == this)
                continue;
            double otherOrigin[3], otherRow[3], otherCol[3];
            const int physical = viewer->physicalIndex(viewer->m_currentFrame);
            if (viewer->m_reader.framePositionAt(physical, otherOrigin)
                && viewer->m_reader.frameOrientationAt(physical, otherRow, otherCol))
                addPlane(otherOrigin, otherRow, otherCol);
        }
        m_panes[pane]->setCrossReferenceLines(lines);
    }
    if (m_threeDPanel && m_threeDPanel->isVisible())
        showThreeDPosition();
}

void ViewerWindow::runCommand(const QString &command)
{
    if (command == QLatin1String("nextSeries")) {
        navigateSeries(1);
        return;
    }
    if (command == QLatin1String("prevSeries")) {
        navigateSeries(-1);
        return;
    }
    if (command == QLatin1String("reset")) {
        resetView();
        return;
    }
    if (command == QLatin1String("threeD")) {
        showThreeDPosition();
        return;
    }
    if (command == QLatin1String("calibrate")) {
        calibrateResolution();
        return;
    }
    if (command == QLatin1String("thickSlab")) {
        showThickSlabPanel();
        return;
    }
    if (command == QLatin1String("flyThru")) {
        showFlyThruEditor();
        return;
    }
    if (command == QLatin1String("roi.cobb")) {
        setDisplayCobb(true);
        applyToolMode(ImageViewport::ToolMode::Cobb);
        return;
    }
    if (command == QLatin1String("roi.cobbDisplay")) {
        setDisplayCobb(!m_displayCobb);
        return;
    }
    if (command == QLatin1String("reset3d")) {
        closeReconstructionWindow();
        resetView();
        return;
    }
    if (command.startsWith(QLatin1String("plugin:"))) {
        runPlugin(command.mid(7));
        return;
    }
    if (command == QLatin1String("revert")) {
        revertSeries();
        return;
    }
    if (command == QLatin1String("axial")) {
        setViewerOrientation(0);
        return;
    }
    if (command == QLatin1String("coronal")) {
        setViewerOrientation(1);
        return;
    }
    if (command == QLatin1String("sagittal")) {
        setViewerOrientation(2);
        return;
    }
    if (command == QLatin1String("roi.import")) {
        if (!m_viewport)
            return;
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import ROIs"), QString(), QStringLiteral("ROI files (*.json *.xml);;All files (*)"));
        if (!path.isEmpty() && !m_viewport->importRois(path))
            QMessageBox::warning(this, QStringLiteral("Import ROIs"), QStringLiteral("Could not read ROIs from %1").arg(path));
        return;
    }
    if (command == QLatin1String("roi.export")) {
        if (!m_viewport)
            return;
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export ROIs"), QStringLiteral("rois.json"), QStringLiteral("ROI files (*.json)"));
        if (!path.isEmpty())
            m_viewport->exportRois(path);
        return;
    }
    if (command == QLatin1String("roi.save")) {
        if (m_viewport && !m_roiPath.isEmpty()) {
            syncRoisFrom(m_viewport);
            statusBar()->showMessage(QStringLiteral("ROIs saved to %1").arg(m_roiPath), 3000);
        }
        return;
    }
    if (!m_viewport)
        return;
    if (command == QLatin1String("roi.deleteAll")) {
        m_viewport->clearAllAnnotations();
        return;
    }
    if (command == QLatin1String("roi.deleteSameName")) {
        const int index = m_viewport->selectedAnnotationIndex();
        if (index >= 0)
            m_viewport->deleteAnnotationsNamed(m_viewport->annotationName(index));
        return;
    }
    if (command == QLatin1String("roi.selectAll")) {
        m_viewport->selectAllAnnotations(true);
        applyToolMode(ImageViewport::ToolMode::Select);
        return;
    }
    if (command == QLatin1String("roi.deselectAll")) {
        m_viewport->selectAllAnnotations(false);
        return;
    }
    if (command == QLatin1String("roi.info")) {
        QMessageBox::information(this, QStringLiteral("ROI Info"), m_viewport->selectedRoiInfo());
        return;
    }
    if (command == QLatin1String("roi.rename")) {
        const int index = m_viewport->selectedAnnotationIndex();
        if (index < 0)
            return;
        const QString name = QInputDialog::getText(this, QStringLiteral("ROI Rename"), QStringLiteral("Name:"), QLineEdit::Normal, m_viewport->annotationName(index));
        if (!name.isEmpty())
            m_viewport->renameAnnotation(index, name);
        return;
    }
    if (command == QLatin1String("roi.defaultName")) {
        const QString name = QInputDialog::getText(this, QStringLiteral("Set Default ROI Name"), QStringLiteral("Name:"), QLineEdit::Normal, m_defaultRoiName);
        if (!name.isEmpty())
            m_defaultRoiName = name;
        return;
    }
    if (command == QLatin1String("roi.thicker")) {
        m_viewport->adjustSelectedThickness(1);
        return;
    }
    if (command == QLatin1String("roi.thinner")) {
        m_viewport->adjustSelectedThickness(-1);
        return;
    }
    if (command == QLatin1String("roi.flipH")) {
        m_viewport->flipSelectedRoi(true);
        return;
    }
    if (command == QLatin1String("roi.flipV")) {
        m_viewport->flipSelectedRoi(false);
        return;
    }
    if (command == QLatin1String("roi.generate")) {
        const int filled = m_viewport->generateMissingRois(m_viewport->selectedAnnotationIndex());
        statusBar()->showMessage(QStringLiteral("Interpolated %1 missing slice(s)").arg(filled), 4000);
        return;
    }
    if (command == QLatin1String("roi.deleteGenerated")) {
        statusBar()->showMessage(QStringLiteral("Deleted %1 generated ROI(s)").arg(m_viewport->deleteGeneratedRois()), 3000);
        return;
    }
    if (command == QLatin1String("roi.erase")) {
        const int index = m_viewport->selectedAnnotationIndex();
        if (index >= 0)
            m_viewport->setPixelsInside(index, -1024.0);
        refreshAllPanes();
        return;
    }
    if (command == QLatin1String("roi.restore")) {
        revertSeries();
        return;
    }
    if (command == QLatin1String("roi.group")) {
        const int index = m_viewport->selectedAnnotationIndex();
        if (index >= 0)
            m_viewport->groupSelected({index});
        return;
    }
    if (command == QLatin1String("roi.ungroup")) {
        m_viewport->ungroup(m_viewport->selectedAnnotationIndex());
        return;
    }
    if (command == QLatin1String("roi.lock")) {
        m_viewport->setSelectedLocked(true);
        return;
    }
    if (command == QLatin1String("roi.unlock")) {
        m_viewport->setSelectedLocked(false);
        return;
    }
    if (command == QLatin1String("roi.unselectable")) {
        m_viewport->setSelectedSelectable(false);
        return;
    }
    if (command == QLatin1String("roi.selectable")) {
        m_viewport->setAllSelectable(true);
        return;
    }
    if (command == QLatin1String("roi.setPixels")) {
        const int index = m_viewport->selectedAnnotationIndex();
        if (index < 0)
            return;
        bool ok = false;
        const double hu = QInputDialog::getDouble(this, QStringLiteral("Set Pixel Values"), QStringLiteral("HU:"), 0.0, -2048.0, 4096.0, 1, &ok);
        if (ok) {
            m_viewport->setPixelsInside(index, hu);
            refreshAllPanes();
        }
        return;
    }
    if (command == QLatin1String("roi.erode")) {
        m_viewport->morphRoi(m_viewport->selectedAnnotationIndex(), ImageViewport::MorphOp::Erode, 1);
        return;
    }
    if (command == QLatin1String("roi.dilate")) {
        m_viewport->morphRoi(m_viewport->selectedAnnotationIndex(), ImageViewport::MorphOp::Dilate, 1);
        return;
    }
    if (command == QLatin1String("roi.close")) {
        m_viewport->morphRoi(m_viewport->selectedAnnotationIndex(), ImageViewport::MorphOp::Close, 1);
        return;
    }
    if (command == QLatin1String("roi.open")) {
        m_viewport->morphRoi(m_viewport->selectedAnnotationIndex(), ImageViewport::MorphOp::Open, 1);
        return;
    }
    if (command == QLatin1String("roi.convert")) {
        m_viewport->convertSelectedBrushPolygon();
        return;
    }
    if (command == QLatin1String("roi.merge")) {
        QVector<int> indices;
        for (int i = 0; i < m_viewport->annotationCount(); ++i)
            indices << i;
        m_viewport->mergeSelected(indices);
        return;
    }
    if (command == QLatin1String("roi.manager")) {
        openRoiManager();
        return;
    }
    if (command == QLatin1String("roi.volume")) {
        showRoiVolumeWindow();
        return;
    }
    if (command == QLatin1String("roi.grow")) {
        armGrowRegion(false);
        return;
    }
    if (command == QLatin1String("roi.brush")) {
        applyToolMode(ImageViewport::ToolMode::Brush);
        return;
    }
    if (command == QLatin1String("roi.histogram")) {
        showRoiHistogram();
        return;
    }
    if (command == QLatin1String("seriesList")) {
        if (m_seriesList && m_seriesList->parentWidget())
            m_seriesList->parentWidget()->setVisible(!m_seriesList->parentWidget()->isVisible());
        return;
    }
    if (command == QLatin1String("wl")) {
        if (m_wlwwCombo)
            m_wlwwCombo->showPopup();
        return;
    }
    if (command == QLatin1String("clut")) {
        if (m_clutCombo)
            m_clutCombo->showPopup();
        return;
    }
    if (command == QLatin1String("tiling")) {
        setTiling(m_tileRows == 1 && m_tileColumns == 1 ? 2 : 1, m_tileRows == 1 && m_tileColumns == 1 ? 2 : 1);
        return;
    }
    if (command == QLatin1String("customizeToolbar")) {
        customizeViewerToolbar();
        return;
    }
    if (command == QLatin1String("mip")) {
        openVolumeRendering(4);
        return;
    }
    if (command == QLatin1String("fourD")) {
        openFourDViewer();
        return;
    }
    if (command == QLatin1String("calcium")) {
        openCalciumScoring();
        return;
    }
    if (command == QLatin1String("petct"))
        openPetCtOrthogonal();
    if (command == QLatin1String("fusion"))
        toggleFusion();
}
