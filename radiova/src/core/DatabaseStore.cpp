#include "DatabaseStore.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QPair>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QVariant>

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

bool DatabaseStore::open()
{
    if (m_open)
        return true;

    const QFileInfo databaseFile(m_databasePath);
    QDir().mkpath(databaseFile.absolutePath());

    m_database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    m_database.setDatabaseName(m_databasePath);
    if (!m_database.open()) {
        m_errorString = m_database.lastError().text();
        return false;
    }

    m_open = createSchema();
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
        ORDER BY patient_name COLLATE NOCASE, study_date DESC, series_description COLLATE NOCASE
    )"))) {
        m_errorString = seriesQuery.lastError().text();
        return records;
    }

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

        QSqlQuery filesQuery(m_database);
        filesQuery.prepare(QStringLiteral("SELECT file_path FROM files WHERE series_key = ? ORDER BY position"));
        filesQuery.addBindValue(record.seriesKey);
        if (filesQuery.exec()) {
            while (filesQuery.next())
                record.filePaths << filesQuery.value(0).toString();
        }
        if (!record.filePaths.isEmpty())
            records << record;
    }

    return records;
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

    QSqlQuery insertFile(m_database);
    insertFile.prepare(QStringLiteral("INSERT OR REPLACE INTO files(series_key, file_path, position) VALUES(?, ?, ?)"));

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

        for (int position = 0; position < record.filePaths.size(); ++position) {
            insertFile.addBindValue(record.seriesKey);
            insertFile.addBindValue(record.filePaths.at(position));
            insertFile.addBindValue(position);
            if (!insertFile.exec()) {
                m_errorString = insertFile.lastError().text();
                m_database.rollback();
                return false;
            }
            insertFile.finish();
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
    if (!query.exec(QStringLiteral("SELECT id, name, rule_json FROM albums ORDER BY name COLLATE NOCASE")))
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
    query.prepare(QStringLiteral("INSERT INTO albums(name, rule_json) VALUES(?, ?)"));
    query.addBindValue(name.trimmed());
    query.addBindValue(ruleJson);
    if (!query.exec()) {
        m_errorString = query.lastError().text();
        return -1;
    }
    return query.lastInsertId().toInt();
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
    query.prepare(QStringLiteral("INSERT OR IGNORE INTO album_items(album_id, series_key) VALUES(?, ?)"));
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
        ORDER BY albums.name COLLATE NOCASE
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
    if (!query.exec(QStringLiteral(R"(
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
            row_spacing REAL,
            column_spacing REAL,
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
    )"))) {
        m_errorString = query.lastError().text();
        return false;
    }

    QStringList existingColumns;
    if (!query.exec(QStringLiteral("PRAGMA table_info(series)"))) {
        m_errorString = query.lastError().text();
        return false;
    }
    while (query.next())
        existingColumns << query.value(1).toString();

    const QVector<QPair<QString, QString>> metadataColumns = {
        {QStringLiteral("patient_age"), QStringLiteral("TEXT")},
        {QStringLiteral("patient_birth_date"), QStringLiteral("TEXT")},
        {QStringLiteral("accession_number"), QStringLiteral("TEXT")},
        {QStringLiteral("study_id"), QStringLiteral("TEXT")},
        {QStringLiteral("referring_physician"), QStringLiteral("TEXT")},
        {QStringLiteral("performing_physician"), QStringLiteral("TEXT")},
        {QStringLiteral("institution_name"), QStringLiteral("TEXT")},
        {QStringLiteral("study_time"), QStringLiteral("TEXT")},
        {QStringLiteral("comments"), QStringLiteral("TEXT")},
        {QStringLiteral("locked"), QStringLiteral("INTEGER DEFAULT 0")},
        {QStringLiteral("date_added"), QStringLiteral("TEXT")},
        {QStringLiteral("date_opened"), QStringLiteral("TEXT")},
        {QStringLiteral("series_number"), QStringLiteral("TEXT")},
        {QStringLiteral("series_date"), QStringLiteral("TEXT")},
        {QStringLiteral("series_time"), QStringLiteral("TEXT")}
    };
    for (const auto &column : metadataColumns) {
        if (existingColumns.contains(column.first))
            continue;
        if (!query.exec(QStringLiteral("ALTER TABLE series ADD COLUMN %1 %2").arg(column.first, column.second))) {
            m_errorString = query.lastError().text();
            return false;
        }
    }

    if (!query.exec(QStringLiteral(R"(
        CREATE TABLE IF NOT EXISTS files(
            series_key TEXT NOT NULL,
            file_path TEXT NOT NULL,
            position INTEGER NOT NULL,
            PRIMARY KEY(series_key, file_path)
        )
    )"))) {
        m_errorString = query.lastError().text();
        return false;
    }

    if (!query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS files_series_position ON files(series_key, position)"))) {
        m_errorString = query.lastError().text();
        return false;
    }

    if (!query.exec(QStringLiteral(R"(
        CREATE TABLE IF NOT EXISTS albums(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            name TEXT NOT NULL,
            rule_json TEXT
        )
    )"))) {
        m_errorString = query.lastError().text();
        return false;
    }

    if (!query.exec(QStringLiteral(R"(
        CREATE TABLE IF NOT EXISTS album_items(
            album_id INTEGER NOT NULL,
            series_key TEXT NOT NULL,
            PRIMARY KEY(album_id, series_key)
        )
    )"))) {
        m_errorString = query.lastError().text();
        return false;
    }

    return true;
}
