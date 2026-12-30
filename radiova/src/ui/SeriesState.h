#pragma once

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QString>

// What the 3D views keep for a series: saved scissor editing and measurements.
// One JSON file per series, next to the database.
namespace SeriesState
{
inline QString filePath(const QString &seriesKey)
{
    const QByteArray name = QCryptographicHash::hash(seriesKey.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/3d-state/") + QString::fromLatin1(name) + QStringLiteral(".json");
}

inline QJsonObject readAll(const QString &seriesKey)
{
    QFile file(filePath(seriesKey));
    if (seriesKey.isEmpty() || !file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

inline QJsonValue load(const QString &seriesKey, const QString &section)
{
    return readAll(seriesKey).value(section);
}

// An undefined value removes the section.
inline bool save(const QString &seriesKey, const QString &section, const QJsonValue &value)
{
    if (seriesKey.isEmpty())
        return false;
    QJsonObject all = readAll(seriesKey);
    if (value.isUndefined())
        all.remove(section);
    else
        all.insert(section, value);
    const QString path = filePath(seriesKey);
    if (all.isEmpty())
        return !QFile::exists(path) || QFile::remove(path);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(all).toJson(QJsonDocument::Compact));
    return file.commit();
}
}
