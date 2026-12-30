#include "PacsNodes.h"

#include <QSettings>

namespace
{
const char kGroup[] = "pacs/nodes";
}

PacsNodes::PacsNodes(QObject *parent)
    : QObject(parent)
{
    reload();
}

PacsNodes &PacsNodes::instance()
{
    static PacsNodes nodes;
    return nodes;
}

QString PacsNodes::normalizedName(const QString &name)
{
    return name.trimmed();
}

QStringList PacsNodes::transferSyntaxNames()
{
    return {
        QStringLiteral("Explicit Little Endian"),
        QStringLiteral("Implicit Little Endian"),
        QStringLiteral("JPEG 2000 Lossless"),
        QStringLiteral("JPEG 2000 Lossy - Good Quality"),
        QStringLiteral("JPEG 2000 Lossy - Medium Quality"),
        QStringLiteral("JPEG 2000 Lossy - Low Quality"),
        QStringLiteral("JPEG LS Lossless"),
        QStringLiteral("JPEG LS Lossy - Low Quality"),
        QStringLiteral("JPEG LS Lossy - Good Quality"),
        QStringLiteral("JPEG LS Lossy - Medium Quality"),
        QStringLiteral("JPEG Lossless")
    };
}

QStringList PacsNodes::retrieveModeNames()
{
    return {QStringLiteral("C-MOVE"), QStringLiteral("C-GET"), QStringLiteral("WADO")};
}

QStringList PacsNodes::stringEncodingNames()
{
    return {
        QStringLiteral("UTF8 (Unicode): ISO_IR 192"),
        QStringLiteral("Western European: ISO_IR 100"),
        QStringLiteral("Western European: ISO_IR 101"),
        QStringLiteral("Western European: ISO_IR 109"),
        QStringLiteral("Central European: ISO_IR 110"),
        QStringLiteral("Arabic: ISO_IR 127"),
        QStringLiteral("Cyrillic: ISO_IR 144"),
        QStringLiteral("Greek: ISO_IR 126"),
        QStringLiteral("Hebrew: ISO_IR 138"),
        QStringLiteral("Chinese: GB18030"),
        QStringLiteral("Korean: ISO 2022 IR 149"),
        QStringLiteral("Japanese: ISO 2022 IR 13"),
        QStringLiteral("Japanese: ISO_IR 13"),
        QStringLiteral("Japanese: ISO 2022 IR 87"),
        QStringLiteral("Thai: ISO_IR 166")
    };
}

QString PacsNodes::validate(const PacsNode &node)
{
    if (node.name.trimmed().isEmpty())
        return QStringLiteral("The node needs a name.");
    if (node.host.trimmed().isEmpty())
        return QStringLiteral("The node needs a host name or IP address.");
    if (node.port <= 0 || node.port > 131072)
        return QStringLiteral("The node port must be between 1 and 131072.");
    if (node.aeTitle.trimmed().isEmpty())
        return QStringLiteral("The node needs a called AE title.");
    if (node.aeTitle.trimmed().toUtf8().size() > 16)
        return QStringLiteral("AE titles are limited to 16 characters.");
    return {};
}

QVector<PacsNode> PacsNodes::nodes() const
{
    return m_nodes;
}

QVector<PacsNode> PacsNodes::queryNodes() const
{
    QVector<PacsNode> out;
    for (const PacsNode &node : m_nodes) {
        if (node.activated && node.qr && !node.host.trimmed().isEmpty() && !node.aeTitle.trimmed().isEmpty())
            out.append(node);
    }
    return out;
}

QVector<PacsNode> PacsNodes::sendNodes() const
{
    QVector<PacsNode> out;
    for (const PacsNode &node : m_nodes) {
        if (node.activated && node.send && !node.host.trimmed().isEmpty() && !node.aeTitle.trimmed().isEmpty())
            out.append(node);
    }
    return out;
}

QStringList PacsNodes::nodeNames() const
{
    QStringList names;
    names.reserve(m_nodes.size());
    for (const PacsNode &node : m_nodes)
        names << node.name;
    return names;
}

QStringList PacsNodes::sendNodeNames() const
{
    QStringList names;
    for (const PacsNode &node : sendNodes())
        names << node.name;
    return names;
}

bool PacsNodes::contains(const QString &name) const
{
    const QString wanted = normalizedName(name);
    for (const PacsNode &node : m_nodes) {
        if (node.name.compare(wanted, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

PacsNode PacsNodes::node(const QString &name) const
{
    const QString wanted = normalizedName(name);
    for (const PacsNode &node : m_nodes) {
        if (node.name.compare(wanted, Qt::CaseInsensitive) == 0)
            return node;
    }
    return {};
}

bool PacsNodes::addNode(const PacsNode &node, QString *errorMessage)
{
    const QString invalid = validate(node);
    if (!invalid.isEmpty()) {
        if (errorMessage)
            *errorMessage = invalid;
        return false;
    }
    if (contains(node.name)) {
        if (errorMessage)
            *errorMessage = QStringLiteral("A node named \"%1\" already exists.").arg(node.name.trimmed());
        return false;
    }
    PacsNode copy = node;
    copy.name = normalizedName(copy.name);
    m_nodes.append(copy);
    save();
    emit nodesChanged();
    return true;
}

bool PacsNodes::updateNode(const QString &name, const PacsNode &node, QString *errorMessage)
{
    const QString invalid = validate(node);
    if (!invalid.isEmpty()) {
        if (errorMessage)
            *errorMessage = invalid;
        return false;
    }
    const QString wanted = normalizedName(name);
    for (int i = 0; i < m_nodes.size(); ++i) {
        if (m_nodes[i].name.compare(wanted, Qt::CaseInsensitive) == 0) {
            if (node.name.compare(m_nodes[i].name, Qt::CaseInsensitive) != 0 && contains(node.name)) {
                if (errorMessage)
                    *errorMessage = QStringLiteral("A node named \"%1\" already exists.").arg(node.name.trimmed());
                return false;
            }
            PacsNode copy = node;
            copy.name = normalizedName(copy.name);
            m_nodes[i] = copy;
            save();
            emit nodesChanged();
            return true;
        }
    }
    if (errorMessage)
        *errorMessage = QStringLiteral("No node named \"%1\" exists.").arg(name);
    return false;
}

bool PacsNodes::removeNode(const QString &name)
{
    const QString wanted = normalizedName(name);
    for (int i = 0; i < m_nodes.size(); ++i) {
        if (m_nodes[i].name.compare(wanted, Qt::CaseInsensitive) == 0) {
            m_nodes.remove(i);
            save();
            emit nodesChanged();
            return true;
        }
    }
    return false;
}

void PacsNodes::replaceNodes(const QVector<PacsNode> &nodes)
{
    m_nodes.clear();
    for (PacsNode node : nodes) {
        node.host = node.host.trimmed();
        node.aeTitle = node.aeTitle.trimmed();
        if (node.name.trimmed().isEmpty())
            node.name = node.aeTitle.isEmpty() ? node.host : node.aeTitle;
        if (node.name.trimmed().isEmpty() || node.host.isEmpty() || node.aeTitle.isEmpty())
            continue;
        if (node.port <= 0 || node.port > 65535)
            node.port = 104;
        node.name = normalizedName(node.name);
        QString unique = node.name;
        int suffix = 2;
        while (contains(unique))
            unique = QStringLiteral("%1 %2").arg(node.name).arg(suffix++);
        node.name = unique;
        m_nodes.append(node);
    }
    save();
    emit nodesChanged();
}

PacsLocationSettings PacsNodes::locationSettings() const
{
    return m_location;
}

void PacsNodes::setLocationSettings(const PacsLocationSettings &settings)
{
    m_location = settings;
    save();
    emit nodesChanged();
}

QVector<PacsNode> PacsNodes::storedNodes()
{
    QVector<PacsNode> nodes;
    QSettings settings;
    const int count = settings.beginReadArray(kGroup);
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        PacsNode node;
        node.name = settings.value(QStringLiteral("name")).toString();
        node.aeTitle = settings.value(QStringLiteral("aeTitle")).toString();
        node.host = settings.value(QStringLiteral("host")).toString();
        node.port = settings.value(QStringLiteral("port"), 104).toInt();
        node.activated = settings.value(QStringLiteral("activated"), true).toBool();
        node.qr = settings.value(QStringLiteral("qr"), true).toBool();
        node.retrieveMode = settings.value(QStringLiteral("retrieveMode"), 0).toInt();
        node.send = settings.value(QStringLiteral("send"), true).toBool();
        node.tlsEnabled = settings.value(QStringLiteral("tlsEnabled"), false).toBool();
        node.transferSyntax = settings.value(QStringLiteral("transferSyntax"), 16).toInt();
        node.wadoPort = settings.value(QStringLiteral("wadoPort"), 8080).toInt();
        node.wadoPath = settings.value(QStringLiteral("wadoPath"), QStringLiteral("wado")).toString();
        node.wadoHttps = settings.value(QStringLiteral("wadoHttps"), true).toBool();
        node.wadoUsername = settings.value(QStringLiteral("wadoUsername")).toString();
        node.wadoPassword = settings.value(QStringLiteral("wadoPassword")).toString();
        node.wadoTransferSyntax = settings.value(QStringLiteral("wadoTransferSyntax"), 13).toInt();
        node.tlsAuthenticated = settings.value(QStringLiteral("tlsAuthenticated"), true).toBool();
        node.tlsCertificate = settings.value(QStringLiteral("tlsCertificate")).toString();
        node.tlsPeerVerification = settings.value(QStringLiteral("tlsPeerVerification"), 2).toInt();
        node.tlsCiphers = settings.value(QStringLiteral("tlsCiphers")).toString();
        node.tlsUseDh = settings.value(QStringLiteral("tlsUseDh"), false).toBool();
        node.tlsDhFile = settings.value(QStringLiteral("tlsDhFile")).toString();
        node.tlsTrustedFile = settings.value(QStringLiteral("tlsTrustedFile")).toString();
        if (!node.name.trimmed().isEmpty())
            nodes.append(node);
    }
    settings.endArray();
    return nodes;
}

void PacsNodes::reload()
{
    m_nodes = storedNodes();
    QSettings settings;

    m_location.searchBonjour = settings.value(QStringLiteral("locations/searchBonjour"), false).toBool();
    m_location.imageLevelRetrieve = settings.value(QStringLiteral("locations/imageLevelRetrieve"), false).toBool();
    m_location.restartAutoQuery = settings.value(QStringLiteral("locations/restartAutoQuery"), false).toBool();
    m_location.cfindComments = settings.value(QStringLiteral("locations/cfindComments"), false).toBool();
    m_location.syncNodes = settings.value(QStringLiteral("locations/syncNodes"), false).toBool();
    m_location.syncUrl = settings.value(QStringLiteral("locations/syncUrl"), m_location.syncUrl).toString();
    m_location.stringEncoding = settings.value(QStringLiteral("locations/stringEncoding"), 0).toInt();
    m_location.syncDatabases = settings.value(QStringLiteral("locations/syncDatabases"), false).toBool();
    m_location.syncDatabasesUrl = settings.value(QStringLiteral("locations/syncDatabasesUrl"), m_location.syncDatabasesUrl).toString();
    m_location.noBonjourDatabases = settings.value(QStringLiteral("locations/noBonjourDatabases"), false).toBool();

    m_location.databases.clear();
    const int dbCount = settings.beginReadArray(QStringLiteral("locations/databases"));
    for (int i = 0; i < dbCount; ++i) {
        settings.setArrayIndex(i);
        RadiovaDbServer server;
        server.address = settings.value(QStringLiteral("address")).toString();
        server.description = settings.value(QStringLiteral("description")).toString();
        if (!server.address.trimmed().isEmpty())
            m_location.databases.append(server);
    }
    settings.endArray();

    m_location.localPaths.clear();
    const int pathCount = settings.beginReadArray(QStringLiteral("locations/localPaths"));
    for (int i = 0; i < pathCount; ++i) {
        settings.setArrayIndex(i);
        LocalDatabasePath path;
        path.path = settings.value(QStringLiteral("path")).toString();
        path.description = settings.value(QStringLiteral("description")).toString();
        if (!path.path.trimmed().isEmpty())
            m_location.localPaths.append(path);
    }
    settings.endArray();
}

void PacsNodes::save() const
{
    QSettings settings;
    settings.beginWriteArray(kGroup);
    for (int i = 0; i < m_nodes.size(); ++i) {
        settings.setArrayIndex(i);
        const PacsNode &node = m_nodes[i];
        settings.setValue(QStringLiteral("name"), node.name);
        settings.setValue(QStringLiteral("aeTitle"), node.aeTitle);
        settings.setValue(QStringLiteral("host"), node.host);
        settings.setValue(QStringLiteral("port"), node.port);
        settings.setValue(QStringLiteral("activated"), node.activated);
        settings.setValue(QStringLiteral("qr"), node.qr);
        settings.setValue(QStringLiteral("retrieveMode"), node.retrieveMode);
        settings.setValue(QStringLiteral("send"), node.send);
        settings.setValue(QStringLiteral("tlsEnabled"), node.tlsEnabled);
        settings.setValue(QStringLiteral("transferSyntax"), node.transferSyntax);
        settings.setValue(QStringLiteral("wadoPort"), node.wadoPort);
        settings.setValue(QStringLiteral("wadoPath"), node.wadoPath);
        settings.setValue(QStringLiteral("wadoHttps"), node.wadoHttps);
        settings.setValue(QStringLiteral("wadoUsername"), node.wadoUsername);
        settings.setValue(QStringLiteral("wadoPassword"), node.wadoPassword);
        settings.setValue(QStringLiteral("wadoTransferSyntax"), node.wadoTransferSyntax);
        settings.setValue(QStringLiteral("tlsAuthenticated"), node.tlsAuthenticated);
        settings.setValue(QStringLiteral("tlsCertificate"), node.tlsCertificate);
        settings.setValue(QStringLiteral("tlsPeerVerification"), node.tlsPeerVerification);
        settings.setValue(QStringLiteral("tlsCiphers"), node.tlsCiphers);
        settings.setValue(QStringLiteral("tlsUseDh"), node.tlsUseDh);
        settings.setValue(QStringLiteral("tlsDhFile"), node.tlsDhFile);
        settings.setValue(QStringLiteral("tlsTrustedFile"), node.tlsTrustedFile);
    }
    settings.endArray();

    settings.setValue(QStringLiteral("locations/searchBonjour"), m_location.searchBonjour);
    settings.setValue(QStringLiteral("locations/imageLevelRetrieve"), m_location.imageLevelRetrieve);
    settings.setValue(QStringLiteral("locations/restartAutoQuery"), m_location.restartAutoQuery);
    settings.setValue(QStringLiteral("locations/cfindComments"), m_location.cfindComments);
    settings.setValue(QStringLiteral("locations/syncNodes"), m_location.syncNodes);
    settings.setValue(QStringLiteral("locations/syncUrl"), m_location.syncUrl);
    settings.setValue(QStringLiteral("locations/stringEncoding"), m_location.stringEncoding);
    settings.setValue(QStringLiteral("locations/syncDatabases"), m_location.syncDatabases);
    settings.setValue(QStringLiteral("locations/syncDatabasesUrl"), m_location.syncDatabasesUrl);
    settings.setValue(QStringLiteral("locations/noBonjourDatabases"), m_location.noBonjourDatabases);

    settings.beginWriteArray(QStringLiteral("locations/databases"));
    for (int i = 0; i < m_location.databases.size(); ++i) {
        settings.setArrayIndex(i);
        settings.setValue(QStringLiteral("address"), m_location.databases[i].address);
        settings.setValue(QStringLiteral("description"), m_location.databases[i].description);
    }
    settings.endArray();

    settings.beginWriteArray(QStringLiteral("locations/localPaths"));
    for (int i = 0; i < m_location.localPaths.size(); ++i) {
        settings.setArrayIndex(i);
        settings.setValue(QStringLiteral("path"), m_location.localPaths[i].path);
        settings.setValue(QStringLiteral("description"), m_location.localPaths[i].description);
    }
    settings.endArray();
}
