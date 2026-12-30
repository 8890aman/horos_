#pragma once

#include "StudyRecord.h"

#include <QString>
#include <QStringList>
#include <QVector>

// One moment of a 4D examination: the same slices, scanned again.
struct TimePhase
{
    QString label;
    QStringList files; // bottom to top along the slice normal
};

class PhaseGroups
{
public:
    // Time phases of `record`, either repeated positions inside it or sibling
    // series of the same study that cover the same slices at another time.
    // Empty when the images prove no time dimension; `reason` then says why.
    static QVector<TimePhase> find(const StudyRecord &record, const QVector<StudyRecord> &related,
                                   QString *reason = nullptr);
};
