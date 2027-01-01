#include "RoutingRules.h"

#include "DicomSender.h"
#include "TransferLog.h"

#include <dcmtk/dcmdata/dcfilefo.h>
#include <dcmtk/dcmdata/dctagkey.h>
#include <dcmtk/dcmdata/dctk.h>

#include "ActivityCenter.h"

#include <QFileInfo>
#include <QSet>
#include <QSettings>
#include <QTimer>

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
    if (filter.isEmpty() || filter == QLatin1String("*")
        || filter.compare(QStringLiteral("Any"), Qt::CaseInsensitive) == 0)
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
    return routeFiles({filePath});
}

QStringList RoutingRules::routeFiles(const QStringList &filePaths)
{
    QStringList matched;
    if (!QSettings().value(QStringLiteral("routing/activate"), true).toBool())
        return matched;

    for (const RoutingRule &r : m_rules) {
        const PacsNode destination = PacsNodes::instance().node(r.destinationNodeName);
        QStringList batch;
        for (const QString &filePath : filePaths) {
            if (filePath.isEmpty() || !QFileInfo::exists(filePath))
                continue;
            if (!matches(r, modalityOf(filePath)))
                continue;
            batch << filePath;
        }
        if (batch.isEmpty())
            continue;
        if (destination.name.isEmpty() || !destination.activated || !destination.send
            || destination.host.trimmed().isEmpty() || destination.aeTitle.trimmed().isEmpty()) {
            const QString message = QStringLiteral("Routing rule \"%1\" cannot send to node \"%2\"")
                                        .arg(r.name, r.destinationNodeName);
            TransferLog::instance().warning(message, QStringLiteral("Send"), QString(), QStringLiteral("Failed"));
            emit routeFailed(batch.first(), r.name, message);
            continue;
        }

        bool merged = false;
        for (PendingSend &pending : m_queue) {
            if (pending.ruleName != r.name || pending.destination.name != destination.name)
                continue;
            QSet<QString> already(pending.files.begin(), pending.files.end());
            for (const QString &filePath : batch) {
                if (!already.contains(filePath))
                    pending.files << filePath;
            }
            merged = true;
            break;
        }
        if (!merged) {
            PendingSend send;
            send.ruleName = r.name;
            send.destination = destination;
            send.files = batch;
            m_queue.enqueue(send);
        }
        matched << r.name;
        for (const QString &filePath : batch)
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
    const QString activity = ActivityCenter::instance().begin(
        QStringLiteral("Forwarding to %1").arg(send.destination.name));
    ActivityCenter::instance().setProgress(activity, 0, send.files.size());
    connect(job, &DicomSendJob::progress, this, [activity](int sent, int total, const QString &) {
        ActivityCenter::instance().setProgress(activity, sent, total);
    });
    auto finishJob = [this, job, send, ruleName, filePath, activity](bool ok, const QString &message) {
        ActivityCenter::instance().end(activity);
        if (!ok && send.retries > 0) {
            PendingSend again = send;
            --again.retries;
            m_queue.enqueue(again);
            TransferLog::instance().warning(
                QStringLiteral("Autorouting \"%1\" failed, will try again: %2").arg(ruleName, message),
                QStringLiteral("Send"), send.destination.host, QStringLiteral("Failed"));
        } else if (!ok) {
            emit routeFailed(filePath, ruleName, message);
        }
        job->deleteLater();
        if (m_activeJob == job)
            m_activeJob = nullptr;
        if (!ok && send.retries > 0)
            QTimer::singleShot(4000, this, [this]() { startNextJob(); });
        else
            startNextJob();
    };
    connect(job, &DicomSendJob::finished, this, [finishJob](const QVector<DicomSendResult> &results) {
        const bool ok = std::all_of(results.cbegin(), results.cend(),
                                    [](const DicomSendResult &r) { return r.success; });
        QString message = QStringLiteral("Forwarding failed.");
        if (!results.isEmpty() && !results.first().message.isEmpty())
            message = results.first().message;
        finishJob(ok, message);
    });
    connect(job, &DicomSendJob::failed, this, [finishJob](const QString &message) {
        finishJob(false, message);
    });

    TransferLog::instance().info(
        QStringLiteral("Routing %1 file(s) to %2 (rule \"%3\")")
            .arg(send.files.size())
            .arg(send.destination.name, ruleName),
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
