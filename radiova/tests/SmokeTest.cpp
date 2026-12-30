#include "../src/core/DicomScanner.h"
#include "../src/core/DicomImageReader.h"

#include <QCoreApplication>
#include <QDebug>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (app.arguments().size() < 2) {
        qWarning() << "usage: radiova-smoke-test <dicom-file-or-folder>";
        return 2;
    }

    const QVector<StudyRecord> records = DicomScanner::scanPaths({app.arguments().at(1)});
    qInfo() << "series" << records.size();
    if (records.isEmpty())
        return 1;

    for (const StudyRecord &record : records)
        qInfo() << record.displayPatient() << record.modality << record.displaySeries() << "files" << record.filePaths.size();

    DicomImageReader reader;
    if (!reader.loadSeries(records.first().filePaths)) {
        qWarning() << reader.errorString();
        return 1;
    }

    qInfo() << "frames" << reader.frameCount() << "size" << reader.imageSize()
            << "wc" << reader.defaultWindowCenter() << "ww" << reader.defaultWindowWidth();
    const QImage image = reader.frameAt(0, reader.defaultWindowCenter(), reader.defaultWindowWidth());
    qInfo() << "image null" << image.isNull() << "format" << image.format() << "bytes" << image.sizeInBytes();
    return image.isNull() ? 1 : 0;
}
