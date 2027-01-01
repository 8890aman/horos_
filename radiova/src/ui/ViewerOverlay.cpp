#include "ViewerOverlay.h"

#include <QDate>
#include <QFont>
#include <QLocale>
#include <QPainter>
#include <QPen>
#include <QTime>

#include <vtkRenderer.h>
#include <vtkTextActor.h>
#include <vtkTextProperty.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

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
    if (uid == QLatin1String("1.2.840.10008.1.2.4.80") || uid == QLatin1String("1.2.840.10008.1.2.4.81"))
        return QStringLiteral("JPEG-LS");
    if (uid == QLatin1String("1.2.840.10008.1.2.4.90") || uid == QLatin1String("1.2.840.10008.1.2.4.91"))
        return QStringLiteral("JPEG2000");
    if (uid == QLatin1String("1.2.840.10008.1.2.5"))
        return QStringLiteral("RLE");
    return uid;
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

QStringList cornerTopLeft(const ViewerCornerText &text, const QRect &rect, double dpr, const QStringList &cursorLines)
{
    QStringList lines;
    if (!text.imageSize.isEmpty())
        lines << text.imageSize;
    Q_UNUSED(rect);
    Q_UNUSED(dpr);
    if (!text.windowLevel.isEmpty())
        lines << text.windowLevel;
    lines << cursorLines;
    return lines;
}

QStringList cornerTopRight(const ViewerCornerText &text)
{
    QStringList lines;
    QString patientLine = text.patientName;
    if (!text.patientDetail.isEmpty()) {
        if (!patientLine.isEmpty())
            patientLine += QLatin1Char(' ');
        patientLine += text.patientDetail;
    }
    if (!patientLine.isEmpty())
        lines << patientLine;
    if (!text.studyDescription.isEmpty())
        lines << text.studyDescription;
    if (!text.seriesDescription.isEmpty())
        lines << text.seriesDescription;
    if (!text.seriesId.isEmpty())
        lines << text.seriesId;
    return lines;
}

QStringList cornerLowerLeft(const ViewerCornerText &text)
{
    QStringList lines;
    if (!text.zoomAngle.isEmpty())
        lines << text.zoomAngle;
    if (!text.imagePosition.isEmpty())
        lines << text.imagePosition;
    if (!text.compression.isEmpty())
        lines << text.compression;
    if (!text.thickness.isEmpty())
        lines << text.thickness;
    return lines;
}

void styleActor(vtkTextActor *actor, int justification)
{
    vtkTextProperty *prop = actor->GetTextProperty();
    prop->SetFontFamilyToArial();
    prop->SetFontSize(11);
    prop->SetColor(0.925, 0.925, 0.925);
    prop->SetJustification(justification);
    prop->SetVerticalJustificationToTop();
    prop->SetShadow(1);
    prop->ShadowOn();
}

} // namespace

ViewerCornerText makeStudyCornerText(const StudyRecord &record, const DicomImageReader &reader, int frameIndex,
                                     const QSize &imageSize, double windowCenter, double windowWidth,
                                     int logicalIndex, int count, double zoomPercent, double angleDegrees)
{
    ViewerCornerText text;
    text.enabled = true;
    text.imageSize = QStringLiteral("%1 x %2").arg(imageSize.width()).arg(imageSize.height());
    text.windowLevel = QStringLiteral("WL: %1 WW: %2")
                           .arg(QString::number(windowCenter, 'f', 0), QString::number(windowWidth, 'f', 0));
    text.patientName = record.displayPatient();

    const QDate birth = QDate::fromString(record.patientBirthDate, QStringLiteral("yyyyMMdd"));
    const QDate acquired = QDate::fromString(record.studyDate, QStringLiteral("yyyyMMdd"));
    const QString currentAge = horosAgeAt(birth, QDate::currentDate());
    const QString acquisitionAge = horosAgeAt(birth, acquired);
    text.patientDetail = record.patientId;
    if (!currentAge.isEmpty() || !acquisitionAge.isEmpty()) {
        if (!text.patientDetail.isEmpty())
            text.patientDetail += QLatin1Char(' ');
        text.patientDetail += QStringLiteral("( %1 , %2 )")
                                  .arg(currentAge.isEmpty() ? QStringLiteral("-") : currentAge,
                                       acquisitionAge.isEmpty() ? QStringLiteral("-") : acquisitionAge);
    }
    text.studyDescription = record.studyDescription;
    text.seriesDescription = record.displaySeries();
    text.seriesId = record.seriesNumber;
    text.zoomAngle = QStringLiteral("Zoom: %1% Angle: %2").arg(qRound(zoomPercent)).arg(qRound(angleDegrees) % 360);

    const int safeFrame = std::clamp(frameIndex, 0, std::max(0, reader.frameCount() - 1));
    QString stackText;
    if (count > 2) {
        double first[3] = {}, second[3] = {}, last[3] = {};
        if (reader.framePositionAt(0, first)
            && reader.framePositionAt(std::min(2, count - 1), second)
            && reader.framePositionAt(count - 1, last)) {
            const double dx = last[0] - first[0];
            const double dy = last[1] - first[1];
            const double dz = last[2] - first[2];
            if (std::hypot(dx, std::hypot(dy, dz)) > 1e-3) {
                const QChar start = horosAxisLetter(dx, dy, dz);
                const QChar end = horosAxisLetter(-dx, -dy, -dz);
                const double pos = count > 0 ? double(logicalIndex) / double(count) : 0.0;
                if (pos < 0.4)
                    stackText = QStringLiteral(" %1 (%2 -> %3)").arg(start, start, end);
                else if (pos > 0.6)
                    stackText = QStringLiteral(" %1 (%2 -> %3)").arg(end, start, end);
                else
                    stackText = QStringLiteral(" (%1 -> %2)").arg(start, end);
            }
        }
    }
    if (count > 0)
        text.imagePosition = QStringLiteral("%1 : %2 / %3%4")
                                 .arg(record.seriesNumber.isEmpty() ? QStringLiteral("-") : record.seriesNumber)
                                 .arg(logicalIndex + 1)
                                 .arg(count)
                                 .arg(stackText);
    if (reader.frameCount() > 0)
        text.compression = compressionName(reader.tagValueAt(safeFrame, 0x0002, 0x0010));

    bool thicknessOk = false;
    const double thickness = reader.frameCount() > 0
        ? reader.tagValueAt(safeFrame, 0x0018, 0x0050).toDouble(&thicknessOk)
        : 0.0;
    const double location = reader.frameCount() > 0 ? reader.sliceLocationAt(safeFrame) : std::numeric_limits<double>::quiet_NaN();
    const bool locationOk = std::isfinite(location);
    if (thicknessOk && thickness != 0.0 && locationOk && location != 0.0) {
        if (thickness < 1.0) {
            text.thickness = QStringLiteral("%1 mm (%2 µm)")
                                 .arg(location, 0, 'f', 2)
                                 .arg(thickness * 1000.0, 0, 'f', 0);
        } else {
            text.thickness = QStringLiteral("%1 mm (%2 mm)")
                                 .arg(location, 0, 'f', 2)
                                 .arg(thickness, 0, 'f', 0);
        }
    }

    if (reader.frameCount() > 0) {
        const QString echoTime = reader.tagValueAt(safeFrame, 0x0018, 0x0081);
        const QString repetitionTime = reader.tagValueAt(safeFrame, 0x0018, 0x0080);
        if (!echoTime.isEmpty() || !repetitionTime.isEmpty()) {
            text.lowerRight << QStringLiteral("TE: %1 TR: %2")
                                   .arg(echoTime.isEmpty() ? QStringLiteral("-") : echoTime,
                                        repetitionTime.isEmpty() ? QStringLiteral("-") : repetitionTime);
        }
        const QString fieldStrength = reader.tagValueAt(safeFrame, 0x0018, 0x0087);
        if (!fieldStrength.isEmpty())
            text.lowerRight << QStringLiteral("FS: %1").arg(fieldStrength);

        QString acquiredDate = reader.tagValueAt(safeFrame, 0x0008, 0x0022);
        QString acquiredTime = reader.tagValueAt(safeFrame, 0x0008, 0x0032);
        if (acquiredDate.isEmpty()) {
            acquiredDate = record.seriesDate.isEmpty() ? record.studyDate : record.seriesDate;
            acquiredTime = record.seriesTime.isEmpty() ? record.studyTime : record.seriesTime;
        }
        const QString acquiredText = dicomDateTimeText(acquiredDate, acquiredTime);
        if (!acquiredText.isEmpty())
            text.lowerRight << acquiredText;

        QString institution = record.institutionName.trimmed();
        if (institution.isEmpty())
            institution = reader.tagValueAt(safeFrame, 0x0008, 0x0080).trimmed();
        QString uhid = record.patientId.trimmed();
        if (uhid.isEmpty())
            uhid = reader.tagValueAt(safeFrame, 0x0010, 0x0020).trimmed();
        QString accession = record.accessionNumber.trimmed();
        if (accession.isEmpty())
            accession = reader.tagValueAt(safeFrame, 0x0008, 0x0050).trimmed();
        text.lowerRight << (institution.isEmpty() ? QStringLiteral("Institution: -") : institution);
        text.lowerRight << QStringLiteral("UHID: %1").arg(uhid.isEmpty() ? QStringLiteral("-") : uhid);
        text.lowerRight << QStringLiteral("Accession: %1").arg(accession.isEmpty() ? QStringLiteral("-") : accession);
    }
    return text;
}

bool volumeMmToPatient(const DicomImageReader &reader, const DicomImageReader::VolumeData &volume,
                       double xMm, double yMm, double zMm, double patient[3])
{
    double origin[3] = {};
    double row[3] = {};
    double column[3] = {};
    const int lastFrame = std::max(0, reader.frameCount() - 1);
    const int originFrame = volume.stackReversed ? lastFrame : 0;
    const int nextFrame = volume.stackReversed ? std::max(0, lastFrame - 1) : std::min(1, lastFrame);
    if (!reader.framePositionAt(originFrame, origin) || !reader.frameOrientationAt(originFrame, row, column) || !volume.valid())
        return false;
    double normal[3] = {
        row[1] * column[2] - row[2] * column[1],
        row[2] * column[0] - row[0] * column[2],
        row[0] * column[1] - row[1] * column[0]
    };
    if (reader.frameCount() > 1) {
        double next[3] = {};
        if (reader.framePositionAt(nextFrame, next)) {
            const double dx = next[0] - origin[0];
            const double dy = next[1] - origin[1];
            const double dz = next[2] - origin[2];
            if (dx * normal[0] + dy * normal[1] + dz * normal[2] < 0.0) {
                normal[0] = -normal[0];
                normal[1] = -normal[1];
                normal[2] = -normal[2];
            }
        }
    }
    patient[0] = origin[0] + xMm * row[0] + yMm * column[0] + zMm * normal[0];
    patient[1] = origin[1] + xMm * row[1] + yMm * column[1] + zMm * normal[1];
    patient[2] = origin[2] + xMm * row[2] + yMm * column[2] + zMm * normal[2];
    return true;
}

void paintHorosRulers(QPainter &painter, int width, int height, double scaleX, double scaleY,
                      double columnSpacing, double rowSpacing)
{
    if (!(columnSpacing > 0.0) || !(rowSpacing > 0.0) || !(scaleX > 0.0) || !(scaleY > 0.0))
        return;
    const bool micron = columnSpacing * 1000.0 < 1.0;
    const double halfMm = micron ? 20.0 : 50.0;
    const double tickMm = micron ? 1.0 : 10.0;
    const int tickCount = micron ? 20 : 5;
    const int longEvery = micron ? 10 : 5;

    // Horos draws the rulers in backing pixels: line width 1 * screen factor,
    // 5/10 px ticks, 32 px from the left and 24 px above the bottom.
    const qreal dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
    const int pixelWidth = std::max(1, qRound(width * dpr));
    const int pixelHeight = std::max(1, qRound(height * dpr));
    const int xOffset = std::max(1, qRound(32.0 * dpr));
    const int yOffset = std::max(1, qRound(24.0 * dpr));
    const int shortTick = std::max(1, qRound(5.0 * dpr));
    const int longTick = std::max(shortTick + 1, qRound(10.0 * dpr));
    const int bottomY = pixelHeight - yOffset;
    const int leftX = xOffset;
    const int centerX = pixelWidth / 2;
    const int centerY = pixelHeight / 2;
    const double scaleXd = scaleX * dpr;
    const double scaleYd = scaleY * dpr;

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.scale(1.0 / dpr, 1.0 / dpr);
    QPen pen(QColor(0, 255, 0));
    pen.setWidthF(std::max<qreal>(1.0, dpr));
    pen.setCosmetic(true);
    painter.setPen(pen);

    const int halfX = qRound(halfMm / columnSpacing * scaleXd);
    const int halfY = qRound(halfMm / rowSpacing * scaleYd);
    painter.drawLine(centerX - halfX, bottomY, centerX + halfX, bottomY);
    painter.drawLine(leftX, centerY - halfY, leftX, centerY + halfY);
    for (int tick = -tickCount; tick <= tickCount; ++tick) {
        const int length = (tick % longEvery == 0) ? longTick : shortTick;
        const int x = centerX + qRound(tick * tickMm / columnSpacing * scaleXd);
        painter.drawLine(x, bottomY, x, bottomY - length);
        const int y = centerY + qRound(tick * tickMm / rowSpacing * scaleYd);
        painter.drawLine(leftX, y, leftX + length, y);
    }
    painter.restore();
}

void paintViewerCorners(QPainter &painter, const QRect &rect, const ViewerCornerText &text,
                        const QStringList &cursorLines)
{
    if (!text.enabled || rect.isEmpty())
        return;
    painter.save();
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    QFont font = painter.font();
    font.setPixelSize(11);
    painter.setFont(font);
    painter.setPen(QColor(236, 236, 236));
    const int lineHeight = 14;
    const qreal dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;

    int y = rect.top() + 16;
    for (const QString &line : cornerTopLeft(text, rect, dpr, cursorLines)) {
        painter.drawText(rect.left() + 8, y, line);
        y += lineHeight;
    }
    y = rect.top() + 16;
    for (const QString &line : cornerTopRight(text)) {
        const int textWidth = painter.fontMetrics().horizontalAdvance(line);
        painter.drawText(rect.right() - 8 - textWidth, y, line);
        y += lineHeight;
    }
    const QStringList lowerLeft = cornerLowerLeft(text);
    y = rect.bottom() - 22;
    for (int i = lowerLeft.size() - 1; i >= 0; --i) {
        painter.drawText(rect.left() + 8, y, lowerLeft.at(i));
        y -= lineHeight;
    }
    y = rect.bottom() - 22;
    for (int i = text.lowerRight.size() - 1; i >= 0; --i) {
        const QString &line = text.lowerRight.at(i);
        const int textWidth = painter.fontMetrics().horizontalAdvance(line);
        painter.drawText(rect.right() - 8 - textWidth, y, line);
        y -= lineHeight;
    }
    painter.restore();
}

void ViewerVtkCorners::ensureActors()
{
    if (m_topLeft)
        return;
    m_topLeft = vtkSmartPointer<vtkTextActor>::New();
    m_topRight = vtkSmartPointer<vtkTextActor>::New();
    m_lowerLeft = vtkSmartPointer<vtkTextActor>::New();
    m_lowerRight = vtkSmartPointer<vtkTextActor>::New();
    styleActor(m_topLeft, VTK_TEXT_LEFT);
    styleActor(m_topRight, VTK_TEXT_RIGHT);
    styleActor(m_lowerLeft, VTK_TEXT_LEFT);
    styleActor(m_lowerRight, VTK_TEXT_RIGHT);
    m_lowerLeft->GetTextProperty()->SetVerticalJustificationToBottom();
    m_lowerRight->GetTextProperty()->SetVerticalJustificationToBottom();
}

void ViewerVtkCorners::attach(vtkRenderer *renderer)
{
    ensureActors();
    if (!renderer || m_renderer == renderer)
        return;
    if (m_renderer) {
        m_renderer->RemoveActor2D(m_topLeft);
        m_renderer->RemoveActor2D(m_topRight);
        m_renderer->RemoveActor2D(m_lowerLeft);
        m_renderer->RemoveActor2D(m_lowerRight);
    }
    m_renderer = renderer;
    m_renderer->AddActor2D(m_topLeft);
    m_renderer->AddActor2D(m_topRight);
    m_renderer->AddActor2D(m_lowerLeft);
    m_renderer->AddActor2D(m_lowerRight);
}

void ViewerVtkCorners::setText(const ViewerCornerText &text, const QStringList &cursorLines, int pixelWidth,
                               int pixelHeight)
{
    ensureActors();
    const int width = std::max(1, pixelWidth);
    const int height = std::max(1, pixelHeight);
    const QRect logical(0, 0, width, height);
    m_topLeftText = cornerTopLeft(text, logical, 1.0, cursorLines).join(QLatin1Char('\n')).toUtf8();
    m_topRightText = cornerTopRight(text).join(QLatin1Char('\n')).toUtf8();
    m_lowerLeftText = cornerLowerLeft(text).join(QLatin1Char('\n')).toUtf8();
    m_lowerRightText = text.lowerRight.join(QLatin1Char('\n')).toUtf8();
    m_topLeft->SetInput(m_topLeftText.constData());
    m_topRight->SetInput(m_topRightText.constData());
    m_lowerLeft->SetInput(m_lowerLeftText.constData());
    m_lowerRight->SetInput(m_lowerRightText.constData());
    const double inset = 8.0;
    const double top = height - 8.0;
    const double bottom = 8.0;
    m_topLeft->SetPosition(inset, top);
    m_topRight->SetPosition(width - inset, top);
    m_lowerLeft->SetPosition(inset, bottom);
    m_lowerRight->SetPosition(width - inset, bottom);
}
