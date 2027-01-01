#pragma once

#include "StudyRecord.h"

#include <QHash>
#include <QSqlDatabase>
#include <QVector>

class DatabaseStore
{
public:
    // A user album: manual list of series keys, or a smart rule evaluated at query time.
    // ruleJson is empty for manual albums; for smart albums it holds e.g.
    // {"modality":"CT","days":7} (both keys optional).
    struct Album
    {
        int id = -1;
        QString name;
        QString ruleJson;
    };

    // Each thread that reads the database needs its own connection name.
    explicit DatabaseStore(const QString &connectionName = QStringLiteral("radiova-database"));
    ~DatabaseStore();

    bool open();
    // Close the current catalog and open the PostgreSQL database for this root.
    // databasePath is still the catalog marker under the database root folder,
    // so switching roots and the existing callers keep the same path.
    bool openAt(const QString &databasePath);
    bool isOpen() const;
    QVector<StudyRecord> loadSeries();
    bool saveSeries(const QVector<StudyRecord> &records);
    QString errorString() const;
    QString databasePath() const;
    // Directory containing the catalog marker — the "database root folder".
    QString rootDirectory() const;
    // <root>/Radiova — folder where imported files are copied into per-series subdirs.
    QString dataDirectory() const;

    // Albums
    QVector<Album> albums() const;
    int createAlbum(const QString &name, const QString &ruleJson = {}); // returns album id or -1
    bool renameAlbum(int albumId, const QString &name);
    bool removeAlbum(int albumId);
    QStringList albumSeriesKeys(int albumId) const;
    bool addToAlbum(int albumId, const QStringList &seriesKeys);
    bool removeFromAlbum(int albumId, const QStringList &seriesKeys);
    // series_key -> names of the (manual) albums containing it
    QHash<QString, QStringList> seriesAlbumNames() const;

    // Record maintenance
    bool removeSeries(const QStringList &seriesKeys);          // series + files + album_items rows
    bool clearSeries();                                        // empty series + files (albums kept)
    bool setSeriesLocked(const QStringList &seriesKeys, bool locked);
    bool setSeriesComments(const QString &seriesKey, const QString &comments);
    bool markSeriesOpened(const QStringList &seriesKeys, const QString &isoDateTime);

private:
    bool createSchema();
    bool ensureServer();
    bool ensureCatalogDatabase(const QString &databaseName);
    bool migrateSqliteIfNeeded();
    QString catalogDatabaseName() const;

    QString m_connectionName;
    QSqlDatabase m_database;
    QString m_errorString;
    QString m_databasePath;
    bool m_open = false;
};
