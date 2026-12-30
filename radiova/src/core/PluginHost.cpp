#include "PluginHost.h"

#include <quickjs.h>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>

#include <cmath>
#include <cstring>

namespace
{
constexpr size_t kMemory = size_t(1024) * 1024 * 1024;
constexpr qint64 kInspectMs = 2000;
constexpr qint64 kMaxFile = 4 * 1024 * 1024;
constexpr int kMaxLines = 2000;

// One engine for one plug-in, thrown away afterwards.
class Engine
{
public:
    Engine(const PluginInput *input, PluginResult *result, const std::atomic_bool *cancel, qint64 limitMs)
        : m_input(input), m_result(result), m_cancel(cancel), m_limitMs(limitMs)
    {
        m_clock.start();
        m_runtime = JS_NewRuntime();
        JS_SetMemoryLimit(m_runtime, kMemory);
        JS_SetMaxStackSize(m_runtime, 256 * 1024);
        JS_SetInterruptHandler(m_runtime, &Engine::interrupted, this);
        m_context = JS_NewContext(m_runtime);
        JS_SetContextOpaque(m_context, this);
        m_definition = JS_UNDEFINED;
        const JSValue global = JS_GetGlobalObject(m_context);
        JS_SetPropertyStr(m_context, global, "plugin", JS_NewCFunction(m_context, &Engine::plugin, "plugin", 1));
        JS_SetPropertyStr(m_context, global, "print", JS_NewCFunction(m_context, &Engine::print, "print", 1));
        JS_FreeValue(m_context, global);
    }
    ~Engine()
    {
        JS_FreeValue(m_context, m_definition);
        JS_FreeContext(m_context);
        JS_FreeRuntime(m_runtime);
    }
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    JSContext *context() const { return m_context; }
    JSValue definition() const { return m_definition; }

    QString load(const QString &path)
    {
        QFile file(path);
        if (file.size() > kMaxFile || !file.open(QIODevice::ReadOnly))
            return QStringLiteral("The plug-in file cannot be read.");
        const QByteArray source = file.readAll();
        const QByteArray name = QFileInfo(path).fileName().toUtf8();
        const JSValue value = JS_Eval(m_context, source.constData(), size_t(source.size()), name.constData(), JS_EVAL_TYPE_GLOBAL);
        const QString error = check(value);
        JS_FreeValue(m_context, value);
        if (!error.isEmpty())
            return error;
        if (!JS_IsObject(m_definition))
            return QStringLiteral("This file is not a Radiova plug-in: it never calls plugin({...}).");
        const JSValue run = JS_GetPropertyStr(m_context, m_definition, "run");
        const bool callable = JS_IsFunction(m_context, run);
        JS_FreeValue(m_context, run);
        return callable ? QString() : QStringLiteral("The plug-in has no run function.");
    }

    // The error a value stands for, or nothing.
    QString check(JSValue value)
    {
        if (!JS_IsException(value))
            return {};
        const JSValue exception = JS_GetException(m_context);
        QString message = toText(exception);
        const JSValue stack = JS_GetPropertyStr(m_context, exception, "stack");
        const QString where = JS_IsString(stack) ? toText(stack).trimmed().section(QLatin1Char('\n'), 0, 0).trimmed() : QString();
        JS_FreeValue(m_context, stack);
        JS_FreeValue(m_context, exception);
        if (m_cancel && m_cancel->load())
            return QStringLiteral("Stopped.");
        if (m_limitMs > 0 && m_clock.elapsed() > m_limitMs)
            return QStringLiteral("The plug-in took too long to start.");
        if (!where.isEmpty())
            message += QStringLiteral(" (%1)").arg(where);
        return message.isEmpty() ? QStringLiteral("The plug-in failed.") : message;
    }

    QString toText(JSValueConst value) const
    {
        size_t length = 0;
        const char *text = JS_ToCStringLen(m_context, &length, value);
        if (!text) {
            JS_FreeValue(m_context, JS_GetException(m_context));
            return {};
        }
        const QString result = QString::fromUtf8(text, qsizetype(length));
        JS_FreeCString(m_context, text);
        return result;
    }

    QString text(JSValueConst object, const char *name) const
    {
        const JSValue value = JS_GetPropertyStr(m_context, object, name);
        const QString result = JS_IsString(value) ? toText(value) : QString();
        JS_FreeValue(m_context, value);
        return result;
    }

    double number(JSValueConst object, const char *name, double fallback) const
    {
        const JSValue value = JS_GetPropertyStr(m_context, object, name);
        double result = fallback;
        if (!JS_IsNumber(value) || JS_ToFloat64(m_context, &result, value) < 0 || !std::isfinite(result))
            result = fallback;
        JS_FreeValue(m_context, value);
        return result;
    }

    JSValue series()
    {
        const JSValue object = JS_NewObject(m_context);
        const auto set = [&](const char *name, JSValue value) { JS_SetPropertyStr(m_context, object, name, value); };
        set("width", JS_NewInt32(m_context, m_input->width));
        set("height", JS_NewInt32(m_context, m_input->height));
        set("count", JS_NewInt32(m_context, m_input->count));
        set("index", JS_NewInt32(m_context, m_input->index));
        set("modality", JS_NewString(m_context, m_input->modality.toUtf8().constData()));
        set("spacing", json(QJsonArray{m_input->spacing[0], m_input->spacing[1], m_input->spacing[2]}));
        set("rois", json(QJsonArray::fromVariantList(m_input->rois)));
        set("pixels", JS_NewCFunction(m_context, &Engine::pixels, "pixels", 1));
        set("setPixels", JS_NewCFunction(m_context, &Engine::setPixels, "setPixels", 2));
        return object;
    }

private:
    static Engine *self(JSContext *context) { return static_cast<Engine *>(JS_GetContextOpaque(context)); }

    static int interrupted(JSContext *, void *opaque)
    {
        const auto *engine = static_cast<Engine *>(opaque);
        return (engine->m_cancel && engine->m_cancel->load())
            || (engine->m_limitMs > 0 && engine->m_clock.elapsed() > engine->m_limitMs);
    }

    JSValue json(const QJsonArray &array)
    {
        const QByteArray text = QJsonDocument(array).toJson(QJsonDocument::Compact);
        return JS_ParseJSON(m_context, text.constData(), size_t(text.size()), "input");
    }

    static JSValue plugin(JSContext *context, JSValueConst, int count, JSValueConst *arguments)
    {
        Engine *engine = self(context);
        if (count < 1 || !JS_IsObject(arguments[0]))
            return JS_ThrowTypeError(context, "plugin() needs an object");
        JS_FreeValue(context, engine->m_definition);
        engine->m_definition = JS_DupValue(context, arguments[0]);
        return JS_UNDEFINED;
    }

    static JSValue print(JSContext *context, JSValueConst, int count, JSValueConst *arguments)
    {
        PluginResult *result = self(context)->m_result;
        QStringList words;
        for (int i = 0; i < count; ++i)
            words << self(context)->toText(arguments[i]).left(4000);
        if (result && result->text.size() < kMaxLines)
            result->text << words.join(QLatin1Char(' '));
        return JS_UNDEFINED;
    }

    static bool imageIndex(JSContext *context, int count, JSValueConst *arguments, int &index)
    {
        const PluginInput *input = self(context)->m_input;
        if (count < 1 || JS_ToInt32(context, &index, arguments[0]) < 0)
            return false;
        if (index < 0 || index >= input->count) {
            JS_ThrowRangeError(context, "there is no image %d", index);
            return false;
        }
        return true;
    }

    static JSValue pixels(JSContext *context, JSValueConst, int count, JSValueConst *arguments)
    {
        Engine *engine = self(context);
        int index = -1;
        if (!imageIndex(context, count, arguments, index))
            return JS_HasException(context) ? JS_EXCEPTION : JS_ThrowTypeError(context, "pixels() needs an image number");
        std::vector<float> values;
        const auto changed = engine->m_result->changed.constFind(index);
        if (changed != engine->m_result->changed.constEnd())
            values = *changed;
        else if (!engine->m_input->pixels || !engine->m_input->pixels(index, values))
            return JS_ThrowTypeError(context, "image %d has no single-channel pixels", index);
        const JSValue buffer = JS_NewArrayBufferCopy(context, reinterpret_cast<const uint8_t *>(values.data()), values.size() * sizeof(float));
        if (JS_IsException(buffer))
            return buffer;
        const JSValue array = JS_NewTypedArray(context, 1, const_cast<JSValue *>(&buffer), JS_TYPED_ARRAY_FLOAT32);
        JS_FreeValue(context, buffer);
        return array;
    }

    static JSValue setPixels(JSContext *context, JSValueConst, int count, JSValueConst *arguments)
    {
        Engine *engine = self(context);
        int index = -1;
        if (!imageIndex(context, count, arguments, index))
            return JS_HasException(context) ? JS_EXCEPTION : JS_ThrowTypeError(context, "setPixels() needs an image number and pixels");
        if (count < 2 || JS_GetTypedArrayType(arguments[1]) != JS_TYPED_ARRAY_FLOAT32)
            return JS_ThrowTypeError(context, "setPixels() needs a Float32Array");
        size_t offset = 0, length = 0, element = 0, whole = 0;
        const JSValue buffer = JS_GetTypedArrayBuffer(context, arguments[1], &offset, &length, &element);
        if (JS_IsException(buffer))
            return buffer;
        const uint8_t *bytes = JS_GetArrayBuffer(context, &whole, buffer);
        const size_t wanted = size_t(engine->m_input->width) * size_t(engine->m_input->height);
        const bool fits = bytes && length == wanted * sizeof(float) && offset + length <= whole;
        if (fits) {
            std::vector<float> values(wanted);
            std::memcpy(values.data(), bytes + offset, length);
            for (float &value : values) {
                if (!std::isfinite(value))
                    value = 0.0f;
            }
            engine->m_result->changed.insert(index, std::move(values));
        }
        JS_FreeValue(context, buffer);
        return fits ? JS_UNDEFINED : JS_ThrowRangeError(context, "setPixels() needs exactly width * height values");
    }

    const PluginInput *m_input;
    PluginResult *m_result;
    const std::atomic_bool *m_cancel;
    qint64 m_limitMs;
    QElapsedTimer m_clock;
    JSRuntime *m_runtime = nullptr;
    JSContext *m_context = nullptr;
    JSValue m_definition;
};
}

QString PluginHost::folder()
{
    const QString path = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("plugins"));
    QDir().mkpath(path);
    return path;
}

QVector<PluginInfo> PluginHost::installed()
{
    QVector<PluginInfo> plugins;
    const QDir directory(folder());
    for (const QString &name : directory.entryList({QStringLiteral("*.js")}, QDir::Files, QDir::Name | QDir::IgnoreCase))
        plugins << inspect(directory.filePath(name));
    return plugins;
}

PluginInfo PluginHost::inspect(const QString &path)
{
    PluginInfo info;
    info.path = path;
    info.name = QFileInfo(path).completeBaseName();
    PluginResult ignored;
    Engine engine(nullptr, &ignored, nullptr, kInspectMs);
    info.error = engine.load(path);
    if (!info.error.isEmpty())
        return info;
    JSContext *context = engine.context();
    const QString name = engine.text(engine.definition(), "name").simplified().left(80);
    if (!name.isEmpty())
        info.name = name;
    info.description = engine.text(engine.definition(), "description").simplified().left(400);
    const JSValue parameters = JS_GetPropertyStr(context, engine.definition(), "parameters");
    JSPropertyEnum *names = nullptr;
    uint32_t count = 0;
    if (JS_IsObject(parameters)
        && JS_GetOwnPropertyNames(context, &names, &count, parameters, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
        for (uint32_t i = 0; i < count; ++i) {
            const JSValue value = JS_GetProperty(context, parameters, names[i].atom);
            const JSValue key = JS_AtomToString(context, names[i].atom);
            PluginParameter parameter;
            parameter.id = engine.toText(key);
            if (JS_IsObject(value)) {
                parameter.label = engine.text(value, "label").left(80);
                parameter.value = engine.number(value, "value", 0.0);
                parameter.minimum = engine.number(value, "min", parameter.minimum);
                parameter.maximum = std::max(parameter.minimum, engine.number(value, "max", parameter.maximum));
            }
            if (parameter.label.isEmpty())
                parameter.label = parameter.id;
            info.parameters << parameter;
            JS_FreeValue(context, key);
            JS_FreeValue(context, value);
        }
        JS_FreePropertyEnum(context, names, count);
    }
    JS_FreeValue(context, parameters);
    return info;
}

bool PluginHost::install(const QString &path, QString *errorMessage)
{
    const PluginInfo info = inspect(path);
    QString error = info.error;
    const QString target = QDir(folder()).filePath(QFileInfo(path).completeBaseName() + QStringLiteral(".js"));
    if (error.isEmpty() && QFileInfo(path).canonicalFilePath() != QFileInfo(target).canonicalFilePath()) {
        QFile::remove(target);
        if (!QFile::copy(path, target))
            error = QStringLiteral("The plug-in could not be copied to %1.").arg(folder());
    }
    if (errorMessage)
        *errorMessage = error;
    return error.isEmpty();
}

PluginResult PluginHost::run(const QString &path, const PluginInput &input, const QMap<QString, double> &parameters,
                             const std::atomic_bool *cancel)
{
    PluginResult result;
    {
        Engine engine(&input, &result, cancel, 0);
        result.error = engine.load(path);
        if (result.error.isEmpty()) {
            JSContext *context = engine.context();
            const JSValue values = JS_NewObject(context);
            for (auto it = parameters.cbegin(); it != parameters.cend(); ++it)
                JS_SetPropertyStr(context, values, it.key().toUtf8().constData(), JS_NewFloat64(context, it.value()));
            JSValue arguments[] = {engine.series(), values};
            const JSValue run = JS_GetPropertyStr(context, engine.definition(), "run");
            const JSValue value = JS_Call(context, run, engine.definition(), 2, arguments);
            result.error = engine.check(value);
            for (JSValue one : {value, run, arguments[0], arguments[1]})
                JS_FreeValue(context, one);
        }
    }
    if (!result.error.isEmpty())
        result.changed.clear(); // never apply half a result
    return result;
}
