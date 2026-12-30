#include "TestDicom.h"

#include "core/DicomImageReader.h"
#include "core/PluginHost.h"

#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

class PluginTests : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;

    QString script(const QByteArray &text)
    {
        static int number = 0;
        const QString path = m_dir.filePath(QStringLiteral("p%1.js").arg(++number));
        QFile file(path);
        if (file.open(QIODevice::WriteOnly))
            file.write(text);
        return path;
    }

    static PluginInput input()
    {
        PluginInput in;
        in.width = 3;
        in.height = 2;
        in.count = 2;
        in.modality = QStringLiteral("CT");
        in.spacing[2] = 2.5;
        in.rois << QVariantMap{{QStringLiteral("name"), QStringLiteral("A")}, {QStringLiteral("slice"), 1}};
        in.pixels = [](int index, std::vector<float> &values) {
            values.assign(6, float(index * 100));
            values[5] = -7.5f;
            return true;
        };
        return in;
    }

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void readsAndChangesPixels()
    {
        const QString path = script("plugin({name:'Add', parameters:{n:{label:'Amount',value:5,min:0,max:9}},"
                                    "run(s,p){const a=s.pixels(1); s.setPixels(1,a.map(v=>v+p.n)); print(a.length,s.spacing[2],s.rois[0].name,s.modality)}})");
        const PluginInfo info = PluginHost::inspect(path);
        QCOMPARE(info.error, QString());
        QCOMPARE(info.name, QStringLiteral("Add"));
        QCOMPARE(info.parameters.size(), 1);
        QCOMPARE(info.parameters[0].label, QStringLiteral("Amount"));
        const PluginResult result = PluginHost::run(path, input(), {{QStringLiteral("n"), 4.0}});
        QCOMPARE(result.error, QString());
        QCOMPARE(result.text, QStringList{QStringLiteral("6 2.5 A CT")});
        QCOMPARE(result.changed.size(), 1);
        QCOMPARE(result.changed[1][0], 104.0f);
        QCOMPARE(result.changed[1][5], -3.5f);
    }

    void mistakesAreReportedAndNothingIsApplied()
    {
        const QByteArray bad[] = {
            "plugin({run(s){s.setPixels(0,s.pixels(0)); missing()}})", "plugin({run(s){s.pixels(2)}})", "plugin({run(s){s.pixels(-1)}})",
            "plugin({run(s){s.setPixels(0,new Float32Array(5))}})", "plugin({run(s){s.setPixels(0,[1,2,3,4,5,6])}})",
            "plugin({run(s){(function f(){f()})()}})", "plugin({run(s){const a=[];for(;;)a.push(new Float32Array(1e7))}})"};
        for (const QByteArray &text : bad) {
            const PluginResult result = PluginHost::run(script(text), input(), {});
            QVERIFY2(!result.error.isEmpty(), text.constData());
            QVERIFY(result.changed.isEmpty());
        }
        QVERIFY(!PluginHost::inspect(script("let x = 1")).error.isEmpty());
        QVERIFY(!PluginHost::inspect(script("plugin({name:'x'})")).error.isEmpty());
        QVERIFY(!PluginHost::inspect(script("not javascript")).error.isEmpty());
        QVERIFY(!PluginHost::inspect(script("for(;;);")).error.isEmpty()); // gives up by itself
    }

    void hasNoWayOut()
    {
        const PluginResult result = PluginHost::run(
            script("plugin({run(){print(['require','process','std','os','fetch','XMLHttpRequest','Worker','load'].filter(n=>n in globalThis).length)}})"), input(), {});
        QCOMPARE(result.text, QStringList{QStringLiteral("0")});
    }

    void canBeStopped()
    {
        std::atomic_bool cancel{false};
        const QString path = script("plugin({run(){for(;;);}})");
        const PluginInput in = input();
        PluginResult result;
        const std::unique_ptr<QThread> thread(QThread::create([&]() { result = PluginHost::run(path, in, {}, &cancel); }));
        thread->setStackSize(4 * 1024 * 1024);
        thread->start();
        QTest::qWait(200);
        QVERIFY(thread->isRunning());
        cancel = true;
        QVERIFY(thread->wait(3000));
        QCOMPARE(result.error, QStringLiteral("Stopped."));
    }

    void examplesWork()
    {
        const QString folder = qEnvironmentVariable("RADIOVA_SOURCE", QStringLiteral(SOURCE_DIR)) + QStringLiteral("/resources/plugins/");
        PluginResult result = PluginHost::run(folder + QStringLiteral("volume-by-value.js"), input(),
                                              {{QStringLiteral("low"), 50.0}, {QStringLiteral("high"), 200.0}});
        QCOMPARE(result.error, QString());
        QVERIFY(result.text.contains(QStringLiteral("Pixels: 5")));
        PluginInput in = input();
        in.width = 5;
        in.height = 5;
        in.pixels = [](int, std::vector<float> &values) {
            values.assign(25, 0.0f);
            values[12] = 9.0f;
            return true;
        };
        result = PluginHost::run(folder + QStringLiteral("smooth.js"), in, {{QStringLiteral("radius"), 1.0}});
        QCOMPARE(result.error, QString());
        QVERIFY(std::abs(result.changed[0][12] - 1.0f) < 1e-5f);
        QVERIFY(std::abs(result.changed[0][6] - 1.0f) < 1e-5f);
        QCOMPARE(result.changed[0][0], 0.0f);
    }

    void changedImagesStayUntilReloaded()
    {
        TestImage image;
        image.value = [](double, double, double z) { return z; };
        QStringList files;
        for (int i = 0; i < 400; ++i) {
            image.instance = i + 1;
            image.position[2] = i;
            files << m_dir.filePath(QStringLiteral("s%1.dcm").arg(i, 3, 10, QLatin1Char('0')));
            QVERIFY(image.write(files.last()));
        }
        DicomImageReader reader;
        QVERIFY(reader.loadSeries(files));
        QVERIFY(reader.setFrameValues(3, std::vector<float>(256, 70000.5f)));
        QVERIFY(reader.setPixelValueAt(4, 2, 2, 1234.0));
        std::vector<float> values;
        for (int i = 0; i < 400; ++i)
            QVERIFY(reader.frameValues(i, values)); // pushes everything through the cache
        double value = 0.0;
        QVERIFY(reader.pixelValueAt(3, 5, 5, value));
        QCOMPARE(value, 70000.5);
        QVERIFY(reader.pixelValueAt(4, 2, 2, value));
        QCOMPARE(value, 1234.0);
        QCOMPARE(int(reader.buildVolume(1, 1).voxels[3 * 256]), 32767);
        QVERIFY(reader.loadSeries(files));
        QVERIFY(reader.pixelValueAt(3, 5, 5, value));
        QCOMPARE(value, 3.0);
    }
};

QTEST_GUILESS_MAIN(PluginTests)
#include "PluginTests.moc"
