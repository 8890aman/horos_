#include "QueryRetrieveDialog.h"

#include "../net/DicomRetrieve.h"
#include "../net/PacsNodes.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QInputDialog>
#include <QStandardPaths>
#include <QComboBox>
#include <QDateTime>
#include <QDateEdit>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QMap>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace
{
constexpr int StudyRole = Qt::UserRole;
constexpr int SeriesRole = Qt::UserRole + 1;
constexpr int InstanceRole = Qt::UserRole + 2;
}

QueryRetrieveDialog::QueryRetrieveDialog(QWidget *parent, DicomListener *listener)
    : QDialog(parent)
    , m_listener(listener)
{
    setWindowTitle(QStringLiteral("DICOM Query/Retrieve"));
    resize(1060, 680);
    buildUi();
    loadSettings();
    refreshNodeList();
}

void QueryRetrieveDialog::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(12);

    auto *title = new QLabel(QStringLiteral("DICOM Query / Retrieve"), this);
    title->setObjectName(QStringLiteral("title"));
    auto *subtitle = new QLabel(QStringLiteral("Query a PACS using DICOM C-FIND and retrieve studies, single series or single images."), this);
    subtitle->setWordWrap(true);
    layout->addWidget(title);
    layout->addWidget(subtitle);

    auto *connectionGroup = new QGroupBox(QStringLiteral("PACS connection"), this);
    auto *connectionGrid = new QGridLayout(connectionGroup);
    connectionGrid->setHorizontalSpacing(12);
    connectionGrid->setVerticalSpacing(8);

    m_hostEdit = new QLineEdit(connectionGroup);
    m_hostEdit->setPlaceholderText(QStringLiteral("pacs.example.org"));
    m_portEdit = new QSpinBox(connectionGroup);
    m_portEdit->setRange(1, 65535);
    m_portEdit->setValue(104);
    m_localScpPortEdit = new QSpinBox(connectionGroup);
    m_localScpPortEdit->setRange(1, 65535);
    m_localScpPortEdit->setValue(11112);
    m_localScpPortEdit->setToolTip(QStringLiteral("Temporary local storage SCP port used to receive C-MOVE instances."));
    m_callingAeEdit = new QLineEdit(QStringLiteral("RADIOVA"), connectionGroup);
    m_callingAeEdit->setMaxLength(16);
    m_calledAeEdit = new QLineEdit(QStringLiteral("ANY-SCP"), connectionGroup);
    m_calledAeEdit->setMaxLength(16);

    m_nodeCombo = new QComboBox(connectionGroup);
    m_nodeCombo->setEditable(false);
    m_saveNodeButton = new QPushButton(QStringLiteral("Save node…"), connectionGroup);
    m_saveNodeButton->setToolTip(QStringLiteral("Store the current connection fields as a named PACS node."));
    m_removeNodeButton = new QPushButton(QStringLiteral("Remove node"), connectionGroup);
    connect(m_nodeCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &QueryRetrieveDialog::applySavedNode);
    connect(m_saveNodeButton, &QPushButton::clicked, this, &QueryRetrieveDialog::saveCurrentNode);
    connect(m_removeNodeButton, &QPushButton::clicked, this, &QueryRetrieveDialog::removeCurrentNode);
    connect(&PacsNodes::instance(), &PacsNodes::nodesChanged,
            this, &QueryRetrieveDialog::refreshNodeList);

    connectionGrid->addWidget(new QLabel(QStringLiteral("Saved nodes"), connectionGroup), 0, 0);
    connectionGrid->addWidget(m_nodeCombo, 0, 1);
    connectionGrid->addWidget(m_saveNodeButton, 0, 2);
    connectionGrid->addWidget(m_removeNodeButton, 0, 3);
    connectionGrid->addWidget(new QLabel(QStringLiteral("Host"), connectionGroup), 1, 0);
    connectionGrid->addWidget(m_hostEdit, 1, 1);
    connectionGrid->addWidget(new QLabel(QStringLiteral("Port"), connectionGroup), 1, 2);
    connectionGrid->addWidget(m_portEdit, 1, 3);
    connectionGrid->addWidget(new QLabel(QStringLiteral("Calling AE"), connectionGroup), 2, 0);
    connectionGrid->addWidget(m_callingAeEdit, 2, 1);
    connectionGrid->addWidget(new QLabel(QStringLiteral("Called AE"), connectionGroup), 2, 2);
    connectionGrid->addWidget(m_calledAeEdit, 2, 3);
    connectionGrid->addWidget(new QLabel(QStringLiteral("Local SCP port"), connectionGroup), 3, 0);
    connectionGrid->addWidget(m_localScpPortEdit, 3, 1);
    layout->addWidget(connectionGroup);

    auto *filterGroup = new QGroupBox(QStringLiteral("Study query"), this);
    auto *filterGrid = new QGridLayout(filterGroup);
    filterGrid->setHorizontalSpacing(12);
    filterGrid->setVerticalSpacing(8);

    m_patientNameEdit = new QLineEdit(filterGroup);
    m_patientNameEdit->setPlaceholderText(QStringLiteral("Patient name or DICOM wildcard, e.g. SMITH*"));
    m_patientIdEdit = new QLineEdit(filterGroup);
    m_patientIdEdit->setPlaceholderText(QStringLiteral("Patient ID"));
    m_accessionEdit = new QLineEdit(filterGroup);
    m_accessionEdit->setPlaceholderText(QStringLiteral("Accession number"));
    m_modalityCombo = new QComboBox(filterGroup);
    m_modalityCombo->addItems({QStringLiteral("Any"), QStringLiteral("CT"), QStringLiteral("MR"), QStringLiteral("PT"), QStringLiteral("US"), QStringLiteral("CR"), QStringLiteral("DX"), QStringLiteral("MG"), QStringLiteral("NM"), QStringLiteral("XA"), QStringLiteral("RF")});
    m_dateFilterCheck = new QCheckBox(QStringLiteral("Filter by study date"), filterGroup);
    m_dateEdit = new QDateEdit(QDate::currentDate(), filterGroup);
    m_dateEdit->setCalendarPopup(true);
    m_dateEdit->setEnabled(false);
    connect(m_dateFilterCheck, &QCheckBox::toggled, m_dateEdit, &QWidget::setEnabled);

    filterGrid->addWidget(new QLabel(QStringLiteral("Patient"), filterGroup), 0, 0);
    filterGrid->addWidget(m_patientNameEdit, 0, 1);
    filterGrid->addWidget(new QLabel(QStringLiteral("Patient ID"), filterGroup), 0, 2);
    filterGrid->addWidget(m_patientIdEdit, 0, 3);
    filterGrid->addWidget(new QLabel(QStringLiteral("Accession"), filterGroup), 1, 0);
    filterGrid->addWidget(m_accessionEdit, 1, 1);
    filterGrid->addWidget(new QLabel(QStringLiteral("Modality"), filterGroup), 1, 2);
    filterGrid->addWidget(m_modalityCombo, 1, 3);
    filterGrid->addWidget(m_dateFilterCheck, 2, 0, 1, 2);
    filterGrid->addWidget(m_dateEdit, 2, 1);
    layout->addWidget(filterGroup);

    auto *resultsLabel = new QLabel(QStringLiteral("Results. Open a study to see its series, and a series to see its images."), this);
    resultsLabel->setObjectName(QStringLiteral("section"));
    layout->addWidget(resultsLabel);

    m_results = new QTreeWidget(this);
    m_results->setHeaderLabels({QStringLiteral("Patient / Series"), QStringLiteral("ID"), QStringLiteral("Description"), QStringLiteral("Modalities"), QStringLiteral("Images"), QStringLiteral("Date"), QStringLiteral("Accession"), QStringLiteral("UID")});
    m_results->header()->setStretchLastSection(true);
    m_results->setAlternatingRowColors(true);
    m_results->setUniformRowHeights(true);
    m_results->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_results->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connect(m_results, &QTreeWidget::itemExpanded, this, &QueryRetrieveDialog::loadChildren);
    layout->addWidget(m_results, 1);

    auto *buttonRow = new QHBoxLayout();
    m_verifyButton = new QPushButton(QStringLiteral("Verify"), this);
    m_queryButton = new QPushButton(QStringLiteral("Query"), this);
    m_retrieveButton = new QPushButton(QStringLiteral("Retrieve"), this);
    m_retrieveButton->setToolTip(QStringLiteral("Retrieve the selected studies, series or images."));
    connect(m_verifyButton, &QPushButton::clicked, this, &QueryRetrieveDialog::verifyNode);
    connect(m_queryButton, &QPushButton::clicked, this, &QueryRetrieveDialog::queryStudies);
    connect(m_retrieveButton, &QPushButton::clicked, this, &QueryRetrieveDialog::retrieveSelected);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    buttonRow->addWidget(m_verifyButton);
    buttonRow->addWidget(m_queryButton);
    buttonRow->addWidget(m_retrieveButton);
    buttonRow->addStretch(1);
    buttonRow->addWidget(buttons);
    layout->addLayout(buttonRow);

    setStyleSheet(QStringLiteral(R"(
        QDialog { background: #ececec; color: #111111; }
        QLabel { color: #222222; }
        QLabel#title { color: #111111; font-size: 18px; font-weight: 700; }
        QLabel#section { color: #333333; font-weight: 700; margin-top: 4px; }
        QGroupBox { border: 1px solid #bdbdbd; border-radius: 4px; margin-top: 10px; padding: 10px; font-weight: 700; color: #222222; background: #f2f2f2; }
        QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; color: #333333; }
        QLineEdit, QComboBox, QDateEdit, QSpinBox, QTableWidget {
            background: white; color: #111111; border: 1px solid #ababab;
            border-radius: 2px; padding: 4px; selection-background-color: #2f66c4; selection-color: white;
        }
        QTableWidget { gridline-color: #d0d0d0; alternate-background-color: #f4f7fb; }
        QHeaderView::section { background: #e4e4e4; color: #111111; border: 0; border-right: 1px solid #c9c9c9; padding: 5px; }
        QPushButton { background: #f7f7f7; color: #111111; border: 1px solid #a9a9a9; border-radius: 4px; padding: 6px 13px; }
        QPushButton:hover { background: #e8f0fb; border-color: #7897c7; }
        QPushButton:pressed { background: #d3e2f7; }
        QPushButton:disabled { background: #eeeeee; color: #888888; border-color: #cccccc; }
    )"));
}

void QueryRetrieveDialog::setPreferredNode(const QString &name)
{
    m_preferredNode = name;
    applyPreferredNode();
}

void QueryRetrieveDialog::setPatientFilter(const QString &patientName, const QString &patientId)
{
    m_patientNameEdit->setText(patientName);
    m_patientIdEdit->setText(patientId);
}

void QueryRetrieveDialog::applyPreferredNode()
{
    if (m_preferredNode.isEmpty() || !m_nodeCombo)
        return;
    const int idx = m_nodeCombo->findData(m_preferredNode);
    if (idx >= 0)
        m_nodeCombo->setCurrentIndex(idx);
}

void QueryRetrieveDialog::refreshNodeList()
{
    const QString previous = m_nodeCombo->currentData().toString();
    m_nodeCombo->blockSignals(true);
    m_nodeCombo->clear();
    m_nodeCombo->addItem(QStringLiteral("— Manual entry —"), QString());
    for (const PacsNode &node : PacsNodes::instance().queryNodes()) {
        m_nodeCombo->addItem(QStringLiteral("%1    %2    %3")
                                 .arg(node.name, node.aeTitle, node.host),
                             node.name);
    }
    int idx = m_preferredNode.isEmpty() ? -1 : m_nodeCombo->findData(m_preferredNode);
    if (idx < 0)
        idx = m_nodeCombo->findData(previous);
    m_nodeCombo->setCurrentIndex(idx >= 0 ? idx : (m_nodeCombo->count() > 1 ? 1 : 0));
    m_nodeCombo->blockSignals(false);
    m_removeNodeButton->setEnabled(m_nodeCombo->currentIndex() > 0);
    if (m_nodeCombo->currentIndex() > 0)
        applySavedNode(m_nodeCombo->currentIndex());
}

void QueryRetrieveDialog::applySavedNode(int index)
{
    m_removeNodeButton->setEnabled(index > 0);
    if (index <= 0)
        return;
    const PacsNode node = PacsNodes::instance().node(m_nodeCombo->currentData().toString());
    if (node.name.isEmpty())
        return;
    m_hostEdit->setText(node.host);
    m_portEdit->setValue(node.port);
    m_calledAeEdit->setText(node.aeTitle);
}

void QueryRetrieveDialog::saveCurrentNode()
{
    PacsNode node = savedNode(); // keeps its encryption and retrieve settings
    node.host = m_hostEdit->text().trimmed();
    node.port = m_portEdit->value();
    node.aeTitle = m_calledAeEdit->text().trimmed();

    const QString name = QInputDialog::getText(
        this, QStringLiteral("Save PACS node"), QStringLiteral("Name for this node:"),
        QLineEdit::Normal,
        node.aeTitle.isEmpty() ? node.host : node.aeTitle);
    if (name.trimmed().isEmpty())
        return;
    node.name = name.trimmed();

    QString error = PacsNodes::validate(node);
    if (!error.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Invalid node"), error);
        return;
    }

    if (PacsNodes::instance().contains(node.name)) {
        if (!PacsNodes::instance().updateNode(node.name, node, &error)) {
            QMessageBox::warning(this, QStringLiteral("Cannot save node"), error);
            return;
        }
    } else if (!PacsNodes::instance().addNode(node, &error)) {
        QMessageBox::warning(this, QStringLiteral("Cannot save node"), error);
        return;
    }
    const int idx = m_nodeCombo->findData(node.name);
    if (idx >= 0)
        m_nodeCombo->setCurrentIndex(idx);
}

void QueryRetrieveDialog::removeCurrentNode()
{
    const QString name = m_nodeCombo->currentData().toString();
    if (name.isEmpty())
        return;
    PacsNodes::instance().removeNode(name);
}

void QueryRetrieveDialog::verifyNode()
{
    saveSettings();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const bool ok = DicomNetworkClient::echo(currentNode(), &error);
    QApplication::restoreOverrideCursor();

    if (ok)
        QMessageBox::information(this, QStringLiteral("C-ECHO successful"), QStringLiteral("The PACS accepted the DICOM verification request."));
    else
        QMessageBox::warning(this, QStringLiteral("C-ECHO failed"), error);
}

void QueryRetrieveDialog::queryStudies()
{
    saveSettings();
    m_verifyButton->setEnabled(false);
    m_queryButton->setEnabled(false);
    QApplication::setOverrideCursor(Qt::WaitCursor);

    QVector<RemoteStudy> studies;
    QString error;
    const bool ok = DicomNetworkClient::findStudies(currentNode(), currentFilter(), studies, &error);

    QApplication::restoreOverrideCursor();
    m_verifyButton->setEnabled(true);
    m_queryButton->setEnabled(true);

    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("C-FIND failed"), error);
        return;
    }

    m_queriedNode = currentNode();
    m_queriedSaved = savedNode();
    m_results->clear();
    for (const RemoteStudy &study : studies) {
        auto *item = new QTreeWidgetItem(m_results, {study.patientName, study.patientId, study.studyDescription, study.modalities,
                                                     study.instanceCount, study.studyDate, study.accessionNumber, study.studyInstanceUid});
        item->setData(0, StudyRole, study.studyInstanceUid);
        item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    }
    for (int column = 0; column < m_results->columnCount(); ++column)
        m_results->resizeColumnToContents(column);

    if (studies.isEmpty())
        QMessageBox::information(this, QStringLiteral("No matching studies"), QStringLiteral("The PACS query succeeded but returned no matching studies."));
}

// Asks the server for the next level the first time a row is opened.
void QueryRetrieveDialog::loadChildren(QTreeWidgetItem *item)
{
    if (item->childCount() > 0 || !item->data(0, InstanceRole).toString().isEmpty())
        return;
    const QString study = item->data(0, StudyRole).toString();
    const QString series = item->data(0, SeriesRole).toString();
    QString error;
    bool ok = false;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    if (series.isEmpty()) {
        QVector<RemoteSeries> found;
        ok = DicomNetworkClient::findSeries(m_queriedNode, study, found, &error);
        for (const RemoteSeries &one : found) {
            auto *child = new QTreeWidgetItem(item, {QStringLiteral("Series %1").arg(one.seriesNumber), QString(), one.description,
                                                     one.modality, one.instanceCount, one.date, QString(), one.seriesInstanceUid});
            child->setData(0, StudyRole, study);
            child->setData(0, SeriesRole, one.seriesInstanceUid);
            child->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
        }
    } else {
        QVector<RemoteInstance> found;
        ok = DicomNetworkClient::findInstances(m_queriedNode, study, series, found, &error);
        for (const RemoteInstance &one : found) {
            auto *child = new QTreeWidgetItem(item, {QStringLiteral("Image %1").arg(one.instanceNumber), QString(), QString(),
                                                     QString(), QString(), QString(), QString(), one.sopInstanceUid});
            child->setData(0, StudyRole, study);
            child->setData(0, SeriesRole, series);
            child->setData(0, InstanceRole, one.sopInstanceUid);
        }
    }
    QApplication::restoreOverrideCursor();
    if (ok && item->childCount() == 0) {
        item->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicator);
    } else if (!ok) {
        item->setExpanded(false);
        QMessageBox::warning(this, QStringLiteral("C-FIND failed"), error);
    }
}

// The selection as few requests, without fetching anything twice.
QVector<RetrieveTarget> QueryRetrieveDialog::selectedTargets() const
{
    QVector<RetrieveTarget> targets;
    QMap<QString, int> images; // series to its request
    for (const QTreeWidgetItem *item : m_results->selectedItems()) {
        bool covered = false;
        for (const QTreeWidgetItem *up = item->parent(); up; up = up->parent())
            covered = covered || up->isSelected();
        if (covered)
            continue;
        const QString study = item->data(0, StudyRole).toString();
        const QString series = item->data(0, SeriesRole).toString();
        const QString instance = item->data(0, InstanceRole).toString();
        if (instance.isEmpty()) {
            targets << RetrieveTarget(study, series);
        } else if (images.contains(series)) {
            targets[images.value(series)].instances << instance;
        } else {
            images.insert(series, int(targets.size()));
            targets << RetrieveTarget(study, series, {instance});
        }
    }
    return targets;
}

bool QueryRetrieveDialog::retrieve(const RetrieveTarget &target, QString &outputDirectory, QString *errorMessage)
{
    if (m_queriedSaved.retrieveMode == 1)
        return DicomRetrieve::getStudy(m_queriedNode, target, outputDirectory, errorMessage);
    if (m_queriedSaved.retrieveMode == 2)
        return DicomRetrieve::retrieveWado(m_queriedSaved, target, outputDirectory, errorMessage);
    if (m_listener && m_listener->isRunning()) {
        outputDirectory = m_listener->inboxDir();
        return DicomRetrieve::moveStudyToAe(m_queriedNode, target, m_listener->settings().aeTitle, errorMessage,
                                            m_listener->settings().port);
    }
    return DicomNetworkClient::moveStudy(m_queriedNode, target, m_localScpPortEdit->value(), outputDirectory, errorMessage);
}

void QueryRetrieveDialog::retrieveSelected()
{
    const QVector<RetrieveTarget> targets = selectedTargets();
    if (targets.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Nothing selected"), QStringLiteral("Select studies, series or images before retrieving."));
        return;
    }

    saveSettings();
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QString outputDirectory = QDir(root).filePath(QStringLiteral("incoming/%1").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmsszzz"))));

    for (QPushButton *button : {m_verifyButton, m_queryButton, m_retrieveButton})
        button->setEnabled(false);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    int done = 0;
    QStringList errors;
    for (const RetrieveTarget &target : targets) {
        QString error;
        if (retrieve(target, outputDirectory, &error))
            ++done;
        else if (!errors.contains(error))
            errors << error;
    }
    QApplication::restoreOverrideCursor();
    for (QPushButton *button : {m_verifyButton, m_queryButton, m_retrieveButton})
        button->setEnabled(true);

    if (done > 0)
        emit studiesRetrieved(outputDirectory);
    if (!errors.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Retrieve failed"),
                             done > 0 ? QStringLiteral("%1 of %2 items were retrieved.\n\n%3").arg(done).arg(targets.size()).arg(errors.join(QLatin1Char('\n')))
                                      : errors.join(QLatin1Char('\n')));
        return;
    }
    QMessageBox::information(this, QStringLiteral("Retrieval complete"), QStringLiteral("The selected images were retrieved and queued for indexing."));
}

void QueryRetrieveDialog::loadSettings()
{
    const DicomListener::Settings listener = m_listener ? m_listener->settings() : DicomListener::loadSettings();
    QSettings settings;
    m_hostEdit->setText(settings.value(QStringLiteral("pacs/host")).toString());
    m_portEdit->setValue(settings.value(QStringLiteral("pacs/port"), 104).toInt());
    m_localScpPortEdit->setValue(listener.port);
    m_callingAeEdit->setText(listener.aeTitle);
    m_calledAeEdit->clear();
    if (m_listener && m_listener->isRunning())
        m_localScpPortEdit->setEnabled(false);
}

void QueryRetrieveDialog::saveSettings() const
{
    QSettings settings;
    settings.setValue(QStringLiteral("pacs/host"), m_hostEdit->text().trimmed());
    settings.setValue(QStringLiteral("pacs/port"), m_portEdit->value());
    settings.setValue(QStringLiteral("pacs/localScpPort"), m_localScpPortEdit->value());
    settings.setValue(QStringLiteral("pacs/callingAe"), m_callingAeEdit->text().trimmed());
    settings.setValue(QStringLiteral("pacs/calledAe"), m_calledAeEdit->text().trimmed());
}

PacsNode QueryRetrieveDialog::savedNode() const
{
    const QString name = m_nodeCombo->currentData().toString();
    return name.isEmpty() ? PacsNode() : PacsNodes::instance().node(name);
}

DicomNode QueryRetrieveDialog::currentNode() const
{
    DicomNode node = savedNode().toDicomNode(); // brings its encryption settings
    node.host = m_hostEdit->text().trimmed();
    node.port = m_portEdit->value();
    node.callingAeTitle = m_callingAeEdit->text().trimmed();
    node.calledAeTitle = m_calledAeEdit->text().trimmed();
    return node;
}

StudyQueryFilter QueryRetrieveDialog::currentFilter() const
{
    StudyQueryFilter filter;
    filter.patientName = m_patientNameEdit->text().trimmed();
    filter.patientId = m_patientIdEdit->text().trimmed();
    filter.accessionNumber = m_accessionEdit->text().trimmed();
    filter.modality = m_modalityCombo->currentText();
    if (m_dateFilterCheck->isChecked())
        filter.studyDate = m_dateEdit->date().toString(QStringLiteral("yyyyMMdd"));
    return filter;
}
