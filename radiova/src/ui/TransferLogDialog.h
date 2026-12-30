#pragma once

#include "../net/DicomSender.h"

#include <QDialog>
#include <QVector>

class QCheckBox;
class QPushButton;
class QTableWidget;
struct TransferLogEntry;

// Non-modal viewer for the TransferLog: one row per entry (time, direction,
// peer, status, details). Optionally tracks active DicomSendJob instances
// so the user can abort running transfers.
class TransferLogDialog : public QDialog
{
    Q_OBJECT

public:
    explicit TransferLogDialog(QWidget *parent = nullptr);

    // Register a running send job so it appears in the "active transfers"
    // list and can be aborted from this dialog. The dialog does not take
    // ownership; the job is forgotten once it finishes.
    void trackSendJob(DicomSendJob *job);

private slots:
    void appendEntry(const TransferLogEntry &entry);
    void rebuildTable();
    void abortSelected();

private:
    QTableWidget *m_table = nullptr;
    QTableWidget *m_jobsTable = nullptr;
    QPushButton *m_clearButton = nullptr;
    QPushButton *m_abortButton = nullptr;
    QCheckBox *m_autoscrollCheck = nullptr;
    QVector<DicomSendJob *> m_jobs;
};
