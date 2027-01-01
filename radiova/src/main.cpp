#include "ui/MainWindow.h"

#include <QApplication>
#include <QByteArray>
#include <QColor>
#include <QPalette>
#include <QLocalSocket>
#include <QVTKOpenGLNativeWidget.h>
#include <QFileInfo>
#include <QIcon>
#include <QTimer>

#include <vtkObject.h>
#include <vtkOutputWindow.h>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#ifdef _WIN32
// Laptops with two graphics chips read these and run Radiova on the NVIDIA or
// Radeon one instead of the slower built-in chip.
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

int main(int argc, char *argv[])
{
    if (qEnvironmentVariable("QT_QPA_PLATFORM") != QStringLiteral("offscreen"))
        QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication application(argc, argv);
    // The desktop theme is dark, and unstyled controls otherwise paint black
    // on the light database and Query windows.
    QApplication::setStyle(QStringLiteral("Fusion"));
    QPalette light;
    light.setColor(QPalette::Window, QColor(QStringLiteral("#f3f3f3")));
    light.setColor(QPalette::WindowText, QColor(QStringLiteral("#1a1a1a")));
    light.setColor(QPalette::Base, QColor(QStringLiteral("#ffffff")));
    light.setColor(QPalette::AlternateBase, QColor(QStringLiteral("#f4f4f4")));
    light.setColor(QPalette::Text, QColor(QStringLiteral("#1a1a1a")));
    light.setColor(QPalette::Button, QColor(QStringLiteral("#f7f7f7")));
    light.setColor(QPalette::ButtonText, QColor(QStringLiteral("#1a1a1a")));
    light.setColor(QPalette::Highlight, QColor(QStringLiteral("#2f66c4")));
    light.setColor(QPalette::HighlightedText, QColor(QStringLiteral("#ffffff")));
    light.setColor(QPalette::PlaceholderText, QColor(QStringLiteral("#666666")));
    light.setColor(QPalette::ToolTipBase, QColor(QStringLiteral("#ffffff")));
    light.setColor(QPalette::ToolTipText, QColor(QStringLiteral("#1a1a1a")));
    QApplication::setPalette(light);
    QApplication::setApplicationName(QStringLiteral("Radiova"));
    QApplication::setApplicationDisplayName(QStringLiteral("Radiova"));
    QApplication::setOrganizationName(QStringLiteral("Radiova"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/branding/radiova-icon.png")));
    // Closing or covering the database window must not stop the listener or
    // the timed Auto Query. The process stays up until Quit Radiova.
    QApplication::setQuitOnLastWindowClosed(false);
    // VTK otherwise opens a separate "VTK Output" window for warnings, including on Windows.
    vtkObject::GlobalWarningDisplayOff();
    if (vtkOutputWindow *output = vtkOutputWindow::GetInstance())
        output->PromptUserOff();

#ifdef Q_OS_WIN
    // Windows otherwise slows a background process and delays the retrieve timer.
    PROCESS_POWER_THROTTLING_STATE power;
    ZeroMemory(&power, sizeof(power));
    power.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    power.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    power.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &power, sizeof(power));
#endif

    {
        QLocalSocket other;
        other.connectToServer(QStringLiteral("radiova-local"));
        if (other.waitForConnected(250)) {
            QByteArray message = QByteArrayLiteral("show");
            const QStringList arguments = QApplication::arguments().mid(1);
            for (const QString &argument : arguments) {
                if (!argument.startsWith(QLatin1Char('-')) && QFileInfo::exists(argument))
                    message += '\n' + QFileInfo(argument).absoluteFilePath().toUtf8();
            }
            other.write(message);
            other.waitForBytesWritten(500);
            return 0;
        }
    }

    MainWindow window;
    window.listenForOtherLaunches();
    window.showMaximized();

    QStringList startupPaths;
    const QStringList arguments = QApplication::arguments().mid(1);
    for (const QString &argument : arguments) {
        if (!argument.startsWith(QLatin1Char('-')) && QFileInfo::exists(argument))
            startupPaths << QFileInfo(argument).absoluteFilePath();
    }
    if (!startupPaths.isEmpty())
        QTimer::singleShot(0, &window, [&window, startupPaths]() { window.importPaths(startupPaths); });

    return QApplication::exec();
}
