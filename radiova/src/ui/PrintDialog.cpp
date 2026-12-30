#include "PrintDialog.h"

#include "core/DicomImageReader.h"
#include "core/DicomPrintJob.h"
#include "net/TransferLog.h"

#include <QtWidgets>
#include <QtConcurrent/QtConcurrentRun>

#include <atomic>

void printSeries(const StudyRecord &record, const QString &callingAeTitle, QWidget *parent)
{
    DicomImageReader reader;
    if (!reader.loadSeries(record.filePaths) || reader.frameCount() <= 0) {
        QMessageBox::warning(parent, QStringLiteral("Print"), QStringLiteral("This series has no images to print."));
        return;
    }
    const int count = reader.frameCount();
    const QVector<DicomPrintJob::Printer> printers = DicomPrintJob::configuredPrinters();
    DicomPrintJob::Film film = DicomPrintJob::defaultFilm();

    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Print"));
    auto *form = new QFormLayout(&dialog);

    auto *destination = new QComboBox(&dialog);
    for (const DicomPrintJob::Printer &printer : printers)
        destination->addItem(QStringLiteral("%1 (%2@%3:%4)").arg(printer.name, printer.aeTitle, printer.host).arg(printer.port));
    destination->addItem(QStringLiteral("PDF file"));
    form->addRow(QStringLiteral("Print to:"), destination);
    if (printers.isEmpty())
        form->addRow(QString(), new QLabel(QStringLiteral("Add film printers in Preferences > Printing."), &dialog));

    const auto combo = [&dialog, form](const QString &label, const QStringList &values, const QString &current) {
        auto *box = new QComboBox(&dialog);
        box->addItems(values);
        box->setCurrentText(current);
        form->addRow(label, box);
        return box;
    };
    const auto spin = [&dialog, form](const QString &label, int minimum, int maximum, int value) {
        auto *box = new QSpinBox(&dialog);
        box->setRange(minimum, maximum);
        box->setValue(value);
        form->addRow(label, box);
        return box;
    };
    auto *columns = spin(QStringLiteral("Images across:"), 1, 8, film.columns);
    auto *rows = spin(QStringLiteral("Images down:"), 1, 10, film.rows);
    auto *orientation = combo(QStringLiteral("Orientation:"),
                              {QStringLiteral("PORTRAIT"), QStringLiteral("LANDSCAPE")}, film.orientation);
    auto *size = combo(QStringLiteral("Film size:"),
                       {QStringLiteral("8INX10IN"), QStringLiteral("8_5INX11IN"), QStringLiteral("10INX12IN"),
                        QStringLiteral("10INX14IN"), QStringLiteral("11INX14IN"), QStringLiteral("14INX17IN"),
                        QStringLiteral("A4"), QStringLiteral("A3")}, film.size);
    auto *medium = combo(QStringLiteral("Medium:"),
                         {QStringLiteral("BLUE FILM"), QStringLiteral("CLEAR FILM"), QStringLiteral("PAPER")}, film.medium);
    auto *copies = spin(QStringLiteral("Copies:"), 1, 99, film.copies);
    auto *from = spin(QStringLiteral("From image:"), 1, count, 1);
    auto *to = spin(QStringLiteral("To image:"), 1, count, count);
    auto *every = spin(QStringLiteral("Every Nth image:"), 1, count, 1);
    auto *summary = new QLabel(&dialog);
    form->addRow(QString(), summary);

    const auto chosenFrames = [from, to, every]() {
        QVector<int> frames;
        const int step = from->value() <= to->value() ? every->value() : -every->value();
        for (int i = from->value(); step > 0 ? i <= to->value() : i >= to->value(); i += step)
            frames << i - 1;
        return frames;
    };
    const auto summarise = [summary, columns, rows, chosenFrames]() {
        const int images = chosenFrames().size();
        const int films = (images + columns->value() * rows->value() - 1) / (columns->value() * rows->value());
        summary->setText(QStringLiteral("%1 images on %2 films").arg(images).arg(films));
    };
    for (QSpinBox *box : {columns, rows, from, to, every})
        QObject::connect(box, &QSpinBox::valueChanged, &dialog, summarise);
    summarise();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    buttons->addButton(QStringLiteral("Print"), QDialogButtonBox::AcceptRole);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    film.columns = columns->value();
    film.rows = rows->value();
    film.orientation = orientation->currentText();
    film.size = size->currentText();
    film.medium = medium->currentText();
    film.copies = copies->value();
    const QVector<int> frames = chosenFrames();
    const int chosen = destination->currentIndex();
    QString path;
    if (chosen >= printers.size()) {
        path = QFileDialog::getSaveFileName(parent, QStringLiteral("Film sheet PDF"), QStringLiteral("filmsheet.pdf"),
                                            QStringLiteral("PDF (*.pdf)"));
        if (path.isEmpty())
            return;
    }

    QProgressDialog progress(QStringLiteral("Printing…"), QStringLiteral("Cancel"), 0, frames.size(), parent);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    std::atomic<bool> cancel{false};
    std::atomic<int> done{0};
    QObject::connect(&progress, &QProgressDialog::canceled, &progress, [&cancel]() { cancel = true; });

    QEventLoop loop;
    QFutureWatcher<QString> watcher;
    QObject::connect(&watcher, &QFutureWatcher<QString>::finished, &loop, &QEventLoop::quit);
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &progress, [&progress, &done]() { progress.setValue(done); });
    poll.start(200);
    const auto report = [&done](int finished, int) { done = finished; };
    const DicomPrintJob::Printer printer = printers.value(chosen);
    watcher.setFuture(QtConcurrent::run([=, &cancel]() {
        return path.isEmpty() ? DicomPrintJob::print(printer, callingAeTitle, record, frames, film, report, &cancel)
                              : DicomPrintJob::printToPdf(record, frames, film, path, report, &cancel);
    }));
    progress.show();
    loop.exec();
    const bool cancelled = cancel; // closing the progress dialog also raises its canceled signal
    progress.close();

    const QString error = watcher.result();
    const QString target = path.isEmpty() ? printer.name : path;
    if (error.isEmpty()) {
        TransferLog::instance().info(QStringLiteral("Printed %1 images to %2").arg(frames.size()).arg(target));
    } else if (!cancelled) {
        QMessageBox::warning(parent, QStringLiteral("Print"), error);
    }
}
