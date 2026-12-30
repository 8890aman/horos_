#include "DicomMetadataDialog.h"

#include "../core/DicomImageReader.h"

#include <QAbstractItemView>
#include <QDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QLineEdit>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <functional>

namespace
{

void addMetadataRows(QTreeWidgetItem *parent, QTreeWidget *tree, const QVector<DicomImageReader::DicomTagEntry> &entries)
{
    for (const DicomImageReader::DicomTagEntry &entry : entries) {
        auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
        item->setText(0, entry.name);
        item->setText(1, entry.tag);
        item->setText(2, entry.value);
        if (!entry.children.isEmpty())
            addMetadataRows(item, tree, entry.children);
    }
}

bool metadataItemMatches(const QTreeWidgetItem *item, const QString &text)
{
    if (text.isEmpty())
        return true;
    for (int column = 0; column < 3; ++column) {
        if (item->text(column).contains(text, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

bool filterMetadataItem(QTreeWidgetItem *item, const QString &text)
{
    bool childMatch = false;
    for (int i = 0; i < item->childCount(); ++i)
        childMatch = filterMetadataItem(item->child(i), text) || childMatch;
    const bool show = metadataItemMatches(item, text) || childMatch;
    item->setHidden(!show);
    if (childMatch && !text.isEmpty())
        item->setExpanded(true);
    return show;
}

}

void showDicomMetadataDialog(QWidget *parent, const QString &filePath)
{
    const QVector<DicomImageReader::DicomTagEntry> entries = DicomImageReader::readAllDicomTags(filePath);
    const QFileInfo info(filePath);
    const qint64 kilobytes = (info.size() + 1023) / 1024;

    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Meta-Data: %1 (%2 KB)").arg(info.fileName()).arg(kilobytes));
    dialog.resize(933, 670);
    auto *layout = new QVBoxLayout(&dialog);
    auto *search = new QLineEdit(&dialog);
    search->setPlaceholderText(QStringLiteral("search string"));
    layout->addWidget(search);

    auto *tree = new QTreeWidget(&dialog);
    tree->setColumnCount(3);
    tree->setHeaderLabels({QStringLiteral("Field Name"), QStringLiteral("Tag"), QStringLiteral("Content")});
    tree->setRootIsDecorated(true);
    tree->setAlternatingRowColors(true);
    tree->setUniformRowHeights(true);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tree->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    tree->setColumnWidth(0, 380);
    addMetadataRows(nullptr, tree, entries);
    tree->scrollToTop();
    layout->addWidget(tree, 1);

    QObject::connect(search, &QLineEdit::textChanged, tree, [tree](const QString &text) {
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            filterMetadataItem(tree->topLevelItem(i), text.trimmed());
    });

    dialog.setStyleSheet(QStringLiteral(
        "QDialog{background:#f7f7f7;color:#111;}"
        "QLineEdit{background:white;color:#111;border:1px solid #aaa;padding:4px;}"
        "QTreeWidget{background:white;color:#111;alternate-background-color:#f1f5fa;}"
        "QHeaderView::section{background:#e8e8e8;color:#111;border:1px solid #c8c8c8;padding:3px;}"));
    dialog.exec();
}
