#include "PhaseGroups.h"

#include <QRegularExpression>
#include <QtConcurrent>

#include <gdcmReader.h>
#include <gdcmStringFilter.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace
{
const double kNone = std::numeric_limits<double>::quiet_NaN();

struct Slice
{
    QString path;
    bool placed = false;
    std::array<double, 6> orientation{};
    std::array<double, 3> position{};
    double z = 0.0; // along the slice normal
    double temporal = kNone, percent = kNone, trigger = kNone, reference = kNone;
    double acquired = kNone, content = kNone, acquisition = kNone;
    double echo = kNone, bValue = kNone;
    double described = kNone; // percent of a breath or heartbeat in the series name
    QString kernel, frameOfReference;
    int rows = 0, columns = 0;
};

using Key = double Slice::*;

// The order in which tags are believed. Each measures time directly.
struct TimeKey { Key key; const char *label; };
const TimeKey kTimeKeys[] = {
    {&Slice::percent, "%1 %"},          {&Slice::temporal, "Phase %1"},
    {&Slice::trigger, "%1 ms"},         {&Slice::reference, "%1 ms"},
    {&Slice::acquired, nullptr},        {&Slice::content, nullptr},
    {&Slice::acquisition, "Acquisition %1"},
    {&Slice::described, "%1 %"}, // last: a name is typed, not measured
};

double timeOfDay(const QString &text)
{
    if (text.size() < 6)
        return kNone;
    bool okH = false, okM = false, okS = false;
    const double seconds = text.left(2).toInt(&okH) * 3600.0 + text.mid(2, 2).toInt(&okM) * 60.0 + text.mid(4).toDouble(&okS);
    return okH && okM && okS ? seconds : kNone;
}

Slice readSlice(const QString &path)
{
    Slice slice;
    slice.path = path;
    gdcm::Reader reader;
    reader.SetFileName(path.toUtf8().constData());
    if (!reader.ReadUpToTag(gdcm::Tag(0x0054, 0x1301)))
        return slice;
    gdcm::StringFilter filter;
    filter.SetFile(reader.GetFile());
    const gdcm::DataSet &ds = reader.GetFile().GetDataSet();
    const auto text = [&](uint16_t group, uint16_t element) {
        const gdcm::Tag tag(group, element);
        return ds.FindDataElement(tag) ? QString::fromLatin1(filter.ToString(tag).c_str()).trimmed() : QString();
    };
    const auto number = [&](uint16_t group, uint16_t element) {
        bool ok = false;
        const double value = text(group, element).section(QLatin1Char('\\'), 0, 0).toDouble(&ok);
        return ok ? value : kNone;
    };
    const QStringList orientation = text(0x0020, 0x0037).split(QLatin1Char('\\'));
    const QStringList position = text(0x0020, 0x0032).split(QLatin1Char('\\'));
    slice.placed = orientation.size() == 6 && position.size() == 3;
    if (slice.placed) {
        for (int i = 0; i < 6; ++i)
            slice.orientation[i] = orientation[i].toDouble();
        for (int i = 0; i < 3; ++i)
            slice.position[i] = position[i].toDouble();
        const auto &o = slice.orientation;
        slice.z = slice.position[0] * (o[1] * o[5] - o[2] * o[4]) + slice.position[1] * (o[2] * o[3] - o[0] * o[5])
            + slice.position[2] * (o[0] * o[4] - o[1] * o[3]);
    }
    slice.temporal = number(0x0020, 0x0100);
    slice.percent = number(0x0020, 0x9241);
    slice.trigger = number(0x0018, 0x1060);
    slice.reference = number(0x0054, 0x1300);
    slice.acquired = timeOfDay(text(0x0008, 0x0032));
    slice.content = timeOfDay(text(0x0008, 0x0033));
    slice.acquisition = number(0x0020, 0x0012);
    slice.echo = number(0x0018, 0x0081);
    slice.bValue = number(0x0018, 0x9087);
    slice.kernel = text(0x0018, 0x1210);
    slice.frameOfReference = text(0x0020, 0x0052);
    slice.rows = int(std::max(0.0, std::isfinite(number(0x0028, 0x0010)) ? number(0x0028, 0x0010) : 0.0));
    slice.columns = int(std::max(0.0, std::isfinite(number(0x0028, 0x0011)) ? number(0x0028, 0x0011) : 0.0));
    return slice;
}

QVector<Slice> readSlices(const QStringList &paths)
{
    return QtConcurrent::blockingMapped<QVector<Slice>>(paths, readSlice);
}

bool sameOrientation(const Slice &a, const Slice &b)
{
    for (int i = 0; i < 6; ++i) {
        if (std::abs(a.orientation[i] - b.orientation[i]) > 1e-3)
            return false;
    }
    return true;
}

bool samePlace(const Slice &a, const Slice &b)
{
    for (int i = 0; i < 3; ++i) {
        if (std::abs(a.position[i] - b.position[i]) > 0.1)
            return false;
    }
    return true;
}

// All values present and different from each other.
bool distinct(const QVector<Slice> &slices, Key key)
{
    QVector<double> values;
    for (const Slice &slice : slices) {
        if (!std::isfinite(slice.*key))
            return false;
        values << slice.*key;
    }
    std::sort(values.begin(), values.end());
    return std::adjacent_find(values.cbegin(), values.cend()) == values.cend();
}

QString labelFor(const TimeKey &time, double value, double first, int number)
{
    if (time.label)
        return QString::fromLatin1(time.label).arg(QString::number(value, 'g', 6));
    double elapsed = value - first;
    if (elapsed < 0.0)
        elapsed += 24.0 * 3600.0; // past midnight
    return QStringLiteral("Phase %1, +%2 s").arg(number).arg(elapsed, 0, 'f', 1);
}

QVector<TimePhase> fail(QString *reason, const QString &text)
{
    if (reason)
        *reason = text;
    return {};
}

QVector<TimePhase> insideSeries(QVector<Slice> slices, QString *reason)
{
    std::stable_sort(slices.begin(), slices.end(), [](const Slice &a, const Slice &b) { return a.z < b.z; });
    QVector<QVector<Slice>> places;
    for (const Slice &slice : slices) {
        if (places.isEmpty() || !samePlace(places.last().first(), slice))
            places << QVector<Slice>();
        places.last() << slice;
    }
    const int repeats = places.first().size();
    if (repeats < 2 && std::all_of(places.cbegin(), places.cend(), [](const auto &p) { return p.size() == 1; }))
        return {}; // an ordinary stack; siblings may still be phases of it
    for (const QVector<Slice> &place : places) {
        if (place.size() != repeats)
            return fail(reason, QStringLiteral("Some slices of this series were scanned more often than others, so it cannot be split into complete phases."));
    }
    const auto everywhere = [&places](Key key) {
        return std::all_of(places.cbegin(), places.cend(), [key](const auto &p) { return distinct(p, key); });
    };
    if (everywhere(&Slice::echo) || everywhere(&Slice::bValue))
        return fail(reason, QStringLiteral("This series repeats its slices with different echo times or diffusion weighting, not over time."));

    for (const TimeKey &time : kTimeKeys) {
        if (!everywhere(time.key))
            continue;
        for (QVector<Slice> &place : places)
            std::sort(place.begin(), place.end(), [&](const Slice &a, const Slice &b) { return a.*time.key < b.*time.key; });
        QVector<TimePhase> phases(repeats);
        for (int i = 0; i < repeats; ++i) {
            const double value = places.first()[i].*time.key;
            phases[i].label = labelFor(time, value, places.first().first().*time.key, i + 1);
            for (const QVector<Slice> &place : places)
                phases[i].files << place[i].path;
        }
        return phases;
    }
    return fail(reason, QStringLiteral("This series repeats its slices, but the files do not say when each was scanned."));
}

QString withoutNumbers(QString name)
{
    static const QRegularExpression numbers(QStringLiteral("[0-9.,%]+"));
    return name.remove(numbers).simplified().toLower();
}

// Gated CT often names the phase only in the series description, such as
// "Gated, 40.0%". Percentages of a reconstruction setting are not times.
double describedPercent(const QString &description, QString *rest)
{
    static const QRegularExpression percent(QStringLiteral("(\\d+(?:\\.\\d+)?)\\s*%"));
    static const QRegularExpression gated(QStringLiteral("gated|gating|phase|4d|resp|breath|cardiac|\\brr\\b|r-r"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression setting(QStringLiteral("asir|safire|admire|dlir|idose|aidr|iterat|blend|\\bir\\b"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = percent.match(description);
    if (!match.hasMatch() || percent.match(description, match.capturedEnd()).hasMatch()
        || !description.contains(gated) || description.contains(setting))
        return kNone;
    const double value = match.captured(1).toDouble();
    *rest = description.left(match.capturedStart()) + description.mid(match.capturedEnd());
    return value <= 100.0 ? value : kNone;
}

QVector<TimePhase> acrossSeries(const StudyRecord &record, const QVector<Slice> &own,
                                const QVector<StudyRecord> &related, QString *reason)
{
    struct Member { StudyRecord series; QVector<Slice> slices; };
    QVector<Member> members{{record, own}};
    const auto byZ = [](const Slice &a, const Slice &b) { return a.z < b.z; };
    std::sort(members[0].slices.begin(), members[0].slices.end(), byZ);
    const QVector<Slice> base = members[0].slices;
    for (const StudyRecord &series : related) {
        if (series.seriesKey == record.seriesKey || series.studyInstanceUid != record.studyInstanceUid
            || series.modality != record.modality || series.imageCount() != record.imageCount()
            || withoutNumbers(series.seriesDescription) != withoutNumbers(record.seriesDescription))
            continue;
        QVector<Slice> slices = readSlices(series.filePaths);
        std::sort(slices.begin(), slices.end(), byZ);
        bool same = slices.size() == base.size();
        for (int i = 0; same && i < slices.size(); ++i) {
            const Slice &a = base[i], &b = slices[i];
            same = b.placed && samePlace(a, b) && sameOrientation(a, b) && a.rows == b.rows && a.columns == b.columns
                && a.kernel == b.kernel && a.frameOfReference == b.frameOfReference;
        }
        if (same)
            members << Member{series, slices};
    }
    if (members.size() < 2)
        return fail(reason, QStringLiteral("This series has one time point, and no other series of the study repeats its slices at another time."));

    QString name;
    describedPercent(record.seriesDescription, &name);
    for (Member &member : members) {
        QString rest;
        const double percent = describedPercent(member.series.seriesDescription, &rest);
        if (rest == name)
            member.slices.first().described = percent;
    }

    for (const TimeKey &time : kTimeKeys) {
        QVector<Slice> firsts;
        for (const Member &member : members)
            firsts << member.slices.first();
        // Acquisition numbers restart in every series, so they prove nothing here.
        if (time.key == &Slice::acquisition || time.key == &Slice::content || !distinct(firsts, time.key))
            continue;
        std::sort(members.begin(), members.end(), [&](const Member &a, const Member &b) {
            return a.slices.first().*time.key < b.slices.first().*time.key;
        });
        QVector<TimePhase> phases;
        for (const Member &member : members) {
            TimePhase phase;
            phase.label = labelFor(time, member.slices.first().*time.key, members.first().slices.first().*time.key, phases.size() + 1);
            for (const Slice &slice : member.slices)
                phase.files << slice.path;
            phases << phase;
        }
        return phases;
    }
    return fail(reason, QStringLiteral("Other series show the same slices, but they come from the same scan, not from another time."));
}
}

QVector<TimePhase> PhaseGroups::find(const StudyRecord &record, const QVector<StudyRecord> &related, QString *reason)
{
    const QVector<Slice> slices = readSlices(record.filePaths);
    if (slices.isEmpty())
        return fail(reason, QStringLiteral("This series has no images."));
    for (const Slice &slice : slices) {
        if (!slice.placed || !sameOrientation(slice, slices.first()))
            return fail(reason, QStringLiteral("The images of this series are not one stack of parallel slices."));
    }
    QString inside;
    const QVector<TimePhase> phases = insideSeries(slices, &inside);
    if (!phases.isEmpty())
        return phases;
    if (!inside.isEmpty())
        return fail(reason, inside);
    return acrossSeries(record, slices, related, reason);
}
