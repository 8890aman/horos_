#include "DocumentWindow.h"

#include "../core/DicomDocument.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QPrintDialog>
#include <QPrinter>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QToolBar>
#include <QUrl>

DocumentWindow::DocumentWindow(const QString &title, const QString &html)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(title);
    resize(760, 860);
    auto *text = new QTextBrowser(this);
    text->setOpenLinks(false);
    text->document()->setDefaultStyleSheet(QStringLiteral("body{font-family:sans-serif} .under{text-decoration:underline}"));
    text->setHtml(html);
    connect(text, &QTextBrowser::anchorClicked, text, [text](const QUrl &link) { text->scrollToAnchor(link.fragment()); });
    setCentralWidget(text);
    QToolBar *bar = addToolBar(QStringLiteral("Report"));
    bar->setMovable(false);
    bar->addAction(QStringLiteral("Print..."), this, [this, text]() {
        QPrinter printer(QPrinter::HighResolution);
        QPrintDialog dialog(&printer, this);
        if (dialog.exec() == QDialog::Accepted)
            text->print(&printer);
    });
}

bool DocumentWindow::open(const StudyRecord &record, QWidget *parent)
{
    bool shown = false;
    for (const QString &path : record.filePaths) {
        const DicomDocument::Kind kind = DicomDocument::kindOf(path);
        if (kind == DicomDocument::Kind::None)
            continue;
        shown = true;
        QString error;
        if (kind == DicomDocument::Kind::StructuredReport) {
            const QString html = DicomDocument::reportHtml(path, &error);
            if (error.isEmpty()) {
                auto *window = new DocumentWindow(record.displayPatient() + QStringLiteral(": ") + record.displaySeries(), html);
                window->show();
            }
        } else {
            // Removed again when Radiova closes.
            static QTemporaryDir folder;
            const QString copy = folder.filePath(QStringLiteral("report-%1.pdf").arg(qHash(path)));
            const QByteArray pdf = DicomDocument::pdf(path, &error);
            QFile file(copy);
            if (error.isEmpty() && (!file.open(QIODevice::WriteOnly) || file.write(pdf) != pdf.size()))
                error = QStringLiteral("The PDF could not be prepared for viewing.");
            file.close();
            if (error.isEmpty() && !QDesktopServices::openUrl(QUrl::fromLocalFile(copy)))
                error = QStringLiteral("No program is set up to open PDF files.");
        }
        if (!error.isEmpty())
            QMessageBox::warning(parent, QStringLiteral("Report"), error);
    }
    return shown;
}
