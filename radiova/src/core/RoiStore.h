#pragma once

#include <QColor>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointF>
#include <QString>
#include <QVector>

// RoiStore: sidecar persistence for viewport ROIs + measurement lines.
// Format: JSON document { "format": "radiova-rois", "version": 1, ... }.
// All methods are inline so this header links without a compiled TU; see
// RoiStore.cpp (add it to CMakeLists when convenient — it is a valid TU).
class RoiStore
{
public:
    struct Measurement
    {
        QPointF start;
        QPointF end;
        int slice = 0;
        QPointF labelOffset = QPointF(9, -22);
        bool labelMoved = false;
        QColor color;
    };

    struct RoiEntry
    {
        QString type; // caller's type vocabulary, e.g. "rectangle", "polygon"
        QVector<QPointF> points;
        QString text; // user label
        int slice = 0;
        QPointF labelOffset = QPointF(8, -18);
        int groupId = 0;
        bool closed = false;
        QString statsText;
    };

    static QString defaultPathForSeries(const QString &seriesDirOrFile)
    {
        const QFileInfo info(seriesDirOrFile);
        const QString dir = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
        return dir + QStringLiteral("/.radiova-rois.json");
    }

    static bool exists(const QString &filePath)
    {
        return QFileInfo::exists(filePath);
    }

    static bool save(const QString &filePath, const QVector<RoiEntry> &rois,
                     const QVector<Measurement> &measurements, QString *errorString = nullptr)
    {
        auto pointToJson = [](const QPointF &p) {
            return QJsonArray{p.x(), p.y()};
        };
        QJsonArray roiArray;
        for (const RoiEntry &roi : rois) {
            QJsonArray pts;
            for (const QPointF &p : roi.points)
                pts.append(pointToJson(p));
            QJsonObject obj;
            obj[QStringLiteral("type")] = roi.type;
            obj[QStringLiteral("points")] = pts;
            obj[QStringLiteral("label")] = roi.text;
            obj[QStringLiteral("slice")] = roi.slice;
            obj[QStringLiteral("labelOffset")] = pointToJson(roi.labelOffset);
            obj[QStringLiteral("groupId")] = roi.groupId;
            obj[QStringLiteral("closed")] = roi.closed;
            if (!roi.statsText.isEmpty())
                obj[QStringLiteral("stats")] = roi.statsText;
            roiArray.append(obj);
        }
        QJsonArray measurementArray;
        for (const Measurement &m : measurements) {
            QJsonObject obj;
            obj[QStringLiteral("start")] = pointToJson(m.start);
            obj[QStringLiteral("end")] = pointToJson(m.end);
            obj[QStringLiteral("slice")] = m.slice;
            obj[QStringLiteral("labelOffset")] = pointToJson(m.labelOffset);
            obj[QStringLiteral("labelMoved")] = m.labelMoved;
            if (m.color.isValid())
                obj[QStringLiteral("color")] = m.color.name(QColor::HexRgb);
            measurementArray.append(obj);
        }
        QJsonObject root;
        root[QStringLiteral("format")] = QStringLiteral("radiova-rois");
        root[QStringLiteral("version")] = 1;
        root[QStringLiteral("rois")] = roiArray;
        root[QStringLiteral("measurements")] = measurementArray;

        QFile file(filePath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            if (errorString)
                *errorString = file.errorString();
            return false;
        }
        file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
        return true;
    }

    static bool load(const QString &filePath, QVector<RoiEntry> &rois,
                     QVector<Measurement> &measurements, QString *errorString = nullptr)
    {
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            if (errorString)
                *errorString = file.errorString();
            return false;
        }
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            if (errorString)
                *errorString = parseError.error != QJsonParseError::NoError
                    ? parseError.errorString() : QStringLiteral("not a JSON object");
            return false;
        }
        const QJsonObject root = doc.object();
        if (root.value(QStringLiteral("format")).toString() != QStringLiteral("radiova-rois")) {
            if (errorString)
                *errorString = QStringLiteral("not a radiova-rois file");
            return false;
        }
        auto pointFromJson = [](const QJsonValue &v) -> QPointF {
            const QJsonArray a = v.toArray();
            return a.size() >= 2 ? QPointF(a[0].toDouble(), a[1].toDouble()) : QPointF();
        };
        rois.clear();
        measurements.clear();
        for (const QJsonValue &v : root.value(QStringLiteral("rois")).toArray()) {
            const QJsonObject obj = v.toObject();
            RoiEntry roi;
            roi.type = obj.value(QStringLiteral("type")).toString();
            for (const QJsonValue &pv : obj.value(QStringLiteral("points")).toArray())
                roi.points << pointFromJson(pv);
            roi.text = obj.value(QStringLiteral("label")).toString();
            roi.slice = obj.value(QStringLiteral("slice")).toInt();
            if (obj.contains(QStringLiteral("labelOffset")))
                roi.labelOffset = pointFromJson(obj.value(QStringLiteral("labelOffset")));
            roi.groupId = obj.value(QStringLiteral("groupId")).toInt();
            roi.closed = obj.value(QStringLiteral("closed")).toBool();
            roi.statsText = obj.value(QStringLiteral("stats")).toString();
            if (!roi.type.isEmpty() && !roi.points.isEmpty())
                rois << roi;
        }
        for (const QJsonValue &v : root.value(QStringLiteral("measurements")).toArray()) {
            const QJsonObject obj = v.toObject();
            Measurement m;
            m.start = pointFromJson(obj.value(QStringLiteral("start")));
            m.end = pointFromJson(obj.value(QStringLiteral("end")));
            m.slice = obj.value(QStringLiteral("slice")).toInt();
            if (obj.contains(QStringLiteral("labelOffset")))
                m.labelOffset = pointFromJson(obj.value(QStringLiteral("labelOffset")));
            m.labelMoved = obj.value(QStringLiteral("labelMoved")).toBool();
            const QColor stored(obj.value(QStringLiteral("color")).toString());
            if (stored.isValid())
                m.color = stored;
            measurements << m;
        }
        return true;
    }
};
