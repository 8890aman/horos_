#include "../src/core/DicomScanner.h"
#include "../src/ui/ImageViewport.h"
#include "../src/ui/MainWindow.h"
#include "../src/ui/PreferencesDialog.h"
#include "../src/ui/ViewerWindow.h"

#include <QAction>
#include <QApplication>
#include <QDebug>
#include <QFileInfo>
#include <QMenu>
#include <QEventLoop>
#include <QMouseEvent>
#include <QPixmap>
#include <QScreen>
#include <QTimer>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    if (app.arguments().size() < 4) {
        qWarning() << "usage: radiova-screenshot-test <dicom-folder> <main-output.png> <viewer-output.png>";
        return 2;
    }

    const QVector<StudyRecord> records = DicomScanner::scanPaths({app.arguments().at(1)});
    if (records.isEmpty()) {
        qWarning() << "no test series found";
        return 1;
    }

    MainWindow mainWindow;
    mainWindow.resize(1440, 900);
    mainWindow.importPaths({app.arguments().at(1)});
    mainWindow.show();
    app.processEvents();
    if (!mainWindow.grab().save(app.arguments().at(2))) {
        qWarning() << "could not save main screenshot";
        return 1;
    }

    ViewerWindow viewer(records.first());
    viewer.resize(1320, 860);
    viewer.show();
    viewer.setAnnotationLevel(0);
    app.processEvents();
    app.processEvents();
    const QString defaultView = QFileInfo(app.arguments().at(3)).absolutePath() + QStringLiteral("/viewer-default.png");
    viewer.grab().save(defaultView);

    ImageViewport *pane = viewer.findChild<ImageViewport *>();
    if (!pane) {
        qWarning() << "no viewer pane";
        return 1;
    }
    auto sendMouse = [pane](QEvent::Type type, const QPoint &pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(pos), QPointF(pane->mapToGlobal(pos)), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(pane, &event);
    };
    pane->setToolMode(ImageViewport::ToolMode::Rectangle);
    const QPoint roiStart(pane->width() / 2 - 80, pane->height() / 2 - 50);
    const QPoint roiEnd(pane->width() / 2 + 80, pane->height() / 2 + 50);
    sendMouse(QEvent::MouseButtonPress, roiStart, Qt::LeftButton, Qt::LeftButton);
    sendMouse(QEvent::MouseMove, roiEnd, Qt::NoButton, Qt::LeftButton);
    sendMouse(QEvent::MouseButtonRelease, roiEnd, Qt::LeftButton, Qt::NoButton);
    app.processEvents();
    if (pane->annotationCount() < 1) {
        qWarning() << "rectangle ROI was not created";
        return 1;
    }
    QPoint roiHit;
    bool foundHit = false;
    for (int y = 0; y < pane->height() && !foundHit; y += 4) {
        for (int x = 0; x < pane->width(); x += 4) {
            if (pane->overlayAt(QPoint(x, y)).found) {
                roiHit = QPoint(x, y);
                foundHit = true;
                break;
            }
        }
    }
    if (!foundHit) {
        qWarning() << "drawn ROI was not hit-testable";
        return 1;
    }
    viewer.activateWindow();
    viewer.raise();
    pane->setFocus(Qt::MouseFocusReason);
    app.processEvents();
    sendMouse(QEvent::MouseButtonPress, roiHit, Qt::RightButton, Qt::RightButton);
    sendMouse(QEvent::MouseButtonRelease, roiHit, Qt::RightButton, Qt::NoButton);
    QMenu *menu = nullptr;
    for (QWidget *widget : QApplication::allWidgets()) {
        auto *candidate = qobject_cast<QMenu *>(widget);
        if (candidate && candidate->isVisible() && candidate->actions().size() <= 4)
            menu = candidate;
    }
    if (!menu) {
        qWarning() << "roi context menu did not open";
        return 1;
    }
    QStringList titles;
    for (QAction *action : menu->actions())
        titles << action->text();
    qInfo() << "roi context menu:" << titles;
    if (QScreen *screen = pane->screen())
        screen->grabWindow(menu->winId()).save(QStringLiteral("/tmp/radiova-shots/roi-menu.png"));
    for (QAction *action : menu->actions()) {
        if (action->text() == QStringLiteral("Remove"))
            action->trigger();
    }
    menu->close();
    app.processEvents();
    if (pane->annotationCount() != 0) {
        qWarning() << "Remove did not delete the ROI, remaining" << pane->annotationCount();
        return 1;
    }
    qInfo() << "roi right-click remove ok";
    viewer.grab().save(QFileInfo(app.arguments().at(3)).absolutePath() + QStringLiteral("/viewer-roi-removed.png"));
    viewer.setTiling(2, 2);
    app.processEvents();
    app.processEvents();
    if (!viewer.grab().save(app.arguments().at(3))) {
        qWarning() << "could not save viewer screenshot";
        return 1;
    }
    viewer.setAnnotationLevel(3);
    app.processEvents();
    const QString annotOff = QFileInfo(app.arguments().at(3)).absolutePath() + QStringLiteral("/viewer-annot-off.png");
    viewer.grab().save(annotOff);
    viewer.setAnnotationLevel(0);
    app.processEvents();

    PreferencesDialog prefs(nullptr, nullptr);
    prefs.resize(760, 480);
    prefs.show();
    app.processEvents();
    const QString prefsPath = QFileInfo(app.arguments().at(2)).absolutePath() + QStringLiteral("/prefs.png");
    prefs.grab().save(prefsPath);

    qInfo() << "screenshots written";
    return 0;
}
