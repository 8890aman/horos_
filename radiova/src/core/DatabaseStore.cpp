#include "DatabaseStore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QThread>
#include <QVariant>

namespace {

constexpr int kPostgresPort = 54329;
const QString kPostgresUser = QStringLiteral("radiova");
const QString kPostgresHost = QStringLiteral("127.0.0.1");

QString postgresPrefix()
{
#ifdef Q_OS_WIN
    const QString besideApp = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("pgsql"));
    if (QFileInfo::exists(QDir(besideApp).filePath(QStringLiteral("bin/pg_ctl.exe"))))
        return besideApp;
    const QString local = QDir::home().filePath(QStringLiteral(".local/radiova-postgres/pgsql"));
    if (QFileInfo::exists(QDir(local).filePath(QStringLiteral("bin/pg_ctl.exe"))))
        return local;
    return besideApp;
#else
    return QDir::home().filePath(QStringLiteral(".local/radiova-postgres"));
#endif
}

QString postgresBin(const QString &name)
{
#ifdef Q_OS_WIN
    return QDir(postgresPrefix()).filePath(QStringLiteral("bin/") + name + QStringLiteral(".exe"));
#else
    return QDir(postgresPrefix()).filePath(QStringLiteral("usr/lib/postgresql/18/bin/") + name);
#endif
}

QString postgresDataDir()
{
    return QDir::home().filePath(QStringLiteral(".local/share/Radiova/postgres"));
}

QString postgresLibDir()
{
    return QDir(postgresPrefix()).filePath(QStringLiteral("usr/lib/x86_64-linux-gnu"));
}

QString postgresPluginDir()
{
    return QDir(postgresPrefix()).filePath(QStringLiteral("usr/lib/x86_64-linux-gnu/qt6/plugins"));
}

bool serverAcceptsConnections()
{
    QTcpSocket socket;
    socket.connectToHost(kPostgresHost, kPostgresPort);
    const bool ok = socket.waitForConnected(250);
    socket.close();
    return ok;
}

#ifdef Q_OS_WIN
QString postgresWindowsPath()
{
    const QString bin = QFileInfo(postgresBin(QStringLiteral("pg_ctl"))).absolutePath();
    // The VC runtime is a PATH fallback so a system/installed runtime (or
    // Wine's) is preferred; pgsql\vcrt is used only when none is present.
    const QString vcrt = QDir(postgresPrefix()).filePath(QStringLiteral("vcrt"));
    if (QDir(vcrt).exists())
        return bin + QLatin1Char(';') + vcrt;
    return bin;
}
#endif

QProcessEnvironment postgresEnvironment()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
#ifdef Q_OS_WIN
    env.insert(QStringLiteral("PATH"), postgresWindowsPath() + QLatin1Char(';') + env.value(QStringLiteral("PATH")));
#else
    const QString libs = postgresLibDir();
    const QString existing = env.value(QStringLiteral("LD_LIBRARY_PATH"));
    env.insert(QStringLiteral("LD_LIBRARY_PATH"), existing.isEmpty() ? libs : libs + QLatin1Char(':') + existing);
    env.insert(QStringLiteral("PATH"), QFileInfo(postgresBin(QStringLiteral("pg_ctl"))).absolutePath()
                                           + QLatin1Char(':') + env.value(QStringLiteral("PATH")));
#endif
    return env;
}

bool runPostgresTool(const QString &program, const QStringList &arguments, QString *error)
{
    QProcess process;
    process.setProcessEnvironment(postgresEnvironment());
    process.start(program, arguments);
    if (!process.waitForFinished(30000)) {
        process.kill();
        if (error)
            *error = QStringLiteral("PostgreSQL tool timed out: %1").arg(program);
        return false;
    }
    if (process.exitCode() != 0) {
        if (error) {
            *error = QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
            if (error->isEmpty())
                *error = QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
            if (error->isEmpty())
                *error = QStringLiteral("%1 failed").arg(QFileInfo(program).fileName());
        }
        return false;
    }
    return true;
}

void addSqlDriverPath()
{
    const QString plugins = postgresPluginDir();
    if (QDir(plugins).exists())
        QCoreApplication::addLibraryPath(plugins);
    const QString besideApp = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("sqldrivers"));
    if (QDir(besideApp).exists())
        QCoreApplication::addLibraryPath(QCoreApplication::applicationDirPath());
}

QString catalogNameForPath(const QString &databasePath)
{
    const QByteArray hash = QCryptographicHash::hash(
        QFileInfo(databasePath).absoluteFilePath().toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStringLiteral("radiova_") + QString::fromLatin1(hash.left(16));
}

} // namespace

DatabaseStore::DatabaseStore(const QString &connectionName)
    : m_connectionName(connectionName)
{
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    m_databasePath = QDir(root).filePath(QStringLiteral("database/radiova.sqlite"));
}

DatabaseStore::~DatabaseStore()
{
    if (m_database.isValid()) {
        m_database.close();
        m_database = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

QString DatabaseStore::catalogDatabaseName() const
{
    return catalogNameForPath(m_databasePath);
}

bool DatabaseStore::ensureServer()
{
    if (serverAcceptsConnections())
        return true;

    const QString dataDir = postgresDataDir();
    const QString initdb = postgresBin(QStringLiteral("initdb"));
    const QString pgCtl = postgresBin(QStringLiteral("pg_ctl"));
    if (!QFileInfo::exists(pgCtl)) {
        m_errorString = QStringLiteral("PostgreSQL is not available. Radiova looks for a local server on port %1.")
                            .arg(kPostgresPort);
        return false;
    }

    QDir().mkpath(dataDir);
    if (!QFileInfo::exists(QDir(dataDir).filePath(QStringLiteral("PG_VERSION")))) {
        QString error;
        if (!runPostgresTool(initdb,
                             {QStringLiteral("-D"), dataDir, QStringLiteral("--auth=trust"),
                              QStringLiteral("--username=") + kPostgresUser, QStringLiteral("--no-instructions")},
                             &error)) {
            m_errorString = QStringLiteral("Could not create the PostgreSQL catalog: %1").arg(error);
            return false;
        }
    }

    QString error;
    if (!runPostgresTool(pgCtl,
                         {QStringLiteral("-D"), dataDir, QStringLiteral("-l"),
                          QDir(dataDir).filePath(QStringLiteral("server.log")),
                          QStringLiteral("-o"),
#ifdef Q_OS_WIN
                          QStringLiteral("-p %1 -c listen_addresses=127.0.0.1").arg(kPostgresPort),
#else
                          QStringLiteral("-p %1 -k /tmp -c listen_addresses=127.0.0.1").arg(kPostgresPort),
#endif
                          QStringLiteral("start")},
                         &error)) {
        if (!serverAcceptsConnections()) {
            m_errorString = QStringLiteral("Could not start PostgreSQL: %1").arg(error);
            return false;
        }
    }

    for (int i = 0; i < 40; ++i) {
        if (serverAcceptsConnections())
            return true;
        QThread::msleep(100);
    }
    m_errorString = QStringLiteral("PostgreSQL did not start on port %1.").arg(kPostgresPort);
    return false;
}

bool DatabaseStore::ensureCatalogDatabase(const QString &databaseName)
{
    const QString adminName = m_connectionName + QStringLiteral("-admin");
    {
        QSqlDatabase admin = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), adminName);
        admin.setHostName(kPostgresHost);
        admin.setPort(kPostgresPort);
        admin.setDatabaseName(QStringLiteral("postgres"));
        admin.setUserName(kPostgresUser);
        admin.setConnectOptions(QStringLiteral("connect_timeout=3"));
        if (!admin.open()) {
            m_errorString = admin.lastError().text();
            admin = QSqlDatabase();
            QSqlDatabase::removeDatabase(adminName);
            return false;
        }

        QSqlQuery exists(admin);
        exists.prepare(QStringLiteral("SELECT 1 FROM pg_database WHERE datname = ?"));
        exists.addBindValue(databaseName);
        if (!exists.exec()) {
            m_errorString = exists.lastError().text();
            admin.close();
            admin = QSqlDatabase();
            QSqlDatabase::removeDatabase(adminName);
            return false;
        }
        if (!exists.next()) {
            QSqlQuery create(admin);
            if (!create.exec(QStringLiteral("CREATE DATABASE %1").arg(databaseName))) {
                m_errorString = create.lastError().text();
                admin.close();
                admin = QSqlDatabase();
                QSqlDatabase::removeDatabase(adminName);
                return false;
            }
        }
        admin.close();
    }
    QSqlDatabase::removeDatabase(adminName);
    return true;
}

bool DatabaseStore::open()
{
    if (m_open)
        return true;

    const QFileInfo databaseFile(m_databasePath);
    QDir().mkpath(databaseFile.absolutePath());

    addSqlDriverPath();
#ifdef Q_OS_WIN
    // qsqlpsql.dll loads LIBPQ.dll from the bundled server directory.
    const QString postgresBinDir = QFileInfo(postgresBin(QStringLiteral("pg_ctl"))).absolutePath();
    if (QDir(postgresBinDir).exists()) {
        const QByteArray path = qgetenv("PATH");
        const QByteArray prefix = QDir::toNativeSeparators(postgresWindowsPath()).toLocal8Bit();
        if (!path.startsWith(prefix))
            qputenv("PATH", prefix + ';' + path);
    }
#endif
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL"))) {
        m_errorString = QStringLiteral("The Qt PostgreSQL driver is missing.");
        return false;
    }
    if (!ensureServer())
        return false;

    const QString databaseName = catalogDatabaseName();
    if (!ensureCatalogDatabase(databaseName))
        return false;

    m_database = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), m_connectionName);
    m_database.setHostName(kPostgresHost);
    m_database.setPort(kPostgresPort);
    m_database.setDatabaseName(databaseName);
    m_database.setUserName(kPostgresUser);
    m_database.setConnectOptions(QStringLiteral("connect_timeout=3"));
    if (!m_database.open()) {
        m_errorString = m_database.lastError().text();
        return false;
    }

    QSqlQuery quiet(m_database);
    quiet.exec(QStringLiteral("SET client_min_messages TO WARNING"));

    m_open = createSchema() && migrateSqliteIfNeeded();
    return m_open;
}

bool DatabaseStore::openAt(const QString &databasePath)
{
    if (m_database.isValid()) {
        m_database.close();
        m_database = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connectionName);
    }
    m_open = false;
    m_databasePath = databasePath;
    return open();
}

bool DatabaseStore::isOpen() const
{
    return m_open;
}

QVector<StudyRecord> DatabaseStore::loadSeries()
{
    QVector<StudyRecord> records;
    if (!m_open)
        return records;

    QSqlQuery seriesQuery(m_database);
    if (!seriesQuery.exec(QStringLiteral(R"(
        SELECT series_key, patient_name, patient_id, study_date, modality, study_description,
               series_description, study_instance_uid, series_instance_uid, rows, columns,
               row_spacing, column_spacing, patient_age, patient_birth_date, accession_number,
               study_id, referring_physician, performing_physician, institution_name,
               study_time, comments, locked, date_added, date_opened,
               series_number, series_date, series_time
        FROM series
        ORDER BY lower(patient_name), study_date DESC, lower(series_description)
    )"))) {
        m_errorString = seriesQuery.lastError().text();
        return records;
    }

    QHash<QString, int> indexByKey;
    while (seriesQuery.next()) {
        StudyRecord record;
        record.seriesKey = seriesQuery.value(0).toString();
        record.patientName = seriesQuery.value(1).toString();
        record.patientId = seriesQuery.value(2).toString();
        record.studyDate = seriesQuery.value(3).toString();
        record.modality = seriesQuery.value(4).toString();
        record.studyDescription = seriesQuery.value(5).toString();
        record.seriesDescription = seriesQuery.value(6).toString();
        record.studyInstanceUid = seriesQuery.value(7).toString();
        record.seriesInstanceUid = seriesQuery.value(8).toString();
        record.rows = seriesQuery.value(9).toInt();
        record.columns = seriesQuery.value(10).toInt();
        record.rowSpacing = seriesQuery.value(11).toDouble();
        record.columnSpacing = seriesQuery.value(12).toDouble();
        record.patientAge = seriesQuery.value(13).toString();
        record.patientBirthDate = seriesQuery.value(14).toString();
        record.accessionNumber = seriesQuery.value(15).toString();
        record.studyId = seriesQuery.value(16).toString();
        record.referringPhysician = seriesQuery.value(17).toString();
        record.performingPhysician = seriesQuery.value(18).toString();
        record.institutionName = seriesQuery.value(19).toString();
        record.studyTime = seriesQuery.value(20).toString();
        record.comments = seriesQuery.value(21).toString();
        record.locked = seriesQuery.value(22).toInt() != 0;
        record.dateAdded = seriesQuery.value(23).toString();
        record.dateOpened = seriesQuery.value(24).toString();
        record.seriesNumber = seriesQuery.value(25).toString();
        record.seriesDate = seriesQuery.value(26).toString();
        record.seriesTime = seriesQuery.value(27).toString();
        indexByKey.insert(record.seriesKey, records.size());
        records << record;
    }

    QSqlQuery filesQuery(m_database);
    if (!filesQuery.exec(QStringLiteral("SELECT series_key, file_path FROM files ORDER BY series_key, position"))) {
        m_errorString = filesQuery.lastError().text();
        return {};
    }
    while (filesQuery.next()) {
        const auto found = indexByKey.constFind(filesQuery.value(0).toString());
        if (found == indexByKey.cend())
            continue;
        records[*found].filePaths << filesQuery.value(1).toString();
    }

    QVector<StudyRecord> withFiles;
    withFiles.reserve(records.size());
    for (StudyRecord &record : records) {
        if (!record.filePaths.isEmpty())
            withFiles << record;
    }
    return withFiles;
}

bool DatabaseStore::saveSeries(const QVector<StudyRecord> &records)
{
    if (!m_open || records.isEmpty())
        return false;

    if (!m_database.transaction()) {
        m_errorString = m_database.lastError().text();
        return false;
    }

    // locked, comments, date_added and date_opened are deliberately NOT part of
    // ON CONFLICT ... DO UPDATE: they carry Radiova-side state that a re-import
    // of the same files must not clobber.
    QSqlQuery upsert(m_database);
    upsert.prepare(QStringLiteral(R"(
        INSERT INTO series(series_key, patient_name, patient_id, study_date, modality,
                           study_description, series_description, study_instance_uid,
                           series_instance_uid, rows, columns, row_spacing, column_spacing,
                           patient_age, patient_birth_date, accession_number, study_id,
                           referring_physician, performing_physician, institution_name,
                           study_time, comments, locked, date_added, date_opened,
                           series_number, series_date, series_time)
        VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(series_key) DO UPDATE SET
            patient_name = excluded.patient_name,
            patient_id = excluded.patient_id,
            study_date = excluded.study_date,
            modality = excluded.modality,
            study_description = excluded.study_description,
            series_description = excluded.series_description,
            study_instance_uid = excluded.study_instance_uid,
            series_instance_uid = excluded.series_instance_uid,
            rows = excluded.rows,
            columns = excluded.columns,
            row_spacing = excluded.row_spacing,
            column_spacing = excluded.column_spacing,
            patient_age = excluded.patient_age,
            patient_birth_date = excluded.patient_birth_date,
            accession_number = excluded.accession_number,
            study_id = excluded.study_id,
            referring_physician = excluded.referring_physician,
            performing_physician = excluded.performing_physician,
            institution_name = excluded.institution_name,
            study_time = excluded.study_time,
            series_number = excluded.series_number,
            series_date = excluded.series_date,
            series_time = excluded.series_time
    )"));

    QSqlQuery deleteFiles(m_database);
    deleteFiles.prepare(QStringLiteral("DELETE FROM files WHERE series_key = ?"));

    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);

    for (const StudyRecord &record : records) {
        upsert.addBindValue(record.seriesKey);
        upsert.addBindValue(record.patientName);
        upsert.addBindValue(record.patientId);
        upsert.addBindValue(record.studyDate);
        upsert.addBindValue(record.modality);
        upsert.addBindValue(record.studyDescription);
        upsert.addBindValue(record.seriesDescription);
        upsert.addBindValue(record.studyInstanceUid);
        upsert.addBindValue(record.seriesInstanceUid);
        upsert.addBindValue(record.rows);
        upsert.addBindValue(record.columns);
        upsert.addBindValue(record.rowSpacing);
        upsert.addBindValue(record.columnSpacing);
        upsert.addBindValue(record.patientAge);
        upsert.addBindValue(record.patientBirthDate);
        upsert.addBindValue(record.accessionNumber);
        upsert.addBindValue(record.studyId);
        upsert.addBindValue(record.referringPhysician);
        upsert.addBindValue(record.performingPhysician);
        upsert.addBindValue(record.institutionName);
        upsert.addBindValue(record.studyTime);
        upsert.addBindValue(record.comments);
        upsert.addBindValue(record.locked ? 1 : 0);
        upsert.addBindValue(record.dateAdded.isEmpty() ? now : record.dateAdded);
        upsert.addBindValue(record.dateOpened);
        upsert.addBindValue(record.seriesNumber);
        upsert.addBindValue(record.seriesDate);
        upsert.addBindValue(record.seriesTime);
        if (!upsert.exec()) {
            m_errorString = upsert.lastError().text();
            m_database.rollback();
            return false;
        }
        upsert.finish();

        deleteFiles.addBindValue(record.seriesKey);
        if (!deleteFiles.exec()) {
            m_errorString = deleteFiles.lastError().text();
            m_database.rollback();
            return false;
        }
        deleteFiles.finish();

        const int chunk = 200;
        for (int start = 0; start < record.filePaths.size(); start += chunk) {
            const int count = qMin(chunk, record.filePaths.size() - start);
            QString sql = QStringLiteral("INSERT INTO files(series_key, file_path, position) VALUES ");
            for (int i = 0; i < count; ++i) {
                if (i)
                    sql += QLatin1Char(',');
                sql += QStringLiteral("(?, ?, ?)");
            }
            sql += QStringLiteral(" ON CONFLICT (series_key, file_path) DO UPDATE SET position = excluded.position");
            QSqlQuery insertFile(m_database);
            insertFile.prepare(sql);
            for (int i = 0; i < count; ++i) {
                insertFile.addBindValue(record.seriesKey);
                insertFile.addBindValue(record.filePaths.at(start + i));
                insertFile.addBindValue(start + i);
            }
            if (!insertFile.exec()) {
                m_errorString = insertFile.lastError().text();
                m_database.rollback();
                return false;
            }
        }
    }

    if (!m_database.commit()) {
        m_errorString = m_database.lastError().text();
        return false;
    }
    return true;
}

QVector<DatabaseStore::Album> DatabaseStore::albums() const
{
    QVector<Album> result;
    if (!m_open)
        return result;

    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral("SELECT id, name, rule_json FROM albums ORDER BY lower(name)")))
        return result;

    while (query.next()) {
        Album album;
        album.id = query.value(0).toInt();
        album.name = query.value(1).toString();
        album.ruleJson = query.value(2).toString();
        result << album;
    }
    return result;
}

int DatabaseStore::createAlbum(const QString &name, const QString &ruleJson)
{
    if (!m_open || name.trimmed().isEmpty())
        return -1;

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("INSERT INTO albums(name, rule_json) VALUES(?, ?) RETURNING id"));
    query.addBindValue(name.trimmed());
    query.addBindValue(ruleJson);
    if (!query.exec() || !query.next()) {
        m_errorString = query.lastError().text();
        return -1;
    }
    return query.value(0).toInt();
}

bool DatabaseStore::renameAlbum(int albumId, const QString &name)
{
    if (!m_open || name.trimmed().isEmpty())
        return false;

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("UPDATE albums SET name = ? WHERE id = ?"));
    query.addBindValue(name.trimmed());
    query.addBindValue(albumId);
    if (!query.exec()) {
        m_errorString = query.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseStore::removeAlbum(int albumId)
{
    if (!m_open)
        return false;

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("DELETE FROM album_items WHERE album_id = ?"));
    query.addBindValue(albumId);
    if (!query.exec()) {
        m_errorString = query.lastError().text();
        return false;
    }
    query.prepare(QStringLiteral("DELETE FROM albums WHERE id = ?"));
    query.addBindValue(albumId);
    if (!query.exec()) {
        m_errorString = query.lastError().text();
        return false;
    }
    return true;
}

QStringList DatabaseStore::albumSeriesKeys(int albumId) const
{
    QStringList keys;
    if (!m_open)
        return keys;

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT series_key FROM album_items WHERE album_id = ?"));
    query.addBindValue(albumId);
    if (!query.exec())
        return keys;
    while (query.next())
        keys << query.value(0).toString();
    return keys;
}

bool DatabaseStore::addToAlbum(int albumId, const QStringList &seriesKeys)
{
    if (!m_open || seriesKeys.isEmpty())
        return false;

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT INTO album_items(album_id, series_key) VALUES(?, ?) ON CONFLICT DO NOTHING"));
    for (const QString &key : seriesKeys) {
        query.addBindValue(albumId);
        query.addBindValue(key);
        if (!query.exec()) {
            m_errorString = query.lastError().text();
            return false;
        }
        query.finish();
    }
    return true;
}

bool DatabaseStore::removeFromAlbum(int albumId, const QStringList &seriesKeys)
{
    if (!m_open || seriesKeys.isEmpty())
        return false;

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("DELETE FROM album_items WHERE album_id = ? AND series_key = ?"));
    for (const QString &key : seriesKeys) {
        query.addBindValue(albumId);
        query.addBindValue(key);
        if (!query.exec()) {
            m_errorString = query.lastError().text();
            return false;
        }
        query.finish();
    }
    return true;
}

QHash<QString, QStringList> DatabaseStore::seriesAlbumNames() const
{
    QHash<QString, QStringList> names;
    if (!m_open)
        return names;

    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral(R"(
        SELECT album_items.series_key, albums.name
        FROM album_items JOIN albums ON albums.id = album_items.album_id
        ORDER BY lower(albums.name)
    )")))
        return names;

    while (query.next())
        names[query.value(0).toString()] << query.value(1).toString();
    return names;
}

bool DatabaseStore::removeSeries(const QStringList &seriesKeys)
{
    if (!m_open || seriesKeys.isEmpty())
        return false;

    if (!m_database.transaction()) {
        m_errorString = m_database.lastError().text();
        return false;
    }

    const QStringList tables = {
        QStringLiteral("DELETE FROM files WHERE series_key = ?"),
        QStringLiteral("DELETE FROM album_items WHERE series_key = ?"),
        QStringLiteral("DELETE FROM series WHERE series_key = ?")
    };
    for (const QString &key : seriesKeys) {
        for (const QString &statement : tables) {
            QSqlQuery query(m_database);
            query.prepare(statement);
            query.addBindValue(key);
            if (!query.exec()) {
                m_errorString = query.lastError().text();
                m_database.rollback();
                return false;
            }
        }
    }

    if (!m_database.commit()) {
        m_errorString = m_database.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseStore::clearSeries()
{
    if (!m_open)
        return false;

    QSqlQuery query(m_database);
    for (const QString &statement : {
             QStringLiteral("DELETE FROM files"),
             QStringLiteral("DELETE FROM album_items"),
             QStringLiteral("DELETE FROM series")}) {
        if (!query.exec(statement)) {
            m_errorString = query.lastError().text();
            return false;
        }
    }
    return true;
}

bool DatabaseStore::setSeriesLocked(const QStringList &seriesKeys, bool locked)
{
    if (!m_open || seriesKeys.isEmpty())
        return false;

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("UPDATE series SET locked = ? WHERE series_key = ?"));
    for (const QString &key : seriesKeys) {
        query.addBindValue(locked ? 1 : 0);
        query.addBindValue(key);
        if (!query.exec()) {
            m_errorString = query.lastError().text();
            return false;
        }
        query.finish();
    }
    return true;
}

bool DatabaseStore::setSeriesComments(const QString &seriesKey, const QString &comments)
{
    if (!m_open || seriesKey.isEmpty())
        return false;

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("UPDATE series SET comments = ? WHERE series_key = ?"));
    query.addBindValue(comments);
    query.addBindValue(seriesKey);
    if (!query.exec()) {
        m_errorString = query.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseStore::markSeriesOpened(const QStringList &seriesKeys, const QString &isoDateTime)
{
    if (!m_open || seriesKeys.isEmpty())
        return false;

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("UPDATE series SET date_opened = ? WHERE series_key = ?"));
    for (const QString &key : seriesKeys) {
        query.addBindValue(isoDateTime);
        query.addBindValue(key);
        if (!query.exec()) {
            m_errorString = query.lastError().text();
            return false;
        }
        query.finish();
    }
    return true;
}

QString DatabaseStore::errorString() const
{
    return m_errorString;
}

QString DatabaseStore::databasePath() const
{
    return m_databasePath;
}

QString DatabaseStore::rootDirectory() const
{
    return QFileInfo(m_databasePath).absolutePath();
}

QString DatabaseStore::dataDirectory() const
{
    return QDir(rootDirectory()).filePath(QStringLiteral("Radiova"));
}

bool DatabaseStore::createSchema()
{
    QSqlQuery query(m_database);
    const QStringList statements = {
        QStringLiteral(R"(
            CREATE TABLE IF NOT EXISTS series(
                series_key TEXT PRIMARY KEY,
                patient_name TEXT,
                patient_id TEXT,
                study_date TEXT,
                modality TEXT,
                study_description TEXT,
                series_description TEXT,
                study_instance_uid TEXT,
                series_instance_uid TEXT,
                rows INTEGER,
                columns INTEGER,
                row_spacing DOUBLE PRECISION,
                column_spacing DOUBLE PRECISION,
                patient_age TEXT,
                patient_birth_date TEXT,
                accession_number TEXT,
                study_id TEXT,
                referring_physician TEXT,
                performing_physician TEXT,
                institution_name TEXT,
                study_time TEXT,
                comments TEXT,
                locked INTEGER DEFAULT 0,
                date_added TEXT,
                date_opened TEXT,
                series_number TEXT,
                series_date TEXT,
                series_time TEXT
            )
        )"),
        QStringLiteral(R"(
            CREATE TABLE IF NOT EXISTS files(
                series_key TEXT NOT NULL,
                file_path TEXT NOT NULL,
                position INTEGER NOT NULL,
                PRIMARY KEY(series_key, file_path)
            )
        )"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS files_series_position ON files(series_key, position)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS series_patient_id ON series(patient_id)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS series_study_date ON series(study_date)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS series_modality ON series(modality)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS series_study_uid ON series(study_instance_uid)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS series_series_uid ON series(series_instance_uid)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS series_name_date ON series(lower(patient_name), study_date DESC)"),
        QStringLiteral(R"(
            CREATE TABLE IF NOT EXISTS albums(
                id INTEGER GENERATED BY DEFAULT AS IDENTITY PRIMARY KEY,
                name TEXT NOT NULL,
                rule_json TEXT
            )
        )"),
        QStringLiteral(R"(
            CREATE TABLE IF NOT EXISTS album_items(
                album_id INTEGER NOT NULL,
                series_key TEXT NOT NULL,
                PRIMARY KEY(album_id, series_key)
            )
        )"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS album_items_series ON album_items(series_key)")
    };

    for (const QString &statement : statements) {
        if (!query.exec(statement)) {
            m_errorString = query.lastError().text();
            return false;
        }
    }
    return true;
}

bool DatabaseStore::migrateSqliteIfNeeded()
{
    if (!QFileInfo::exists(m_databasePath) || !QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        return true;

    QSqlQuery count(m_database);
    if (!count.exec(QStringLiteral("SELECT COUNT(*) FROM series")) || !count.next()) {
        m_errorString = count.lastError().text();
        return false;
    }
    if (count.value(0).toInt() > 0)
        return true;

    const QString sqliteName = m_connectionName + QStringLiteral("-sqlite");
    bool migrated = false;
    {
        QSqlDatabase sqlite = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), sqliteName);
        sqlite.setDatabaseName(m_databasePath);
        if (!sqlite.open()) {
            m_errorString = sqlite.lastError().text();
            sqlite = QSqlDatabase();
            QSqlDatabase::removeDatabase(sqliteName);
            return false;
        }

        QSqlQuery sqliteCount(sqlite);
        if (!sqliteCount.exec(QStringLiteral("SELECT COUNT(*) FROM series")) || !sqliteCount.next()) {
            sqlite.close();
            sqlite = QSqlDatabase();
            QSqlDatabase::removeDatabase(sqliteName);
            return true;
        }
        if (sqliteCount.value(0).toInt() == 0) {
            sqlite.close();
            sqlite = QSqlDatabase();
            QSqlDatabase::removeDatabase(sqliteName);
            return true;
        }

        if (!m_database.transaction()) {
            m_errorString = m_database.lastError().text();
            sqlite.close();
            sqlite = QSqlDatabase();
            QSqlDatabase::removeDatabase(sqliteName);
            return false;
        }

        QSqlQuery readSeries(sqlite);
        if (!readSeries.exec(QStringLiteral(R"(
            SELECT series_key, patient_name, patient_id, study_date, modality, study_description,
                   series_description, study_instance_uid, series_instance_uid, rows, columns,
                   row_spacing, column_spacing, patient_age, patient_birth_date, accession_number,
                   study_id, referring_physician, performing_physician, institution_name,
                   study_time, comments, locked, date_added, date_opened,
                   series_number, series_date, series_time
            FROM series
        )"))) {
            m_errorString = readSeries.lastError().text();
            m_database.rollback();
            sqlite.close();
            sqlite = QSqlDatabase();
            QSqlDatabase::removeDatabase(sqliteName);
            return false;
        }

        QSqlQuery insertSeries(m_database);
        insertSeries.prepare(QStringLiteral(R"(
            INSERT INTO series(series_key, patient_name, patient_id, study_date, modality,
                               study_description, series_description, study_instance_uid,
                               series_instance_uid, rows, columns, row_spacing, column_spacing,
                               patient_age, patient_birth_date, accession_number, study_id,
                               referring_physician, performing_physician, institution_name,
                               study_time, comments, locked, date_added, date_opened,
                               series_number, series_date, series_time)
            VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            ON CONFLICT (series_key) DO NOTHING
        )"));
        while (readSeries.next()) {
            for (int i = 0; i < 28; ++i)
                insertSeries.addBindValue(readSeries.value(i));
            if (!insertSeries.exec()) {
                m_errorString = insertSeries.lastError().text();
                m_database.rollback();
                sqlite.close();
                sqlite = QSqlDatabase();
                QSqlDatabase::removeDatabase(sqliteName);
                return false;
            }
            insertSeries.finish();
        }

        QSqlQuery readFiles(sqlite);
        if (readFiles.exec(QStringLiteral("SELECT series_key, file_path, position FROM files"))) {
            QSqlQuery insertFile(m_database);
            insertFile.prepare(QStringLiteral(
                "INSERT INTO files(series_key, file_path, position) VALUES(?, ?, ?) ON CONFLICT DO NOTHING"));
            while (readFiles.next()) {
                insertFile.addBindValue(readFiles.value(0));
                insertFile.addBindValue(readFiles.value(1));
                insertFile.addBindValue(readFiles.value(2));
                if (!insertFile.exec()) {
                    m_errorString = insertFile.lastError().text();
                    m_database.rollback();
                    sqlite.close();
                    sqlite = QSqlDatabase();
                    QSqlDatabase::removeDatabase(sqliteName);
                    return false;
                }
                insertFile.finish();
            }
        }

        QSqlQuery readAlbums(sqlite);
        if (readAlbums.exec(QStringLiteral("SELECT id, name, rule_json FROM albums"))) {
            QSqlQuery insertAlbum(m_database);
            insertAlbum.prepare(QStringLiteral(
                "INSERT INTO albums(id, name, rule_json) VALUES(?, ?, ?) ON CONFLICT (id) DO NOTHING"));
            while (readAlbums.next()) {
                insertAlbum.addBindValue(readAlbums.value(0));
                insertAlbum.addBindValue(readAlbums.value(1));
                insertAlbum.addBindValue(readAlbums.value(2));
                if (!insertAlbum.exec()) {
                    m_errorString = insertAlbum.lastError().text();
                    m_database.rollback();
                    sqlite.close();
                    sqlite = QSqlDatabase();
                    QSqlDatabase::removeDatabase(sqliteName);
                    return false;
                }
                insertAlbum.finish();
            }
        }

        QSqlQuery readItems(sqlite);
        if (readItems.exec(QStringLiteral("SELECT album_id, series_key FROM album_items"))) {
            QSqlQuery insertItem(m_database);
            insertItem.prepare(QStringLiteral(
                "INSERT INTO album_items(album_id, series_key) VALUES(?, ?) ON CONFLICT DO NOTHING"));
            while (readItems.next()) {
                insertItem.addBindValue(readItems.value(0));
                insertItem.addBindValue(readItems.value(1));
                if (!insertItem.exec()) {
                    m_errorString = insertItem.lastError().text();
                    m_database.rollback();
                    sqlite.close();
                    sqlite = QSqlDatabase();
                    QSqlDatabase::removeDatabase(sqliteName);
                    return false;
                }
                insertItem.finish();
            }
        }

        if (!m_database.commit()) {
            m_errorString = m_database.lastError().text();
            sqlite.close();
            sqlite = QSqlDatabase();
            QSqlDatabase::removeDatabase(sqliteName);
            return false;
        }

        QSqlQuery resetIds(m_database);
        resetIds.exec(QStringLiteral(
            "SELECT setval(pg_get_serial_sequence('albums', 'id'), COALESCE((SELECT MAX(id) FROM albums), 1), true)"));
        migrated = true;
        sqlite.close();
    }
    QSqlDatabase::removeDatabase(sqliteName);
    Q_UNUSED(migrated);
    return true;
}
