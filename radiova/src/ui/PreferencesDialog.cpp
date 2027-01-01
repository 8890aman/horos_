#include "PreferencesDialog.h"
#include "net/DicomFailure.h"

#include "../core/DatabaseStore.h"
#include "../core/DicomNetworkClient.h"
#include "../net/WebServer.h"
#include "../net/RoutingRules.h"

#include <QCheckBox>
#include <QComboBox>
#include <QAbstractItemView>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QShowEvent>
#include <QSpinBox>
#include <QStackedWidget>
#include <QSysInfo>
#include <QTableWidget>
#include <QVBoxLayout>

namespace
{
const int kNodeRole = Qt::UserRole;

int syntaxIndexFromTag(int tag)
{
    switch (tag) {
    case 0: return 0;
    case 9: return 1;
    case 1: return 2;
    case 2: return 3;
    case 3: return 4;
    case 4: return 5;
    case 13: return 6;
    case 14: return 7;
    case 15: return 8;
    case 16: return 9;
    case 5: return 10;
    default: return 9;
    }
}

int syntaxTagFromIndex(int index)
{
    static const int tags[] = {0, 9, 1, 2, 3, 4, 13, 14, 15, 16, 5};
    if (index < 0 || index >= 11)
        return 16;
    return tags[index];
}

QTableWidgetItem *checkItem(bool on)
{
    auto *item = new QTableWidgetItem;
    item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    item->setTextAlignment(Qt::AlignCenter);
    return item;
}

bool itemChecked(const QTableWidget *table, int row, int column)
{
    const QTableWidgetItem *item = table->item(row, column);
    return item && item->checkState() == Qt::Checked;
}

QString itemText(const QTableWidget *table, int row, int column)
{
    const QTableWidgetItem *item = table->item(row, column);
    return item ? item->text().trimmed() : QString();
}

QComboBox *comboCell(const QTableWidget *table, int row, int column)
{
    return qobject_cast<QComboBox *>(table->cellWidget(row, column));
}
}

namespace
{
// A setting Radiova cannot honour is shown greyed out with the reason.
void unavailable(QWidget *widget, const QString &why)
{
    widget->setEnabled(false);
    widget->setToolTip(why);
}
}

PreferencesDialog::PreferencesDialog(DicomListener *listener, DatabaseStore *database, QWidget *parent)
    : QDialog(parent)
    , m_listener(listener)
    , m_database(database)
{
    setWindowTitle(QStringLiteral("Radiova Preferences"));
    QRect available(0, 0, 1280, 800);
    if (QScreen *current = screen() ? screen() : QGuiApplication::primaryScreen())
        available = current->availableGeometry();
    const int width = qBound(900, available.width() - 80, 1040);
    const int height = qBound(540, available.height() - 72, 680);
    resize(width, height);
    setMinimumSize(780, 480);
    setMaximumSize(available.width() - 16, available.height() - 16);
    buildUi();
    loadFromSettings();
}

void PreferencesDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    QScreen *current = screen() ? screen() : QGuiApplication::primaryScreen();
    if (!current)
        return;
    const QRect available = current->availableGeometry().adjusted(8, 8, -8, -8);
    QRect next = geometry();
    next.setWidth(qMin(next.width(), available.width()));
    next.setHeight(qMin(next.height(), available.height()));
    next.moveCenter(available.center());
    if (next.top() < available.top())
        next.moveTop(available.top());
    if (next.left() < available.left())
        next.moveLeft(available.left());
    setGeometry(next);
}

void PreferencesDialog::showPane(const QString &name)
{
    if (!m_panes)
        return;
    for (int i = 0; i < m_panes->count(); ++i) {
        if (m_panes->item(i)->text() == name) {
            m_panes->setCurrentRow(i);
            return;
        }
    }
}

QWidget *PreferencesDialog::makePage(const QString &title, QWidget *body)
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 8, 12, 8);
    layout->setSpacing(6);
    auto *heading = new QLabel(title, page);
    heading->setObjectName(QStringLiteral("prefHeading"));
    layout->addWidget(heading);
    auto *scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    body->setParent(scroll);
    scroll->setWidget(body);
    layout->addWidget(scroll, 1);
    return page;
}

QWidget *PreferencesDialog::buildListenerPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    m_listenerActivate = new QCheckBox(QStringLiteral("Activate DICOM listener when Radiova is running"), page);
    m_listenerActivate->setChecked(true);
    layout->addWidget(m_listenerActivate);

    auto *idBox = new QGroupBox(page);
    auto *form = new QFormLayout(idBox);
    m_listenerAe = new QLineEdit(idBox);
    m_listenerUseHostAe = new QCheckBox(QStringLiteral("Use Host Name for AETitle"), idBox);
    auto *aeRow = new QHBoxLayout;
    aeRow->addWidget(m_listenerAe, 1);
    aeRow->addWidget(m_listenerUseHostAe);
    form->addRow(QStringLiteral("AETitle:"), aeRow);
    m_listenerPort = new QSpinBox(idBox);
    m_listenerPort->setRange(1, 131072);
    auto *portRow = new QHBoxLayout;
    portRow->addWidget(m_listenerPort);
    portRow->addWidget(new QLabel(QStringLiteral("(between 1 and 131072)"), idBox));
    portRow->addStretch(1);
    form->addRow(QStringLiteral("Port Number:"), portRow);
    m_listenerAddresses = new QLineEdit(idBox);
    m_listenerAddresses->setReadOnly(true);
    m_listenerAddresses->setToolTip(QStringLiteral("This computer's addresses, for entering on other machines."));
    form->addRow(QStringLiteral("Address(es):"), m_listenerAddresses);
    m_listenerHostName = new QLineEdit(idBox);
    m_listenerHostName->setReadOnly(true);
    m_listenerHostName->setToolTip(QStringLiteral("This computer's name."));
    form->addRow(QStringLiteral("Host Name:"), m_listenerHostName);
    m_listenerSyntax = new QComboBox(idBox);
    m_listenerSyntax->addItems({
        QStringLiteral("Explicit Little Endian"),
        QStringLiteral("JPEG 2000 Lossless & Lossy"),
        QStringLiteral("JPEG LS Lossless & Lossy"),
        QStringLiteral("JPEG Lossless"),
        QStringLiteral("JPEG Baseline"),
        QStringLiteral("JPEG Extended"),
        QStringLiteral("RLE"),
        QStringLiteral("Implicit Little Endian - Only"),
        QStringLiteral("JPEG 2000 Lossless - Only"),
        QStringLiteral("JPEG LS Lossless - Only")
    });
    form->addRow(QStringLiteral("Preferred Syntax:"), m_listenerSyntax);
    m_listenerTimeout = new QSpinBox(idBox);
    m_listenerTimeout->setRange(1, 3600);
    m_listenerTimeout->setSuffix(QStringLiteral(" seconds"));
    form->addRow(QStringLiteral("Time-out for DICOM communications:"), m_listenerTimeout);
    m_listenerConnectTimeout = new QSpinBox(idBox);
    m_listenerConnectTimeout->setRange(1, 600);
    m_listenerConnectTimeout->setSuffix(QStringLiteral(" seconds"));
    form->addRow(QStringLiteral("Connection time-out:"), m_listenerConnectTimeout);
    m_listenerAnyAe = new QCheckBox(QStringLiteral("Accept any called AE title"), idBox);
    form->addRow(QString(), m_listenerAnyAe);
    m_listenerStoreSrcAe = new QCheckBox(QStringLiteral("Store Source AETitle in SourceApplicationEntityTitle (0002,0016)"), idBox);
    unavailable(m_listenerStoreSrcAe, QStringLiteral("Radiova always records the sender in received files."));
    form->addRow(QString(), m_listenerStoreSrcAe);
    m_listenerStoreDstAe = new QCheckBox(QStringLiteral("Store Destination AETitle in PrivateInformationCreatorUID (0002,0100)"), idBox);
    unavailable(m_listenerStoreDstAe, QStringLiteral("The destination AE title is not written into files."));
    form->addRow(QString(), m_listenerStoreDstAe);
    layout->addWidget(idBox);

    auto *incoming = new QGroupBox(QStringLiteral("Incoming files"), page);
    auto *incomingLayout = new QVBoxLayout(incoming);
    incomingLayout->addWidget(new QLabel(QStringLiteral("If Radiova is not able to open a file received by the DICOM listener:"), incoming));
    m_listenerUnreadable = new QComboBox(incoming);
    unavailable(m_listenerUnreadable, QStringLiteral("Radiova keeps received files it cannot read in the inbox folder."));
    m_listenerUnreadable->addItems({QStringLiteral("Delete it"), QStringLiteral("Move it to the NOT READABLE folder")});
    incomingLayout->addWidget(m_listenerUnreadable);
    auto *intervalRow = new QHBoxLayout;
    intervalRow->addWidget(new QLabel(QStringLiteral("Check for new files every:"), incoming));
    m_listenerIncomingInterval = new QSpinBox(incoming);
    unavailable(m_listenerIncomingInterval, QStringLiteral("Radiova imports received files as soon as they arrive."));
    m_listenerIncomingInterval->setRange(1, 86400);
    m_listenerIncomingInterval->setSuffix(QStringLiteral(" seconds"));
    intervalRow->addWidget(m_listenerIncomingInterval);
    intervalRow->addStretch(1);
    incomingLayout->addLayout(intervalRow);
    m_listenerIncomingMode = new QComboBox(incoming);
    m_listenerIncomingMode->addItems({
        QStringLiteral("Don't modify"),
        QStringLiteral("Decompress compressed images"),
        QStringLiteral("Compress non-compressed images with JPEG")
    });
    incomingLayout->addWidget(new QLabel(QStringLiteral("Incoming files:"), incoming));
    incomingLayout->addWidget(m_listenerIncomingMode);
    m_listenerReplaceExisting = new QCheckBox(QStringLiteral("Replace existing files with the newly received files"), incoming);
    incomingLayout->addWidget(m_listenerReplaceExisting);
    m_listenerInbox = new QLineEdit(incoming);
    incomingLayout->addWidget(new QLabel(QStringLiteral("Inbox folder"), incoming));
    incomingLayout->addWidget(m_listenerInbox);
    layout->addWidget(incoming);

    auto *tlsRow = new QHBoxLayout;
    m_listenerTls = new QCheckBox(QStringLiteral("Activate DICOM TLS Listener"), page);
    tlsRow->addWidget(m_listenerTls);
    tlsRow->addWidget(new QLabel(QStringLiteral("AETitle:"), page));
    m_tlsAe = new QLineEdit(page);
    tlsRow->addWidget(m_tlsAe);
    tlsRow->addWidget(new QLabel(QStringLiteral("Port:"), page));
    m_tlsPort = new QSpinBox(page);
    m_tlsPort->setRange(1, 131072);
    tlsRow->addWidget(m_tlsPort);
    auto *tlsButton = new QPushButton(QStringLiteral("TLS Settings"), page);
    tlsRow->addWidget(tlsButton);
    tlsRow->addStretch(1);
    layout->addLayout(tlsRow);
    connect(tlsButton, &QPushButton::clicked, this, [this]() {
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("TLS Settings"));
        auto *tlsLayout = new QVBoxLayout(&dialog);
        tlsLayout->addWidget(new QCheckBox(QStringLiteral("Activate DICOM TLS Listener"), &dialog));
        qobject_cast<QCheckBox *>(tlsLayout->itemAt(0)->widget())->setChecked(m_listenerTls->isChecked());
        const auto fileRow = [&dialog](QWidget *parent, const QString &current) {
            auto *row = new QHBoxLayout;
            auto *edit = new QLineEdit(current, parent);
            auto *choose = new QPushButton(QStringLiteral("Choose"), parent);
            row->addWidget(edit, 1);
            row->addWidget(choose);
            QObject::connect(choose, &QPushButton::clicked, &dialog, [&dialog, edit]() {
                const QString path = QFileDialog::getOpenFileName(&dialog, QStringLiteral("Choose a PEM file"));
                if (!path.isEmpty())
                    edit->setText(path);
            });
            return qMakePair(row, edit);
        };
        auto *id = new QGroupBox(QStringLiteral("Identification"), &dialog);
        auto *idForm = new QFormLayout(id);
        const auto cert = fileRow(id, m_listenerTlsOptions.value(QStringLiteral("listener/tlsCertificate")).toString());
        cert.second->setPlaceholderText(QStringLiteral("PEM file with certificate and private key"));
        idForm->addRow(QStringLiteral("Certificate:"), cert.first);
        idForm->addRow(QStringLiteral("Port Number:"), new QLabel(QString::number(m_tlsPort->value()), id));
        idForm->addRow(QStringLiteral("AETitle:"), new QLabel(m_tlsAe->text(), id));
        tlsLayout->addWidget(id);
        auto *ciphers = new QGroupBox(QStringLiteral("Cipher Suites (none ticked: the recommended set)"), &dialog);
        auto *cipherLayout = new QVBoxLayout(ciphers);
        const QStringList names = {
            QStringLiteral("TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384"),
            QStringLiteral("TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"),
            QStringLiteral("TLS_RSA_WITH_AES_256_CBC_SHA"),
            QStringLiteral("TLS_RSA_WITH_AES_128_CBC_SHA")
        };
        auto *cipherTable = new QTableWidget(names.size(), 2, ciphers);
        cipherTable->setHorizontalHeaderLabels({QString(), QStringLiteral("Cipher")});
        cipherTable->horizontalHeader()->setStretchLastSection(true);
        cipherTable->setColumnWidth(0, 30);
        const QStringList chosen = m_listenerTlsOptions.value(QStringLiteral("listener/tlsCiphers")).toString()
                                       .split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (int i = 0; i < names.size(); ++i) {
            cipherTable->setItem(i, 0, checkItem(chosen.contains(names[i])));
            cipherTable->setItem(i, 1, new QTableWidgetItem(names[i]));
        }
        cipherLayout->addWidget(cipherTable);
        auto *dh = new QCheckBox(QStringLiteral("DH Parameter file"), ciphers);
        dh->setChecked(m_listenerTlsOptions.value(QStringLiteral("listener/tlsUseDh")).toBool());
        cipherLayout->addWidget(dh);
        const auto dhFile = fileRow(ciphers, m_listenerTlsOptions.value(QStringLiteral("listener/tlsDhFile")).toString());
        cipherLayout->addLayout(dhFile.first);
        tlsLayout->addWidget(ciphers);
        auto *peer = new QGroupBox(QStringLiteral("Peer Authentication"), &dialog);
        auto *peerForm = new QFormLayout(peer);
        auto *peerCombo = new QComboBox(peer);
        peerCombo->addItem(QStringLiteral("Require"), 2);
        peerCombo->addItem(QStringLiteral("Verify"), 1);
        peerCombo->addItem(QStringLiteral("Ignore"), 0);
        peerCombo->setCurrentIndex(peerCombo->findData(m_listenerTlsOptions.value(QStringLiteral("listener/tlsVerify"), 0).toInt()));
        peerForm->addRow(QStringLiteral("Peer Certificate:"), peerCombo);
        const auto trusted = fileRow(peer, m_listenerTlsOptions.value(QStringLiteral("listener/tlsTrusted")).toString());
        peerForm->addRow(QStringLiteral("Trusted certificates:"), trusted.first);
        tlsLayout->addWidget(peer);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        tlsLayout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted)
            return;
        m_listenerTls->setChecked(qobject_cast<QCheckBox *>(tlsLayout->itemAt(0)->widget())->isChecked());
        QStringList ticked;
        for (int i = 0; i < names.size(); ++i) {
            if (cipherTable->item(i, 0)->checkState() == Qt::Checked)
                ticked << names[i];
        }
        m_listenerTlsOptions = {
            {QStringLiteral("listener/tlsCertificate"), cert.second->text().trimmed()},
            {QStringLiteral("listener/tlsCiphers"), ticked.join(QLatin1Char(' '))},
            {QStringLiteral("listener/tlsUseDh"), dh->isChecked()},
            {QStringLiteral("listener/tlsDhFile"), dhFile.second->text().trimmed()},
            {QStringLiteral("listener/tlsVerify"), peerCombo->currentData()},
            {QStringLiteral("listener/tlsTrusted"), trusted.second->text().trimmed()}};
    });

    auto *other = new QGroupBox(QStringLiteral("Other options"), page);
    auto *otherLayout = new QVBoxLayout(other);
    auto *box489 = new QCheckBox(QStringLiteral("Incoming and shared files are always linked to the default database"), other);
    box489->setChecked(true);
    unavailable(box489, QStringLiteral("Radiova has one database."));
    otherLayout->addWidget(box489);
    m_listenerLogs = new QCheckBox(QStringLiteral("Generate logs for DICOM Network events"), other);
    otherLayout->addWidget(m_listenerLogs);
    auto *keepRow = new QHBoxLayout;
    keepRow->addWidget(new QLabel(QStringLiteral("Keep logs for:"), other));
    m_listenerLogKeep = new QComboBox(other);
    unavailable(m_listenerLogKeep, QStringLiteral("The log is kept while Radiova is running."));
    m_listenerLogKeep->addItems({QStringLiteral("1 day"), QStringLiteral("1 week"), QStringLiteral("1 month"),
                                 QStringLiteral("3 months"), QStringLiteral("6 months"), QStringLiteral("1 year"),
                                 QStringLiteral("2 years"), QStringLiteral("4 years")});
    keepRow->addWidget(m_listenerLogKeep);
    keepRow->addStretch(1);
    otherLayout->addLayout(keepRow);
    m_listenerBonjour = new QCheckBox(QStringLiteral("Publish my DICOM node over the network through the Bonjour protocol"), other);
    unavailable(m_listenerBonjour, QStringLiteral("Radiova does not use Bonjour."));
    otherLayout->addWidget(m_listenerBonjour);
    auto *box259 = new QCheckBox(QStringLiteral("Server mode (don't display error messages, hide Database window at startup)"), other);
    unavailable(box259, QStringLiteral("Server mode is not supported."));
    otherLayout->addWidget(box259);
    auto *box2 = new QCheckBox(QStringLiteral("Activate the URL support and HTTP XML-RPC Server"), other);
    unavailable(box2, QStringLiteral("XML-RPC is not supported."));
    otherLayout->addWidget(box2);
    m_listenerCGet = new QCheckBox(QStringLiteral("Activate C-GET SCP support"), other);
    otherLayout->addWidget(m_listenerCGet);
    m_listenerCFind = new QCheckBox(QStringLiteral("Activate C-FIND and C-MOVE SCP support"), other);
    otherLayout->addWidget(m_listenerCFind);
    m_listenerShare = new QCheckBox(QStringLiteral("Activate Radiova database sharing"), other);
    unavailable(m_listenerShare, QStringLiteral("Database sharing is not available. Use the C-FIND and C-MOVE options."));
    otherLayout->addWidget(m_listenerShare);
    m_listenerSearchPod = new QCheckBox(QStringLiteral("Also search on PACS-On-Demand servers"), other);
    unavailable(m_listenerSearchPod, QStringLiteral("PACS-On-Demand servers are not supported."));
    otherLayout->addWidget(m_listenerSearchPod);
    layout->addWidget(other);
    layout->addStretch(1);
    return page;
}

void PreferencesDialog::setNodeRow(int row, const PacsNode &node)
{
    m_nodesTable->setItem(row, 0, checkItem(node.activated));
    m_nodesTable->setItem(row, 1, new QTableWidgetItem(node.host));
    m_nodesTable->setItem(row, 2, new QTableWidgetItem(node.aeTitle));
    m_nodesTable->setItem(row, 3, new QTableWidgetItem(QString::number(node.port)));
    m_nodesTable->setItem(row, 4, checkItem(node.qr));
    auto *retrieve = new QComboBox(m_nodesTable);
    retrieve->addItems(PacsNodes::retrieveModeNames());
    retrieve->setCurrentIndex(qBound(0, node.retrieveMode, 2));
    m_nodesTable->setCellWidget(row, 5, retrieve);
    connect(retrieve, qOverload<int>(&QComboBox::activated), this, [this, retrieve](int index) {
        if (index == 2)
            editWadoSettings(nodeRowForWidget(retrieve));
    });
    m_nodesTable->setItem(row, 6, checkItem(node.send));
    auto *tls = new QComboBox(m_nodesTable);
    tls->addItems({QStringLiteral("No"), QStringLiteral("Yes")});
    tls->setCurrentIndex(node.tlsEnabled ? 1 : 0);
    m_nodesTable->setCellWidget(row, 7, tls);
    connect(tls, qOverload<int>(&QComboBox::activated), this, [this, tls](int index) {
        if (index == 1)
            editTlsSettings(nodeRowForWidget(tls));
    });
    m_nodesTable->setItem(row, 8, new QTableWidgetItem(node.name));
    auto *syntax = new QComboBox(m_nodesTable);
    syntax->addItems(PacsNodes::transferSyntaxNames());
    syntax->setCurrentIndex(syntaxIndexFromTag(node.transferSyntax));
    m_nodesTable->setCellWidget(row, 9, syntax);
    auto *store = m_nodesTable->item(row, 8);
    store->setData(kNodeRole, QVariant::fromValue(QByteArray()));
    m_nodesTable->item(row, 1)->setData(kNodeRole, QStringList{
        QString::number(node.wadoPort), node.wadoPath, node.wadoHttps ? QStringLiteral("1") : QStringLiteral("0"),
        node.wadoUsername, node.wadoPassword, QString::number(node.wadoTransferSyntax),
        node.tlsAuthenticated ? QStringLiteral("1") : QStringLiteral("0"), node.tlsCertificate,
        QString::number(node.tlsPeerVerification), node.tlsCiphers,
        node.tlsUseDh ? QStringLiteral("1") : QStringLiteral("0"), node.tlsDhFile, node.tlsTrustedFile
    });
}

PacsNode PreferencesDialog::nodeFromRow(int row) const
{
    PacsNode node;
    node.activated = itemChecked(m_nodesTable, row, 0);
    node.host = itemText(m_nodesTable, row, 1);
    node.aeTitle = itemText(m_nodesTable, row, 2);
    node.port = itemText(m_nodesTable, row, 3).toInt();
    if (node.port <= 0)
        node.port = 104;
    node.qr = itemChecked(m_nodesTable, row, 4);
    if (auto *retrieve = comboCell(m_nodesTable, row, 5))
        node.retrieveMode = retrieve->currentIndex();
    node.send = itemChecked(m_nodesTable, row, 6);
    if (auto *tls = comboCell(m_nodesTable, row, 7))
        node.tlsEnabled = tls->currentIndex() == 1;
    node.name = itemText(m_nodesTable, row, 8);
    if (node.name.isEmpty())
        node.name = node.aeTitle.isEmpty() ? node.host : node.aeTitle;
    if (auto *syntax = comboCell(m_nodesTable, row, 9))
        node.transferSyntax = syntaxTagFromIndex(syntax->currentIndex());
    const QStringList extra = m_nodesTable->item(row, 1) ? m_nodesTable->item(row, 1)->data(kNodeRole).toStringList() : QStringList();
    if (extra.size() >= 13) {
        node.tlsTrustedFile = extra[12];
        node.wadoPort = extra[0].toInt();
        node.wadoPath = extra[1];
        node.wadoHttps = extra[2] == QLatin1String("1");
        node.wadoUsername = extra[3];
        node.wadoPassword = extra[4];
        node.wadoTransferSyntax = extra[5].toInt();
        node.tlsAuthenticated = extra[6] == QLatin1String("1");
        node.tlsCertificate = extra[7];
        node.tlsPeerVerification = extra[8].toInt();
        node.tlsCiphers = extra[9];
        node.tlsUseDh = extra[10] == QLatin1String("1");
        node.tlsDhFile = extra[11];
    }
    return node;
}

void PreferencesDialog::fillNodesTable()
{
    m_nodesTable->setRowCount(0);
    for (const PacsNode &node : PacsNodes::instance().nodes()) {
        const int row = m_nodesTable->rowCount();
        m_nodesTable->insertRow(row);
        setNodeRow(row, node);
    }
}

int PreferencesDialog::nodeRowForWidget(QWidget *widget) const
{
    if (!widget || !m_nodesTable)
        return -1;
    for (int row = 0; row < m_nodesTable->rowCount(); ++row) {
        if (m_nodesTable->cellWidget(row, 5) == widget || m_nodesTable->cellWidget(row, 7) == widget)
            return row;
    }
    return -1;
}

bool PreferencesDialog::applyNodesFromTable()
{
    QVector<PacsNode> nodes;
    for (int row = 0; row < m_nodesTable->rowCount(); ++row) {
        PacsNode node = nodeFromRow(row);
        if (node.host.isEmpty() && node.aeTitle.isEmpty() && itemText(m_nodesTable, row, 8).isEmpty())
            continue;
        const QString invalid = PacsNodes::validate(node);
        if (!invalid.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("DICOM Nodes"),
                                 QStringLiteral("Row %1: %2").arg(row + 1).arg(invalid));
            return false;
        }
        nodes.append(node);
    }
    PacsNodes::instance().replaceNodes(nodes);

    PacsLocationSettings location = PacsNodes::instance().locationSettings();
    location.searchBonjour = m_searchBonjour->isChecked();
    location.imageLevelRetrieve = m_imageLevelRetrieve->isChecked();
    location.restartAutoQuery = m_restartAutoQuery->isChecked();
    location.cfindComments = m_cfindComments->isChecked();
    location.syncNodes = m_syncNodes->isChecked();
    location.syncUrl = m_syncUrl->text().trimmed();
    location.stringEncoding = m_stringEncoding->currentIndex();
    location.syncDatabases = m_syncDatabases->isChecked();
    location.syncDatabasesUrl = m_syncDatabasesUrl->text().trimmed();
    location.noBonjourDatabases = m_noBonjourDatabases->isChecked();
    location.databases.clear();
    for (int row = 0; row < m_dbServersTable->rowCount(); ++row) {
        RadiovaDbServer server;
        server.address = itemText(m_dbServersTable, row, 0);
        server.description = itemText(m_dbServersTable, row, 1);
        if (!server.address.isEmpty())
            location.databases.append(server);
    }
    location.localPaths.clear();
    for (int row = 0; row < m_localPathsTable->rowCount(); ++row) {
        LocalDatabasePath path;
        path.path = itemText(m_localPathsTable, row, 0);
        path.description = itemText(m_localPathsTable, row, 1);
        if (!path.path.isEmpty())
            location.localPaths.append(path);
    }
    PacsNodes::instance().setLocationSettings(location);
    return true;
}

void PreferencesDialog::editWadoSettings(int row)
{
    if (row < 0 || row >= m_nodesTable->rowCount())
        return;
    PacsNode node = nodeFromRow(row);
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("WADO Settings"));
    auto *form = new QFormLayout(&dialog);
    auto *path = new QLineEdit(node.wadoPath, &dialog);
    auto *port = new QSpinBox(&dialog);
    port->setRange(1, 131072);
    port->setValue(node.wadoPort);
    auto *https = new QCheckBox(QStringLiteral("HTTPS"), &dialog);
    https->setChecked(node.wadoHttps);
    auto *user = new QLineEdit(node.wadoUsername, &dialog);
    auto *pass = new QLineEdit(node.wadoPassword, &dialog);
    pass->setEchoMode(QLineEdit::Password);
    auto *syntax = new QComboBox(&dialog);
    syntax->addItem(QStringLiteral("Original Syntax"), -1);
    const QStringList syntaxNames = PacsNodes::transferSyntaxNames();
    const int syntaxTags[] = {0, 9, 1, 2, 3, 4, 13, 14, 15, 16, 5};
    for (int i = 0; i < syntaxNames.size(); ++i)
        syntax->addItem(syntaxNames.at(i), syntaxTags[i]);
    const int syntaxIndex = syntax->findData(node.wadoTransferSyntax);
    syntax->setCurrentIndex(syntaxIndex >= 0 ? syntaxIndex : 0);
    form->addRow(QStringLiteral("WADO Path:"), path);
    form->addRow(QStringLiteral("WADO Port:"), port);
    form->addRow(QStringLiteral("Encryption:"), https);
    form->addRow(QStringLiteral("HTTP Username:"), user);
    form->addRow(QStringLiteral("HTTP Password:"), pass);
    form->addRow(QStringLiteral("Retrieve Syntax:"), syntax);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    node.wadoPath = path->text().trimmed();
    node.wadoPort = port->value();
    node.wadoHttps = https->isChecked();
    node.wadoUsername = user->text();
    node.wadoPassword = pass->text();
    node.wadoTransferSyntax = syntax->currentData().toInt();
    setNodeRow(row, node);
}

void PreferencesDialog::editTlsSettings(int row)
{
    if (row < 0 || row >= m_nodesTable->rowCount())
        return;
    PacsNode node = nodeFromRow(row);
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("TLS Settings"));
    dialog.resize(430, 520);
    auto *layout = new QVBoxLayout(&dialog);
    auto *enable = new QCheckBox(QStringLiteral("Enable TLS communications"), &dialog);
    enable->setChecked(true);
    layout->addWidget(enable);
    auto *type = new QGroupBox(QStringLiteral("Type of communications"), &dialog);
    auto *typeLayout = new QVBoxLayout(type);
    auto *anon = new QRadioButton(QStringLiteral("Anonymous"), type);
    auto *auth = new QRadioButton(QStringLiteral("Authenticated, with the following certificate:"), type);
    (node.tlsAuthenticated ? auth : anon)->setChecked(true);
    typeLayout->addWidget(anon);
    typeLayout->addWidget(auth);
    auto *cert = new QLineEdit(node.tlsCertificate, type);
    cert->setPlaceholderText(QStringLiteral("PEM file with certificate and private key"));
    auto *choose = new QPushButton(QStringLiteral("Choose"), type);
    auto *certRow = new QHBoxLayout;
    certRow->addWidget(cert, 1);
    certRow->addWidget(choose);
    typeLayout->addLayout(certRow);
    connect(choose, &QPushButton::clicked, &dialog, [&dialog, cert]() {
        const QString path = QFileDialog::getOpenFileName(&dialog, QStringLiteral("Certificate"));
        if (!path.isEmpty())
            cert->setText(path);
    });
    layout->addWidget(type);
    auto *ciphers = new QGroupBox(QStringLiteral("Cipher Suites"), &dialog);
    auto *cipherLayout = new QVBoxLayout(ciphers);
    auto *cipherEdit = new QLineEdit(node.tlsCiphers, ciphers);
    cipherEdit->setPlaceholderText(QStringLiteral("TLS_RSA_WITH_AES_128_CBC_SHA"));
    cipherLayout->addWidget(cipherEdit);
    auto *dh = new QCheckBox(QStringLiteral("DH Parameter file"), ciphers);
    dh->setChecked(node.tlsUseDh);
    auto *dhFile = new QLineEdit(node.tlsDhFile, ciphers);
    cipherLayout->addWidget(dh);
    cipherLayout->addWidget(dhFile);
    layout->addWidget(ciphers);
    auto *peer = new QGroupBox(QStringLiteral("Peer Authentication"), &dialog);
    auto *peerForm = new QFormLayout(peer);
    auto *peerCombo = new QComboBox(peer);
    peerCombo->addItem(QStringLiteral("Verify"), 1);
    peerCombo->addItem(QStringLiteral("Ignore"), 2);
    peerCombo->setCurrentIndex(node.tlsPeerVerification == 1 ? 0 : 1);
    peerForm->addRow(QStringLiteral("Peer Certificate:"), peerCombo);
    auto *trusted = new QLineEdit(node.tlsTrustedFile, peer);
    trusted->setPlaceholderText(QStringLiteral("PEM file, needed to verify"));
    auto *chooseTrusted = new QPushButton(QStringLiteral("Choose"), peer);
    auto *trustedRow = new QHBoxLayout;
    trustedRow->addWidget(trusted, 1);
    trustedRow->addWidget(chooseTrusted);
    peerForm->addRow(QStringLiteral("Trusted certificates:"), trustedRow);
    connect(chooseTrusted, &QPushButton::clicked, &dialog, [&dialog, trusted]() {
        const QString path = QFileDialog::getOpenFileName(&dialog, QStringLiteral("Trusted certificates"));
        if (!path.isEmpty())
            trusted->setText(path);
    });
    layout->addWidget(peer);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    node.tlsEnabled = enable->isChecked();
    node.tlsAuthenticated = auth->isChecked();
    node.tlsCertificate = cert->text().trimmed();
    node.tlsCiphers = cipherEdit->text().trimmed();
    node.tlsUseDh = dh->isChecked();
    node.tlsDhFile = dhFile->text().trimmed();
    node.tlsTrustedFile = trusted->text().trimmed();
    node.tlsPeerVerification = peerCombo->currentData().toInt();
    setNodeRow(row, node);
}

void PreferencesDialog::verifySelectedNode()
{
    const int row = m_nodesTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, QStringLiteral("Verify"), QStringLiteral("Select a DICOM node first."));
        return;
    }
    const PacsNode node = nodeFromRow(row);
    const QString invalid = PacsNodes::validate(node);
    if (!invalid.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Verify"), invalid);
        return;
    }
    QString error;
    const QString calling = m_listener ? m_listener->settings().aeTitle : QStringLiteral("RADIOVA");
    if (DicomNetworkClient::echo(node.toDicomNode(calling), &error))
        QMessageBox::information(this, QStringLiteral("Verify"), QStringLiteral("C-ECHO succeeded for %1.").arg(node.name));
    else
        QMessageBox::warning(this, QStringLiteral("Verify"), error);
}

QWidget *PreferencesDialog::buildLocationsPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);

    auto *nodesBox = new QGroupBox(QStringLiteral("DICOM Nodes for DICOM Query/Retrieve and DICOM Send"), page);
    auto *nodesLayout = new QVBoxLayout(nodesBox);
    nodesLayout->setContentsMargins(8, 8, 8, 8);
    nodesLayout->setSpacing(4);
    nodesLayout->addWidget(new QLabel(QStringLiteral("Press Delete key to remove a node"), nodesBox));
    m_nodesTable = new QTableWidget(0, 10, nodesBox);
    m_nodesTable->setHorizontalHeaderLabels({
        QStringLiteral("☉"), QStringLiteral("Address"), QStringLiteral("AETitle"), QStringLiteral("Port"),
        QStringLiteral("Q&R"), QStringLiteral("Retrieve"), QStringLiteral("Send"), QStringLiteral("TLS"),
        QStringLiteral("Name"), QStringLiteral("Send Transfer Syntax")
    });
    m_nodesTable->horizontalHeader()->setStretchLastSection(false);
    m_nodesTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_nodesTable->horizontalHeader()->setSectionResizeMode(8, QHeaderView::Stretch);
    m_nodesTable->horizontalHeader()->setSectionResizeMode(9, QHeaderView::Interactive);
    m_nodesTable->setColumnWidth(9, 248);
    m_nodesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_nodesTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_nodesTable->verticalHeader()->hide();
    m_nodesTable->verticalHeader()->setDefaultSectionSize(22);
    m_nodesTable->setMinimumHeight(148);
    m_nodesTable->setMaximumHeight(220);
    nodesLayout->addWidget(m_nodesTable);

    auto *nodeButtons = new QHBoxLayout;
    auto *allButton = new QPushButton(QStringLiteral("All"), nodesBox);
    auto *noneButton = new QPushButton(QStringLiteral("None"), nodesBox);
    auto *saveButton = new QPushButton(QStringLiteral("Save..."), nodesBox);
    auto *loadButton = new QPushButton(QStringLiteral("Load..."), nodesBox);
    auto *verifyButton = new QPushButton(QStringLiteral("Verify"), nodesBox);
    auto *addButton = new QPushButton(QStringLiteral("Add new node"), nodesBox);
    nodeButtons->addWidget(allButton);
    nodeButtons->addWidget(noneButton);
    nodeButtons->addStretch(1);
    nodeButtons->addWidget(saveButton);
    nodeButtons->addWidget(loadButton);
    nodeButtons->addWidget(verifyButton);
    nodeButtons->addWidget(addButton);
    nodesLayout->addLayout(nodeButtons);

    connect(addButton, &QPushButton::clicked, this, [this]() {
        PacsNode node;
        node.name = QStringLiteral("New node");
        node.port = 104;
        node.retrieveMode = 0;
        node.transferSyntax = 16;
        node.wadoTransferSyntax = -1;
        const int row = m_nodesTable->rowCount();
        m_nodesTable->insertRow(row);
        setNodeRow(row, node);
        m_nodesTable->setCurrentCell(row, 1);
    });
    connect(allButton, &QPushButton::clicked, this, [this]() {
        for (int row = 0; row < m_nodesTable->rowCount(); ++row)
            m_nodesTable->item(row, 0)->setCheckState(Qt::Checked);
    });
    connect(noneButton, &QPushButton::clicked, this, [this]() {
        for (int row = 0; row < m_nodesTable->rowCount(); ++row)
            m_nodesTable->item(row, 0)->setCheckState(Qt::Unchecked);
    });
    connect(verifyButton, &QPushButton::clicked, this, &PreferencesDialog::verifySelectedNode);
    connect(saveButton, &QPushButton::clicked, this, [this]() {
        if (!applyNodesFromTable())
            return;
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save DICOM Nodes"), QString(), QStringLiteral("JSON (*.json)"));
        if (path.isEmpty())
            return;
        QJsonArray array;
        for (const PacsNode &n : PacsNodes::instance().nodes()) {
            QJsonObject object;
            object.insert(QStringLiteral("Address"), n.host);
            object.insert(QStringLiteral("AETitle"), n.aeTitle);
            object.insert(QStringLiteral("Port"), n.port);
            object.insert(QStringLiteral("Description"), n.name);
            object.insert(QStringLiteral("Activated"), n.activated);
            object.insert(QStringLiteral("QR"), n.qr);
            object.insert(QStringLiteral("Send"), n.send);
            object.insert(QStringLiteral("RetrieveMode"), n.retrieveMode);
            object.insert(QStringLiteral("TLS"), n.tlsEnabled);
            object.insert(QStringLiteral("TransferSyntax"), n.transferSyntax);
            object.insert(QStringLiteral("WadoPort"), n.wadoPort);
            object.insert(QStringLiteral("WadoPath"), n.wadoPath);
            object.insert(QStringLiteral("WadoHttps"), n.wadoHttps);
            object.insert(QStringLiteral("WadoTransferSyntax"), n.wadoTransferSyntax);
            array.append(object);
        }
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
            return;
        file.write(QJsonDocument(array).toJson(QJsonDocument::Indented));
    });
    connect(loadButton, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Load DICOM Nodes"), QString(), QStringLiteral("JSON (*.json);;All files (*)"));
        if (path.isEmpty())
            return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            return;
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        if (!document.isArray()) {
            QMessageBox::warning(this, QStringLiteral("Load DICOM Nodes"), QStringLiteral("The file is not a JSON list of DICOM nodes."));
            return;
        }
        QVector<PacsNode> nodes;
        for (const QJsonValue &value : document.array()) {
            const QJsonObject object = value.toObject();
            PacsNode node;
            node.host = object.value(QStringLiteral("Address")).toString(object.value(QStringLiteral("host")).toString());
            node.aeTitle = object.value(QStringLiteral("AETitle")).toString(object.value(QStringLiteral("aeTitle")).toString());
            node.name = object.value(QStringLiteral("Description")).toString(object.value(QStringLiteral("name")).toString());
            node.port = object.value(QStringLiteral("Port")).toInt(object.value(QStringLiteral("port")).toInt(104));
            node.activated = object.value(QStringLiteral("Activated")).toBool(true);
            node.qr = object.value(QStringLiteral("QR")).toBool(true);
            node.send = object.value(QStringLiteral("Send")).toBool(true);
            node.retrieveMode = object.value(QStringLiteral("RetrieveMode")).toInt(0);
            node.tlsEnabled = object.value(QStringLiteral("TLS")).toBool(false);
            node.transferSyntax = object.value(QStringLiteral("TransferSyntax")).toInt(16);
            node.wadoPort = object.value(QStringLiteral("WadoPort")).toInt(8080);
            node.wadoPath = object.value(QStringLiteral("WadoPath")).toString(QStringLiteral("wado"));
            node.wadoHttps = object.value(QStringLiteral("WadoHttps")).toBool(true);
            node.wadoTransferSyntax = object.value(QStringLiteral("WadoTransferSyntax")).toInt(-1);
            if (!node.host.trimmed().isEmpty())
                nodes.append(node);
        }
        PacsNodes::instance().replaceNodes(nodes);
        fillNodesTable();
    });
    m_nodesTable->installEventFilter(this);

    m_imageLevelRetrieve = new QCheckBox(QStringLiteral("For C-GET and C-MOVE, try to retrieve images, at IMAGE level (instead of STUDY or SERIES level)"), nodesBox);
    unavailable(m_imageLevelRetrieve, QStringLiteral("Choose the level in Query/Retrieve: select a study, a series or single images."));
    m_restartAutoQuery = new QCheckBox(QStringLiteral("Restart DICOM Auto Query & Retrieve settings, at launch"), nodesBox);
    m_searchBonjour = new QCheckBox(QStringLiteral("Search for other DICOM Nodes through Bonjour protocol"), nodesBox);
    unavailable(m_searchBonjour, QStringLiteral("Radiova does not use Bonjour."));
    m_cfindComments = new QCheckBox(QStringLiteral("For C-FIND, support status (0x4008,0x0212) and comments (0x0032,0x4000; 0x0020,0x4000) fields"), nodesBox);
    unavailable(m_cfindComments, QStringLiteral("C-FIND status and comment fields are not supported."));
    nodesLayout->addWidget(m_imageLevelRetrieve);
    nodesLayout->addWidget(m_restartAutoQuery);
    nodesLayout->addWidget(m_searchBonjour);
    nodesLayout->addWidget(m_cfindComments);
    auto *syncRow = new QHBoxLayout;
    m_syncNodes = new QCheckBox(QStringLiteral("Automatically sync the DICOM Nodes list from this URL:"), nodesBox);
    unavailable(m_syncNodes, QStringLiteral("Syncing nodes from a URL is not supported. Use Import."));
    m_syncUrl = new QLineEdit(nodesBox);
    unavailable(m_syncUrl, QStringLiteral("Syncing nodes from a URL is not supported."));
    syncRow->addWidget(m_syncNodes);
    syncRow->addWidget(m_syncUrl, 1);
    nodesLayout->addLayout(syncRow);
    auto *encRow = new QHBoxLayout;
    encRow->addWidget(new QLabel(QStringLiteral("Text encoding:"), nodesBox));
    m_stringEncoding = new QComboBox(nodesBox);
    unavailable(m_stringEncoding, QStringLiteral("Character sets are read from each response."));
    m_stringEncoding->addItems(PacsNodes::stringEncodingNames());
    encRow->addWidget(m_stringEncoding, 1);
    nodesLayout->addLayout(encRow);
    layout->addWidget(nodesBox);

    auto *dbBox = new QGroupBox(QStringLiteral("Network - Radiova Databases with Fixed Addresses (tcp/ip port 8780):"), page);
    auto *dbLayout = new QVBoxLayout(dbBox);
    dbLayout->setContentsMargins(8, 8, 8, 8);
    dbLayout->setSpacing(4);
    m_dbServersTable = new QTableWidget(0, 2, dbBox);
    m_dbServersTable->setHorizontalHeaderLabels({QStringLiteral("Address"), QStringLiteral("Description")});
    m_dbServersTable->horizontalHeader()->setStretchLastSection(true);
    m_dbServersTable->verticalHeader()->hide();
    m_dbServersTable->verticalHeader()->setDefaultSectionSize(22);
    m_dbServersTable->setFixedHeight(56);
    dbLayout->addWidget(m_dbServersTable);
    auto *dbButtons = new QHBoxLayout;
    auto *dbSave = new QPushButton(QStringLiteral("Save as..."), dbBox);
    auto *dbLoad = new QPushButton(QStringLiteral("Load from..."), dbBox);
    auto *dbAdd = new QPushButton(QStringLiteral("Add new server"), dbBox);
    dbButtons->addWidget(dbSave);
    dbButtons->addWidget(dbLoad);
    dbButtons->addStretch(1);
    dbButtons->addWidget(dbAdd);
    dbLayout->addLayout(dbButtons);
    connect(dbAdd, &QPushButton::clicked, this, [this]() {
        const int row = m_dbServersTable->rowCount();
        m_dbServersTable->insertRow(row);
        m_dbServersTable->setItem(row, 0, new QTableWidgetItem);
        m_dbServersTable->setItem(row, 1, new QTableWidgetItem);
    });
    auto *dbSync = new QHBoxLayout;
    m_syncDatabases = new QCheckBox(QStringLiteral("Automatically sync this list from this URL:"), dbBox);
    unavailable(m_syncDatabases, QStringLiteral("Shared Radiova databases are not supported."));
    m_syncDatabasesUrl = new QLineEdit(dbBox);
    unavailable(m_syncDatabasesUrl, QStringLiteral("Shared Radiova databases are not supported."));
    dbSync->addWidget(m_syncDatabases);
    dbSync->addWidget(m_syncDatabasesUrl, 1);
    dbLayout->addLayout(dbSync);
    m_noBonjourDatabases = new QCheckBox(QStringLiteral("Turn Off Bonjour searching protocol - Do not search for Bonjour Radiova Databases"), dbBox);
    unavailable(m_noBonjourDatabases, QStringLiteral("Radiova does not use Bonjour."));
    dbLayout->addWidget(m_noBonjourDatabases);
    layout->addWidget(dbBox);

    auto *localBox = new QGroupBox(QStringLiteral("Local - Radiova Databases files / folder:"), page);
    auto *localLayout = new QVBoxLayout(localBox);
    localLayout->setContentsMargins(8, 8, 8, 8);
    localLayout->setSpacing(4);
    m_localPathsTable = new QTableWidget(0, 2, localBox);
    unavailable(m_localPathsTable, QStringLiteral("Change the database folder under Database."));
    m_localPathsTable->setHorizontalHeaderLabels({QStringLiteral("Local Path"), QStringLiteral("Description")});
    m_localPathsTable->horizontalHeader()->setStretchLastSection(true);
    m_localPathsTable->verticalHeader()->hide();
    m_localPathsTable->verticalHeader()->setDefaultSectionSize(22);
    m_localPathsTable->setFixedHeight(48);
    localLayout->addWidget(m_localPathsTable);
    auto *localAdd = new QPushButton(QStringLiteral("Add a local path"), localBox);
    localLayout->addWidget(localAdd, 0, Qt::AlignRight);
    connect(localAdd, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getExistingDirectory(this, QStringLiteral("Local Database"));
        if (path.isEmpty())
            return;
        const int row = m_localPathsTable->rowCount();
        m_localPathsTable->insertRow(row);
        m_localPathsTable->setItem(row, 0, new QTableWidgetItem(path));
        m_localPathsTable->setItem(row, 1, new QTableWidgetItem(QFileInfo(path).fileName()));
    });
    layout->addWidget(localBox);
    layout->addStretch(1);
    return page;
}

QWidget *PreferencesDialog::buildPrintPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *printers = new QGroupBox(QStringLiteral("DICOM Print printers"), page);
    auto *printerLayout = new QVBoxLayout(printers);
    m_printTable = new QTableWidget(0, 4, printers);
    m_printTable->setHorizontalHeaderLabels({QStringLiteral("Printer"), QStringLiteral("Host"), QStringLiteral("Port"), QStringLiteral("AETitle")});
    m_printTable->horizontalHeader()->setStretchLastSection(true);
    m_printTable->verticalHeader()->hide();
    printerLayout->addWidget(m_printTable);
    auto *row = new QHBoxLayout;
    auto *add = new QPushButton(QStringLiteral("+"), printers);
    auto *remove = new QPushButton(QStringLiteral("-"), printers);
    row->addWidget(add);
    row->addWidget(remove);
    row->addStretch(1);
    printerLayout->addLayout(row);
    connect(add, &QPushButton::clicked, this, [this]() {
        const int r = m_printTable->rowCount();
        m_printTable->insertRow(r);
        m_printTable->setItem(r, 0, new QTableWidgetItem(QStringLiteral("Printer")));
        m_printTable->setItem(r, 1, new QTableWidgetItem);
        m_printTable->setItem(r, 2, new QTableWidgetItem(QStringLiteral("104")));
        m_printTable->setItem(r, 3, new QTableWidgetItem);
    });
    connect(remove, &QPushButton::clicked, this, [this]() {
        if (m_printTable->currentRow() >= 0)
            m_printTable->removeRow(m_printTable->currentRow());
    });
    layout->addWidget(printers, 1);

    auto *settings = new QGroupBox(QStringLiteral("Settings"), page);
    auto *form = new QFormLayout(settings);
    m_printFormat = new QComboBox(settings);
    m_printFormat->addItems({QStringLiteral("Standard 1,1"), QStringLiteral("Standard 1,2"), QStringLiteral("Standard 2,1"),
                             QStringLiteral("Standard 2,2"), QStringLiteral("Standard 2,3"), QStringLiteral("Standard 2,4")});
    m_printOrientation = new QComboBox(settings);
    m_printOrientation->addItems({QStringLiteral("Portrait"), QStringLiteral("Landscape")});
    m_printFilmSize = new QComboBox(settings);
    m_printFilmSize->addItems({QStringLiteral("8 IN x 10 IN"), QStringLiteral("8.5 IN x 11 IN"), QStringLiteral("10 IN x 12 IN"),
                               QStringLiteral("10 IN x 14 IN"), QStringLiteral("11 IN x 14 IN"), QStringLiteral("14 IN x 17 IN"),
                               QStringLiteral("A4"), QStringLiteral("A3")});
    m_printDestination = new QComboBox(settings);
    m_printDestination->addItems({QStringLiteral("Processor"), QStringLiteral("Magazine")});
    m_printPriority = new QComboBox(settings);
    m_printPriority->addItems({QStringLiteral("HIGH"), QStringLiteral("MED"), QStringLiteral("LOW")});
    m_printMedium = new QComboBox(settings);
    m_printMedium->addItems({QStringLiteral("Blue Film"), QStringLiteral("Clear Film"), QStringLiteral("Paper")});
    m_printCopies = new QSpinBox(settings);
    m_printCopies->setRange(1, 99);
    form->addRow(QStringLiteral("Format:"), m_printFormat);
    form->addRow(QStringLiteral("Film Orientation:"), m_printOrientation);
    form->addRow(QStringLiteral("Film Size:"), m_printFilmSize);
    form->addRow(QStringLiteral("Film Destination:"), m_printDestination);
    form->addRow(QStringLiteral("Priority:"), m_printPriority);
    form->addRow(QStringLiteral("Medium:"), m_printMedium);
    form->addRow(QStringLiteral("Copies:"), m_printCopies);
    layout->addWidget(settings);
    return page;
}

QWidget *PreferencesDialog::buildAutoroutingPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    m_routingActivate = new QCheckBox(QStringLiteral("Activate AutoRouting"), page);
    layout->addWidget(m_routingActivate);
    layout->addWidget(new QLabel(QStringLiteral("Radiova will automatically send data added in the database according to the following routes:"), page));
    m_routingTable = new QTableWidget(0, 4, page);
    m_routingTable->setHorizontalHeaderLabels({QStringLiteral("Activated"), QStringLiteral("Routes"), QStringLiteral("Destination"), QStringLiteral("Modality")});
    m_routingTable->horizontalHeader()->setStretchLastSection(true);
    m_routingTable->verticalHeader()->hide();
    layout->addWidget(m_routingTable, 1);
    auto *add = new QPushButton(QStringLiteral("Add new route"), page);
    layout->addWidget(add, 0, Qt::AlignLeft);
    m_routingShowErrors = new QCheckBox(QStringLiteral("Display an error if an autorouting rule failed"), page);
    layout->addWidget(m_routingShowErrors);
    connect(add, &QPushButton::clicked, this, [this]() {
        QDialog form(this);
        form.setWindowTitle(QStringLiteral("New Route"));
        auto *formLayout = new QFormLayout(&form);
        auto *name = new QLineEdit(&form);
        auto *dest = new QComboBox(&form);
        dest->addItems(PacsNodes::instance().sendNodeNames());
        auto *comments = new QLineEdit(&form);
        formLayout->addRow(QStringLiteral("Name:"), name);
        formLayout->addRow(QStringLiteral("Destination Server:"), dest);
        comments->setText(QStringLiteral("Any"));
        comments->setPlaceholderText(QStringLiteral("Any, or CT,MR"));
        formLayout->addRow(QStringLiteral("Modality:"), comments);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &form);
        formLayout->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &form, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &form, &QDialog::reject);
        if (form.exec() != QDialog::Accepted || name->text().trimmed().isEmpty())
            return;
        RoutingRule rule;
        rule.name = name->text().trimmed();
        rule.destinationNodeName = dest->currentText();
        rule.modalityFilter = comments->text().trimmed().toUpper();
        rule.enabled = true;
        QString error;
        RoutingRules::instance().addRule(rule, &error);
        const int row = m_routingTable->rowCount();
        m_routingTable->insertRow(row);
        m_routingTable->setItem(row, 0, checkItem(true));
        m_routingTable->setItem(row, 1, new QTableWidgetItem(rule.name));
        m_routingTable->setItem(row, 2, new QTableWidgetItem(rule.destinationNodeName));
        m_routingTable->setItem(row, 3, new QTableWidgetItem(comments->text()));
    });
    return page;
}

QWidget *PreferencesDialog::buildPacsOnDemandPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(new QLabel(QStringLiteral("DICOM Nodes for PACS On Demand matching and retrieving:"), page));
    layout->addWidget(new QLabel(QStringLiteral("See Locations Preferences for editing these DICOM Nodes"), page));
    m_podTable = new QTableWidget(0, 3, page);
    m_podTable->setHorizontalHeaderLabels({QStringLiteral("On Demand"), QStringLiteral("AETitle"), QStringLiteral("Address")});
    m_podTable->horizontalHeader()->setStretchLastSection(true);
    m_podTable->verticalHeader()->hide();
    layout->addWidget(m_podTable, 1);
    return page;
}

void PreferencesDialog::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 10);
    root->setSpacing(0);

    auto *body = new QWidget(this);
    auto *bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    m_panes = new QListWidget(body);
    m_panes->setObjectName(QStringLiteral("prefPanes"));
    m_panes->setFixedWidth(148);
    m_panes->addItems({
        QStringLiteral("General"),
        QStringLiteral("Listener"),
        QStringLiteral("Locations"),
        QStringLiteral("Database"),
        QStringLiteral("CD/DVD"),
        QStringLiteral("Viewer"),
        QStringLiteral("Annotations"),
        QStringLiteral("Hot Keys"),
        QStringLiteral("CLUT"),
        QStringLiteral("WL/WW"),
        QStringLiteral("PET"),
        QStringLiteral("Hanging Protocols"),
        QStringLiteral("3D"),
        QStringLiteral("Autorouting"),
        QStringLiteral("DICOM Print"),
        QStringLiteral("PACS On-Demand"),
        QStringLiteral("Web Server")
    });
    bodyLayout->addWidget(m_panes);

    m_stack = new QStackedWidget(body);
    bodyLayout->addWidget(m_stack, 1);
    root->addWidget(body, 1);

    auto *generalPage = new QWidget;
    auto *generalForm = new QFormLayout(generalPage);
    m_language = new QComboBox(generalPage);
    m_language->addItems({QStringLiteral("English")});
    generalForm->addRow(QStringLiteral("Language"), m_language);
    m_openViewerOnImport = new QCheckBox(QStringLiteral("Open the 2D viewer after import"), generalPage);
    generalForm->addRow(QString(), m_openViewerOnImport);
    m_stack->addWidget(makePage(QStringLiteral("General"), generalPage));

    m_stack->addWidget(makePage(QStringLiteral("DICOM Listener"), buildListenerPage()));
    m_stack->addWidget(makePage(QStringLiteral("Locations"), buildLocationsPage()));

    auto *databasePage = new QWidget;
    auto *databaseLayout = new QVBoxLayout(databasePage);
    m_copyOnImport = new QCheckBox(QStringLiteral("Copy imported files into the database folder"), databasePage);
    databaseLayout->addWidget(m_copyOnImport);
    m_databaseRoot = new QLineEdit(databasePage);
    m_databaseRoot->setReadOnly(true);
    databaseLayout->addWidget(new QLabel(QStringLiteral("Database folder"), databasePage));
    databaseLayout->addWidget(m_databaseRoot);
    databaseLayout->addWidget(new QLabel(QStringLiteral("Keep local copies so studies remain available if the original media is removed."), databasePage));
    databaseLayout->addStretch();
    m_stack->addWidget(makePage(QStringLiteral("Database"), databasePage));

    auto *cdPage = new QWidget;
    auto *cdLayout = new QVBoxLayout(cdPage);
    m_compressOnBurn = new QCheckBox(QStringLiteral("Compress DICOM files before burning"), cdPage);
    cdLayout->addWidget(m_compressOnBurn);
    cdLayout->addWidget(new QLabel(QStringLiteral("Burn selected studies from File > Burn."), cdPage));
    cdLayout->addStretch();
    m_stack->addWidget(makePage(QStringLiteral("CD/DVD"), cdPage));

    auto *viewerPage = new QWidget;
    auto *viewerForm = new QFormLayout(viewerPage);
    m_annotationLevel = new QComboBox(viewerPage);
    m_annotationLevel->addItems({QStringLiteral("Full"), QStringLiteral("Basic"), QStringLiteral("Graphics only"), QStringLiteral("None")});
    viewerForm->addRow(QStringLiteral("Default annotations"), m_annotationLevel);
    m_loopCine = new QCheckBox(QStringLiteral("Loop cine playback"), viewerPage);
    viewerForm->addRow(QString(), m_loopCine);
    m_cineRate = new QSpinBox(viewerPage);
    m_cineRate->setRange(1, 60);
    m_cineRate->setSuffix(QStringLiteral(" im/s"));
    viewerForm->addRow(QStringLiteral("Default cine rate"), m_cineRate);
    m_stack->addWidget(makePage(QStringLiteral("2D Viewer"), viewerPage));

    auto *annotationsPage = new QWidget;
    auto *annotationsForm = new QFormLayout(annotationsPage);
    m_annotationFont = new QSpinBox(annotationsPage);
    m_annotationFont->setRange(8, 28);
    annotationsForm->addRow(QStringLiteral("Annotation font size"), m_annotationFont);
    m_showCrossLines = new QCheckBox(QStringLiteral("Display cross reference lines"), annotationsPage);
    annotationsForm->addRow(QString(), m_showCrossLines);
    m_stack->addWidget(makePage(QStringLiteral("Annotations"), annotationsPage));

    auto *hotkeysPage = new QWidget;
    auto *hotkeysLayout = new QVBoxLayout(hotkeysPage);
    hotkeysLayout->addWidget(new QLabel(QStringLiteral(
        "Database: Ctrl+D Show Database, Ctrl+O Import, Ctrl+R Query/Retrieve, Ctrl+E Edit Metadata, Delete selected studies.\n"
        "Viewer: Ctrl+0 Actual Size, Ctrl++ / Ctrl+- Zoom, mouse wheel scrolls slices, Space toggles cine, I Rotate.\n"
        "Rotate: Ctrl+Alt+click drag. MPR Rotate: Ctrl+click drag."), hotkeysPage));
    hotkeysLayout->addStretch();
    m_stack->addWidget(makePage(QStringLiteral("Hot Keys"), hotkeysPage));

    auto *clutPage = new QWidget;
    auto *clutForm = new QFormLayout(clutPage);
    m_defaultClut = new QComboBox(clutPage);
    m_defaultClut->addItems({QStringLiteral("B&W"), QStringLiteral("Inverted"), QStringLiteral("PET / Hot"),
                             QStringLiteral("Rainbow"), QStringLiteral("NIH"), QStringLiteral("Fire")});
    clutForm->addRow(QStringLiteral("Default CLUT"), m_defaultClut);
    m_stack->addWidget(makePage(QStringLiteral("Color Look Up Tables"), clutPage));

    auto *wlPage = new QWidget;
    auto *wlForm = new QFormLayout(wlPage);
    m_defaultWlPreset = new QComboBox(wlPage);
    m_defaultWlPreset->addItems({
        QStringLiteral("DICOM default"), QStringLiteral("Full dynamic"),
        QStringLiteral("CT Abdomen (40/400)"), QStringLiteral("CT Bone (300/1500)"),
        QStringLiteral("CT Brain (40/80)"), QStringLiteral("CT Lung (-600/1500)"),
        QStringLiteral("CT Angio (300/600)"), QStringLiteral("CT Mediastinum (50/350)"),
        QStringLiteral("CT Liver (60/160)"), QStringLiteral("CT Soft Tissue (40/350)")
    });
    wlForm->addRow(QStringLiteral("Default WL/WW"), m_defaultWlPreset);
    m_stack->addWidget(makePage(QStringLiteral("Window Width & Level"), wlPage));

    auto *petPage = new QWidget;
    auto *petForm = new QFormLayout(petPage);
    m_petOpacity = new QSpinBox(petPage);
    m_petOpacity->setRange(0, 100);
    m_petOpacity->setSuffix(QStringLiteral(" %"));
    petForm->addRow(QStringLiteral("Default fusion opacity"), m_petOpacity);
    m_stack->addWidget(makePage(QStringLiteral("PET"), petPage));

    auto *hangingPage = new QWidget;
    auto *hangingForm = new QFormLayout(hangingPage);
    m_hangingProtocol = new QComboBox(hangingPage);
    const QStringList layouts{QStringLiteral("1x1"), QStringLiteral("1x2"), QStringLiteral("2x1"), QStringLiteral("2x2"),
                              QStringLiteral("1x3"), QStringLiteral("2x3"), QStringLiteral("3x3"), QStringLiteral("4x4")};
    m_hangingProtocol->addItems(layouts);
    hangingForm->addRow(QStringLiteral("Default layout (rows x columns)"), m_hangingProtocol);
    for (const char *modality : {"CT", "MR", "CR", "DX", "US", "MG", "XA", "NM", "PT"}) {
        auto *combo = new QComboBox(hangingPage);
        combo->addItem(QStringLiteral("Default"));
        combo->addItems(layouts);
        hangingForm->addRow(QString::fromLatin1(modality), combo);
        m_hangingByModality.insert(QString::fromLatin1(modality), combo);
    }
    m_stack->addWidget(makePage(QStringLiteral("Hanging Protocols"), hangingPage));

    auto *threeDPage = new QWidget;
    auto *threeDForm = new QFormLayout(threeDPage);
    m_default3d = new QComboBox(threeDPage);
    m_default3d->addItems({QStringLiteral("3D MPR"), QStringLiteral("3D Volume Rendering"), QStringLiteral("3D MIP"), QStringLiteral("3D Surface Rendering")});
    threeDForm->addRow(QStringLiteral("Default 3D viewer"), m_default3d);
    auto *shading = new QCheckBox(QStringLiteral("Enable shading"), threeDPage);
    shading->setChecked(QSettings().value(QStringLiteral("viewer/3dShading"), true).toBool());
    connect(shading, &QCheckBox::toggled, threeDPage, [](bool on) { QSettings().setValue(QStringLiteral("viewer/3dShading"), on); });
    threeDForm->addRow(QString(), shading);
    m_stack->addWidget(makePage(QStringLiteral("3D"), threeDPage));

    m_stack->addWidget(makePage(QStringLiteral("Autorouting"), buildAutoroutingPage()));
    m_stack->addWidget(makePage(QStringLiteral("DICOM Print"), buildPrintPage()));
    m_stack->addWidget(makePage(QStringLiteral("PACS On-Demand"), buildPacsOnDemandPage()));

    auto *webPage = new QWidget;
    auto *webForm = new QFormLayout(webPage);
    m_webEnabled = new QCheckBox(QStringLiteral("Start the web server"), webPage);
    m_webNetwork = new QCheckBox(QStringLiteral("Let other computers on the network connect (encrypted)"), webPage);
    m_webPort = new QSpinBox(webPage);
    m_webPort->setRange(1024, 65535);
    m_webPort->setValue(8080);
    auto *webUrl = new QLabel(webPage);
    webUrl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    webUrl->setWordWrap(true);
    const auto refreshWebUrl = [this, webUrl]() {
        const bool network = m_webNetwork->isChecked();
        QString text = WebServer::addresses(quint16(m_webPort->value()), network).join(QLatin1Char('\n'));
        if (network)
            text += QStringLiteral("\nBrowsers warn about the certificate the first time, because Radiova makes its own.");
        webUrl->setText(text);
    };
    refreshWebUrl();
    connect(m_webPort, &QSpinBox::valueChanged, this, refreshWebUrl);
    connect(m_webNetwork, &QCheckBox::toggled, this, refreshWebUrl);
    auto *webUsers = new QListWidget(webPage);
    webUsers->setMaximumHeight(110);
    webUsers->addItems(WebAccounts::users());
    auto *addWebUser = new QPushButton(QStringLiteral("Add or change password..."), webPage);
    auto *removeWebUser = new QPushButton(QStringLiteral("Remove"), webPage);
    connect(addWebUser, &QPushButton::clicked, this, [this, webUsers]() {
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("Web server user"));
        auto *form = new QFormLayout(&dialog);
        auto *name = new QLineEdit(webUsers->currentItem() ? webUsers->currentItem()->text() : QString(), &dialog);
        auto *password = new QLineEdit(&dialog);
        password->setEchoMode(QLineEdit::Password);
        password->setPlaceholderText(QStringLiteral("At least 10 characters"));
        auto *box = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
        form->addRow(QStringLiteral("User"), name);
        form->addRow(QStringLiteral("Password"), password);
        form->addRow(box);
        connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(box, &QDialogButtonBox::accepted, &dialog, [&]() {
            QString error;
            if (WebAccounts::setPassword(name->text(), password->text(), &error))
                dialog.accept();
            else
                QMessageBox::warning(&dialog, dialog.windowTitle(), error);
        });
        if (dialog.exec() == QDialog::Accepted) {
            webUsers->clear();
            webUsers->addItems(WebAccounts::users());
        }
    });
    connect(removeWebUser, &QPushButton::clicked, this, [webUsers]() {
        if (QListWidgetItem *item = webUsers->currentItem()) {
            WebAccounts::remove(item->text());
            delete item;
        }
    });
    auto *webUserButtons = new QHBoxLayout;
    webUserButtons->addWidget(addWebUser);
    webUserButtons->addWidget(removeWebUser);
    webUserButtons->addStretch(1);
    webForm->addRow(QString(), m_webEnabled);
    webForm->addRow(QString(), m_webNetwork);
    webForm->addRow(QStringLiteral("Port"), m_webPort);
    webForm->addRow(QStringLiteral("Address"), webUrl);
    webForm->addRow(QStringLiteral("Users"), webUsers);
    webForm->addRow(QString(), webUserButtons);
    m_stack->addWidget(makePage(QStringLiteral("Web Server"), webPage));

    connect(m_panes, &QListWidget::currentRowChanged, m_stack, &QStackedWidget::setCurrentIndex);
    m_panes->setCurrentRow(0);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->setContentsMargins(12, 8, 12, 0);
    root->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
        if (applySettings())
            accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    setStyleSheet(QStringLiteral(R"(
        QDialog { background: #f4f4f4; color: #1a1a1a; }
        QListWidget#prefPanes { background: #ececec; border: 0; border-right: 1px solid #d0d0d0; outline: 0; font-size: 12px; }
        QListWidget#prefPanes::item { padding: 5px 10px; }
        QListWidget#prefPanes::item:selected { background: #2f66c4; color: white; }
        QLabel#prefHeading { font-size: 14px; font-weight: 700; color: #1a1a1a; padding-bottom: 2px; }
        QGroupBox { font-size: 12px; margin-top: 8px; padding-top: 8px; }
        QCheckBox { font-size: 11px; }
        QLineEdit, QComboBox, QSpinBox { background: white; border: 1px solid #b7b7b7; border-radius: 3px; padding: 2px 6px; min-height: 18px; }
        QPushButton { background: #f7f7f7; border: 1px solid #b7b7b7; border-radius: 3px; padding: 3px 10px; }
        QPushButton:hover { background: #e8eef8; }
        QTableWidget { background: white; font-size: 11px; }
    )"));
}

bool PreferencesDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_nodesTable && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace) {
            if (m_nodesTable->currentRow() >= 0)
                m_nodesTable->removeRow(m_nodesTable->currentRow());
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void PreferencesDialog::loadFromSettings()
{
    QSettings settings;
    DicomListener::Settings listener = m_listener ? m_listener->settings() : DicomListener::loadSettings();
    m_listenerActivate->setChecked(settings.value(QStringLiteral("listener/activate"), true).toBool());
    m_listenerPort->setValue(listener.port);
    m_listenerUseHostAe->setChecked(settings.value(QStringLiteral("listener/useHostNameForAETitle"), false).toBool());
    m_listenerAe->setText(listener.aeTitle);
    m_listenerAe->setEnabled(!m_listenerUseHostAe->isChecked());
    connect(m_listenerUseHostAe, &QCheckBox::toggled, this, [this](bool on) {
        m_listenerAe->setEnabled(!on);
        if (on)
            m_listenerAe->setText(QSysInfo::machineHostName().left(16).toUpper());
    });
    m_listenerAddresses->setText(settings.value(QStringLiteral("listener/addresses")).toString());
    m_listenerAddresses->setText(DicomFailure::localAddresses());
    m_listenerHostName->setText(settings.value(QStringLiteral("listener/hostName"), QSysInfo::machineHostName()).toString());
    m_listenerHostName->setText(QSysInfo::machineHostName());
    m_listenerSyntax->setCurrentIndex(settings.value(QStringLiteral("listener/preferredSyntax"), 3).toInt());
    m_listenerTimeout->setValue(settings.value(QStringLiteral("listener/timeout"), 60).toInt());
    m_listenerConnectTimeout->setValue(settings.value(QStringLiteral("listener/connectTimeout"), 5).toInt());
    m_listenerAnyAe->setChecked(listener.acceptAnyCalledAETitle);
    m_listenerStoreSrcAe->setChecked(settings.value(QStringLiteral("listener/storeSrcAe"), true).toBool());
    m_listenerStoreSrcAe->setChecked(true);
    m_listenerUnreadable->setCurrentIndex(settings.value(QStringLiteral("listener/unreadable"), 0).toInt());
    m_listenerIncomingInterval->setValue(settings.value(QStringLiteral("listener/incomingInterval"), 600).toInt());
    m_listenerIncomingMode->setCurrentIndex(settings.value(QStringLiteral("listener/incomingMode"), 0).toInt());
    m_listenerReplaceExisting->setChecked(settings.value(QStringLiteral("listener/replaceExisting"), false).toBool());
    QString inbox = listener.inboxDir.trimmed();
    if (inbox.isEmpty())
        inbox = m_listener ? m_listener->inboxDir() : DicomListener::defaultSettings().inboxDir;
    m_listenerInbox->setText(inbox);
    m_listenerTls->setChecked(settings.value(QStringLiteral("listener/tls"), false).toBool());
    m_tlsPort->setValue(settings.value(QStringLiteral("listener/tlsPort"), 2762).toInt());
    m_tlsAe->setText(settings.value(QStringLiteral("listener/tlsAe"), listener.aeTitle).toString());
    m_listenerTlsOptions.clear();
    for (const char *key : {"listener/tlsCertificate", "listener/tlsCiphers", "listener/tlsUseDh",
                            "listener/tlsDhFile", "listener/tlsVerify", "listener/tlsTrusted"}) {
        if (settings.contains(QLatin1String(key)))
            m_listenerTlsOptions.insert(QLatin1String(key), settings.value(QLatin1String(key)));
    }
    m_listenerLogs->setChecked(settings.value(QStringLiteral("listener/logs"), true).toBool());
    m_listenerLogKeep->setCurrentIndex(settings.value(QStringLiteral("listener/logKeep"), 2).toInt());
    m_listenerBonjour->setChecked(settings.value(QStringLiteral("listener/bonjour"), false).toBool());
    m_listenerCGet->setChecked(settings.value(QStringLiteral("listener/cget"), false).toBool());
    m_listenerCFind->setChecked(settings.value(QStringLiteral("listener/cfind"), false).toBool());
    if (m_listenerShare)
        m_listenerShare->setChecked(settings.value(QStringLiteral("listener/shareDatabase"), false).toBool());
    if (m_listenerSearchPod)
        m_listenerSearchPod->setChecked(settings.value(QStringLiteral("listener/searchPod"), false).toBool());

    fillNodesTable();
    const PacsLocationSettings location = PacsNodes::instance().locationSettings();
    m_searchBonjour->setChecked(location.searchBonjour);
    m_imageLevelRetrieve->setChecked(location.imageLevelRetrieve);
    m_restartAutoQuery->setChecked(location.restartAutoQuery);
    m_cfindComments->setChecked(location.cfindComments);
    m_syncNodes->setChecked(location.syncNodes);
    m_syncUrl->setText(location.syncUrl);
    m_stringEncoding->setCurrentIndex(location.stringEncoding);
    m_syncDatabases->setChecked(location.syncDatabases);
    m_syncDatabasesUrl->setText(location.syncDatabasesUrl);
    m_noBonjourDatabases->setChecked(location.noBonjourDatabases);
    m_dbServersTable->setRowCount(0);
    for (const RadiovaDbServer &server : location.databases) {
        const int row = m_dbServersTable->rowCount();
        m_dbServersTable->insertRow(row);
        m_dbServersTable->setItem(row, 0, new QTableWidgetItem(server.address));
        m_dbServersTable->setItem(row, 1, new QTableWidgetItem(server.description));
    }
    m_localPathsTable->setRowCount(0);
    for (const LocalDatabasePath &path : location.localPaths) {
        const int row = m_localPathsTable->rowCount();
        m_localPathsTable->insertRow(row);
        m_localPathsTable->setItem(row, 0, new QTableWidgetItem(path.path));
        m_localPathsTable->setItem(row, 1, new QTableWidgetItem(path.description));
    }

    m_copyOnImport->setChecked(settings.value(QStringLiteral("import/copyToDatabaseFolder"), true).toBool());
    if (m_database)
        m_databaseRoot->setText(m_database->rootDirectory());
    m_annotationLevel->setCurrentIndex(settings.value(QStringLiteral("viewer/defaultAnnotationLevel"), 0).toInt());
    m_loopCine->setChecked(settings.value(QStringLiteral("viewer/loopCine"), true).toBool());
    m_cineRate->setValue(settings.value(QStringLiteral("viewer/cineRate"), 12).toInt());
    m_defaultClut->setCurrentIndex(settings.value(QStringLiteral("viewer/defaultClut"), 0).toInt());
    m_defaultWlPreset->setCurrentIndex(settings.value(QStringLiteral("viewer/defaultWlPreset"), 0).toInt());
    if (m_openViewerOnImport)
        m_openViewerOnImport->setChecked(settings.value(QStringLiteral("general/openViewerOnImport"), false).toBool());
    if (m_compressOnBurn)
        m_compressOnBurn->setChecked(settings.value(QStringLiteral("cd/compressOnBurn"), false).toBool());
    if (m_annotationFont)
        m_annotationFont->setValue(settings.value(QStringLiteral("annotations/fontSize"), 11).toInt());
    if (m_showCrossLines)
        m_showCrossLines->setChecked(settings.value(QStringLiteral("annotations/crossLines"), true).toBool());
    if (m_petOpacity)
        m_petOpacity->setValue(settings.value(QStringLiteral("pet/opacity"), 50).toInt());
    if (m_hangingProtocol)
        m_hangingProtocol->setCurrentText(settings.value(QStringLiteral("viewer/hangingProtocol"), QStringLiteral("1x1")).toString());
    for (auto it = m_hangingByModality.cbegin(); it != m_hangingByModality.cend(); ++it)
        it.value()->setCurrentText(settings.value(QStringLiteral("hanging/") + it.key(), QStringLiteral("Default")).toString());
    if (m_default3d)
        m_default3d->setCurrentIndex(settings.value(QStringLiteral("viewer/default3d"), 0).toInt());
    if (m_webEnabled)
        m_webEnabled->setChecked(settings.value(QStringLiteral("web/enabled"), false).toBool());
    if (m_webNetwork)
        m_webNetwork->setChecked(settings.value(QStringLiteral("web/network"), false).toBool());
    if (m_webPort)
        m_webPort->setValue(settings.value(QStringLiteral("web/port"), 8080).toInt());

    m_printFormat->setCurrentIndex(settings.value(QStringLiteral("print/format"), 2).toInt());
    m_printOrientation->setCurrentIndex(settings.value(QStringLiteral("print/orientation"), 1).toInt());
    m_printFilmSize->setCurrentIndex(settings.value(QStringLiteral("print/filmSize"), 2).toInt());
    m_printDestination->setCurrentIndex(settings.value(QStringLiteral("print/destination"), 1).toInt());
    m_printPriority->setCurrentIndex(settings.value(QStringLiteral("print/priority"), 2).toInt());
    m_printMedium->setCurrentIndex(settings.value(QStringLiteral("print/medium"), 2).toInt());
    m_printCopies->setValue(settings.value(QStringLiteral("print/copies"), 1).toInt());
    m_printTable->setRowCount(0);
    const int printerCount = settings.beginReadArray(QStringLiteral("print/printers"));
    for (int i = 0; i < printerCount; ++i) {
        settings.setArrayIndex(i);
        const int row = m_printTable->rowCount();
        m_printTable->insertRow(row);
        m_printTable->setItem(row, 0, new QTableWidgetItem(settings.value(QStringLiteral("name")).toString()));
        m_printTable->setItem(row, 1, new QTableWidgetItem(settings.value(QStringLiteral("host")).toString()));
        m_printTable->setItem(row, 2, new QTableWidgetItem(settings.value(QStringLiteral("port"), 104).toString()));
        m_printTable->setItem(row, 3, new QTableWidgetItem(settings.value(QStringLiteral("aeTitle")).toString()));
    }
    settings.endArray();

    m_routingActivate->setChecked(settings.value(QStringLiteral("routing/activate"), true).toBool());
    m_routingShowErrors->setChecked(settings.value(QStringLiteral("routing/showErrors"), true).toBool());
    m_routingTable->setRowCount(0);
    for (const RoutingRule &rule : RoutingRules::instance().rules()) {
        const int row = m_routingTable->rowCount();
        m_routingTable->insertRow(row);
        m_routingTable->setItem(row, 0, checkItem(rule.enabled));
        m_routingTable->setItem(row, 1, new QTableWidgetItem(rule.name));
        m_routingTable->setItem(row, 2, new QTableWidgetItem(rule.destinationNodeName));
        m_routingTable->setItem(row, 3, new QTableWidgetItem(rule.modalityFilter));
    }

    m_podTable->setRowCount(0);
    for (const PacsNode &node : PacsNodes::instance().queryNodes()) {
        const int row = m_podTable->rowCount();
        m_podTable->insertRow(row);
        m_podTable->setItem(row, 0, checkItem(settings.value(QStringLiteral("pod/%1").arg(node.name), false).toBool()));
        m_podTable->setItem(row, 1, new QTableWidgetItem(node.aeTitle));
        m_podTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("%1:%2").arg(node.host).arg(node.port)));
        m_podTable->item(row, 1)->setData(Qt::UserRole, node.name);
    }
}

bool PreferencesDialog::applySettings()
{
    QSettings settings;
    settings.setValue(QStringLiteral("import/copyToDatabaseFolder"), m_copyOnImport->isChecked());
    settings.setValue(QStringLiteral("viewer/defaultAnnotationLevel"), m_annotationLevel->currentIndex());
    settings.setValue(QStringLiteral("viewer/loopCine"), m_loopCine->isChecked());
    settings.setValue(QStringLiteral("viewer/cineRate"), m_cineRate->value());
    settings.setValue(QStringLiteral("viewer/defaultClut"), m_defaultClut->currentIndex());
    settings.setValue(QStringLiteral("viewer/defaultWlPreset"), m_defaultWlPreset->currentIndex());
    settings.setValue(QStringLiteral("general/openViewerOnImport"), m_openViewerOnImport->isChecked());
    settings.setValue(QStringLiteral("cd/compressOnBurn"), m_compressOnBurn->isChecked());
    settings.setValue(QStringLiteral("annotations/fontSize"), m_annotationFont->value());
    settings.setValue(QStringLiteral("annotations/crossLines"), m_showCrossLines->isChecked());
    settings.setValue(QStringLiteral("pet/opacity"), m_petOpacity->value());
    settings.setValue(QStringLiteral("viewer/hangingProtocol"), m_hangingProtocol->currentText());
    for (auto it = m_hangingByModality.cbegin(); it != m_hangingByModality.cend(); ++it) {
        if (it.value()->currentIndex() == 0)
            settings.remove(QStringLiteral("hanging/") + it.key());
        else
            settings.setValue(QStringLiteral("hanging/") + it.key(), it.value()->currentText());
    }
    settings.setValue(QStringLiteral("viewer/default3d"), m_default3d->currentIndex());
    settings.setValue(QStringLiteral("web/enabled"), m_webEnabled->isChecked());
    settings.setValue(QStringLiteral("web/network"), m_webNetwork->isChecked());
    settings.setValue(QStringLiteral("web/port"), m_webPort->value());

    const auto tuning = [&settings]() {
        return QStringList{settings.value(QStringLiteral("listener/preferredSyntax"), 3).toString(),
                           settings.value(QStringLiteral("listener/timeout"), 60).toString()};
    };
    const QStringList tuningBefore = tuning();
    settings.setValue(QStringLiteral("listener/activate"), m_listenerActivate->isChecked());
    settings.setValue(QStringLiteral("listener/useHostNameForAETitle"), m_listenerUseHostAe->isChecked());
    settings.setValue(QStringLiteral("listener/addresses"), m_listenerAddresses->text().trimmed());
    settings.setValue(QStringLiteral("listener/hostName"), m_listenerHostName->text().trimmed());
    settings.setValue(QStringLiteral("listener/preferredSyntax"), m_listenerSyntax->currentIndex());
    settings.setValue(QStringLiteral("listener/timeout"), m_listenerTimeout->value());
    settings.setValue(QStringLiteral("listener/connectTimeout"), m_listenerConnectTimeout->value());
    settings.setValue(QStringLiteral("listener/storeSrcAe"), m_listenerStoreSrcAe->isChecked());
    settings.setValue(QStringLiteral("listener/unreadable"), m_listenerUnreadable->currentIndex());
    settings.setValue(QStringLiteral("listener/incomingInterval"), m_listenerIncomingInterval->value());
    settings.setValue(QStringLiteral("listener/incomingMode"), m_listenerIncomingMode->currentIndex());
    settings.setValue(QStringLiteral("listener/replaceExisting"), m_listenerReplaceExisting->isChecked());
    settings.setValue(QStringLiteral("listener/tls"), m_listenerTls->isChecked());
    settings.setValue(QStringLiteral("listener/tlsPort"), m_tlsPort->value());
    settings.setValue(QStringLiteral("listener/tlsAe"), m_tlsAe->text().trimmed());
    for (auto it = m_listenerTlsOptions.cbegin(); it != m_listenerTlsOptions.cend(); ++it)
        settings.setValue(it.key(), it.value());
    settings.setValue(QStringLiteral("listener/logs"), m_listenerLogs->isChecked());
    settings.setValue(QStringLiteral("listener/logKeep"), m_listenerLogKeep->currentIndex());
    settings.setValue(QStringLiteral("listener/bonjour"), m_listenerBonjour->isChecked());
    settings.setValue(QStringLiteral("listener/cget"), m_listenerCGet->isChecked());
    settings.setValue(QStringLiteral("listener/cfind"), m_listenerCFind->isChecked());
    if (m_listenerShare)
        settings.setValue(QStringLiteral("listener/shareDatabase"), m_listenerShare->isChecked());
    if (m_listenerSearchPod)
        settings.setValue(QStringLiteral("listener/searchPod"), m_listenerSearchPod->isChecked());

    DicomListener::Settings listener = m_listener ? m_listener->settings() : DicomListener::loadSettings();
    const DicomListener::Settings previous = listener;
    listener.port = m_listenerPort->value();
    listener.aeTitle = m_listenerUseHostAe->isChecked()
        ? QSysInfo::machineHostName().left(16).toUpper()
        : m_listenerAe->text().trimmed();
    listener.acceptAnyCalledAETitle = m_listenerAnyAe->isChecked();
    listener.inboxDir = m_listenerInbox->text().trimmed();
    listener.cfind = m_listenerCFind->isChecked();
    listener.cget = m_listenerCGet->isChecked();
    // The TLS values were written above; pick them up as the listener reads them.
    const DicomListener::Settings stored = DicomListener::loadSettings();
    listener.tls = stored.tls;
    listener.tlsPort = stored.tlsPort;
    listener.tlsAeTitle = stored.tlsAeTitle;
    listener.security = stored.security;
    const bool activate = m_listenerActivate->isChecked();
    m_listenerChanged = listener.port != previous.port
        || listener.aeTitle != previous.aeTitle
        || listener.acceptAnyCalledAETitle != previous.acceptAnyCalledAETitle
        || listener.inboxDir != previous.inboxDir
        || listener.cfind != previous.cfind
        || listener.cget != previous.cget
        || listener.tls != previous.tls
        || tuning() != tuningBefore
        || (listener.tls && (listener.tlsPort != previous.tlsPort || listener.tlsAeTitle != previous.tlsAeTitle
                             || listener.security.tlsCertificate != previous.security.tlsCertificate
                             || listener.security.tlsTrusted != previous.security.tlsTrusted
                             || listener.security.tlsCiphers != previous.security.tlsCiphers
                             || listener.security.tlsVerify != previous.security.tlsVerify
                             || listener.security.tlsDhFile != previous.security.tlsDhFile))
        || activate != settings.value(QStringLiteral("listener/wasActive"), true).toBool()
        || (m_listener && m_listener->isRunning() != activate);
    settings.setValue(QStringLiteral("listener/wasActive"), activate);
    if (m_listener) {
        m_listener->setSettings(listener);
        m_listener->saveSettings();
        if (!activate && m_listener->isRunning())
            m_listener->stop();
    }

    if (!applyNodesFromTable())
        return false;

    settings.setValue(QStringLiteral("print/format"), m_printFormat->currentIndex());
    settings.setValue(QStringLiteral("print/orientation"), m_printOrientation->currentIndex());
    settings.setValue(QStringLiteral("print/filmSize"), m_printFilmSize->currentIndex());
    settings.setValue(QStringLiteral("print/destination"), m_printDestination->currentIndex());
    settings.setValue(QStringLiteral("print/priority"), m_printPriority->currentIndex());
    settings.setValue(QStringLiteral("print/medium"), m_printMedium->currentIndex());
    settings.setValue(QStringLiteral("print/copies"), m_printCopies->value());
    settings.beginWriteArray(QStringLiteral("print/printers"));
    for (int row = 0; row < m_printTable->rowCount(); ++row) {
        settings.setArrayIndex(row);
        settings.setValue(QStringLiteral("name"), itemText(m_printTable, row, 0));
        settings.setValue(QStringLiteral("host"), itemText(m_printTable, row, 1));
        settings.setValue(QStringLiteral("port"), itemText(m_printTable, row, 2).toInt());
        settings.setValue(QStringLiteral("aeTitle"), itemText(m_printTable, row, 3));
    }
    settings.endArray();

    settings.setValue(QStringLiteral("routing/activate"), m_routingActivate->isChecked());
    settings.setValue(QStringLiteral("routing/showErrors"), m_routingShowErrors->isChecked());
    QVector<RoutingRule> rules;
    for (int row = 0; row < m_routingTable->rowCount(); ++row) {
        RoutingRule rule;
        rule.enabled = itemChecked(m_routingTable, row, 0);
        rule.name = itemText(m_routingTable, row, 1);
        rule.destinationNodeName = itemText(m_routingTable, row, 2);
        rule.modalityFilter = itemText(m_routingTable, row, 3);
        if (!rule.name.isEmpty())
            rules.append(rule);
    }
    // Each rule keeps its own tick; routing/activate gates them all in routeFile.
    RoutingRules::instance().setRules(rules);
    if (!m_routingActivate->isChecked())
        RoutingRules::instance().cancelAll();

    for (int row = 0; row < m_podTable->rowCount(); ++row) {
        const QString name = m_podTable->item(row, 1) ? m_podTable->item(row, 1)->data(Qt::UserRole).toString() : QString();
        if (!name.isEmpty())
            settings.setValue(QStringLiteral("pod/%1").arg(name), itemChecked(m_podTable, row, 0));
    }
    return true;
}
