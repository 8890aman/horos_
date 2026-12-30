#include "ui/MainWindow.h"

#include <QApplication>
#include <QVTKOpenGLNativeWidget.h>
#include <QFileInfo>
#include <QIcon>
#include <QTimer>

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
    QApplication::setApplicationName(QStringLiteral("Radiova"));
    QApplication::setApplicationDisplayName(QStringLiteral("Radiova"));
    QApplication::setOrganizationName(QStringLiteral("Radiova"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/branding/radiova-icon.png")));

    MainWindow window;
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
