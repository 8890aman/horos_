#pragma once

#include "core/StudyRecord.h"

#include <QString>

class QWidget;

// Asks where and how to print a series, then prints it with a cancellable
// progress bar.
void printSeries(const StudyRecord &record, const QString &callingAeTitle, QWidget *parent);
