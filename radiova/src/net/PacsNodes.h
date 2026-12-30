#pragma once

#include "../core/DicomNetworkClient.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

// Horos Locations → DICOM Nodes row. Description is stored as name.
struct PacsNode
{
    QString name;
    QString aeTitle;
    QString host;
    int port = 104;
    bool activated = true;
    bool qr = true;
    int retrieveMode = 0; // 0 C-MOVE, 1 C-GET, 2 WADO
    bool send = true;
    bool tlsEnabled = false;
    int transferSyntax = 16; // Horos JPEG LS Lossy - Medium Quality
    int wadoPort = 8080;
    QString wadoPath = QStringLiteral("wado");
    bool wadoHttps = true;
    QString wadoUsername;
    QString wadoPassword;
    int wadoTransferSyntax = 13;
    bool tlsAuthenticated = true;
    QString tlsCertificate;
    int tlsPeerVerification = 2; // 1 Verify, 2 Ignore
    QString tlsCiphers;
    bool tlsUseDh = false;
    QString tlsDhFile;
    QString tlsTrustedFile;

    DicomNode toDicomNode(const QString &callingAeTitle = QStringLiteral("RADIOVA")) const
    {
        DicomNode node;
        node.host = host;
        node.port = port;
        node.calledAeTitle = aeTitle;
        if (!callingAeTitle.trimmed().isEmpty())
            node.callingAeTitle = callingAeTitle.trimmed();
        node.tls = tlsEnabled;
        if (tlsEnabled) {
            if (tlsAuthenticated)
                node.tlsCertificate = tlsCertificate;
            node.tlsTrusted = tlsTrustedFile;
            node.tlsVerify = tlsPeerVerification == 1 ? 2 : 0;
            node.tlsCiphers = tlsCiphers;
            if (tlsUseDh)
                node.tlsDhFile = tlsDhFile;
        }
        return node;
    }
};

struct RadiovaDbServer
{
    QString address;
    QString description;
};

struct LocalDatabasePath
{
    QString path;
    QString description;
};

struct PacsLocationSettings
{
    bool searchBonjour = false;
    bool imageLevelRetrieve = false;
    bool restartAutoQuery = false;
    bool cfindComments = false;
    bool syncNodes = false;
    QString syncUrl = QStringLiteral("http://www.dicom.dcm/dicomNodes.plist");
    int stringEncoding = 0;
    bool syncDatabases = false;
    QString syncDatabasesUrl = QStringLiteral("http://www.dicom.dcm/OsiriXDB.plist");
    bool noBonjourDatabases = false;
    QVector<RadiovaDbServer> databases;
    QVector<LocalDatabasePath> localPaths;
};

class PacsNodes : public QObject
{
    Q_OBJECT

public:
    static PacsNodes &instance();

    QVector<PacsNode> nodes() const;
    QVector<PacsNode> queryNodes() const;
    QVector<PacsNode> sendNodes() const;
    QStringList nodeNames() const;
    QStringList sendNodeNames() const;
    bool contains(const QString &name) const;
    PacsNode node(const QString &name) const;

    bool addNode(const PacsNode &node, QString *errorMessage = nullptr);
    bool updateNode(const QString &name, const PacsNode &node, QString *errorMessage = nullptr);
    bool removeNode(const QString &name);
    void replaceNodes(const QVector<PacsNode> &nodes);

    PacsLocationSettings locationSettings() const;
    void setLocationSettings(const PacsLocationSettings &settings);

    void reload();
    // Reads the saved nodes straight from settings; safe on any thread.
    static QVector<PacsNode> storedNodes();
    void save() const;

    static QString validate(const PacsNode &node);
    static QStringList transferSyntaxNames();
    static QStringList retrieveModeNames();
    static QStringList stringEncodingNames();

signals:
    void nodesChanged();

private:
    explicit PacsNodes(QObject *parent = nullptr);
    static QString normalizedName(const QString &name);

    QVector<PacsNode> m_nodes;
    PacsLocationSettings m_location;
};
