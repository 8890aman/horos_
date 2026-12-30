#include "DicomPrintJob.h"

#include "DicomImageReader.h"

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dctk.h>
#include <dcmtk/dcmnet/diutil.h>
#include <dcmtk/dcmpstat/dvpspr.h>

#include <QImage>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPrinter>
#include <QSettings>

#include <cmath>
#include <memory>

namespace
{
// One image as it goes onto the film: grayscale, square pixels, with enough
// identification burned in that a loose film can't be mistaken for another
// patient's.
QImage filmImage(const DicomImageReader &reader, const StudyRecord &record, int frame)
{
    QImage image = reader.frameAt(frame, reader.defaultWindowCenter(), reader.defaultWindowWidth());
    if (image.isNull())
        return image;
    double aspect = 1.0;
    if (record.rowSpacing > 0.0 && record.columnSpacing > 0.0)
        aspect = record.rowSpacing / record.columnSpacing;
    const int width = std::max(1024, image.width());
    const int height = std::max(1, int(std::lround(double(image.height()) * width / image.width() * aspect)));
    image = image.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                .convertToFormat(QImage::Format_Grayscale8);

    QPainter painter(&image);
    QFont font;
    font.setPixelSize(std::max(18, width / 40));
    painter.setFont(font);
    const QStringList lines{
        record.displayPatient(),
        QStringLiteral("ID %1").arg(record.patientId),
        QStringLiteral("%1  %2").arg(record.displayDate(), record.modality),
        record.displayStudy(),
        record.displaySeries(),
        QStringLiteral("Im %1/%2   WL %3 WW %4").arg(frame + 1).arg(reader.frameCount())
            .arg(std::lround(reader.defaultWindowCenter())).arg(std::lround(reader.defaultWindowWidth()))};
    const int step = painter.fontMetrics().height();
    for (int i = 0; i < lines.size(); ++i) {
        const QPoint at(12, 12 + painter.fontMetrics().ascent() + i * step);
        painter.setPen(Qt::black);
        painter.drawText(at + QPoint(2, 2), lines[i]);
        painter.setPen(Qt::white);
        painter.drawText(at, lines[i]);
    }
    return image;
}

OFString newUid()
{
    char uid[100];
    return dcmGenerateUniqueIdentifier(uid, SITE_INSTANCE_UID_ROOT);
}

void reference(DcmDataset &dataset, const DcmTagKey &sequence, const char *sopClass, const OFString &instance)
{
    DcmItem *item = nullptr;
    if (dataset.findOrCreateSequenceItem(sequence, item, -2).good()) {
        item->putAndInsertString(DCM_ReferencedSOPClassUID, sopClass);
        item->putAndInsertString(DCM_ReferencedSOPInstanceUID, instance.c_str());
    }
}

// Status 0 and the print warnings (0xB6xx, 0x0107, 0x0116) mean it was done.
bool accepted(Uint16 status)
{
    return status == STATUS_Success || (status & 0xf000) == 0xb000 || status == 0x0107 || status == 0x0116;
}

QString failed(const char *step, const OFCondition &condition, Uint16 status)
{
    if (condition.bad())
        return QStringLiteral("Printer did not answer while %1: %2").arg(QLatin1String(step), QLatin1String(condition.text()));
    return QStringLiteral("Printer refused while %1 (status 0x%2).").arg(QLatin1String(step))
        .arg(status, 4, 16, QLatin1Char('0'));
}
}

QVector<DicomPrintJob::Printer> DicomPrintJob::configuredPrinters()
{
    QVector<Printer> printers;
    QSettings settings;
    const int count = settings.beginReadArray(QStringLiteral("print/printers"));
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        Printer printer;
        printer.name = settings.value(QStringLiteral("name")).toString();
        printer.host = settings.value(QStringLiteral("host")).toString().trimmed();
        printer.port = settings.value(QStringLiteral("port"), 104).toInt();
        printer.aeTitle = settings.value(QStringLiteral("aeTitle")).toString().trimmed();
        if (!printer.host.isEmpty() && !printer.aeTitle.isEmpty() && printer.port > 0 && printer.port < 65536)
            printers << printer;
    }
    settings.endArray();
    return printers;
}

DicomPrintJob::Film DicomPrintJob::defaultFilm()
{
    // Indexes are those of the combo boxes in Preferences > Printing.
    static const int formats[][2] = {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 3}, {2, 4}};
    static const char *const orientations[] = {"PORTRAIT", "LANDSCAPE"};
    static const char *const sizes[] = {"8INX10IN", "8_5INX11IN", "10INX12IN", "10INX14IN", "11INX14IN", "14INX17IN", "A4", "A3"};
    static const char *const destinations[] = {"PROCESSOR", "MAGAZINE"};
    static const char *const priorities[] = {"HIGH", "MED", "LOW"};
    static const char *const media[] = {"BLUE FILM", "CLEAR FILM", "PAPER"};
    const QSettings settings;
    const auto index = [&settings](const char *key, int fallback, int count) {
        return std::clamp(settings.value(QLatin1String(key), fallback).toInt(), 0, count - 1);
    };
    Film film;
    const int format = index("print/format", 2, 6);
    film.columns = formats[format][0];
    film.rows = formats[format][1];
    film.orientation = QLatin1String(orientations[index("print/orientation", 1, 2)]);
    film.size = QLatin1String(sizes[index("print/filmSize", 2, 8)]);
    film.destination = QLatin1String(destinations[index("print/destination", 1, 2)]);
    film.priority = QLatin1String(priorities[index("print/priority", 2, 3)]);
    film.medium = QLatin1String(media[index("print/medium", 2, 3)]);
    film.copies = std::clamp(settings.value(QStringLiteral("print/copies"), 1).toInt(), 1, 99);
    return film;
}

QString DicomPrintJob::print(const Printer &printer, const QString &callingAeTitle, const StudyRecord &record,
                             const QVector<int> &frames, const Film &film, const ProgressCallback &progress,
                             const std::atomic<bool> *cancel)
{
    DicomImageReader reader;
    if (!reader.loadSeries(record.filePaths) || reader.frameCount() <= 0)
        return QStringLiteral("Could not load series for printing: %1").arg(reader.errorString());

    DVPSPrintMessageHandler link;
    link.setTimeout(DIMSE_NONBLOCKING, 60);
    OFCondition condition = link.negotiateAssociation(nullptr, callingAeTitle.toLatin1().constData(),
        printer.aeTitle.toLatin1().constData(), printer.host.toUtf8().constData(), printer.port, ASC_AF_Default,
        ASC_DEFAULTMAXPDU, OFFalse, OFFalse, OFFalse);
    if (condition.bad())
        return QStringLiteral("Could not connect to printer %1 (%2@%3:%4): %5")
            .arg(printer.name, printer.aeTitle, printer.host).arg(printer.port).arg(QLatin1String(condition.text()));

    Uint16 status = 0;
    DcmDataset *reply = nullptr;
    // Takes ownership of the last reply so no path leaks it.
    const auto keep = [&reply]() {
        std::unique_ptr<DcmDataset> owned(reply);
        reply = nullptr;
        return owned;
    };
    const auto abort = [&link](const QString &why) {
        link.abortAssociation();
        return why;
    };

    DcmDataset session;
    session.putAndInsertString(DCM_NumberOfCopies, QByteArray::number(film.copies).constData());
    session.putAndInsertString(DCM_PrintPriority, film.priority.toLatin1().constData());
    session.putAndInsertString(DCM_MediumType, film.medium.toLatin1().constData());
    session.putAndInsertString(DCM_FilmDestination, film.destination.toLatin1().constData());
    OFString sessionUid = newUid();
    condition = link.createRQ(UID_BasicFilmSessionSOPClass, sessionUid, &session, status, reply);
    keep();
    if (condition.bad() || !accepted(status))
        return abort(failed("creating the film session", condition, status));

    const int perFilm = std::max(1, film.columns * film.rows);
    for (int first = 0; first < frames.size(); first += perFilm) {
        DcmDataset box;
        box.putAndInsertString(DCM_ImageDisplayFormat,
                               QStringLiteral("STANDARD\\%1,%2").arg(film.columns).arg(film.rows).toLatin1().constData());
        box.putAndInsertString(DCM_FilmOrientation, film.orientation.toLatin1().constData());
        box.putAndInsertString(DCM_FilmSizeID, film.size.toLatin1().constData());
        reference(box, DCM_ReferencedFilmSessionSequence, UID_BasicFilmSessionSOPClass, sessionUid);
        OFString boxUid = newUid();
        condition = link.createRQ(UID_BasicFilmBoxSOPClass, boxUid, &box, status, reply);
        const std::unique_ptr<DcmDataset> created = keep();
        if (condition.bad() || !accepted(status) || !created)
            return abort(failed("creating a film", condition, status));

        for (int position = 0; position < perFilm && first + position < frames.size(); ++position) {
            if (cancel && cancel->load())
                return abort(QStringLiteral("Printing cancelled."));
            DcmItem *imageBox = nullptr;
            const char *imageBoxClass = nullptr;
            const char *imageBoxUid = nullptr;
            if (created->findAndGetSequenceItem(DCM_ReferencedImageBoxSequence, imageBox, position).bad()
                || imageBox->findAndGetString(DCM_ReferencedSOPClassUID, imageBoxClass).bad()
                || imageBox->findAndGetString(DCM_ReferencedSOPInstanceUID, imageBoxUid).bad()
                || !imageBoxClass || !imageBoxUid)
                return abort(QStringLiteral("Printer offered fewer image positions than the chosen layout."));

            const QImage image = filmImage(reader, record, frames[first + position]);
            if (image.isNull())
                return abort(QStringLiteral("Could not render image %1.").arg(frames[first + position] + 1));
            QByteArray pixels;
            pixels.reserve(image.width() * image.height() + 1);
            for (int y = 0; y < image.height(); ++y)
                pixels.append(reinterpret_cast<const char *>(image.constScanLine(y)), image.width());
            if (pixels.size() % 2)
                pixels.append('\0');

            DcmDataset content;
            content.putAndInsertUint16(DCM_ImageBoxPosition, Uint16(position + 1));
            DcmItem *picture = nullptr;
            content.findOrCreateSequenceItem(DCM_BasicGrayscaleImageSequence, picture, -2);
            picture->putAndInsertUint16(DCM_SamplesPerPixel, 1);
            picture->putAndInsertString(DCM_PhotometricInterpretation, "MONOCHROME2");
            picture->putAndInsertUint16(DCM_Rows, Uint16(image.height()));
            picture->putAndInsertUint16(DCM_Columns, Uint16(image.width()));
            picture->putAndInsertUint16(DCM_BitsAllocated, 8);
            picture->putAndInsertUint16(DCM_BitsStored, 8);
            picture->putAndInsertUint16(DCM_HighBit, 7);
            picture->putAndInsertUint16(DCM_PixelRepresentation, 0);
            picture->putAndInsertUint8Array(DCM_PixelData, reinterpret_cast<const Uint8 *>(pixels.constData()),
                                            static_cast<unsigned long>(pixels.size()));
            condition = link.setRQ(imageBoxClass, imageBoxUid, &content, status, reply);
            keep();
            if (condition.bad() || !accepted(status))
                return abort(failed("sending an image", condition, status));
            if (progress)
                progress(first + position + 1, frames.size());
        }

        condition = link.actionRQ(UID_BasicFilmBoxSOPClass, boxUid.c_str(), 1, nullptr, status, reply);
        keep();
        if (condition.bad() || !accepted(status))
            return abort(failed("printing a film", condition, status));
        link.deleteRQ(UID_BasicFilmBoxSOPClass, boxUid.c_str(), status);
    }
    link.deleteRQ(UID_BasicFilmSessionSOPClass, sessionUid.c_str(), status);
    link.releaseAssociation();
    return {};
}

QString DicomPrintJob::printToPdf(const StudyRecord &record, const QVector<int> &frames, const Film &film,
                                  const QString &destPath, const ProgressCallback &progress,
                                  const std::atomic<bool> *cancel)
{
    DicomImageReader reader;
    if (!reader.loadSeries(record.filePaths) || reader.frameCount() <= 0)
        return QStringLiteral("Could not load series for printing: %1").arg(reader.errorString());

    static const QHash<QString, QPageSize::PageSizeId> standard{
        {QStringLiteral("A4"), QPageSize::A4}, {QStringLiteral("A3"), QPageSize::A3},
        {QStringLiteral("8_5INX11IN"), QPageSize::Letter}};
    QPageSize page;
    if (standard.contains(film.size)) {
        page = QPageSize(standard.value(film.size));
    } else { // "10INX12IN"
        const QStringList sides = film.size.split(QStringLiteral("INX"));
        page = QPageSize(QSizeF(sides.value(0).toDouble(), sides.value(1).chopped(2).toDouble()), QPageSize::Inch);
    }

    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(destPath);
    printer.setPageSize(page);
    printer.setPageOrientation(film.orientation == QLatin1String("LANDSCAPE") ? QPageLayout::Landscape
                                                                              : QPageLayout::Portrait);
    QPainter painter;
    if (!painter.begin(&printer))
        return QStringLiteral("Could not write %1").arg(destPath);

    const int columns = std::max(1, film.columns);
    const int perPage = columns * std::max(1, film.rows);
    for (int i = 0; i < frames.size(); ++i) {
        if (cancel && cancel->load())
            return QStringLiteral("Printing cancelled.");
        const int slot = i % perPage;
        if (i > 0 && slot == 0)
            printer.newPage();
        const QRect area = painter.viewport();
        if (slot == 0)
            painter.fillRect(area, Qt::black);
        const int cellW = area.width() / columns;
        const int cellH = area.height() / std::max(1, film.rows);
        const QRect cell((slot % columns) * cellW, (slot / columns) * cellH, cellW, cellH);
        const QImage image = filmImage(reader, record, frames[i]);
        if (!image.isNull()) {
            const QSize size = image.size().scaled(cell.size(), Qt::KeepAspectRatio);
            painter.drawImage(QRect(cell.center() - QPoint(size.width() / 2, size.height() / 2), size), image);
        }
        if (progress)
            progress(i + 1, frames.size());
    }
    painter.end();
    return {};
}
