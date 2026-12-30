#include "Horos3DChrome.h"

#include <QAction>
#include <algorithm>
#include <QComboBox>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QScreen>
#include <QSizePolicy>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

namespace Horos3DChrome
{
QString toolbarStyle()
{
    return QStringLiteral(
        "QMainWindow{background:#ececec;}"
        "QMenuBar{background:#ececec;color:#1a1a1a;}"
        "QMenuBar::item:selected{background:#d6d6d6;}"
        "QToolBar{background:#e7e7e7;border:0;border-bottom:1px solid #c8c8c8;padding:0px;spacing:0px;}"
        "QToolButton{color:#1a1a1a;background:transparent;border:1px solid transparent;padding:0px 1px;margin:0px;}"
        "QToolBar QToolButton{padding:0px 1px;margin:0px;}"
        "QToolButton:hover{background:#dcdcdc;}"
        "QToolButton:pressed,QToolButton:checked{background:#c5d4ea;border-color:#8eadd4;}"
        "QToolButton::menu-indicator{image:none;width:0;}"
        "QComboBox{background:#f7f7f7;color:#1a1a1a;border:1px solid #b5b5b5;min-height:15px;max-height:17px;padding:0 2px;font-size:11px;}"
        "QComboBox::drop-down{width:14px;border:0;}"
        "QLabel{color:#222;}"
        "QMenu{background:#fbfbfb;color:#1a1a1a;border:1px solid #bdbdbd;}"
        "QMenu::item:selected{background:#2f66c4;color:white;}");
}

QIcon icon(const QString &resource)
{
    return QIcon(resource);
}

QWidget *labeledItem(QWidget *parent, QWidget *control, const QString &caption)
{
    auto *item = new QWidget(parent);
    item->setFixedHeight(78);
    auto *layout = new QVBoxLayout(item);
    layout->setContentsMargins(1, 1, 1, 0);
    layout->setSpacing(0);
    layout->addWidget(control, 1, Qt::AlignHCenter);
    auto *label = new QLabel(caption, item);
    label->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    label->setFixedHeight(13);
    label->setStyleSheet(QStringLiteral("color:#222;font-size:10px;"));
    layout->addWidget(label);
    int contentWidth = control->sizeHint().width();
    if (control->maximumWidth() < QWIDGETSIZE_MAX)
        contentWidth = std::min(contentWidth, control->maximumWidth());
    if (control->minimumWidth() > 0 && control->minimumWidth() == control->maximumWidth())
        contentWidth = control->minimumWidth();
    contentWidth = std::max(contentWidth, control->minimumWidth());
    QFont captionFont = label->font();
    captionFont.setPixelSize(10);
    const int captionWidth = QFontMetrics(captionFont).horizontalAdvance(caption);
    item->setMinimumWidth(std::max(contentWidth, captionWidth) + 4);
    item->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    return item;
}

QToolBar *addToolbar(QMainWindow *window, const QString &name)
{
    auto *toolbar = window->addToolBar(name);
    toolbar->setMovable(false);
    toolbar->setFloatable(false);
    toolbar->setIconSize(QSize(28, 28));
    toolbar->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    toolbar->setContentsMargins(0, 0, 0, 0);
    toolbar->setFixedHeight(86);
    window->setStyleSheet(toolbarStyle());
    return toolbar;
}

QToolButton *toolButton(QWidget *parent, const QString &resource, const QString &tip, bool checkable)
{
    auto *button = new QToolButton(parent);
    button->setIcon(icon(resource));
    button->setIconSize(QSize(26, 26));
    button->setToolTip(tip);
    button->setCheckable(checkable);
    button->setAutoRaise(true);
    button->setFixedSize(32, 34);
    return button;
}

QComboBox *popup(QWidget *parent, const QStringList &items)
{
    auto *combo = new QComboBox(parent);
    combo->addItems(items);
    combo->setFixedHeight(18);
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->setMinimumContentsLength(8);
    combo->setMaximumWidth(132);
    return combo;
}

void addMenuBar(QMainWindow *window, const QString &viewerMenuTitle)
{
    QMenu *fileMenu = window->menuBar()->addMenu(QStringLiteral("&File"));
    fileMenu->addAction(QStringLiteral("Close"), window, &QWidget::close);
    window->menuBar()->addMenu(viewerMenuTitle);
    QMenu *windowMenu = window->menuBar()->addMenu(QStringLiteral("&Window"));
    windowMenu->addAction(QStringLiteral("Minimize"), window, &QWidget::showMinimized);
}

void placeOnViewerScreen(QWidget *window, QWidget *viewer)
{
    if (!window)
        return;
    QScreen *screen = viewer ? viewer->screen() : window->screen();
    if (screen)
        window->setGeometry(screen->availableGeometry());
    window->showMaximized();
    window->raise();
    window->activateWindow();
}
}
