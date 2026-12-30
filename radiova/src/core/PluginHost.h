#pragma once

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

#include <atomic>
#include <functional>
#include <vector>

// A plug-in is one JavaScript file that calls plugin({...}) once:
//
//   plugin({
//     name: "Invert",
//     description: "Turns bright into dark.",
//     parameters: { top: { label: "Brightest value", value: 1000, min: 0, max: 4000 } },
//     run(series, p) {
//       for (let i = 0; i < series.count; i++) {
//         const pixels = series.pixels(i);          // Float32Array, HU for CT
//         series.setPixels(i, pixels.map(v => p.top - v));
//       }
//       print("Done");
//     }
//   });
//
// series also has width, height, index (the open image), spacing [x, y, z] in
// mm, modality and rois [{ name, type, slice, points: [[x, y], ...] }].
//
// Plug-ins cannot reach files, the network or patient names. Each run has its
// own engine with a memory limit and can be stopped.
struct PluginParameter
{
    QString id;
    QString label;
    double value = 0.0;
    double minimum = -1e9;
    double maximum = 1e9;
};

struct PluginInfo
{
    QString path;
    QString name;
    QString description;
    QVector<PluginParameter> parameters;
    QString error; // set when the file cannot be used
};

struct PluginInput
{
    int width = 0;
    int height = 0;
    int count = 0;
    int index = 0;
    double spacing[3] = {1.0, 1.0, 1.0};
    QString modality;
    QVariantList rois;
    std::function<bool(int, std::vector<float> &)> pixels;
};

struct PluginResult
{
    QString error; // empty when the plug-in finished
    QStringList text;
    QMap<int, std::vector<float>> changed; // image index to its new pixels
};

class PluginHost
{
public:
    static QString folder();
    static QVector<PluginInfo> installed();
    static PluginInfo inspect(const QString &path);
    // Checks the file, then copies it to the plug-in folder.
    static bool install(const QString &path, QString *errorMessage = nullptr);
    static PluginResult run(const QString &path, const PluginInput &input, const QMap<QString, double> &parameters,
                            const std::atomic_bool *cancel = nullptr);
};
