#include "TransferLogDialog.h"

#include "../net/TransferLog.h"

#include <QCheckBox>
#include <QColor>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

TransferLogDialog::TransferLogDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Network Transfer Log — Radiova"));
    resize(900, 520);
    setModal(false);
    setAttribute(Qt::WA_DeleteOnClose, false);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    auto *title = new QLabel(QStringLiteral("DICOM network activity"), this);
    title->setObjectName(QStringLiteral("title"));
    layout->addWidget(title);

    auto *jobsLabel = new QLabel(QStringLiteral("Active transfers"), this);
    jobsLabel->setObjectName(QStringLiteral("section"));
    layout->addWidget(jobsLabel);

    m_jobsTable = new QTableWidget(0, 3, this);
    m_jobsTable->setHorizontalHeaderLabels(
        {QStringLiteral("Transfer"), QStringLiteral("Progress"), QStringLiteral("State")});
    m_jobsTable->horizontalHeader()->setStretchLastSection(true);
    m_jobsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_jobsTable->verticalHeader()->hide();
    m_jobsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_jobsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_jobsTable->setMaximumHeight(110);
    layout->addWidget(m_jobsTable);

    auto *logLabel = new QLabel(QStringLiteral("Log"), this);
    logLabel->setObjectName(QStringLiteral("section"));
    layout->addWidget(logLabel);

    m_table = new QTableWidget(0, 6, this);
    m_table->setHorizontalHeaderLabels(
        {QStringLiteral("Time"), QStringLiteral("Level"), QStringLiteral("Direction"),
         QStringLiteral("Peer"), QStringLiteral("Status"), QStringLiteral("Details")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_table->setAlternatingRowColors(true);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(m_table, 1);

    auto *buttonRow = new QHBoxLayout();
    m_clearButton = new QPushButton(QStringLiteral("Clear log"), this);
    m_abortButton = new QPushButton(QStringLiteral("Abort selected transfer"), this);
    m_abortButton->setEnabled(false);
    m_autoscrollCheck = new QCheckBox(QStringLiteral("Follow new entries"), this);
    m_autoscrollCheck->setChecked(true);

    connect(m_clearButton, &QPushButton::clicked, &TransferLog::instance(), &TransferLog::clear);
    connect(m_abortButton, &QPushButton::clicked, this, &TransferLogDialog::abortSelected);
    connect(m_jobsTable, &QTableWidget::itemSelectionChanged, this, [this]() {
        m_abortButton->setEnabled(!m_jobsTable->selectedItems().isEmpty());
    });

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    buttonRow->addWidget(m_clearButton);
    buttonRow->addWidget(m_abortButton);
    buttonRow->addWidget(m_autoscrollCheck);
    buttonRow->addStretch(1);
    buttonRow->addWidget(buttons);
    layout->addLayout(buttonRow);

    connect(&TransferLog::instance(), &TransferLog::newEntry,
            this, &TransferLogDialog::appendEntry);
    connect(&TransferLog::instance(), &TransferLog::cleared,
            this, [this]() { m_table->setRowCount(0); });

    rebuildTable();
    setStyleSheet(QStringLiteral(R"(
        QDialog { background: #ececec; color: #111111; }
        QLabel { color: #222222; }
        QLabel#title { color: #111111; font-size: 18px; font-weight: 700; }
        QLabel#section { color: #333333; font-weight: 700; margin-top: 4px; }
        QTableWidget, QCheckBox {
            background: white; color: #111111; border: 1px solid #ababab;
            border-radius: 2px; padding: 4px; selection-background-color: #2f66c4; selection-color: white;
        }
        QCheckBox { border: 0; background: transparent; }
        QTableWidget { gridline-color: #d0d0d0; alternate-background-color: #f4f7fb; }
        QHeaderView::section { background: #e4e4e4; color: #111111; border: 0; border-right: 1px solid #c9c9c9; padding: 5px; }
        QPushButton { background: #f7f7f7; color: #111111; border: 1px solid #a9a9a9; border-radius: 4px; padding: 6px 13px; }
        QPushButton:hover { background: #e8f0fb; border-color: #7897c7; }
        QPushButton:pressed { background: #d3e2f7; }
        QPushButton:disabled { background: #eeeeee; color: #888888; border-color: #cccccc; }
    )"));
}

void TransferLogDialog::rebuildTable()
{
    m_table->setRowCount(0);
    const QVector<TransferLogEntry> entries = TransferLog::instance().entries();
    for (const TransferLogEntry &entry : entries)
        appendEntry(entry);
}

void TransferLogDialog::appendEntry(const TransferLogEntry &entry)
{
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    const QStringList values = {
        entry.timestamp.toString(QStringLiteral("yyyy-MM-dd hh:mm:ss")),
        entry.level, entry.direction, entry.peer, entry.status, entry.message
    };
    for (int column = 0; column < values.size(); ++column) {
        auto *item = new QTableWidgetItem(values[column]);
        if (entry.level == QStringLiteral("Error"))
            item->setForeground(QColor(178, 34, 34));
        else if (entry.level == QStringLiteral("Warning"))
            item->setForeground(QColor(160, 110, 0));
        m_table->setItem(row, column, item);
    }
    if (m_autoscrollCheck->isChecked())
        m_table->scrollToBottom();
}

void TransferLogDialog::trackSendJob(DicomSendJob *job)
{
    if (!job || m_jobs.contains(job))
        return;
    m_jobs.append(job);

    const int row = m_jobsTable->rowCount();
    m_jobsTable->insertRow(row);
    m_jobsTable->setItem(row, 0, new QTableWidgetItem(job->description()));
    m_jobsTable->setItem(row, 1, new QTableWidgetItem(QStringLiteral("queued")));
    m_jobsTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("Running")));
    m_jobsTable->item(row, 0)->setData(Qt::UserRole, QVariant::fromValue<quintptr>(
                                                          reinterpret_cast<quintptr>(job)));

    connect(job, &DicomSendJob::progress, this, [this, job](int sent, int total, const QString &) {
        for (int row = 0; row < m_jobsTable->rowCount(); ++row) {
            if (m_jobsTable->item(row, 0)
                && reinterpret_cast<DicomSendJob *>(
                       m_jobsTable->item(row, 0)->data(Qt::UserRole).value<quintptr>()) == job) {
                m_jobsTable->setItem(row, 1, new QTableWidgetItem(QStringLiteral("%1/%2").arg(sent).arg(total)));
                break;
            }
        }
    });
    const auto forget = [this, job]() {
        for (int row = 0; row < m_jobsTable->rowCount(); ++row) {
            if (m_jobsTable->item(row, 0)
                && reinterpret_cast<DicomSendJob *>(
                       m_jobsTable->item(row, 0)->data(Qt::UserRole).value<quintptr>()) == job) {
                m_jobsTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("Done")));
                break;
            }
        }
        m_jobs.removeAll(job);
    };
    connect(job, &DicomSendJob::finished, this, [forget](const QVector<DicomSendResult> &) { forget(); });
    connect(job, &DicomSendJob::failed, this, [this, job](const QString &) {
        for (int row = 0; row < m_jobsTable->rowCount(); ++row) {
            if (m_jobsTable->item(row, 0)
                && reinterpret_cast<DicomSendJob *>(
                       m_jobsTable->item(row, 0)->data(Qt::UserRole).value<quintptr>()) == job) {
                m_jobsTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("Failed")));
                break;
            }
        }
        m_jobs.removeAll(job);
    });
    connect(job, &QObject::destroyed, this, [this, job]() { m_jobs.removeAll(job); });
}

void TransferLogDialog::abortSelected()
{
    const int row = m_jobsTable->currentRow();
    if (row < 0 || !m_jobsTable->item(row, 0))
        return;
    auto *job = reinterpret_cast<DicomSendJob *>(
        m_jobsTable->item(row, 0)->data(Qt::UserRole).value<quintptr>());
    if (job && m_jobs.contains(job) && job->isRunning()) {
        job->cancel();
        m_jobsTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("Aborting...")));
    }
}

