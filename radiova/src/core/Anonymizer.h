#pragma once

#include "StudyRecord.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

// Creates anonymized copies of a record's DICOM files inside a destination
// directory. Originals are never modified. One Anonymizer gives a UID the same
// new value every time, so the series of a study stay together.
class Anonymizer : public QObject
{
    Q_OBJECT

public:
    struct Options
    {
        bool keepDates = false;        // keep Study/Series/Acquisition/Content dates+times
        bool keepUIDs = false;         // keep original UIDs; otherwise remap consistently
        bool removePrivateTags = true; // strip every private tag
        QString patientName;           // default "ANONYMOUS" when empty
        QString patientId;             // default "ANON" when empty
        QString accessionNumber;       // emptied when empty
        QString patientBirthDate;      // emptied when empty
        QString institutionName;       // emptied when empty
    };

    struct TagPreview { QString tag; QString before; QString after; };

    using ProgressCallback = std::function<void(int done, int total, const QString &path)>;

    explicit Anonymizer(QObject *parent = nullptr);

    // Anonymizes every file of record.filePaths into destDir under new file
    // names. Returns an empty string on success, else what was left out.
    QString anonymize(const StudyRecord &record, const Options &options, const QString &destDir,
                      const ProgressCallback &progress = {});

    // Before -> after preview of the identifying tags, for UI display.
    static QVector<TagPreview> previewTags(const StudyRecord &record, const Options &options);

signals:
    void progress(int done, int total, const QString &path);
    void finished(int fileCount);
    void failed(const QString &error);

private:
    QString replacementUid(const QString &uid);
    QString anonymizeFile(const QString &path, const Options &options, const QString &destination);

    QHash<QString, QString> m_uids;
};
