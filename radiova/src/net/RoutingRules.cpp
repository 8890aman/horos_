#include "RoutingRules.h"

#include "DicomSender.h"
#include "TransferLog.h"

#include <dcmtk/dcmdata/dcfilefo.h>
#include <dcmtk/dcmdata/dctagkey.h>
#include <dcmtk/dcmdata/dctk.h>

#include <QFileInfo>
#include <QSettings>

#include <algorithm>

namespace
{
const char kGroup[] = "pacs/routing";
}

RoutingRules::RoutingRules(QObject *parent)
    : QObject(parent)
{
    load();
    // The "Activate autorouting" switch used to be ignored. Start it ticked
    // where rules exist, so that upgrading does not silently stop auto-send.
    QSettings settings;
    if (!settings.value(QStringLiteral("routing/switchHonoured")).toBool()) {
        if (!m_rules.isEmpty())
            settings.setValue(QStringLiteral("routing/activate"), true);
        settings.setValue(QStringLiteral("routing/switchHonoured"), true);
    }
}

RoutingRules &RoutingRules::instance()
{
    static RoutingRules rules;
    return rules;
}

QVector<RoutingRule> RoutingRules::rules() const
{
    return m_rules;
}

RoutingRule RoutingRules::rule(const QString &name) const
{
    for (const RoutingRule &r : m_rules) {
        if (r.name.compare(name.trimmed(), Qt::CaseInsensitive) == 0)
            return r;
    }
    return {};
}

void RoutingRules::setRules(const QVector<RoutingRule> &rules)
{
    m_rules = rules;
    save();
    emit rulesChanged();
}

bool RoutingRules::addRule(const RoutingRule &rule, QString *errorMessage)
{
    if (rule.name.trimmed().isEmpty()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("The rule needs a name.");
        return false;
    }
    if (!this->rule(rule.name).name.isEmpty()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("A rule named \"%1\" already exists.").arg(rule.name.trimmed());
        return false;
    }
    if (rule.destinationNodeName.trimmed().isEmpty()
        || !PacsNodes::instance().contains(rule.destinationNodeName)) {
        if (errorMessage)
            *errorMessage = QStringLiteral("The destination node \"%1\" does not exist.")
                                .arg(rule.destinationNodeName);
        return false;
    }
    RoutingRule copy = rule;
    copy.name = copy.name.trimmed();
    m_rules.append(copy);
    save();
    emit rulesChanged();
    return true;
}

bool RoutingRules::updateRule(const QString &name, const RoutingRule &rule, QString *errorMessage)
{
    for (int i = 0; i < m_rules.size(); ++i) {
        if (m_rules[i].name.compare(name.trimmed(), Qt::CaseInsensitive) == 0) {
            RoutingRule copy = rule;
            copy.name = copy.name.trimmed().isEmpty() ? m_rules[i].name : copy.name.trimmed();
            m_rules[i] = copy;
            save();
            emit rulesChanged();
            return true;
        }
    }
    if (errorMessage)
        *errorMessage = QStringLiteral("No rule named \"%1\" exists.").arg(name);
    return false;
}

bool RoutingRules::removeRule(const QString &name)
{
    for (int i = 0; i < m_rules.size(); ++i) {
        if (m_rules[i].name.compare(name.trimmed(), Qt::CaseInsensitive) == 0) {
            m_rules.remove(i);
            save();
            emit rulesChanged();
            return true;
        }
    }
    return false;
}

void RoutingRules::load()
{
    m_rules.clear();
    QSettings settings;
    const int count = settings.beginReadArray(kGroup);
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        RoutingRule rule;
        rule.name = settings.value(QStringLiteral("name")).toString();
        rule.modalityFilter = settings.value(QStringLiteral("modality")).toString();
        rule.destinationNodeName = settings.value(QStringLiteral("destination")).toString();
        rule.enabled = settings.value(QStringLiteral("enabled"), true).toBool();
        if (!rule.name.trimmed().isEmpty())
            m_rules.append(rule);
    }
    settings.endArray();
    m_callingAeTitle =
        settings.value(QStringLiteral("pacs/callingAe"), m_callingAeTitle).toString();
}

void RoutingRules::save() const
{
    QSettings settings;
    settings.beginWriteArray(kGroup);
    for (int i = 0; i < m_rules.size(); ++i) {
        settings.setArrayIndex(i);
        settings.setValue(QStringLiteral("name"), m_rules[i].name);
        settings.setValue(QStringLiteral("modality"), m_rules[i].modalityFilter);
        settings.setValue(QStringLiteral("destination"), m_rules[i].destinationNodeName);
        settings.setValue(QStringLiteral("enabled"), m_rules[i].enabled);
    }
    settings.endArray();
}

QString RoutingRules::modalityOf(const QString &filePath)
{
    DcmFileFormat fileFormat;
    // Header-only read: stop after 4 KiB, enough for Modality (0008,0060).
    if (fileFormat.loadFile(filePath.toUtf8().constData(), EXS_Unknown,
                            EGL_noChange, 4096, ERM_autoDetect)
            .bad()
        || !fileFormat.getDataset())
        return {};

    OFString modality;
    if (fileFormat.getDataset()->findAndGetOFString(DCM_Modality, modality).bad())
        return {};
    return QString::fromLatin1(modality.c_str()).trimmed();
}

bool RoutingRules::matches(const RoutingRule &rule, const QString &modality)
{
    if (!rule.enabled)
        return false;
    const QString filter = rule.modalityFilter.trimmed();
    if (filter.isEmpty() || filter.compare(QStringLiteral("Any"), Qt::CaseInsensitive) == 0)
        return true;
    const QStringList accepted = filter.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &acceptedModality : accepted) {
        if (acceptedModality.trimmed().compare(modality, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

QStringList RoutingRules::routeFile(const QString &filePath)
{
    QStringList matched;
    if (!QSettings().value(QStringLiteral("routing/activate"), true).toBool())
        return matched;
    const QString modality = modalityOf(filePath);
    for (const RoutingRule &r : m_rules) {
        if (!matches(r, modality))
            continue;
        const PacsNode destination = PacsNodes::instance().node(r.destinationNodeName);
        if (destination.name.isEmpty() || !destination.activated || !destination.send
            || destination.host.trimmed().isEmpty() || destination.aeTitle.trimmed().isEmpty()) {
            const QString message = QStringLiteral("Routing rule \"%1\" cannot send to node \"%2\"")
                                        .arg(r.name, r.destinationNodeName);
            TransferLog::instance().warning(message, QStringLiteral("Send"), QString(), QStringLiteral("Failed"));
            emit routeFailed(filePath, r.name, message);
            continue;
        }
        PendingSend send;
        send.ruleName = r.name;
        send.destination = destination;
        send.files = {filePath};
        m_queue.enqueue(send);
        matched << r.name;
        emit fileRouted(filePath, r.name);
    }
    startNextJob();
    return matched;
}

void RoutingRules::startNextJob()
{
    if (m_activeJob || m_queue.isEmpty())
        return;

    const PendingSend send = m_queue.dequeue();
    const DicomNode node = send.destination.toDicomNode(m_callingAeTitle);
    auto *job = new DicomSendJob(node, send.files, this);
    m_activeJob = job;

    const QString ruleName = send.ruleName;
    const QString filePath = send.files.value(0);
    connect(job, &DicomSendJob::finished, this, [this, job, ruleName, filePath](const QVector<DicomSendResult> &results) {
        const bool ok = std::all_of(results.cbegin(), results.cend(),
                                    [](const DicomSendResult &r) { return r.success; });
        if (!ok) {
            QString message = QStringLiteral("Forwarding via rule \"%1\" failed.").arg(ruleName);
            if (!results.isEmpty())
                message = results.first().message;
            emit routeFailed(filePath, ruleName, message);
        }
        job->deleteLater();
        if (m_activeJob == job)
            m_activeJob = nullptr;
        startNextJob();
    });
    connect(job, &DicomSendJob::failed, this, [this, job, ruleName, filePath](const QString &message) {
        emit routeFailed(filePath, ruleName, message);
        job->deleteLater();
        if (m_activeJob == job)
            m_activeJob = nullptr;
        startNextJob();
    });

    TransferLog::instance().info(
        QStringLiteral("Routing %1 to %2 (rule \"%3\")")
            .arg(QFileInfo(filePath).fileName(), send.destination.name, ruleName),
        QStringLiteral("Send"), send.destination.host, QStringLiteral("In progress"));
    job->start();
}

int RoutingRules::pendingJobs() const
{
    return m_queue.size() + (m_activeJob ? 1 : 0);
}

void RoutingRules::cancelAll()
{
    m_queue.clear();
    if (m_activeJob)
        m_activeJob->cancel();
}

QString RoutingRules::callingAeTitle() const
{
    return m_callingAeTitle;
}

void RoutingRules::setCallingAeTitle(const QString &aeTitle)
{
    m_callingAeTitle = aeTitle.trimmed();
}
