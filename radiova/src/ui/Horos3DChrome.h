#pragma once

#include <QIcon>
#include <QString>
#include <functional>

class QAction;
class QComboBox;
class QMainWindow;
class QMenu;
class QToolBar;
class QToolButton;
class QWidget;

namespace Horos3DChrome
{
QString toolbarStyle();
QIcon icon(const QString &resource);
QWidget *labeledItem(QWidget *parent, QWidget *control, const QString &caption);
QToolBar *addToolbar(QMainWindow *window, const QString &name);
QToolButton *toolButton(QWidget *parent, const QString &resource, const QString &tip, bool checkable = true);
QComboBox *popup(QWidget *parent, const QStringList &items);
void addMenuBar(QMainWindow *window, const QString &viewerMenuTitle);
void placeOnViewerScreen(QWidget *window, QWidget *viewer);
}
