#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

struct DicomNode
{
    QString host;
    int port = 104;
    QString callingAeTitle = QStringLiteral("RADIOVA");
    QString calledAeTitle = QStringLiteral("ANY-SCP");
    // DICOM TLS. The certificate is a PEM file holding this computer's
    // certificate and private key; empty connects anonymously.
    bool tls = false;
    QString tlsCertificate;
    QString tlsTrusted; // PEM certificates the other side is checked against
    int tlsVerify = 0;  // 0 ignore, 1 check if presented, 2 require
    QString tlsCiphers; // empty: the recommended set
    QString tlsDhFile;
};

struct StudyQueryFilter
{
    QString patientName;
    QString patientId;
    QString accessionNumber;
    QString patientBirthDate;
    QString studyDescription;
    QString referringPhysician;
    QString comments;
    QString institution;
    QString studyInstanceUid;
    QString modality;
    QString studyDate;
};

struct RemoteStudy
{
    QString patientName;
    QString patientId;
    QString accessionNumber;
    QString modalities;
    QString studyDescription;
    QString studyDate;
    QString studyTime;
    QString patientBirthDate;
    QString patientAge;
    QString studyInstanceUid;
    QString seriesCount;
    QString instanceCount;
};

struct RemoteSeries
{
    QString seriesInstanceUid;
    QString seriesNumber;
    QString description;
    QString modality;
    QString date;
    QString instanceCount;
};

struct RemoteInstance
{
    QString sopInstanceUid;
    QString instanceNumber;
};

// What to fetch: a study, one of its series, or some images of one series.
struct RetrieveTarget
{
    QString study;
    QString series;
    QStringList instances;

    RetrieveTarget(const QString &studyUid = {}, const QString &seriesUid = {}, const QStringList &instanceUids = {})
        : study(studyUid.trimmed()), series(seriesUid.trimmed()), instances(instanceUids) {}
    // An image request needs its series, as DICOM asks for every level above.
    bool valid() const { return !study.isEmpty() && (instances.isEmpty() || !series.isEmpty()); }
    const char *level() const { return !instances.isEmpty() ? "IMAGE" : !series.isEmpty() ? "SERIES" : "STUDY"; }
};

class DicomNetworkClient
{
public:
    static bool echo(const DicomNode &node, QString *errorMessage = nullptr);
    static bool findStudies(const DicomNode &node, const StudyQueryFilter &filter,
                            QVector<RemoteStudy> &studies, QString *errorMessage = nullptr);
    static bool findSeries(const DicomNode &node, const QString &studyInstanceUid,
                           QVector<RemoteSeries> &series, QString *errorMessage = nullptr);
    static bool findInstances(const DicomNode &node, const QString &studyInstanceUid, const QString &seriesInstanceUid,
                              QVector<RemoteInstance> &instances, QString *errorMessage = nullptr);
    static bool moveStudy(const DicomNode &node, const RetrieveTarget &target, int localScpPort,
                          const QString &outputDirectory, QString *errorMessage = nullptr);
};
