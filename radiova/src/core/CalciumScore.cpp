#include "CalciumScore.h"

#include <QSet>

#include <algorithm>
#include <cmath>

QString CalciumScore::arteryName(int artery)
{
    static const char *names[] = {"Left main", "LAD", "Circumflex", "Right coronary"};
    return artery >= 0 && artery < ArteryCount ? QString::fromLatin1(names[artery]) : QString();
}

int CalciumScore::densityFactor(int maximum)
{
    return maximum < kThreshold ? 0 : maximum < 200 ? 1 : maximum < 300 ? 2 : maximum < 400 ? 3 : 4;
}

CalciumScore::Region CalciumScore::regionAt(int slice, int seed) const
{
    Region region;
    region.slice = slice;
    if (valueAt(slice, seed) < kThreshold)
        return region;
    std::vector<char> seen(size_t(m_volume.width) * m_volume.height, 0);
    QVector<int> open{seed};
    seen[size_t(seed)] = 1;
    while (!open.isEmpty()) {
        const int pixel = open.takeLast();
        region.pixels << pixel;
        region.maximum = std::max(region.maximum, valueAt(slice, pixel));
        const int x = pixel % m_volume.width, y = pixel / m_volume.width;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= m_volume.width || ny >= m_volume.height)
                    continue;
                const int next = ny * m_volume.width + nx;
                if (seen[size_t(next)] || valueAt(slice, next) < kThreshold)
                    continue;
                seen[size_t(next)] = 1;
                open << next;
            }
        }
    }
    region.area = region.pixels.size() * m_volume.spacingX * m_volume.spacingY;
    return region;
}

CalciumScore::Plaque CalciumScore::plaqueAt(int slice, int x, int y, QString *note) const
{
    const auto say = [note](const QString &text) {
        if (note)
            *note = text;
    };
    say({});
    if (!m_volume.valid() || slice < 0 || slice >= m_volume.depth || x < 0 || y < 0 || x >= m_volume.width || y >= m_volume.height)
        return {};
    const Region first = regionAt(slice, y * m_volume.width + x);
    if (first.pixels.isEmpty()) {
        say(QStringLiteral("Nothing above %1 HU here.").arg(int(kThreshold)));
        return {};
    }
    if (first.area < kMinimumArea) {
        say(QStringLiteral("Smaller than 1 mm², so it counts as noise."));
        return {};
    }
    if (first.area > kLargestArea) {
        say(QStringLiteral("This is far larger than a plaque. It is probably bone or contrast."));
        return {};
    }

    Plaque plaque;
    plaque.regions << first;
    QHash<int, QSet<int>> taken;
    taken[slice] = QSet<int>(first.pixels.begin(), first.pixels.end());
    double volume = first.area * m_volume.spacingZ;
    for (qsizetype i = 0; i < plaque.regions.size(); ++i) {
        const Region current = plaque.regions[i];
        for (const int next : {current.slice - 1, current.slice + 1}) {
            if (next < 0 || next >= m_volume.depth)
                continue;
            for (const int pixel : current.pixels) {
                if (valueAt(next, pixel) < kThreshold || taken[next].contains(pixel))
                    continue;
                const Region found = regionAt(next, pixel);
                volume += found.area * m_volume.spacingZ;
                if (found.area > kLargestArea || volume > kLargestPlaque) {
                    say(QStringLiteral("In other slices this joins something large, probably bone, so only this slice was taken."));
                    plaque.regions = {first};
                    return plaque;
                }
                taken[next].unite(QSet<int>(found.pixels.begin(), found.pixels.end()));
                if (found.area >= kMinimumArea)
                    plaque.regions << found;
            }
        }
    }
    std::sort(plaque.regions.begin(), plaque.regions.end(), [](const Region &a, const Region &b) { return a.slice < b.slice; });
    return plaque;
}

bool CalciumScore::toggle(int slice, int x, int y, int artery, QString *note)
{
    const int pixel = y * m_volume.width + x;
    for (qsizetype i = 0; i < m_plaques.size(); ++i) {
        for (const Region &region : std::as_const(m_plaques[i].regions)) {
            if (region.slice == slice && region.pixels.contains(pixel)) {
                m_plaques.removeAt(i);
                if (note)
                    note->clear();
                return true;
            }
        }
    }
    Plaque plaque = plaqueAt(slice, x, y, note);
    // A slice that already belongs to another plaque must not count twice.
    plaque.regions.removeIf([this](const Region &region) {
        for (const Plaque &other : std::as_const(m_plaques)) {
            for (const Region &one : other.regions) {
                if (one.slice == region.slice && one.pixels.contains(region.pixels.first()))
                    return true;
            }
        }
        return false;
    });
    if (plaque.regions.isEmpty())
        return false;
    plaque.artery = artery;
    m_plaques << plaque;
    return true;
}

double CalciumScore::agatston(const Plaque &plaque) const
{
    double score = 0.0;
    for (const Region &region : plaque.regions)
        score += region.area * densityFactor(region.maximum);
    // The score is defined for slices 3 mm apart.
    return score * m_volume.spacingZ / 3.0;
}

double CalciumScore::volumeOf(const Plaque &plaque) const
{
    double area = 0.0;
    for (const Region &region : plaque.regions)
        area += region.area;
    return area * m_volume.spacingZ;
}

CalciumScore::Totals CalciumScore::totals(int artery) const
{
    Totals totals;
    for (const Plaque &plaque : m_plaques) {
        if (artery >= 0 && plaque.artery != artery)
            continue;
        ++totals.plaques;
        totals.agatston += agatston(plaque);
        totals.volume += volumeOf(plaque);
    }
    return totals;
}

QString CalciumScore::category(double agatston)
{
    if (!(agatston > 0.0))
        return QStringLiteral("0");
    if (agatston <= 10.0)
        return QStringLiteral("1 to 10, minimal");
    if (agatston <= 100.0)
        return QStringLiteral("11 to 100, mild");
    if (agatston <= 400.0)
        return QStringLiteral("101 to 400, moderate");
    return QStringLiteral("over 400, severe");
}

QStringList CalciumScore::warnings(const DicomImageReader &reader, double sliceSpacing)
{
    QStringList list;
    if (!reader.modality().startsWith(QLatin1String("CT"), Qt::CaseInsensitive))
        list << QStringLiteral("This is not a CT, so its values are not HU.");
    const double kilovolts = reader.tagValueAt(0, 0x0018, 0x0060).trimmed().toDouble();
    if (kilovolts > 0.0 && std::abs(kilovolts - 120.0) > 1.0)
        list << QStringLiteral("Scanned at %1 kV. The score is defined for 120 kV.").arg(kilovolts);
    if (!reader.tagValueAt(0, 0x0018, 0x0010).trimmed().isEmpty())
        list << QStringLiteral("Scanned with contrast, which also passes 130 HU.");
    if (std::abs(sliceSpacing - 3.0) > 0.5)
        list << QStringLiteral("Slices are %1 mm apart, not 3 mm. The score is scaled to 3 mm.").arg(sliceSpacing, 0, 'f', 2);
    return list;
}
