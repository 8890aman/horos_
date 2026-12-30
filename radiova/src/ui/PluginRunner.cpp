#include "PluginRunner.h"

#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>

#include <memory>

void PluginRunner::fillMenu(QMenu *menu, QWidget *parent, const std::function<void(const QString &)> &chosen)
{
    menu->clear();
    if (chosen) {
        for (const PluginInfo &plugin : PluginHost::installed()) {
            if (plugin.error.isEmpty())
                menu->addAction(QString(plugin.name).replace(QLatin1Char('&'), QStringLiteral("&&")), parent,
                                [chosen, path = plugin.path]() { chosen(path); });
        }
        if (!menu->isEmpty())
            menu->addSeparator();
    }
    menu->addAction(QStringLiteral("Plugins Manager..."), parent, [parent]() { showManager(parent); });
}

void PluginRunner::showManager(QWidget *parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Plugins Manager"));
    dialog.resize(560, 380);
    auto *layout = new QVBoxLayout(&dialog);
    auto *list = new QListWidget(&dialog);
    list->setWordWrap(true);
    const auto reload = [list]() {
        list->clear();
        for (const PluginInfo &plugin : PluginHost::installed()) {
            auto *item = new QListWidgetItem(plugin.name + QLatin1Char('\n')
                                                 + (plugin.error.isEmpty() ? plugin.description : QStringLiteral("Cannot be used: %1").arg(plugin.error)),
                                             list);
            item->setData(Qt::UserRole, plugin.path);
        }
    };
    reload();
    layout->addWidget(new QLabel(QStringLiteral("Installed plugins appear in the Plugins menu. They cannot read your files or use the network."), &dialog));
    layout->addWidget(list, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto *install = buttons->addButton(QStringLiteral("Install Plugin..."), QDialogButtonBox::ActionRole);
    auto *examples = buttons->addButton(QStringLiteral("Add Examples"), QDialogButtonBox::ActionRole);
    auto *remove = buttons->addButton(QStringLiteral("Remove"), QDialogButtonBox::ActionRole);
    auto *folder = buttons->addButton(QStringLiteral("Open Folder"), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(install, &QPushButton::clicked, &dialog, [&]() {
        const QString path = QFileDialog::getOpenFileName(&dialog, QStringLiteral("Install Plugin"), QString(), QStringLiteral("Radiova plugins (*.js)"));
        QString error;
        if (!path.isEmpty() && !PluginHost::install(path, &error))
            QMessageBox::warning(&dialog, dialog.windowTitle(), error);
        reload();
    });
    QObject::connect(examples, &QPushButton::clicked, &dialog, [&]() {
        for (const QString &name : QDir(QStringLiteral(":/plugins")).entryList()) {
            const QString target = QDir(PluginHost::folder()).filePath(name);
            if (QFile::copy(QStringLiteral(":/plugins/") + name, target))
                QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        }
        reload();
    });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&]() {
        QListWidgetItem *item = list->currentItem();
        if (item && QMessageBox::question(&dialog, dialog.windowTitle(), QStringLiteral("Remove this plugin?")) == QMessageBox::Yes) {
            QFile::remove(item->data(Qt::UserRole).toString());
            reload();
        }
    });
    QObject::connect(folder, &QPushButton::clicked, &dialog, []() { QDesktopServices::openUrl(QUrl::fromLocalFile(PluginHost::folder())); });
    dialog.exec();
}

QMap<int, std::vector<float>> PluginRunner::run(const QString &path, const PluginInput &source, QWidget *parent, QString *name)
{
    const PluginInfo info = PluginHost::inspect(path);
    if (name)
        *name = info.name;
    if (!info.error.isEmpty()) {
        QMessageBox::warning(parent, info.name, info.error);
        return {};
    }
    QMap<QString, double> parameters;
    if (!info.parameters.isEmpty()) {
        QDialog dialog(parent);
        dialog.setWindowTitle(info.name);
        auto *form = new QFormLayout(&dialog);
        if (!info.description.isEmpty()) {
            auto *about = new QLabel(info.description, &dialog);
            about->setTextFormat(Qt::PlainText);
            about->setWordWrap(true);
            form->addRow(about);
        }
        QMap<QString, QDoubleSpinBox *> fields;
        for (const PluginParameter &parameter : info.parameters) {
            auto *field = new QDoubleSpinBox(&dialog);
            field->setDecimals(3);
            field->setRange(parameter.minimum, parameter.maximum);
            field->setValue(parameter.value);
            form->addRow(parameter.label, field);
            fields.insert(parameter.id, field);
        }
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
        buttons->addButton(QStringLiteral("Run"), QDialogButtonBox::AcceptRole);
        form->addRow(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted)
            return {};
        for (auto it = fields.cbegin(); it != fields.cend(); ++it)
            parameters.insert(it.key(), it.value()->value());
    }

    // The script runs beside the window; pixels are still read on this thread,
    // which owns the image reader.
    QProgressDialog progress(QStringLiteral("Running %1...").arg(info.name), QStringLiteral("Stop"), 0, 0, parent);
    progress.setWindowModality(Qt::ApplicationModal);
    progress.setMinimumDuration(300);
    progress.setAutoClose(false);
    QObject here;
    PluginInput input = source;
    input.pixels = [&here, &source](int index, std::vector<float> &values) {
        bool ok = false;
        QMetaObject::invokeMethod(&here, [&]() { ok = source.pixels(index, values); }, Qt::BlockingQueuedConnection);
        return ok;
    };
    std::atomic_bool cancel{false};
    QObject::connect(&progress, &QProgressDialog::canceled, &here, [&cancel]() { cancel = true; });
    PluginResult result;
    const std::unique_ptr<QThread> thread(QThread::create([&]() { result = PluginHost::run(path, input, parameters, &cancel); }));
    thread->setStackSize(4 * 1024 * 1024);
    QEventLoop loop;
    QObject::connect(thread.get(), &QThread::finished, &loop, &QEventLoop::quit);
    // setValue handles waiting events, so it must come before the thread starts:
    // a quick script's finished signal would be used up before exec() and
    // the wait would never end.
    progress.setValue(0);
    thread->start();
    loop.exec();
    thread->wait();
    progress.reset();

    if (!result.error.isEmpty() && !cancel) {
        QMessageBox::warning(parent, info.name, result.error);
    } else if (!result.text.isEmpty() && !cancel) {
        QDialog dialog(parent);
        dialog.setWindowTitle(info.name);
        dialog.resize(420, 260);
        auto *layout = new QVBoxLayout(&dialog);
        auto *text = new QPlainTextEdit(result.text.join(QLatin1Char('\n')), &dialog);
        text->setReadOnly(true);
        layout->addWidget(text);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        dialog.exec();
    }
    return result.changed;
}
