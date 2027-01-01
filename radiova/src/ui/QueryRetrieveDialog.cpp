#include "QueryRetrieveDialog.h"

#include "../core/DatabaseStore.h"
#include "../net/ActivityCenter.h"
#include "../net/DicomRetrieve.h"
#include "../net/PacsNodes.h"
#include "../net/TransferLog.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDate>
#include <QDateEdit>
#include <QDateTime>
#include <QDir>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QPalette>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSet>
#include <QSettings>
#include <QShowEvent>
#include <QSpinBox>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTabBar>
#include <QTableWidget>
#include <QTime>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <memory>

namespace
{
constexpr int StudyRole = Qt::UserRole;
constexpr int SeriesRole = Qt::UserRole + 1;
constexpr int InstanceRole = Qt::UserRole + 2;
constexpr int NodeNameRole = Qt::UserRole + 3;
constexpr int SourceNameRole = Qt::UserRole + 4;

QString displayDate(const QString &dicom)
{
    const QDate date = QDate::fromString(dicom.left(8), QStringLiteral("yyyyMMdd"));
    return date.isValid() ? date.toString(QStringLiteral("dd/MM/yyyy")) : dicom;
}

QString displayTime(const QString &dicom)
{
    const QString digits = dicom.left(6);
    const QTime time = QTime::fromString(digits, QStringLiteral("HHmmss"));
    return time.isValid() ? time.toString(QStringLiteral("hh:mm AP")) : dicom;
}

QString ageYears(const QDate &from, const QDate &to)
{
    if (!from.isValid() || !to.isValid() || to < from)
        return {};
    int years = to.year() - from.year();
    if (to < from.addYears(years))
        --years;
    return QString::number(years);
}

QString displayAge(const RemoteStudy &study)
{
    const QDate birth = QDate::fromString(study.patientBirthDate.left(8), QStringLiteral("yyyyMMdd"));
    const QDate acquired = QDate::fromString(study.studyDate.left(8), QStringLiteral("yyyyMMdd"));
    const QString now = ageYears(birth, QDate::currentDate());
    const QString then = ageYears(birth, acquired.isValid() ? acquired : QDate::currentDate());
    if (!now.isEmpty() && !then.isEmpty())
        return QStringLiteral("%1/%2y").arg(now, then);
    QString age = study.patientAge.trimmed();
    if (age.size() >= 4 && age.at(3).isLetter()) {
        const int years = age.left(3).toInt();
        if (years <= 0)
            return {};
        return QStringLiteral("%1%2").arg(years).arg(age.at(3).toLower());
    }
    return age;
}

QTableWidgetItem *cell(const QString &text)
{
    auto *item = new QTableWidgetItem(text);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    return item;
}

QColor modalityColor(const QString &modality)
{
    const QString code = modality.split(QLatin1Char('\\')).value(0).trimmed().toUpper();
    if (code == QLatin1String("CR"))
        return QColor(QStringLiteral("#e6c84a"));
    if (code == QLatin1String("CT"))
        return QColor(QStringLiteral("#d24b4b"));
    if (code == QLatin1String("MR"))
        return QColor(QStringLiteral("#7a4bb5"));
    if (code == QLatin1String("XA") || code == QLatin1String("RF"))
        return QColor(QStringLiteral("#e08a2c"));
    if (code == QLatin1String("MG"))
        return QColor(QStringLiteral("#d46aa5"));
    if (code == QLatin1String("US"))
        return QColor(QStringLiteral("#3d8fd1"));
    if (code == QLatin1String("NM") || code == QLatin1String("PT"))
        return QColor(QStringLiteral("#5aa36a"));
    if (code == QLatin1String("DX") || code == QLatin1String("DR"))
        return QColor(QStringLiteral("#c9a227"));
    return QColor(QStringLiteral("#555555"));
}

QTreeWidgetItem *studyItemOf(QTreeWidgetItem *item)
{
    while (item && item->parent())
        item = item->parent();
    return item;
}
}

QueryRetrieveDialog::QueryRetrieveDialog(QWidget *parent, DicomListener *listener)
    : QDialog(parent)
    , m_listener(listener)
{
    setWindowTitle(QStringLiteral("DICOM Query/Retrieve"));
    setWindowFlags(Qt::Window);
    resize(1240, 820);
    buildUi();
    loadSettings();
    refreshNodeList();
}

void QueryRetrieveDialog::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(8);

    m_autoPullBar = new QWidget(this);
    m_autoPullBar->setObjectName(QStringLiteral("autoPullBar"));
    auto *autoPullLayout = new QHBoxLayout(m_autoPullBar);
    autoPullLayout->setContentsMargins(10, 8, 10, 8);
    autoPullLayout->setSpacing(10);
    auto *autoPullText = new QVBoxLayout();
    autoPullText->setSpacing(2);
    m_autoPullStatus = new QLabel(m_autoPullBar);
    m_autoPullStatus->setObjectName(QStringLiteral("autoPullStatus"));
    m_autoPullSettings = new QLabel(m_autoPullBar);
    m_autoPullSettings->setObjectName(QStringLiteral("autoPullSettings"));
    m_autoPullSettings->setWordWrap(true);
    autoPullText->addWidget(m_autoPullStatus);
    autoPullText->addWidget(m_autoPullSettings);
    m_autoPullToggle = new QPushButton(m_autoPullBar);
    m_autoPullSettingsButton = new QPushButton(QStringLiteral("Auto Pull settings"), m_autoPullBar);
    autoPullLayout->addLayout(autoPullText, 1);
    autoPullLayout->addWidget(m_autoPullToggle);
    autoPullLayout->addWidget(m_autoPullSettingsButton);
    connect(m_autoPullToggle, &QPushButton::clicked, this, [this]() {
        if (QSettings().value(QStringLiteral("autoquery/running"), false).toBool())
            emit autoQueryStopRequested();
        else
            emit autoQueryStartRequested();
    });
    connect(m_autoPullSettingsButton, &QPushButton::clicked, this, &QueryRetrieveDialog::autoQuerySettingsRequested);
    layout->addWidget(m_autoPullBar);

    m_searchTabs = new QTabBar(this);
    m_searchTabs->setExpanding(false);
    m_searchTabs->setDrawBase(false);
    for (const QString &name : {QStringLiteral("Name"), QStringLiteral("Patient ID"), QStringLiteral("Accession Number"),
                                QStringLiteral("Birthdate"), QStringLiteral("Description"), QStringLiteral("Body Part"),
                                QStringLiteral("Referring Physician"), QStringLiteral("Comments"), QStringLiteral("Institution"),
                                QStringLiteral("Custom DICOM field"), QStringLiteral("Status"), QStringLiteral("WorkList Status"),
                                QStringLiteral("Study UID")})
        m_searchTabs->addTab(name);
    connect(m_searchTabs, &QTabBar::currentChanged, this, &QueryRetrieveDialog::searchFieldChanged);
    layout->addWidget(m_searchTabs);

    auto *searchRow = new QHBoxLayout();
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText(QStringLiteral("Patient Name"));
    m_searchEdit->setClearButtonEnabled(true);
    m_addToQuery = new QCheckBox(QStringLiteral("Add '*' to the query"), this);
    m_addToQuery->setChecked(true);
    searchRow->addWidget(m_searchEdit, 1);
    searchRow->addWidget(m_addToQuery);
    layout->addLayout(searchRow);

    auto *top = new QHBoxLayout();
    auto *nodesCol = new QVBoxLayout();
    auto *nodesLabel = new QLabel(QStringLiteral("DICOM Nodes:"), this);
    auto *nodesHint = new QLabel(QStringLiteral("Drag sources into the priority order for retrieving"), this);
    nodesHint->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    nodesHint->setMinimumWidth(0);
    nodesHint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *nodesHead = new QHBoxLayout();
    nodesHead->addWidget(nodesLabel);
    nodesHead->addWidget(nodesHint, 1);
    nodesCol->addLayout(nodesHead);
    m_nodes = new QTableWidget(this);
    m_nodes->setColumnCount(4);
    m_nodes->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Address"), QStringLiteral("Retrieve"), QStringLiteral("Auto Pull")});
    m_nodes->horizontalHeader()->setStretchLastSection(false);
    m_nodes->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_nodes->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_nodes->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_nodes->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_nodes->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_nodes->setSelectionMode(QAbstractItemView::SingleSelection);
    m_nodes->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_nodes->verticalHeader()->setVisible(false);
    m_nodes->setMinimumHeight(132);
    m_nodes->setDragDropMode(QAbstractItemView::InternalMove);
    connect(&PacsNodes::instance(), &PacsNodes::nodesChanged, this, &QueryRetrieveDialog::refreshNodeList);
    connect(m_nodes, &QTableWidget::cellDoubleClicked, this, [this](int, int) { verifyNode(); });
    nodesCol->addWidget(m_nodes, 1);
    top->addLayout(nodesCol, 3);

    auto *dateCol = new QVBoxLayout();
    m_anyDate = new QRadioButton(QStringLiteral("Any date"), this);
    m_anyDate->setChecked(true);
    m_hoursDate = new QRadioButton(QStringLiteral("Hours:"), this);
    m_hoursCombo = new QComboBox(this);
    m_daysDate = new QRadioButton(QStringLiteral("Days:"), this);
    m_daysCombo = new QComboBox(this);
    m_rangeDate = new QRadioButton(QStringLiteral("Date range:"), this);
    m_rangeCombo = new QComboBox(this);
    m_monthsDate = new QRadioButton(QStringLiteral("Months:"), this);
    m_monthsCombo = new QComboBox(this);
    m_onDate = new QRadioButton(QStringLiteral("On Date:"), this);
    m_onDateEdit = new QDateEdit(QDate::currentDate(), this);
    m_onDateEdit->setCalendarPopup(true);
    m_onDateEdit->setDisplayFormat(QStringLiteral("dd/MM/yyyy"));
    m_intervalDate = new QRadioButton(QStringLiteral("Interval:"), this);
    m_intervalFrom = new QDateEdit(QDate::currentDate(), this);
    m_intervalTo = new QDateEdit(QDate::currentDate(), this);
    m_intervalFrom->setCalendarPopup(true);
    m_intervalTo->setCalendarPopup(true);
    m_intervalFrom->setDisplayFormat(QStringLiteral("dd/MM/yyyy"));
    m_intervalTo->setDisplayFormat(QStringLiteral("dd/MM/yyyy"));
    auto *dateGroup = new QButtonGroup(this);
    for (QRadioButton *button : {m_anyDate, m_hoursDate, m_daysDate, m_rangeDate, m_monthsDate, m_onDate, m_intervalDate}) {
        dateGroup->addButton(button);
        button->setMinimumWidth(108);
    }
    auto addDateRow = [&](QRadioButton *radio, QWidget *field, QWidget *field2 = nullptr) {
        auto *row = new QHBoxLayout();
        row->addWidget(radio);
        if (field)
            row->addWidget(field, 1);
        if (field2)
            row->addWidget(field2, 1);
        dateCol->addLayout(row);
    };
    dateCol->addWidget(m_anyDate);
    addDateRow(m_hoursDate, m_hoursCombo);
    addDateRow(m_daysDate, m_daysCombo);
    addDateRow(m_rangeDate, m_rangeCombo);
    addDateRow(m_monthsDate, m_monthsCombo);
    addDateRow(m_onDate, m_onDateEdit);
    addDateRow(m_intervalDate, m_intervalFrom, m_intervalTo);
    dateCol->addStretch(1);
    top->addLayout(dateCol, 2);

    auto *modGrid = new QGridLayout();
    modGrid->setHorizontalSpacing(3);
    modGrid->setVerticalSpacing(2);
    const QStringList left = {QStringLiteral("CR"), QStringLiteral("CT"), QStringLiteral("MG"), QStringLiteral("XA"),
                              QStringLiteral("RF"), QStringLiteral("NM"), QStringLiteral("DX"), QStringLiteral("ES"),
                              QStringLiteral("PT"), QStringLiteral("SR"), QStringLiteral("BMD")};
    const QStringList right = {QStringLiteral("SC"), QStringLiteral("MR"), QStringLiteral("AU"), QStringLiteral("OT"),
                               QStringLiteral("RG"), QStringLiteral("DR"), QStringLiteral("XC"), QStringLiteral("VL"),
                               QStringLiteral("US"), QStringLiteral("PX"), QStringLiteral("ECG")};
    for (int row = 0; row < left.size(); ++row) {
        for (int col = 0; col < 2; ++col) {
            const QString modality = col == 0 ? left.at(row) : right.at(row);
            auto *button = new QPushButton(modality, this);
            button->setCheckable(true);
            button->setFixedSize(34, 18);
            const QColor color = modalityColor(modality);
            button->setStyleSheet(QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid #8a8a8a; border-radius: 2px; padding: 0; font-size: 9px; font-weight: 700; }"
                                                 "QPushButton:checked { border: 2px solid #111111; }")
                                      .arg(color.name(), color.lightness() > 150 ? QStringLiteral("#111111") : QStringLiteral("#ffffff")));
            m_modalityButtons.append(button);
            modGrid->addWidget(button, row, col);
        }
    }
    top->addLayout(modGrid);
    layout->addLayout(top);

    m_localScpPortEdit = new QSpinBox(this);
    m_localScpPortEdit->setRange(1, 65535);
    m_localScpPortEdit->hide();

    auto *actionRow = new QHBoxLayout();
    m_retrieveTo = new QComboBox(this);
    m_verifyButton = new QPushButton(QStringLiteral("Verify"), this);
    m_verifyButton->hide();
    m_queryButton = new QPushButton(QStringLiteral("Query"), this);
    m_queryButton->setObjectName(QStringLiteral("queryPrimary"));
    m_queryButton->setDefault(true);
    m_queryPatientButton = new QPushButton(QStringLiteral("Query Patient"), this);
    m_retrieveButton = new QPushButton(QStringLiteral("Retrieve"), this);
    m_retrieveButton->setObjectName(QStringLiteral("retrievePrimary"));
    m_clearButton = new QPushButton(QStringLiteral("Clear"), this);
    m_dontRefresh = new QCheckBox(QStringLiteral("Don't refresh"), this);
    connect(m_verifyButton, &QPushButton::clicked, this, &QueryRetrieveDialog::verifyNode);
    connect(m_queryButton, &QPushButton::clicked, this, &QueryRetrieveDialog::queryStudies);
    connect(m_queryPatientButton, &QPushButton::clicked, this, &QueryRetrieveDialog::queryPatient);
    connect(m_retrieveButton, &QPushButton::clicked, this, &QueryRetrieveDialog::retrieveSelected);
    connect(m_clearButton, &QPushButton::clicked, this, &QueryRetrieveDialog::clearResults);
    actionRow->addWidget(new QLabel(QStringLiteral("Retrieve to:"), this));
    actionRow->addWidget(m_retrieveTo, 1);
    actionRow->addStretch(1);
    actionRow->addWidget(m_queryButton);
    actionRow->addWidget(m_queryPatientButton);
    actionRow->addWidget(m_retrieveButton);
    actionRow->addWidget(m_clearButton);
    actionRow->addWidget(m_dontRefresh);
    layout->addLayout(actionRow);

    auto *filterRow = new QHBoxLayout();
    m_filterResults = new QLineEdit(this);
    m_filterResults->setPlaceholderText(QStringLiteral("Search"));
    m_filterResults->setClearButtonEnabled(true);
    m_autoRetrieve = new QCheckBox(QStringLiteral("Auto-Retrieve studies that already have local images"), this);
    connect(m_filterResults, &QLineEdit::textChanged, this, &QueryRetrieveDialog::filterResults);
    filterRow->addWidget(new QLabel(QStringLiteral("Filter results:"), this));
    filterRow->addWidget(m_filterResults, 1);
    filterRow->addWidget(m_autoRetrieve);
    layout->addLayout(filterRow);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->hide();
    layout->addWidget(m_status);

    m_results = new QTreeWidget(this);
    m_results->setHeaderLabels({QString(), QStringLiteral("Patient name"), QString(), QStringLiteral("Patient ID"),
                                QStringLiteral("Date of Birth"), QStringLiteral("Age"), QStringLiteral("Study Description"),
                                QStringLiteral("Modality"), QStringLiteral("# im"), QStringLiteral("Date"), QStringLiteral("Time")});
    m_results->header()->setVisible(true);
    m_results->header()->setMinimumHeight(24);
    m_results->header()->setStretchLastSection(false);
    m_results->header()->setSectionResizeMode(6, QHeaderView::Stretch);
    m_results->setColumnWidth(1, 180);
    m_results->setColumnWidth(3, 110);
    m_results->setColumnWidth(4, 100);
    m_results->setColumnWidth(5, 64);
    m_results->setColumnWidth(7, 72);
    m_results->setColumnWidth(8, 52);
    m_results->setColumnWidth(9, 92);
    m_results->setColumnWidth(10, 80);
    m_results->setAlternatingRowColors(true);
    m_results->setUniformRowHeights(true);
    m_results->setRootIsDecorated(true);
    m_results->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_results->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_results->setColumnWidth(0, 18);
    m_results->setColumnWidth(2, 22);
    connect(m_results, &QTreeWidget::itemExpanded, this, &QueryRetrieveDialog::loadChildren);
    layout->addWidget(m_results, 1);

    auto *bottom = new QHBoxLayout();
    m_keepOnTop = new QCheckBox(QStringLiteral("Keep this window on top of all other windows"), this);
    connect(m_keepOnTop, &QCheckBox::toggled, this, &QueryRetrieveDialog::keepOnTopChanged);
    m_countLabel = new QLabel(this);
    m_countLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_footerNode = new QLabel(this);
    m_footerNode->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    m_progress->setFixedWidth(120);
    m_progress->setFixedHeight(14);
    m_progress->hide();
    auto *bottomRight = new QVBoxLayout();
    bottomRight->setSpacing(0);
    bottomRight->addWidget(m_countLabel);
    bottomRight->addWidget(m_footerNode);
    bottom->addWidget(m_keepOnTop);
    bottom->addStretch(1);
    bottom->addWidget(m_progress);
    bottom->addLayout(bottomRight);
    layout->addLayout(bottom);

    QPalette light = palette();
    light.setColor(QPalette::Window, QColor(QStringLiteral("#ececec")));
    light.setColor(QPalette::WindowText, QColor(QStringLiteral("#111111")));
    light.setColor(QPalette::Button, QColor(QStringLiteral("#f7f7f7")));
    light.setColor(QPalette::ButtonText, QColor(QStringLiteral("#111111")));
    light.setColor(QPalette::Base, QColor(QStringLiteral("#ffffff")));
    light.setColor(QPalette::AlternateBase, QColor(QStringLiteral("#f4f4f4")));
    light.setColor(QPalette::Text, QColor(QStringLiteral("#111111")));
    light.setColor(QPalette::PlaceholderText, QColor(QStringLiteral("#666666")));
    light.setColor(QPalette::Highlight, QColor(QStringLiteral("#2f66c4")));
    light.setColor(QPalette::HighlightedText, QColor(QStringLiteral("#ffffff")));
    setPalette(light);
    setAutoFillBackground(true);
    m_results->setPalette(light);
    m_nodes->setPalette(light);
    setStyleSheet(QStringLiteral(R"(
        QDialog { background: #ececec; color: #111111; }
        QLabel, QRadioButton, QCheckBox { color: #111111; }
        QRadioButton, QCheckBox { spacing: 5px; }
        QRadioButton::indicator, QCheckBox::indicator { width: 13px; height: 13px; border: 1px solid #6a6a6a; background: #ffffff; }
        QRadioButton::indicator { border-radius: 7px; }
        QRadioButton::indicator:checked, QCheckBox::indicator:checked { background: #2f66c4; border-color: #1f4f9a; }
        QCheckBox::indicator:checked { image: none; }
        QTabBar::tab { background: #e4e4e4; color: #222222; border: 1px solid #bdbdbd; border-bottom: 0; padding: 3px 8px; margin-right: 1px; font-size: 11px; }
        QTabBar::tab:selected { background: #ffffff; font-weight: 600; }
        QLineEdit, QComboBox, QDateEdit, QSpinBox, QTableWidget, QTreeWidget {
            background: white; alternate-background-color: #f4f4f4; color: #111111; border: 1px solid #ababab;
            selection-background-color: #2f66c4; selection-color: white;
        }
        QTreeWidget::item { color: #111111; }
        QTreeWidget::item:alternate { background: #f4f4f4; color: #111111; }
        QTreeWidget::item:selected { background: #2f66c4; color: white; }
        QHeaderView::section { background: #e4e4e4; color: #111111; border: 0; border-right: 1px solid #c9c9c9; padding: 4px 6px; font-weight: 600; }
        QPushButton { background: #f7f7f7; color: #111111; border: 1px solid #a9a9a9; border-radius: 3px; padding: 4px 10px; }
        QPushButton:disabled { background: #eeeeee; color: #888888; }
        QPushButton#queryPrimary, QPushButton#retrievePrimary { background: #2f66c4; color: #ffffff; border-color: #1f4f9a; font-weight: 600; }
        QPushButton#queryPrimary:disabled, QPushButton#retrievePrimary:disabled { background: #9bb3d9; color: #f4f4f4; border-color: #9bb3d9; }
        QWidget#autoPullBar { background: #ffffff; border: 1px solid #c8c8c8; }
        QLabel#autoPullStatus { color: #111111; font-size: 12px; font-weight: 700; }
        QLabel#autoPullSettings { color: #333333; font-size: 11px; }
        QScrollBar:vertical { background: #f0f0f0; width: 14px; margin: 0; border: 0; }
        QScrollBar:horizontal { background: #f0f0f0; height: 14px; margin: 0; border: 0; }
        QScrollBar::handle:vertical, QScrollBar::handle:horizontal { background: #b8b8b8; border-radius: 4px; min-height: 24px; min-width: 24px; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical, QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { height: 0; width: 0; background: none; border: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical, QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: #f0f0f0; }
    )"));
    updateDateChoices();
    refreshAutoPullPanel();
}

void QueryRetrieveDialog::updateDateChoices()
{
    const QDate today = QDate::currentDate();
    const QTime now = QTime::currentTime();
    const auto stamp = [](const QDate &date) { return date.toString(QStringLiteral("dd/MM/yyyy")); };
    m_hoursCombo->clear();
    const QList<int> minutes = {10, 30, 60, 120, 180, 360, 480, 720, 1440};
    for (int value : minutes) {
        const QTime start = now.addSecs(-value * 60);
        const QString label = value < 60 ? QStringLiteral("%1 minutes").arg(value)
                                         : (value == 60 ? QStringLiteral("1 hour") : QStringLiteral("%1 hours").arg(value / 60));
        m_hoursCombo->addItem(QStringLiteral("%1 : %2 → now").arg(label, start.toString(QStringLiteral("h:mm AP"))), value);
    }
    m_hoursCombo->setCurrentIndex(0);
    m_daysCombo->clear();
    m_daysCombo->addItem(QStringLiteral("Today : %1").arg(stamp(today)), today);
    m_daysCombo->addItem(QStringLiteral("Yesterday : %1").arg(stamp(today.addDays(-1))), today.addDays(-1));
    m_daysCombo->addItem(QStringLiteral("Day Before Yesterday : %1").arg(stamp(today.addDays(-2))), today.addDays(-2));
    m_rangeCombo->clear();
    const int mondayOffset = today.dayOfWeek() == 1 ? 7 : today.dayOfWeek() - 1;
    m_rangeCombo->addItem(QStringLiteral("Last Monday : %1").arg(stamp(today.addDays(-mondayOffset))), today.addDays(-mondayOffset));
    m_rangeCombo->addItem(QStringLiteral("Last 2 days : %1").arg(stamp(today.addDays(-1))), today.addDays(-1));
    m_rangeCombo->addItem(QStringLiteral("Last 7 days : %1").arg(stamp(today.addDays(-6))), today.addDays(-6));
    m_monthsCombo->clear();
    m_monthsCombo->addItem(QStringLiteral("One Month : %1 → now").arg(stamp(today.addMonths(-1))), 1);
    m_monthsCombo->addItem(QStringLiteral("2 Months : %1 → now").arg(stamp(today.addMonths(-2))), 2);
    m_monthsCombo->addItem(QStringLiteral("3 Months : %1 → now").arg(stamp(today.addMonths(-3))), 3);
    m_monthsCombo->addItem(QStringLiteral("One Year : %1 → now").arg(stamp(today.addYears(-1))), 12);
}

void QueryRetrieveDialog::setPreferredNode(const QString &name)
{
    m_preferredNode = name;
    applyPreferredNode();
}

void QueryRetrieveDialog::setPatientFilter(const QString &patientName, const QString &patientId)
{
    m_patientName = patientName;
    m_patientId = patientId;
    if (!patientName.isEmpty()) {
        m_searchTabs->setCurrentIndex(0);
        m_searchEdit->setText(patientName);
    } else if (!patientId.isEmpty()) {
        m_searchTabs->setCurrentIndex(1);
        m_searchEdit->setText(patientId);
    }
}

QString QueryRetrieveDialog::searchFieldName() const
{
    return m_searchTabs ? m_searchTabs->tabText(m_searchTabs->currentIndex()) : QStringLiteral("Name");
}

void QueryRetrieveDialog::searchFieldChanged(int)
{
    const QString field = searchFieldName();
    m_searchEdit->setPlaceholderText(field == QLatin1String("Name") ? QStringLiteral("Patient Name") : field);
}

void QueryRetrieveDialog::applyPreferredNode()
{
    if (m_preferredNode.isEmpty() || !m_nodes)
        return;
    for (int row = 0; row < m_nodes->rowCount(); ++row) {
        if (m_nodes->item(row, 0) && m_nodes->item(row, 0)->data(NodeNameRole).toString() == m_preferredNode) {
            m_nodes->selectRow(row);
            return;
        }
    }
}

void QueryRetrieveDialog::refreshLocalStudyIds()
{
    m_localStudyIds.clear();
    DatabaseStore store(QStringLiteral("radiova-qr-local"));
    if (!store.open())
        return;
    for (const StudyRecord &record : store.loadSeries()) {
        if (!record.studyInstanceUid.isEmpty())
            m_localStudyIds.insert(record.studyInstanceUid);
    }
}

void QueryRetrieveDialog::refreshNodeList()
{
    const QString previous = savedNode().name;
    m_nodes->setRowCount(0);
    QVector<PacsNode> nodes = PacsNodes::instance().queryNodes();
    if (nodes.isEmpty()) {
        QSettings settings;
        PacsNode fallback;
        fallback.name = settings.value(QStringLiteral("pacs/calledAe")).toString();
        fallback.aeTitle = fallback.name;
        fallback.host = settings.value(QStringLiteral("pacs/host")).toString();
        fallback.port = settings.value(QStringLiteral("pacs/port"), 104).toInt();
        fallback.qr = true;
        if (!fallback.host.trimmed().isEmpty() && !fallback.aeTitle.trimmed().isEmpty())
            nodes.append(fallback);
    }
    for (const PacsNode &node : nodes) {
        const int row = m_nodes->rowCount();
        m_nodes->insertRow(row);
        auto *name = cell(node.name);
        name->setData(NodeNameRole, node.name);
        name->setFlags(name->flags() | Qt::ItemIsUserCheckable);
        name->setCheckState(Qt::Checked);
        m_nodes->setItem(row, 0, name);
        m_nodes->setItem(row, 1, cell(QStringLiteral("%1:%2").arg(node.host).arg(node.port)));
        const QStringList modes = PacsNodes::retrieveModeNames();
        const QString mode = (node.retrieveMode >= 0 && node.retrieveMode < modes.size())
                                 ? modes.at(node.retrieveMode)
                                 : QStringLiteral("C-MOVE");
        m_nodes->setItem(row, 2, cell(mode));
        m_nodes->setItem(row, 3, cell(QString()));
    }
    refreshAutoPullColumn();
    int select = 0;
    const QString want = m_preferredNode.isEmpty() ? previous : m_preferredNode;
    for (int row = 0; row < m_nodes->rowCount(); ++row) {
        if (m_nodes->item(row, 0)->data(NodeNameRole).toString() == want)
            select = row;
    }
    if (m_nodes->rowCount() > 0)
        m_nodes->selectRow(select);
}

void QueryRetrieveDialog::verifyNode()
{
    if (currentNode().host.trimmed().isEmpty() || currentNode().calledAeTitle.trimmed().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Verify"),
                             QStringLiteral("Select a DICOM node before verifying."));
        return;
    }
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

void QueryRetrieveDialog::setBusy(bool busy, const QString &activityTitle)
{
    m_busy = busy;
    for (QPushButton *button : {m_queryButton, m_queryPatientButton, m_retrieveButton, m_clearButton})
        button->setEnabled(!busy);
    if (m_progress)
        m_progress->setVisible(busy);
    if (busy) {
        if (!m_activityId.isEmpty())
            ActivityCenter::instance().end(m_activityId);
        m_activityId = ActivityCenter::instance().begin(activityTitle);
        ActivityCenter::instance().setDetail(m_activityId, QStringLiteral("Talking to the PACS"));
    } else if (!m_activityId.isEmpty()) {
        ActivityCenter::instance().end(m_activityId);
        m_activityId.clear();
    }
}

void QueryRetrieveDialog::showStudies(const QVector<RemoteStudy> &studies)
{
    refreshLocalStudyIds();
    m_results->clear();
    int images = 0;
    const QString modalityWanted = selectedModalityFilter();
    const QStringList wanted = modalityWanted.split(QLatin1Char('\\'), Qt::SkipEmptyParts);
    for (const RemoteStudy &study : studies) {
        if (!wanted.isEmpty()) {
            bool hit = false;
            for (const QString &one : wanted)
                hit = hit || study.modalities.contains(one, Qt::CaseInsensitive);
            if (!hit)
                continue;
        }
        if (searchFieldName() == QStringLiteral("Description") || searchFieldName() == QStringLiteral("Body Part")
            || searchFieldName() == QStringLiteral("Status") || searchFieldName() == QStringLiteral("WorkList Status")
            || searchFieldName() == QStringLiteral("Custom DICOM field")) {
            QString text = m_searchEdit->text().trimmed();
            if (text.endsWith(QLatin1Char('*')))
                text.chop(1);
            if (!text.isEmpty() && searchFieldName() == QStringLiteral("Description")
                && !study.studyDescription.contains(text, Qt::CaseInsensitive))
                continue;
        }
        const bool local = m_localStudyIds.contains(study.studyInstanceUid);
        auto *item = new QTreeWidgetItem(m_results, {QString(), study.patientName, local ? QStringLiteral("↓") : QString(),
                                                     study.patientId, displayDate(study.patientBirthDate), displayAge(study),
                                                     study.studyDescription, study.modalities, study.instanceCount,
                                                     displayDate(study.studyDate), displayTime(study.studyTime)});
        item->setData(0, StudyRole, study.studyInstanceUid);
        item->setData(0, SourceNameRole, m_queriedSaved.name);
        item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
        for (int column = 0; column < m_results->columnCount(); ++column)
            item->setForeground(column, QColor(QStringLiteral("#111111")));
        const QColor color = modalityColor(study.modalities);
        item->setBackground(7, color);
        item->setForeground(7, color.lightness() > 150 ? QColor(Qt::black) : QColor(Qt::white));
        if (local)
            item->setForeground(2, QColor(QStringLiteral("#1f9d3a")));
        images += study.instanceCount.toInt();
    }
    for (int column = 0; column < m_results->columnCount(); ++column) {
        if (column != 6)
            m_results->resizeColumnToContents(column);
    }
    m_countLabel->setText(QStringLiteral("%1 studies / %2 images / %3")
                              .arg(m_results->topLevelItemCount())
                              .arg(images)
                              .arg(QTime::currentTime().toString(QStringLiteral("hh:mm:ss AP"))));
    const PacsNode node = m_queriedSaved.name.isEmpty() ? savedNode() : m_queriedSaved;
    m_footerNode->setText(QStringLiteral("%1 - %2:%3")
                              .arg(node.name, node.host)
                              .arg(node.port));
    filterResults(m_filterResults->text());
    if (m_results->topLevelItemCount() == 0) {
        m_status->setText(QStringLiteral("The PACS query succeeded but returned no matching studies."));
        m_status->show();
    }
}

void QueryRetrieveDialog::queryPatient()
{
    emit queryPatientRequested();
    queryStudies();
}

void QueryRetrieveDialog::queryStudies()
{
    if (m_busy)
        return;
    QVector<PacsNode> nodes = checkedNodes();
    if (nodes.isEmpty() && !savedNode().name.isEmpty())
        nodes.append(savedNode());
    if (nodes.isEmpty() || nodes.first().host.trimmed().isEmpty() || nodes.first().aeTitle.trimmed().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Query"),
                             QStringLiteral("Select a DICOM node before querying."));
        return;
    }
    saveSettings();
    updateDateChoices();
    const StudyQueryFilter filter = currentFilter();
    const QString calling = m_listener ? m_listener->settings().aeTitle : QStringLiteral("RADIOVA");
    if (m_status)
        m_status->hide();
    setBusy(true, QStringLiteral("Querying %1").arg(nodes.first().aeTitle.isEmpty() ? nodes.first().host : nodes.first().aeTitle));
    TransferLog::instance().info(QStringLiteral("C-FIND %1").arg(nodes.first().aeTitle),
                                 QStringLiteral("Query"), nodes.first().aeTitle, QStringLiteral("In progress"));

    struct Hit {
        RemoteStudy study;
        PacsNode node;
    };
    struct Outcome {
        bool ok = false;
        QString error;
        QString warning;
        QVector<Hit> hits;
        PacsNode lastNode;
    };
    auto outcome = std::make_shared<Outcome>();
    auto *watcher = new QFutureWatcher<void>(this);
    QPointer<QueryRetrieveDialog> self(this);
    connect(watcher, &QFutureWatcher<void>::finished, this, [this, self, watcher, outcome]() {
        watcher->deleteLater();
        if (!self)
            return;
        setBusy(false);
        if (!outcome->ok) {
            TransferLog::instance().error(outcome->error, QStringLiteral("Query"), outcome->lastNode.aeTitle, QStringLiteral("Failed"));
            QMessageBox::warning(this, QStringLiteral("C-FIND failed"), outcome->error);
            return;
        }
        TransferLog::instance().info(QStringLiteral("C-FIND found %1 studies").arg(outcome->hits.size()),
                                     QStringLiteral("Query"), outcome->lastNode.aeTitle, QStringLiteral("Success"));
        m_queriedSaved = outcome->lastNode;
        m_queriedNode = outcome->lastNode.toDicomNode(m_listener ? m_listener->settings().aeTitle : QStringLiteral("RADIOVA"));
        QVector<RemoteStudy> studies;
        studies.reserve(outcome->hits.size());
        for (const Hit &hit : outcome->hits)
            studies.append(hit.study);
        showStudies(studies);
        for (int i = 0; i < m_results->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = m_results->topLevelItem(i);
            const QString uid = item->data(0, StudyRole).toString();
            for (const Hit &hit : outcome->hits) {
                if (hit.study.studyInstanceUid == uid) {
                    item->setData(0, SourceNameRole, hit.node.name);
                    break;
                }
            }
        }
        if (!outcome->warning.isEmpty())
            QMessageBox::warning(this, QStringLiteral("C-FIND failed"), outcome->warning);
        if (m_autoRetrieve->isChecked() && m_results->topLevelItemCount() > 0) {
            m_results->clearSelection();
            int localRows = 0;
            for (int i = 0; i < m_results->topLevelItemCount(); ++i) {
                QTreeWidgetItem *item = m_results->topLevelItem(i);
                const QString uid = item->data(0, StudyRole).toString();
                if (!m_localStudyIds.contains(uid))
                    continue;
                item->setSelected(true);
                ++localRows;
            }
            if (localRows > 0)
                retrieveSelected();
        }
    });
    watcher->setFuture(QtConcurrent::run([nodes, filter, calling, outcome]() {
        QStringList failures;
        bool anyOk = false;
        for (const PacsNode &saved : nodes) {
            outcome->lastNode = saved;
            QVector<RemoteStudy> found;
            QString error;
            if (!DicomNetworkClient::findStudies(saved.toDicomNode(calling), filter, found, &error)) {
                failures << QStringLiteral("%1: %2").arg(saved.name, error);
                continue;
            }
            anyOk = true;
            outcome->lastNode = saved;
            for (const RemoteStudy &study : found)
                outcome->hits.append({study, saved});
        }
        if (!anyOk) {
            outcome->ok = false;
            outcome->error = failures.join(QLatin1Char('\n'));
            return;
        }
        outcome->ok = true;
        outcome->warning = failures.join(QLatin1Char('\n'));
    }));
}

void QueryRetrieveDialog::clearResults()
{
    m_results->clear();
    m_filterResults->clear();
    m_countLabel->clear();
    m_footerNode->clear();
    if (m_status)
        m_status->hide();
}

void QueryRetrieveDialog::filterResults(const QString &text)
{
    const QString needle = text.trimmed();
    for (int i = 0; i < m_results->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_results->topLevelItem(i);
        bool match = needle.isEmpty();
        for (int column = 0; !match && column < item->columnCount(); ++column)
            match = item->text(column).contains(needle, Qt::CaseInsensitive);
        item->setHidden(!match);
    }
}

void QueryRetrieveDialog::keepOnTopChanged(bool on)
{
    const bool visible = isVisible();
    setWindowFlag(Qt::WindowStaysOnTopHint, on);
    if (visible)
        show();
}

void QueryRetrieveDialog::loadChildren(QTreeWidgetItem *item)
{
    if (item->childCount() > 0 || !item->data(0, InstanceRole).toString().isEmpty())
        return;
    const QString study = item->data(0, StudyRole).toString();
    const QString series = item->data(0, SeriesRole).toString();
    const PacsNode saved = nodeNamed(studyItemOf(item)->data(0, SourceNameRole).toString());
    const DicomNode node = saved.name.isEmpty() ? m_queriedNode
                                                : saved.toDicomNode(m_listener ? m_listener->settings().aeTitle : QStringLiteral("RADIOVA"));
    QString error;
    bool ok = false;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    if (series.isEmpty()) {
        QVector<RemoteSeries> found;
        ok = DicomNetworkClient::findSeries(node, study, found, &error);
        for (const RemoteSeries &one : found) {
            auto *child = new QTreeWidgetItem(item, {QString(), QStringLiteral("Series %1").arg(one.seriesNumber), QString(),
                                                     QString(), QString(), QString(), one.description, one.modality, one.instanceCount,
                                                     displayDate(one.date), QString()});
            child->setData(0, StudyRole, study);
            child->setData(0, SeriesRole, one.seriesInstanceUid);
            child->setData(0, SourceNameRole, saved.name);
            child->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
            for (int column = 0; column < m_results->columnCount(); ++column)
                child->setForeground(column, QColor(QStringLiteral("#111111")));
        }
    } else {
        QVector<RemoteInstance> found;
        ok = DicomNetworkClient::findInstances(node, study, series, found, &error);
        for (const RemoteInstance &one : found) {
            auto *child = new QTreeWidgetItem(item, {QString(), QStringLiteral("Image %1").arg(one.instanceNumber), QString(),
                                                     QString(), QString(), QString(), QString(), QString(), QString(), QString(), QString()});
            child->setData(0, StudyRole, study);
            child->setData(0, SeriesRole, series);
            child->setData(0, InstanceRole, one.sopInstanceUid);
            child->setData(0, SourceNameRole, saved.name);
            for (int column = 0; column < m_results->columnCount(); ++column)
                child->setForeground(column, QColor(QStringLiteral("#111111")));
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

QVector<RetrieveTarget> QueryRetrieveDialog::selectedTargets() const
{
    QVector<RetrieveTarget> targets;
    QMap<QString, int> images;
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
    if (m_busy)
        return;
    struct Job {
        RetrieveTarget target;
        PacsNode node;
    };
    QVector<Job> jobs;
    QMap<QString, int> images;
    for (QTreeWidgetItem *item : m_results->selectedItems()) {
        bool covered = false;
        for (QTreeWidgetItem *up = item->parent(); up; up = up->parent())
            covered = covered || up->isSelected();
        if (covered)
            continue;
        const QString study = item->data(0, StudyRole).toString();
        const QString series = item->data(0, SeriesRole).toString();
        const QString instance = item->data(0, InstanceRole).toString();
        PacsNode node = nodeNamed(studyItemOf(item)->data(0, SourceNameRole).toString());
        if (node.name.isEmpty())
            node = m_queriedSaved.name.isEmpty() ? savedNode() : m_queriedSaved;
        if (instance.isEmpty()) {
            jobs.append({RetrieveTarget(study, series), node});
        } else if (images.contains(series)) {
            jobs[images.value(series)].target.instances << instance;
        } else {
            images.insert(series, int(jobs.size()));
            jobs.append({RetrieveTarget(study, series, {instance}), node});
        }
    }
    if (jobs.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Nothing selected"), QStringLiteral("Select studies, series or images before retrieving."));
        return;
    }

    saveSettings();
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString fallbackDir = QDir(root).filePath(QStringLiteral("incoming/%1").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmsszzz"))));
    const PacsNode first = jobs.first().node;
    const bool listenerRunning = m_listener && m_listener->isListening();
    const QString destinationAe = m_listener ? m_listener->settings().aeTitle : QStringLiteral("RADIOVA");
    const int destinationPort = m_listener ? m_listener->settings().port : m_localScpPortEdit->value();
    const int localScpPort = m_localScpPortEdit->value();
    const QString inbox = listenerRunning ? m_listener->inboxDir() : fallbackDir;
    const QString calling = destinationAe;
    m_lastRetrieveUsedListener = listenerRunning && first.retrieveMode == 0;
    m_queriedSaved = first;
    m_queriedNode = first.toDicomNode(calling);

    setBusy(true, QStringLiteral("Retrieving from %1").arg(first.aeTitle.isEmpty() ? first.host : first.aeTitle));
    int expectedImages = 0;
    for (QTreeWidgetItem *item : m_results->selectedItems()) {
        if (item->parent())
            continue;
        expectedImages += item->text(8).toInt();
    }
    ActivityCenter::instance().setDetail(m_activityId, QStringLiteral("Waiting for images"));
    ActivityCenter::instance().setCounts(m_activityId, 0, expectedImages > 0 ? expectedImages : -1);
    if (m_lastRetrieveUsedListener)
        ActivityCenter::instance().watchIncoming(m_activityId);
    TransferLog::instance().info(QStringLiteral("Retrieve %1 item(s) from %2").arg(jobs.size()).arg(first.aeTitle),
                                 QStringLiteral("Retrieve"), first.aeTitle, QStringLiteral("In progress"));

    struct Outcome {
        int done = 0;
        QStringList errors;
        QString outputDirectory;
    };
    auto outcome = std::make_shared<Outcome>();
    outcome->outputDirectory = inbox;
    auto *watcher = new QFutureWatcher<void>(this);
    QPointer<QueryRetrieveDialog> self(this);
    const QString activityId = m_activityId;
    connect(watcher, &QFutureWatcher<void>::finished, this, [this, self, watcher, outcome, first, jobs, activityId]() {
        watcher->deleteLater();
        if (!self)
            return;
        ActivityCenter::instance().clearIncoming(activityId);
        setBusy(false);
        if (outcome->done > 0 && !m_lastRetrieveUsedListener)
            emit studiesRetrieved(outcome->outputDirectory);
        if (!outcome->errors.isEmpty()) {
            TransferLog::instance().error(outcome->errors.join(QLatin1Char(' ')), QStringLiteral("Retrieve"),
                                          first.aeTitle, QStringLiteral("Failed"));
            QMessageBox::warning(this, QStringLiteral("Retrieve failed"),
                                 outcome->done > 0 ? QStringLiteral("%1 of %2 items were retrieved.\n\n%3").arg(outcome->done).arg(jobs.size()).arg(outcome->errors.join(QLatin1Char('\n')))
                                                   : outcome->errors.join(QLatin1Char('\n')));
            return;
        }
        TransferLog::instance().info(QStringLiteral("Retrieved %1 item(s)").arg(outcome->done),
                                     QStringLiteral("Retrieve"), first.aeTitle, QStringLiteral("Success"));
        bool viewerOpen = false;
        for (QWidget *window : QApplication::topLevelWidgets()) {
            if (window && window->isVisible() && window->inherits("ViewerWindow")) {
                viewerOpen = true;
                window->raise();
                window->activateWindow();
            }
        }
        if (!viewerOpen)
            QMessageBox::information(this, QStringLiteral("Retrieval complete"), QStringLiteral("The selected images were retrieved and queued for indexing."));
        if (!m_dontRefresh->isChecked())
            refreshLocalStudyIds();
        if (viewerOpen) {
            for (QWidget *window : QApplication::topLevelWidgets()) {
                if (window && window->isVisible() && window->inherits("ViewerWindow")) {
                    window->raise();
                    window->activateWindow();
                }
            }
        }
    });
    watcher->setFuture(QtConcurrent::run([=]() {
        QString outputDirectory = inbox;
        int already = 0;
        for (int i = 0; i < jobs.size(); ++i) {
            const DicomNode node = jobs[i].node.toDicomNode(calling);
            const bool usesListener = jobs[i].node.retrieveMode == 0 && listenerRunning;
            int studyReceived = 0;
            const RetrieveProgress progress = [&](int received, int remaining) {
                studyReceived = qMax(studyReceived, received);
                QMetaObject::invokeMethod(&ActivityCenter::instance(), [activityId, usesListener, already, received, remaining]() {
                    if (usesListener)
                        ActivityCenter::instance().setRemaining(activityId, remaining);
                    else
                        ActivityCenter::instance().setCounts(activityId, already + received, remaining);
                }, Qt::QueuedConnection);
            };
            QString error;
            bool ok = false;
            if (jobs[i].node.retrieveMode == 1)
                ok = DicomRetrieve::getStudy(node, jobs[i].target, outputDirectory, &error, progress);
            else if (jobs[i].node.retrieveMode == 2)
                ok = DicomRetrieve::retrieveWado(jobs[i].node, jobs[i].target, outputDirectory, &error, progress);
            else if (listenerRunning) {
                outputDirectory = inbox;
                ok = DicomRetrieve::moveStudyToAe(node, jobs[i].target, destinationAe, &error, destinationPort, progress);
            } else {
                ok = DicomNetworkClient::moveStudy(node, jobs[i].target, localScpPort, outputDirectory, &error);
            }
            already += studyReceived;
            if (ok)
                ++outcome->done;
            else if (!outcome->errors.contains(error))
                outcome->errors << error;
        }
        outcome->outputDirectory = outputDirectory;
    }));
}

void QueryRetrieveDialog::refreshAutoPullPanel()
{
    applyAutoPullControls();
    refreshAutoPullColumn();
}

void QueryRetrieveDialog::refreshAutoPullColumn()
{
    if (!m_nodes)
        return;
    const QSettings settings;
    const bool running = settings.value(QStringLiteral("autoquery/running"), false).toBool();
    const QString pullNode = settings.value(QStringLiteral("autoquery/node")).toString();
    for (int row = 0; row < m_nodes->rowCount(); ++row) {
        QTableWidgetItem *name = m_nodes->item(row, 0);
        QTableWidgetItem *status = m_nodes->item(row, 3);
        if (!name)
            continue;
        if (!status) {
            status = cell(QString());
            m_nodes->setItem(row, 3, status);
        }
        const bool enabled = running && name->data(NodeNameRole).toString() == pullNode;
        status->setText(enabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled"));
    }
}

void QueryRetrieveDialog::applyAutoPullControls()
{
    if (!m_autoPullStatus || !m_autoPullSettings || !m_autoPullToggle)
        return;

    const QSettings settings;
    const bool running = settings.value(QStringLiteral("autoquery/running"), false).toBool();
    const QString node = settings.value(QStringLiteral("autoquery/node")).toString();
    const int interval = settings.value(QStringLiteral("autoquery/interval"), 300).toInt();
    const bool today = settings.value(QStringLiteral("autoquery/today"), true).toBool();
    const QString modality = settings.value(QStringLiteral("autoquery/modality")).toString().trimmed();
    const bool retrieve = settings.value(QStringLiteral("autoquery/retrieve"), true).toBool();

    m_autoPullStatus->setText(running ? QStringLiteral("Auto Pull is on")
                                      : QStringLiteral("Auto Pull is off"));
    m_autoPullToggle->setText(running ? QStringLiteral("Stop Auto Pull")
                                      : QStringLiteral("Start Auto Pull"));

    if (running) {
        QStringList bits;
        bits << (node.isEmpty() ? QStringLiteral("No PACS node saved") : QStringLiteral("Node %1").arg(node));
        bits << QStringLiteral("every %1 s").arg(interval);
        bits << (today ? QStringLiteral("today") : QStringLiteral("all dates"));
        bits << (modality.isEmpty() ? QStringLiteral("all modalities") : modality);
        bits << (retrieve ? QStringLiteral("pulls new studies") : QStringLiteral("query only"));
        m_autoPullSettings->setText(bits.join(QStringLiteral(" · ")));
        m_autoPullSettings->show();
    } else {
        m_autoPullSettings->clear();
        m_autoPullSettings->hide();
    }
}

void QueryRetrieveDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    refreshAutoPullPanel();
}

void QueryRetrieveDialog::loadSettings()
{
    const DicomListener::Settings listener = m_listener ? m_listener->settings() : DicomListener::loadSettings();
    m_localScpPortEdit->setValue(listener.port);
    m_retrieveTo->clear();
    m_retrieveTo->addItem(QStringLiteral("This Computer - %1/%2:%3")
                              .arg(QSysInfo::machineHostName(), listener.aeTitle)
                              .arg(listener.port));
    QSettings settings;
    m_keepOnTop->setChecked(settings.value(QStringLiteral("qr/keepOnTop"), false).toBool());
    m_dontRefresh->setChecked(settings.value(QStringLiteral("qr/dontRefresh"), false).toBool());
    m_autoRetrieve->setChecked(settings.value(QStringLiteral("qr/autoRetrieve"), false).toBool());
    m_addToQuery->setChecked(settings.value(QStringLiteral("qr/addStar"), true).toBool());
}

void QueryRetrieveDialog::saveSettings() const
{
    const PacsNode node = savedNode();
    QSettings settings;
    if (!node.host.isEmpty()) {
        settings.setValue(QStringLiteral("pacs/host"), node.host);
        settings.setValue(QStringLiteral("pacs/port"), node.port);
        settings.setValue(QStringLiteral("pacs/calledAe"), node.aeTitle);
    }
    settings.setValue(QStringLiteral("pacs/localScpPort"), m_localScpPortEdit->value());
    settings.setValue(QStringLiteral("qr/keepOnTop"), m_keepOnTop->isChecked());
    settings.setValue(QStringLiteral("qr/dontRefresh"), m_dontRefresh->isChecked());
    settings.setValue(QStringLiteral("qr/autoRetrieve"), m_autoRetrieve->isChecked());
    settings.setValue(QStringLiteral("qr/addStar"), m_addToQuery->isChecked());
}

PacsNode QueryRetrieveDialog::nodeNamed(const QString &name) const
{
    if (name.isEmpty())
        return {};
    PacsNode node = PacsNodes::instance().node(name);
    if (!node.name.isEmpty())
        return node;
    if (!m_nodes)
        return {};
    for (int row = 0; row < m_nodes->rowCount(); ++row) {
        if (!m_nodes->item(row, 0) || m_nodes->item(row, 0)->data(NodeNameRole).toString() != name)
            continue;
        QSettings settings;
        node.name = name;
        node.aeTitle = settings.value(QStringLiteral("pacs/calledAe"), name).toString();
        node.host = settings.value(QStringLiteral("pacs/host")).toString();
        node.port = settings.value(QStringLiteral("pacs/port"), 104).toInt();
        const QStringList modes = PacsNodes::retrieveModeNames();
        const QString mode = m_nodes->item(row, 2) ? m_nodes->item(row, 2)->text() : QString();
        node.retrieveMode = qMax(0, modes.indexOf(mode));
        return node;
    }
    return {};
}

PacsNode QueryRetrieveDialog::savedNode() const
{
    if (!m_nodes || m_nodes->currentRow() < 0 || !m_nodes->item(m_nodes->currentRow(), 0))
        return {};
    return nodeNamed(m_nodes->item(m_nodes->currentRow(), 0)->data(NodeNameRole).toString());
}

QVector<PacsNode> QueryRetrieveDialog::checkedNodes() const
{
    QVector<PacsNode> nodes;
    if (!m_nodes)
        return nodes;
    for (int row = 0; row < m_nodes->rowCount(); ++row) {
        QTableWidgetItem *item = m_nodes->item(row, 0);
        if (item && item->checkState() == Qt::Checked)
            nodes.append(nodeNamed(item->data(NodeNameRole).toString()));
    }
    return nodes;
}

DicomNode QueryRetrieveDialog::currentNode() const
{
    const QString calling = m_listener ? m_listener->settings().aeTitle : QStringLiteral("RADIOVA");
    return savedNode().toDicomNode(calling);
}

QString QueryRetrieveDialog::selectedModalityFilter() const
{
    QStringList selected;
    for (QPushButton *button : m_modalityButtons) {
        if (button->isChecked())
            selected << button->text();
    }
    return selected.join(QLatin1Char('\\'));
}

QString QueryRetrieveDialog::selectedDateFilter() const
{
    const QDate today = QDate::currentDate();
    auto range = [](const QDate &from, const QDate &to) {
        return from.toString(QStringLiteral("yyyyMMdd")) + QLatin1Char('-') + to.toString(QStringLiteral("yyyyMMdd"));
    };
    if (m_hoursDate->isChecked()) {
        const int minutes = m_hoursCombo->currentData().toInt();
        return minutes >= 24 * 60 || QTime::currentTime().addSecs(-minutes * 60) > QTime::currentTime()
                   ? range(today.addDays(-1), today)
                   : today.toString(QStringLiteral("yyyyMMdd"));
    }
    if (m_daysDate->isChecked())
        return m_daysCombo->currentData().toDate().toString(QStringLiteral("yyyyMMdd"));
    if (m_rangeDate->isChecked())
        return range(m_rangeCombo->currentData().toDate(), today);
    if (m_monthsDate->isChecked())
        return range(today.addMonths(-m_monthsCombo->currentData().toInt()), today);
    if (m_onDate->isChecked())
        return m_onDateEdit->date().toString(QStringLiteral("yyyyMMdd"));
    if (m_intervalDate->isChecked())
        return range(m_intervalFrom->date(), m_intervalTo->date());
    return {};
}

StudyQueryFilter QueryRetrieveDialog::currentFilter() const
{
    StudyQueryFilter filter;
    QString text = m_searchEdit->text().trimmed();
    const QString field = searchFieldName();
    const bool starOk = field != QStringLiteral("Birthdate") && field != QStringLiteral("Study UID")
                        && field != QStringLiteral("Status") && field != QStringLiteral("WorkList Status");
    if (starOk && m_addToQuery->isChecked() && !text.isEmpty() && !text.endsWith(QLatin1Char('*')))
        text += QLatin1Char('*');
    if (field == QStringLiteral("Name"))
        filter.patientName = text;
    else if (field == QStringLiteral("Patient ID"))
        filter.patientId = text;
    else if (field == QStringLiteral("Accession Number"))
        filter.accessionNumber = text;
    else if (field == QStringLiteral("Birthdate"))
        filter.patientBirthDate = text;
    else if (field == QStringLiteral("Description"))
        filter.studyDescription = text;
    else if (field == QStringLiteral("Referring Physician"))
        filter.referringPhysician = text;
    else if (field == QStringLiteral("Comments"))
        filter.comments = text;
    else if (field == QStringLiteral("Institution"))
        filter.institution = text;
    else if (field == QStringLiteral("Study UID"))
        filter.studyInstanceUid = text;
    filter.modality = selectedModalityFilter();
    filter.studyDate = selectedDateFilter();
    if (!m_patientId.isEmpty() && filter.patientId.isEmpty() && field != QStringLiteral("Patient ID"))
        filter.patientId = m_patientId;
    return filter;
}
