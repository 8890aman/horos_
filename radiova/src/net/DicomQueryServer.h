#pragma once

#include "../core/StudyRecord.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>
#include <vector>

class DcmDataset;

// Answers another machine's C-FIND, C-MOVE and C-GET from the local database.
// Built per request on the listener thread.
class DicomQueryServer
{
public:
    DicomQueryServer(const QString &databasePath, const QString &aeTitle);

    // C-FIND: one response identifier per match.
    std::vector<std::unique_ptr<DcmDataset>> find(DcmDataset &query) const;

    // Files named by a C-MOVE or C-GET identifier. Empty when the identifier
    // lacks the unique key of its level, so a blank request never returns
    // the whole database.
    QStringList files(DcmDataset &query) const;


private:
    QVector<StudyRecord> m_records;
    QString m_aeTitle;
};
