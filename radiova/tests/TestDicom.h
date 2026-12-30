#pragma once

// Writes small made-up DICOM images, so the tests need no patient data.

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dctk.h>

#include <QByteArray>
#include <QMap>
#include <QString>

#include <array>
#include <functional>
#include <vector>

struct TestImage
{
    QString sopClass = QStringLiteral(UID_CTImageStorage);
    QString modality = QStringLiteral("CT");
    QString patient = QStringLiteral("TEST^FUSION");
    QString patientId = QStringLiteral("T-1");
    QString study = QStringLiteral("1.2.826.0.1.3680043.9.7777.1");
    QString series = QStringLiteral("1.2.826.0.1.3680043.9.7777.1.1");
    QString frameOfReference = QStringLiteral("1.2.826.0.1.3680043.9.7777.9");
    QString description = QStringLiteral("Test");
    int seriesNumber = 1;
    int instance = 1;
    int columns = 16;
    int rows = 16;
    double dx = 1.0; // between columns
    double dy = 1.0; // between rows
    std::array<double, 3> position{0, 0, 0};
    std::array<double, 6> orientation{1, 0, 0, 0, 1, 0};
    double slope = 1.0;
    // Value of a pixel, by patient position.
    std::function<double(double, double, double)> value = [](double, double, double) { return 0.0; };
    QMap<QString, QString> extra; // "gggg,eeee" to value

    QString sopInstance() const { return QStringLiteral("%1.%2").arg(series).arg(instance); }

    bool write(const QString &path) const
    {
        DcmFileFormat file;
        DcmDataset *ds = file.getDataset();
        const auto put = [ds](const DcmTagKey &tag, const QString &text) {
            ds->putAndInsertString(tag, text.toUtf8().constData());
        };
        put(DCM_SOPClassUID, sopClass);
        put(DCM_SOPInstanceUID, sopInstance());
        put(DCM_StudyInstanceUID, study);
        put(DCM_SeriesInstanceUID, series);
        put(DCM_FrameOfReferenceUID, frameOfReference);
        put(DCM_Modality, modality);
        put(DCM_PatientName, patient);
        put(DCM_PatientID, patientId);
        put(DCM_StudyDate, QStringLiteral("20260101"));
        put(DCM_StudyTime, QStringLiteral("100000"));
        put(DCM_StudyDescription, QStringLiteral("Test study"));
        put(DCM_SeriesDescription, description);
        put(DCM_SeriesNumber, QString::number(seriesNumber));
        put(DCM_InstanceNumber, QString::number(instance));
        put(DCM_PixelSpacing, QStringLiteral("%1\\%2").arg(dy).arg(dx));
        put(DCM_ImagePositionPatient, QStringLiteral("%1\\%2\\%3").arg(position[0]).arg(position[1]).arg(position[2]));
        QStringList direction;
        for (double d : orientation)
            direction << QString::number(d);
        put(DCM_ImageOrientationPatient, direction.join(QLatin1Char('\\')));
        put(DCM_RescaleSlope, QString::number(slope));
        put(DCM_RescaleIntercept, QStringLiteral("0"));
        put(DCM_PhotometricInterpretation, QStringLiteral("MONOCHROME2"));
        ds->putAndInsertUint16(DCM_SamplesPerPixel, 1);
        ds->putAndInsertUint16(DCM_Rows, Uint16(rows));
        ds->putAndInsertUint16(DCM_Columns, Uint16(columns));
        ds->putAndInsertUint16(DCM_BitsAllocated, 16);
        ds->putAndInsertUint16(DCM_BitsStored, 16);
        ds->putAndInsertUint16(DCM_HighBit, 15);
        ds->putAndInsertUint16(DCM_PixelRepresentation, 1);
        for (auto it = extra.cbegin(); it != extra.cend(); ++it) {
            const DcmTagKey tag(Uint16(it.key().left(4).toUInt(nullptr, 16)), Uint16(it.key().mid(5).toUInt(nullptr, 16)));
            put(tag, it.value());
        }
        std::vector<Uint16> pixels;
        for (int y = 0; y < rows; ++y) {
            for (int x = 0; x < columns; ++x) {
                const double u = x * dx, v = y * dy;
                const double stored = value(position[0] + orientation[0] * u + orientation[3] * v,
                                            position[1] + orientation[1] * u + orientation[4] * v,
                                            position[2] + orientation[2] * u + orientation[5] * v) / slope;
                pixels.push_back(Uint16(Sint16(stored)));
            }
        }
        ds->putAndInsertUint16Array(DCM_PixelData, pixels.data(), static_cast<unsigned long>(pixels.size()));
        return file.saveFile(path.toLocal8Bit().constData(), EXS_LittleEndianExplicit).good();
    }
};
