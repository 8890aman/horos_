// Generated-input check for PacsNodes. No C++ model checker is installed on
// this machine, so the real PacsNodes code is run against every generated
// node list inside the bounds in run.sh.

#include "net/PacsNodes.h"

#include <QCoreApplication>
#include <QSettings>

#include <cstdio>
#include <cstdint>

namespace
{
struct Rng
{
    uint32_t state;
    uint32_t next()
    {
        state = state * 1664525u + 1013904223u;
        return state;
    }
    int range(int lo, int hi)
    {
        return lo + int(next() % uint32_t(hi - lo + 1));
    }
    bool bit()
    {
        return (next() & 1u) != 0;
    }
};

QString token(Rng &rng, int maxLen)
{
    const int len = rng.range(0, maxLen);
    QString out;
    for (int i = 0; i < len; ++i) {
        const int kind = rng.range(0, 4);
        if (kind == 0)
            out.append(QChar(u'a' + rng.range(0, 25)));
        else if (kind == 1)
            out.append(QChar(u'A' + rng.range(0, 25)));
        else if (kind == 2)
            out.append(QChar(u'0' + rng.range(0, 9)));
        else if (kind == 3)
            out.append(QLatin1Char('.'));
        else
            out.append(QLatin1Char(' '));
    }
    return out;
}

PacsNode randomNode(Rng &rng, int index)
{
    PacsNode node;
    node.name = token(rng, 8);
    node.host = token(rng, 10);
    node.aeTitle = token(rng, 8);
    node.port = rng.range(-2, 70000);
    node.activated = rng.bit();
    node.qr = rng.bit();
    node.send = rng.bit();
    node.retrieveMode = rng.range(0, 2);
    node.tlsEnabled = rng.bit();
    node.transferSyntax = rng.range(0, 16);
    if (index == 0 && rng.bit())
        node.name = QStringLiteral("Same");
    return node;
}

int fail(const QString &message)
{
    std::fprintf(stderr, "COUNTEREXAMPLE %s\n", qPrintable(message));
    return 1;
}

bool sameTransfer(const PacsNode &node, const QString &calling)
{
    const DicomNode dicom = node.toDicomNode(calling);
    const QString expectedCalling = calling.trimmed().isEmpty()
        ? QStringLiteral("RADIOVA")
        : calling.trimmed();
    return dicom.host == node.host && dicom.port == node.port
        && dicom.calledAeTitle == node.aeTitle
        && dicom.callingAeTitle == expectedCalling;
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("RadiovaNodeVerify"));
    QCoreApplication::setApplicationName(QStringLiteral("RadiovaNodeVerify"));

    const int cases = argc > 1 ? QString::fromLocal8Bit(argv[1]).toInt() : 4000;
    Rng rng{0xC0FFEEu};

    for (int caseIndex = 0; caseIndex < cases; ++caseIndex) {
        QSettings wipe;
        wipe.clear();

        QVector<PacsNode> input;
        const int count = rng.range(0, 6);
        for (int i = 0; i < count; ++i)
            input.append(randomNode(rng, i));
        if (count >= 2 && rng.bit())
            input[1].name = input[0].name;

        PacsNodes::instance().replaceNodes(input);
        PacsNodes::instance().reload();

        QVector<PacsNode> expected;
        for (PacsNode node : input) {
            node.host = node.host.trimmed();
            node.aeTitle = node.aeTitle.trimmed();
            if (node.name.trimmed().isEmpty())
                node.name = node.aeTitle.isEmpty() ? node.host : node.aeTitle;
            if (node.name.trimmed().isEmpty() || node.host.isEmpty() || node.aeTitle.isEmpty())
                continue;
            if (node.port <= 0 || node.port > 65535)
                node.port = 104;
            node.name = node.name.trimmed();
            QString unique = node.name;
            int suffix = 2;
            bool taken = false;
            do {
                taken = false;
                for (const PacsNode &kept : expected) {
                    if (kept.name.compare(unique, Qt::CaseInsensitive) == 0) {
                        taken = true;
                        break;
                    }
                }
                if (taken)
                    unique = QStringLiteral("%1 %2").arg(node.name).arg(suffix++);
            } while (taken);
            node.name = unique;
            expected.append(node);
        }

        const QVector<PacsNode> stored = PacsNodes::instance().nodes();
        if (stored.size() != expected.size()) {
            return fail(QStringLiteral("case %1: saved %2 node(s), reload kept %3")
                            .arg(caseIndex)
                            .arg(expected.size())
                            .arg(stored.size()));
        }

        for (int i = 0; i < expected.size(); ++i) {
            const PacsNode &want = expected[i];
            const PacsNode got = PacsNodes::instance().node(want.name);
            if (got.name != want.name || got.host != want.host || got.aeTitle != want.aeTitle
                || got.port != want.port || got.activated != want.activated || got.qr != want.qr
                || got.send != want.send || got.retrieveMode != want.retrieveMode) {
                return fail(QStringLiteral(
                                "case %1: node %2 reloaded as host=%3 ae=%4 port=%5, expected host=%6 ae=%7 port=%8")
                                .arg(caseIndex)
                                .arg(want.name, got.host, got.aeTitle)
                                .arg(got.port)
                                .arg(want.host, want.aeTitle)
                                .arg(want.port));
            }
            if (!sameTransfer(got, QStringLiteral(" radiova "))
                || !sameTransfer(got, QString())) {
                return fail(QStringLiteral("case %1: transfer for %2 does not use the saved host, port, and AE")
                                .arg(caseIndex)
                                .arg(got.name));
            }
        }

        QStringList queryNames;
        QStringList sendNames;
        for (const PacsNode &node : stored) {
            const bool usable = node.activated && !node.host.trimmed().isEmpty()
                && !node.aeTitle.trimmed().isEmpty();
            if (usable && node.qr)
                queryNames << node.name;
            if (usable && node.send)
                sendNames << node.name;
        }
        if (PacsNodes::instance().queryNodes().size() != queryNames.size())
            return fail(QStringLiteral("case %1: Query/Retrieve node list does not match activated Q&R nodes")
                            .arg(caseIndex));
        for (const PacsNode &node : PacsNodes::instance().queryNodes()) {
            if (!queryNames.contains(node.name))
                return fail(QStringLiteral("case %1: %2 is listed for query but is not an activated Q&R node")
                                .arg(caseIndex)
                                .arg(node.name));
        }
        if (PacsNodes::instance().sendNodeNames() != sendNames)
            return fail(QStringLiteral("case %1: Send and autorouting destinations do not match activated Send nodes")
                            .arg(caseIndex));

        // Query/Retrieve Save uses addNode, not replaceNodes.
        QSettings wipeAgain;
        wipeAgain.clear();
        PacsNodes::instance().reload();
        PacsNode added;
        added.name = QStringLiteral("Saved");
        added.host = QStringLiteral("10.0.0.%1").arg(rng.range(1, 20));
        added.port = rng.range(1, 65535);
        added.aeTitle = QStringLiteral("NODE%1").arg(rng.range(1, 9));
        added.qr = true;
        added.send = true;
        QString error;
        if (!PacsNodes::instance().addNode(added, &error))
            return fail(QStringLiteral("case %1: addNode rejected a complete node: %2").arg(caseIndex).arg(error));
        PacsNodes::instance().reload();
        const PacsNode reloaded = PacsNodes::instance().node(added.name);
        if (reloaded.host != added.host || reloaded.port != added.port || reloaded.aeTitle != added.aeTitle)
            return fail(QStringLiteral("case %1: addNode did not keep host, port, and AE after reload").arg(caseIndex));
        if (PacsNodes::instance().queryNodes().isEmpty() || PacsNodes::instance().sendNodes().isEmpty())
            return fail(QStringLiteral("case %1: added node is missing from query or send lists").arg(caseIndex));
        if (!sameTransfer(reloaded, QStringLiteral("RADIOVA")))
            return fail(QStringLiteral("case %1: added node transfer fields changed").arg(caseIndex));
    }

    std::fprintf(stdout, "dicom node check passed %d generated cases\n", cases);
    return 0;
}
