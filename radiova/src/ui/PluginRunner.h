#pragma once

#include "../core/PluginHost.h"

#include <functional>

class QMenu;
class QWidget;

// The windows around PluginHost: the Plugins menu, the manager, the settings
// of a plug-in, and progress with a Stop button.
class PluginRunner
{
public:
    static void fillMenu(QMenu *menu, QWidget *parent, const std::function<void(const QString &)> &chosen);
    static void showManager(QWidget *parent);
    // Asks for the plug-in's settings, runs it and shows what it printed.
    // Returns the images it changed.
    static QMap<int, std::vector<float>> run(const QString &path, const PluginInput &input, QWidget *parent, QString *name);
};
