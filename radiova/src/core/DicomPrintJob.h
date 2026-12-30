#pragma once

#include "StudyRecord.h"

#include <QString>
#include <QVector>

#include <atomic>
#include <functional>

// Film printing: DICOM Basic Grayscale Print Management to a film printer, or
// the same film sheets as a PDF.
class DicomPrintJob
{
public:
    struct Printer
    {
        QString name;
        QString host;
        int port = 104;
        QString aeTitle;
    };

    // Values are the DICOM defined terms for the film session and film box.
    struct Film
    {
        int columns = 2;
        int rows = 1;
        QString orientation = QStringLiteral("LANDSCAPE");
        QString size = QStringLiteral("10INX12IN");
        QString medium = QStringLiteral("PAPER");
        QString destination = QStringLiteral("MAGAZINE");
        QString priority = QStringLiteral("LOW");
        int copies = 1;
    };

    using ProgressCallback = std::function<void(int done, int total)>;

    // Printers entered in Preferences > Printing.
    static QVector<Printer> configuredPrinters();
    // Film settings chosen in Preferences > Printing.
    static Film defaultFilm();

    // Prints the given frames of the series. Returns an empty string on success.
    // Safe to call from a worker thread.
    static QString print(const Printer &printer, const QString &callingAeTitle, const StudyRecord &record,
                         const QVector<int> &frames, const Film &film, const ProgressCallback &progress = {},
                         const std::atomic<bool> *cancel = nullptr);

    static QString printToPdf(const StudyRecord &record, const QVector<int> &frames, const Film &film,
                              const QString &destPath, const ProgressCallback &progress = {},
                              const std::atomic<bool> *cancel = nullptr);
};
