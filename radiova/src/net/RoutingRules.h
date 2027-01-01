#pragma once

#include "PacsNodes.h"

#include <QObject>
#include <QQueue>
#include <QString>
#include <QStringList>
#include <QVector>

class DicomSendJob;

// One auto-forwarding rule: any received instance whose Modality matches
// modalityFilter (empty or "Any" matches everything; comma-separated list
// like "CT,MR" matches any of them) is sent on to destinationNodeName,
// which must reference a node stored in PacsNodes.
struct RoutingRule
{
    QString name;
    QString modalityFilter;     // empty/"Any" = all modalities
    QString destinationNodeName;
    bool enabled = true;
};

// Evaluates routing rules for files received by DicomListener and forwards
// matching instances with DicomSendJob. Sending is serialized: only one
// job runs at a time, further matches are queued.
//
// Typical wiring (done by the integrator):
//   connect(listener, &DicomListener::instanceReceived,
//           &RoutingRules::instance(), [](const QString &f) {
//               RoutingRules::instance().routeFile(f);
//           });
class RoutingRules : public QObject
{
    Q_OBJECT

public:
    static RoutingRules &instance();

    QVector<RoutingRule> rules() const;
    void setRules(const QVector<RoutingRule> &rules);
    bool addRule(const RoutingRule &rule, QString *errorMessage = nullptr);
    bool updateRule(const QString &name, const RoutingRule &rule, QString *errorMessage = nullptr);
    bool removeRule(const QString &name);
    RoutingRule rule(const QString &name) const;

    void load();
    void save() const;

    // Reads the Modality tag of filePath (dcmdata, header-only read) and
    // enqueues a send for every matching enabled rule. Returns the names
    // of the rules that matched.
    QStringList routeFile(const QString &filePath);
    // Same rules, applied to every newly added file. Matching files are
    // batched per rule, the way Horos forwards a study.
    QStringList routeFiles(const QStringList &filePaths);

    int pendingJobs() const;
    void cancelAll();

    QString callingAeTitle() const;
    void setCallingAeTitle(const QString &aeTitle); // local AE used when sending

signals:
    void rulesChanged();
    void fileRouted(const QString &filePath, const QString &ruleName);
    void routeFailed(const QString &filePath, const QString &ruleName, const QString &message);

private:
    explicit RoutingRules(QObject *parent = nullptr);

    struct PendingSend
    {
        QString ruleName;
        PacsNode destination;
        QStringList files;
        int retries = 3;
    };

    void startNextJob();
    static QString modalityOf(const QString &filePath);
    static bool matches(const RoutingRule &rule, const QString &modality);

    QVector<RoutingRule> m_rules;
    QQueue<PendingSend> m_queue;
    DicomSendJob *m_activeJob = nullptr;
    QString m_callingAeTitle = QStringLiteral("RADIOVA");
    int m_serial = 0;
};
