#pragma once

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QStringList>

struct StudyRecord
{
    QString patientName;
    QString patientId;
    QString studyDate;
    QString modality;
    QString studyDescription;
    QString seriesDescription;
    QString patientAge;
    QString patientBirthDate;
    QString accessionNumber;
    QString studyId;
    QString referringPhysician;
    QString performingPhysician;
    QString institutionName;
    QString studyInstanceUid;
    QString seriesInstanceUid;
    QString seriesKey;
    QString studyTime;      // (0008,0030) Study Time, "HHMMSS[.frac]"
    QString seriesNumber;   // (0020,0011) Series Number, shown in the Horos ID column on series rows
    QString seriesDate;     // (0008,0021) Series Date
    QString seriesTime;     // (0008,0031) Series Time
    QString comments;       // Radiova-side user comment, stored in the DB only
    bool locked = false;    // Radiova-side write protection, stored in the DB only
    QString dateAdded;      // ISO date/time the series entered the database
    QString dateOpened;     // ISO date/time the series was last opened in a viewer
    QStringList filePaths;
    int rows = 0;
    int columns = 0;
    double rowSpacing = 1.0;
    double columnSpacing = 1.0;

    int imageCount() const { return filePaths.size(); }

    QString displayPatient() const
    {
        if (patientName.isEmpty())
            return QStringLiteral("Unknown patient");
        QString display = patientName;
        display.replace(QLatin1Char('^'), QStringLiteral(" "));
        return display.simplified();
    }

    QString displayDate() const
    {
        const QDate date = QDate::fromString(studyDate, QStringLiteral("yyyyMMdd"));
        return date.isValid() ? date.toString(Qt::ISODate) : studyDate;
    }

    // Combined Study Date + Study Time as a QDateTime (invalid if no usable date).
    QDateTime studyDateTime() const
    {
        const QDate date = QDate::fromString(studyDate, QStringLiteral("yyyyMMdd"));
        if (!date.isValid())
            return {};
        const QTime time = QTime::fromString(studyTime.left(6), QStringLiteral("HHmmss"));
        return QDateTime(date, time.isValid() ? time : QTime(0, 0));
    }

    bool isRtStruct() const
    {
        return modality.compare(QStringLiteral("RTSTRUCT"), Qt::CaseInsensitive) == 0;
    }

    QString displayBirthDate() const
    {
        const QDate date = QDate::fromString(patientBirthDate, QStringLiteral("yyyyMMdd"));
        return date.isValid() ? date.toString(Qt::ISODate) : patientBirthDate;
    }

    QString displayStudy() const
    {
        return studyDescription.isEmpty() ? QStringLiteral("Unnamed study") : studyDescription;
    }

    QString displaySeries() const
    {
        return seriesDescription.isEmpty() ? QStringLiteral("Unnamed series") : seriesDescription;
    }
};
