#pragma once

#include "../core/StudyRecord.h"

#include <QMainWindow>

// Shows structured reports. PDFs open in the system's PDF program.
class DocumentWindow : public QMainWindow
{
    Q_OBJECT

public:
    // False when the record is neither a report nor a PDF.
    static bool open(const StudyRecord &record, QWidget *parent);

private:
    DocumentWindow(const QString &title, const QString &html);
};
