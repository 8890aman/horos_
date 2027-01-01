#include "MainWindow.h"
#include <QPointer>
#include <dcmtk/dcmdata/dctk.h>

#include "../core/FileConverter.h"
#include "../core/BatchExporter.h"
#include "PrintDialog.h"
#include "../core/DicomScanner.h"
#include "../core/DicomTagEditor.h"
#include "../core/DicomText.h"
#include "../core/EmailSender.h"
#include "../core/MediaBurner.h"
#include "../net/WebServer.h"
#include "../net/AutoQuery.h"
#include "../net/DicomListener.h"
#include "../net/DicomSender.h"
#include "../net/ActivityCenter.h"
#include "../net/PacsNodes.h"
#include "../net/RoutingRules.h"
#include "../net/TransferLog.h"
#include "AnonymizeDialog.h"
#include "EndoscopyWindow.h"
#include "Horos3DChrome.h"
#include "ExportDialog.h"
#include "ImageViewport.h"
#include "DicomMetadataDialog.h"
#include "MetadataEditDialog.h"
#include "MprWindow.h"
#include "PreferencesDialog.h"
#include "DocumentWindow.h"
#include "PluginRunner.h"
#include "ReportDialog.h"
#include "SurfaceRenderWindow.h"
#include "TransferLogDialog.h"
#include "VolumeRenderWindow.h"
#include "QueryRetrieveDialog.h"
#include "ViewerWindow.h"
#include "HorosExtras.h"

#include <gdcmAttribute.h>
#include <gdcmDataSet.h>
#include <gdcmFile.h>
#include <gdcmImageChangeTransferSyntax.h>
#include <gdcmImageReader.h>
#include <gdcmImageWriter.h>
#include <gdcmReader.h>
#include <gdcmTag.h>
#include <gdcmTransferSyntax.h>
#include <gdcmUIDGenerator.h>
#include <gdcmWriter.h>

#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QAction>
#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCloseEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSystemTrayIcon>
#include <QLocale>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QProgressBar>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QList>
#include <QMimeData>
#include <QPair>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPoint>
#include <QProgressDialog>
#include <QPushButton>
#include <QResizeEvent>
#include <QRegularExpression>
#include <QShowEvent>
#include <QRadioButton>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace
{

// ---------------------------------------------------------------------------
// Generic DICOM tag write-back for tags outside DicomTagEditor::Field
// (study merge, patient identity unification).
// ---------------------------------------------------------------------------

struct FileTagEdit
{
    unsigned short group;
    unsigned short element;
    QString value;
};

bool backupDicomFile(const QString &path)
{
    const QString backupPath = path + QStringLiteral(".radiova-bak");
    if (QFileInfo::exists(backupPath))
        return true; // keep the original backup untouched on re-edits
    return QFile::copy(path, backupPath);
}

struct FileWriteResult
{
    int filesOk = 0;
    int filesFailed = 0;
    QStringList errors;
};

FileWriteResult writeTagsToFiles(const QStringList &filePaths, const QVector<FileTagEdit> &edits,
                                 const std::function<void(int, int)> &progress = {})
{
    FileWriteResult result;
    int index = 0;
    for (const QString &path : filePaths) {
        if (progress)
            progress(index, filePaths.size());
        ++index;

        gdcm::Reader reader;
        reader.SetFileName(path.toUtf8().constData());
        if (!reader.Read()) {
            ++result.filesFailed;
            result.errors << QStringLiteral("Could not read %1").arg(path);
            continue;
        }
        gdcm::File &file = reader.GetFile();
        gdcm::DataSet &ds = file.GetDataSet();
        const bool fits = std::all_of(edits.begin(), edits.end(), [&ds](const FileTagEdit &edit) {
            return DicomText::put(ds, gdcm::Tag(edit.group, edit.element), edit.value);
        });
        if (!fits) {
            ++result.filesFailed;
            result.errors << QStringLiteral("%1 cannot hold these letters: it uses the character set %2")
                                 .arg(path, QString::fromLatin1(DicomText::characterSet(ds)));
            continue;
        }
        if (!backupDicomFile(path)) {
            ++result.filesFailed;
            result.errors << QStringLiteral("Could not create backup for %1 — file left unchanged").arg(path);
            continue;
        }

        gdcm::Writer writer;
        writer.SetFileName(path.toUtf8().constData());
        writer.SetFile(file);
        if (!writer.Write()) {
            ++result.filesFailed;
            result.errors << QStringLiteral("Could not write %1").arg(path);
            continue;
        }
        ++result.filesOk;
    }
    return result;
}

// In-place transfer syntax conversion via GDCM ImageChangeTransferSyntax.
enum class TsResult { Converted, Skipped, Failed };

TsResult changeFileTransferSyntax(const QString &path, gdcm::TransferSyntax::TSType target, QString *error)
{
    gdcm::ImageReader reader;
    reader.SetFileName(path.toUtf8().constData());
    if (!reader.Read()) {
        if (error) *error = QStringLiteral("Could not read %1").arg(path);
        return TsResult::Failed;
    }

    gdcm::ImageChangeTransferSyntax changer;
    changer.SetInput(reader.GetImage());
    changer.SetTransferSyntax(gdcm::TransferSyntax(target));
    if (!changer.Change()) {
        // Target identical to source or no codec available — nothing written.
        return TsResult::Skipped;
    }

    if (!backupDicomFile(path)) {
        if (error) *error = QStringLiteral("Could not create backup for %1 — file left unchanged").arg(path);
        return TsResult::Failed;
    }

    gdcm::ImageWriter writer;
    writer.SetFileName(path.toUtf8().constData());
    writer.SetFile(reader.GetFile());
    writer.SetImage(changer.GetOutput());
    if (!writer.Write()) {
        if (error) *error = QStringLiteral("Could not write %1").arg(path);
        return TsResult::Failed;
    }
    return TsResult::Converted;
}

// Re-read DICOM metadata of a record's first file back into the record.
void reloadRecordMetadata(StudyRecord &record)
{
    if (record.filePaths.isEmpty())
        return;
    StudyRecord metadata;
    if (!DicomScanner::readMetadata(record.filePaths.first(), metadata))
        return;
    record.patientName = metadata.patientName;
    record.patientId = metadata.patientId;
    record.studyDate = metadata.studyDate;
    record.studyTime = metadata.studyTime;
    record.modality = metadata.modality;
    record.studyDescription = metadata.studyDescription;
    record.seriesDescription = metadata.seriesDescription;
    record.patientAge = metadata.patientAge;
    record.patientBirthDate = metadata.patientBirthDate;
    record.accessionNumber = metadata.accessionNumber;
    record.studyId = metadata.studyId;
    record.referringPhysician = metadata.referringPhysician;
    record.performingPhysician = metadata.performingPhysician;
    record.institutionName = metadata.institutionName;
    record.seriesNumber = metadata.seriesNumber;
    record.seriesDate = metadata.seriesDate;
    record.seriesTime = metadata.seriesTime;
    record.studyInstanceUid = metadata.studyInstanceUid;
    record.seriesInstanceUid = metadata.seriesInstanceUid;
    record.rows = metadata.rows;
    record.columns = metadata.columns;
    record.rowSpacing = metadata.rowSpacing;
    record.columnSpacing = metadata.columnSpacing;
}

QString sanitizeFileComponent(const QString &name)
{
    QString cleaned = name;
    for (const QChar &ch : QStringLiteral("\\/:*?\"<>|"))
        cleaned.replace(ch, QLatin1Char('_'));
    return cleaned.isEmpty() ? QStringLiteral("series") : cleaned;
}

// Copy a record's files into <dataDir>/<seriesUID>/, updating record.filePaths.
// Files already inside dataDir are kept in place; name collisions get a suffix.
// Slices of one scan are all the same size, so the size says nothing.
bool sameContents(const QString &first, const QString &second)
{
    QFile a(first);
    QFile b(second);
    if (a.size() != b.size() || !a.open(QIODevice::ReadOnly) || !b.open(QIODevice::ReadOnly))
        return false;
    while (!a.atEnd()) {
        if (a.read(1 << 20) != b.read(1 << 20))
            return false;
    }
    return true;
}

QString sopInstanceUid(const QString &path)
{
    DcmFileFormat file;
    if (file.loadFileUntilTag(OFFilename(path.toUtf8().constData()), EXS_Unknown, EGL_noChange,
                              DCM_MaxReadLength, ERM_autoDetect, DCM_StudyDate).bad())
        return path;
    OFString uid;
    file.getDataset()->findAndGetOFString(DCM_SOPInstanceUID, uid);
    return uid.empty() ? path : QString::fromLatin1(uid.c_str());
}

// More images of a series already in the database: a modality may send one
// series over several connections. Keep what was there and add the new ones.
// Where both hold the same instance, `replaceExisting` picks the newer file.
QStringList mergeSeriesFiles(const QStringList &existing, const QStringList &incoming, bool replaceExisting)
{
    QStringList older;
    const QSet<QString> incomingPaths(incoming.cbegin(), incoming.cend());
    for (const QString &path : existing) {
        if (!incomingPaths.contains(path) && QFileInfo::exists(path))
            older << path;
    }
    if (older.isEmpty())
        return incoming;
    const QStringList &winners = replaceExisting ? incoming : older;
    const QStringList &others = replaceExisting ? older : incoming;
    QStringList merged = winners;
    QSet<QString> instances;
    for (const QString &path : winners)
        instances.insert(sopInstanceUid(path));
    for (const QString &path : others) {
        if (!instances.contains(sopInstanceUid(path)))
            merged << path;
    }
    // The scanner puts them back in instance order.
    const QVector<StudyRecord> sorted = DicomScanner::scanPaths(merged);
    return sorted.size() == 1 ? sorted.first().filePaths : merged;
}

bool copyRecordIntoDatabase(StudyRecord &record, const QString &dataDir)
{
    if (record.filePaths.isEmpty())
        return false;

    QStringList newPaths;
    bool copiedAny = false;
    const QString dataRoot = QDir(dataDir).absolutePath();
    const QString seriesDir = QDir(dataRoot).filePath(sanitizeFileComponent(
        !record.seriesInstanceUid.isEmpty() ? record.seriesInstanceUid : record.seriesKey));
    QDir().mkpath(seriesDir);

    for (const QString &path : record.filePaths) {
        const QFileInfo info(path);
        if (info.absoluteFilePath().startsWith(dataRoot + QLatin1Char('/'))) {
            newPaths << info.absoluteFilePath();
            continue;
        }

        QString target = QDir(seriesDir).filePath(info.fileName());
        if (QFileInfo::exists(target) && !sameContents(target, info.absoluteFilePath())) {
            // Same name, different content — disambiguate.
            const QString base = info.completeBaseName();
            const QString suffix = info.suffix();
            for (int n = 2; QFileInfo::exists(target) && !sameContents(target, info.absoluteFilePath()); ++n)
                target = QDir(seriesDir).filePath(
                    QStringLiteral("%1_%2%3").arg(base).arg(n).arg(suffix.isEmpty() ? QString() : QStringLiteral(".") + suffix));
        }
        if (QFileInfo::exists(target) || QFile::copy(info.absoluteFilePath(), target)) {
            newPaths << target;
            copiedAny = true;
        } else {
            newPaths << info.absoluteFilePath(); // copy failed — keep referencing in place
        }
    }

    record.filePaths = newPaths;
    return copiedAny;
}

QIcon lockIcon()
{
    static const QIcon icon = [] {
        QPixmap pixmap(14, 14);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor color(80, 80, 80);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(2.5, 6.5, 9, 6.5), 1.5, 1.5);
        painter.setPen(QPen(color, 1.5));
        painter.setBrush(Qt::NoBrush);
        painter.drawArc(QRectF(3.5, 1.5, 7, 8), 15 * 16, 150 * 16);
        painter.end();
        return QIcon(pixmap);
    }();
    return icon;
}

QString isoToDisplay(const QString &iso)
{
    if (iso.isEmpty())
        return {};
    const QDateTime dt = QDateTime::fromString(iso, Qt::ISODate);
    if (!dt.isValid())
        return iso;
    return QLocale::system().toString(dt, QLocale::ShortFormat);
}

QDateTime dicomDateTime(const QString &date, const QString &time)
{
    const QDate day = QDate::fromString(date, QStringLiteral("yyyyMMdd"));
    if (!day.isValid())
        return {};
    const QTime clock = QTime::fromString(time.left(6), QStringLiteral("HHmmss"));
    return QDateTime(day, clock.isValid() ? clock : QTime(0, 0));
}

QString dicomDateTimeDisplay(const QString &date, const QString &time)
{
    const QDateTime dt = dicomDateTime(date, time);
    if (!dt.isValid())
        return date;
    if (time.trimmed().isEmpty())
        return QLocale::system().toString(dt.date(), QLocale::ShortFormat);
    return QLocale::system().toString(dt, QLocale::ShortFormat);
}

QString horosAgeText(const StudyRecord &record)
{
    const QDate birth = QDate::fromString(record.patientBirthDate, QStringLiteral("yyyyMMdd"));
    if (!birth.isValid())
        return record.patientAge;
    auto yearsAt = [&birth](const QDate &when) {
        if (!when.isValid() || when < birth)
            return -1;
        int years = when.year() - birth.year();
        if (when < birth.addYears(years))
            --years;
        return years;
    };
    const int current = yearsAt(QDate::currentDate());
    const QDate acquired = QDate::fromString(record.studyDate, QStringLiteral("yyyyMMdd"));
    const int atAcquisition = yearsAt(acquired);
    if (current < 0)
        return record.patientAge;
    if (atAcquisition < 0 || atAcquisition == current)
        return QStringLiteral("%1 y").arg(current);
    return QStringLiteral("%1/%2 y").arg(current).arg(atAcquisition);
}

QString soundexCode(const QString &word)
{
    QString letters;
    for (const QChar ch : word.toUpper()) {
        if (ch.isLetter())
            letters.append(ch);
    }
    if (letters.isEmpty())
        return {};
    auto digit = [](QChar ch) -> QChar {
        switch (ch.toLatin1()) {
        case 'B': case 'F': case 'P': case 'V': return QLatin1Char('1');
        case 'C': case 'G': case 'J': case 'K': case 'Q': case 'S': case 'X': case 'Z': return QLatin1Char('2');
        case 'D': case 'T': return QLatin1Char('3');
        case 'L': return QLatin1Char('4');
        case 'M': case 'N': return QLatin1Char('5');
        case 'R': return QLatin1Char('6');
        default: return QLatin1Char('0');
        }
    };
    QString code;
    code.append(letters.at(0));
    QChar previous = digit(letters.at(0));
    for (int i = 1; i < letters.size() && code.size() < 4; ++i) {
        const QChar mapped = digit(letters.at(i));
        if (mapped != QLatin1Char('0') && mapped != previous)
            code.append(mapped);
        if (letters.at(i) != QLatin1Char('H') && letters.at(i) != QLatin1Char('W'))
            previous = mapped;
    }
    while (code.size() < 4)
        code.append(QLatin1Char('0'));
    return code;
}

bool soundexMatches(const QString &haystack, const QString &needle)
{
    const QStringList needleWords = needle.split(QRegularExpression(QStringLiteral("[\\s^,_-]+")), Qt::SkipEmptyParts);
    const QStringList hayWords = haystack.split(QRegularExpression(QStringLiteral("[\\s^,_-]+")), Qt::SkipEmptyParts);
    if (needleWords.isEmpty() || hayWords.isEmpty())
        return false;
    for (const QString &needleWord : needleWords) {
        const QString needleCode = soundexCode(needleWord);
        bool found = false;
        for (const QString &hayWord : hayWords) {
            if (soundexCode(hayWord) == needleCode) {
                found = true;
                break;
            }
        }
        if (!found)
            return false;
    }
    return true;
}

QIcon searchFieldIcon()
{
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(QColor(QStringLiteral("#5a5a5a")), 1.4));
    painter.drawEllipse(QRectF(2.2, 2.2, 8.2, 8.2));
    painter.drawLine(QPointF(9.4, 9.4), QPointF(13.4, 13.4));
    return QIcon(pixmap);
}

QWidget *labeledToolbarItem(QWidget *parent, QWidget *control, const QString &caption, QLabel **captionOut = nullptr)
{
    auto *item = new QWidget(parent);
    auto *layout = new QVBoxLayout(item);
    layout->setContentsMargins(2, 1, 2, 0);
    layout->setSpacing(0);
    layout->addWidget(control, 0, Qt::AlignHCenter);
    auto *label = new QLabel(caption, item);
    label->setObjectName(QStringLiteral("toolbarCaption"));
    label->setAlignment(Qt::AlignHCenter);
    layout->addWidget(label);
    if (captionOut)
        *captionOut = label;
    return item;
}

QStringList horosColumnTitles()
{
    return {
        QStringLiteral("Patient name"), QStringLiteral("Report"), QStringLiteral("Lock"),
        QStringLiteral("Patient ID"), QStringLiteral("Age"), QStringLiteral("Accession Number"),
        QStringLiteral("Study Description"), QStringLiteral("Modality"), QStringLiteral("ID"),
        QStringLiteral("Comments"), QStringLiteral("Status"), QStringLiteral("Date Acquired"),
        QStringLiteral("# im"), QStringLiteral("# series"), QStringLiteral("Date Added"),
        QStringLiteral("Date Opened"), QStringLiteral("Referring Physician"), QStringLiteral("Performing Physician"),
        QStringLiteral("Institution"), QStringLiteral("Albums"), QStringLiteral("Date of Birth")
    };
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("Local Database"));
    setAcceptDrops(true);
    resize(1360, 860);
    buildUi();
    buildMenusAndToolbar();
    applyWebServerSettings();

    if (m_database.open()) {
        // Keep the classic Horos starter album around.
        const QVector<DatabaseStore::Album> existing = m_database.albums();
        const bool hasInteresting = std::any_of(existing.begin(), existing.end(), [](const DatabaseStore::Album &a) {
            return a.name == QStringLiteral("Interesting Cases");
        });
        if (!hasInteresting)
            m_database.createAlbum(QStringLiteral("Interesting Cases"));
        refreshAlbumsList();
        updateLocalDatabaseSource();

        m_records = m_database.loadSeries();
        QVector<StudyRecord> backfilled;
        for (StudyRecord &record : m_records) {
            if (!record.filePaths.isEmpty()
                && (record.studyTime.isEmpty() || record.seriesNumber.isEmpty()
                    || (record.patientAge.isEmpty() && record.patientBirthDate.isEmpty()
                        && record.accessionNumber.isEmpty() && record.studyId.isEmpty()
                        && record.institutionName.isEmpty()))) {
                StudyRecord metadata;
                if (DicomScanner::readMetadata(record.filePaths.first(), metadata)) {
                    if (record.patientAge.isEmpty())
                        record.patientAge = metadata.patientAge;
                    if (record.patientBirthDate.isEmpty())
                        record.patientBirthDate = metadata.patientBirthDate;
                    if (record.accessionNumber.isEmpty())
                        record.accessionNumber = metadata.accessionNumber;
                    if (record.studyId.isEmpty())
                        record.studyId = metadata.studyId;
                    if (record.referringPhysician.isEmpty())
                        record.referringPhysician = metadata.referringPhysician;
                    if (record.performingPhysician.isEmpty())
                        record.performingPhysician = metadata.performingPhysician;
                    if (record.institutionName.isEmpty())
                        record.institutionName = metadata.institutionName;
                    if (record.studyTime.isEmpty())
                        record.studyTime = metadata.studyTime;
                    if (record.seriesNumber.isEmpty())
                        record.seriesNumber = metadata.seriesNumber;
                    if (record.seriesDate.isEmpty())
                        record.seriesDate = metadata.seriesDate;
                    if (record.seriesTime.isEmpty())
                        record.seriesTime = metadata.seriesTime;
                    backfilled << record;
                }
            }
            if (record.dateAdded.isEmpty() && !record.filePaths.isEmpty()) {
                const QFileInfo info(record.filePaths.first());
                if (info.exists()) {
                    record.dateAdded = info.lastModified().toString(Qt::ISODate);
                    backfilled << record;
                }
            }
        }
        if (!backfilled.isEmpty())
            m_database.saveSeries(backfilled);
        populateTable();
        refreshAlbumsList();
        statusBar()->showMessage(QStringLiteral("Local Database — %1 series").arg(m_records.size()));
    } else {
        statusBar()->showMessage(QStringLiteral("Database unavailable — imported series will only persist for this session"));
    }

    connect(&RoutingRules::instance(), &RoutingRules::routeFailed, this,
            [this](const QString &, const QString &rule, const QString &message) {
        statusBar()->showMessage(QStringLiteral("Autorouting \"%1\" failed: %2").arg(rule, message), 10000);
        if (!QSettings().value(QStringLiteral("routing/showErrors"), true).toBool())
            return;
        // One box however many files fail, and it must not block receiving.
        static QPointer<QMessageBox> box;
        if (box)
            return;
        box = new QMessageBox(QMessageBox::Warning, QStringLiteral("Autorouting"),
                              QStringLiteral("Rule \"%1\" could not forward a study.\n\n%2").arg(rule, message),
                              QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setModal(false);
        box->show();
    });

    setupBackgroundStay();
    startDicomListener();
    if (m_listener)
        RoutingRules::instance().setCallingAeTitle(m_listener->settings().aeTitle);
    if (PacsNodes::instance().locationSettings().restartAutoQuery
        || QSettings().value(QStringLiteral("autoquery/running"), false).toBool())
        startSavedAutoQuery();
}

void MainWindow::buildUi()
{
    auto *verticalSplitter = new QSplitter(Qt::Vertical, this);
    verticalSplitter->setObjectName(QStringLiteral("databaseSplitter"));
    verticalSplitter->setChildrenCollapsible(false);

    m_studyTable = new QTreeWidget(verticalSplitter);
    m_studyTable->setObjectName(QStringLiteral("studyOutline"));
    m_studyTable->setColumnCount(horosColumnTitles().size());
    m_studyTable->setHeaderLabels(horosColumnTitles());
    m_studyTable->header()->setVisible(true);
    m_studyTable->header()->setMinimumHeight(22);
    m_studyTable->header()->setDefaultSectionSize(86);
    m_studyTable->header()->setSectionResizeMode(QHeaderView::Interactive);
    m_studyTable->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    const int horosWidths[] = {190, 64, 40, 92, 64, 114, 176, 52, 48, 72, 56, 128, 42, 54, 128, 128, 128, 120, 168, 80, 84};
    for (int column = 0; column < int(sizeof(horosWidths) / sizeof(horosWidths[0])); ++column)
        m_studyTable->setColumnWidth(column, horosWidths[column]);
    m_studyTable->header()->setStretchLastSection(false);
    m_studyTable->setRootIsDecorated(true);
    m_studyTable->setItemsExpandable(true);
    m_studyTable->setUniformRowHeights(true);
    m_studyTable->setSortingEnabled(false);
    m_studyTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_studyTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_studyTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_studyTable->setAlternatingRowColors(true);
    m_studyTable->setAllColumnsShowFocus(true);
    m_studyTable->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_studyTable->setContextMenuPolicy(Qt::CustomContextMenu);
    m_studyTable->setIndentation(14);
    verticalSplitter->addWidget(m_studyTable);

    auto *previewPane = new QWidget(verticalSplitter);
    auto *previewLayout = new QHBoxLayout(previewPane);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    previewLayout->setSpacing(1);

    m_thumbnailStrip = new QListWidget(previewPane);
    m_thumbnailStrip->setObjectName(QStringLiteral("databaseThumbnails"));
    m_thumbnailStrip->setViewMode(QListView::IconMode);
    m_thumbnailStrip->setFlow(QListView::LeftToRight);
    m_thumbnailStrip->setWrapping(true);
    m_thumbnailStrip->setResizeMode(QListView::Adjust);
    m_thumbnailStrip->setIconSize(QSize(140, 140));
    m_thumbnailStrip->setGridSize(QSize(154, 172));
    m_thumbnailStrip->setSpacing(0);
    m_thumbnailStrip->setMinimumWidth(220);
    m_thumbnailStrip->setMaximumWidth(430);
    m_thumbnailStrip->setFixedWidth(328);
    m_thumbnailStrip->setMovement(QListView::Static);
    m_thumbnailStrip->setUniformItemSizes(true);
    m_thumbnailStrip->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_thumbnailStrip->setWordWrap(true);
    m_thumbnailStrip->setTextElideMode(Qt::ElideRight);
    previewLayout->addWidget(m_thumbnailStrip);

    auto *previewRight = new QWidget(previewPane);
    auto *previewRightLayout = new QVBoxLayout(previewRight);
    previewRightLayout->setContentsMargins(0, 0, 0, 0);
    previewRightLayout->setSpacing(0);

    m_previewViewport = new ImageViewport(previewRight);
    m_previewViewport->setMinimumHeight(210);
    previewRightLayout->addWidget(m_previewViewport, 1);
    previewLayout->addWidget(previewRight, 1);
    verticalSplitter->addWidget(previewPane);
    verticalSplitter->setSizes({400, 300});

    m_sourcesPanel = new QWidget;
    m_sourcesPanel->setObjectName(QStringLiteral("sourcesPanel"));
    auto *sourcesLayout = new QVBoxLayout(m_sourcesPanel);
    sourcesLayout->setContentsMargins(0, 0, 0, 0);
    sourcesLayout->setSpacing(0);

    m_albumsSplit = new QSplitter(Qt::Vertical, m_sourcesPanel);
    m_albumsSplit->setObjectName(QStringLiteral("albumsAndSources"));
    m_albumsSplit->setChildrenCollapsible(false);
    auto *sourcesSplit = m_albumsSplit;

    auto *albumsBox = new QWidget(sourcesSplit);
    auto *albumsBoxLayout = new QVBoxLayout(albumsBox);
    albumsBoxLayout->setContentsMargins(0, 0, 0, 0);
    albumsBoxLayout->setSpacing(0);
    auto *albumsHeader = new QLabel(QStringLiteral("Albums"), albumsBox);
    albumsHeader->setObjectName(QStringLiteral("sourceHeader"));
    albumsHeader->setAlignment(Qt::AlignCenter);
    albumsBoxLayout->addWidget(albumsHeader);
    m_albumsList = new QListWidget(albumsBox);
    m_albumsList->setObjectName(QStringLiteral("sourceList"));
    m_albumsList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_albumsList->setToolTip(QStringLiteral("Right-click to add or manage albums"));
    m_albumsList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_albumsList->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
    albumsBoxLayout->addWidget(m_albumsList, 1);
    sourcesSplit->addWidget(albumsBox);

    auto *sourcesBox = new QWidget(sourcesSplit);
    auto *sourcesBoxLayout = new QVBoxLayout(sourcesBox);
    sourcesBoxLayout->setContentsMargins(0, 0, 0, 0);
    sourcesBoxLayout->setSpacing(0);
    auto *sourcesHeader = new QLabel(QStringLiteral("Sources"), sourcesBox);
    sourcesHeader->setObjectName(QStringLiteral("sourceHeader"));
    sourcesHeader->setAlignment(Qt::AlignCenter);
    sourcesBoxLayout->addWidget(sourcesHeader);
    m_sourcesTree = new QTreeWidget(sourcesBox);
    m_sourcesTree->setObjectName(QStringLiteral("sourceList"));
    m_sourcesTree->setHeaderHidden(true);
    m_sourcesTree->setRootIsDecorated(true);
    m_sourcesTree->setTextElideMode(Qt::ElideMiddle);
    m_sourcesTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sourcesTree->setMinimumHeight(48);
    m_sourcesTree->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
    m_localDatabaseItem = new QTreeWidgetItem(m_sourcesTree, {QStringLiteral("Local Database")});
    m_localDatabaseItem->setIcon(0, QIcon(QStringLiteral(":/icons/DatabaseIcon.png")));
    new QTreeWidgetItem(m_localDatabaseItem, {QString()});
    auto *media = new QTreeWidgetItem(m_sourcesTree, {QStringLiteral("CD / DVD / Media")});
    media->setIcon(0, QIcon(QStringLiteral(":/icons/CD.png")));
    new QTreeWidgetItem(media, {QStringLiteral("No media mounted")});
    m_pacsNodesItem = new QTreeWidgetItem(m_sourcesTree, {QStringLiteral("PACS Nodes")});
    m_pacsNodesItem->setIcon(0, QIcon(QStringLiteral(":/icons/QueryRetrieve.png")));
    refreshPacsSources();
    connect(&PacsNodes::instance(), &PacsNodes::nodesChanged, this, &MainWindow::refreshPacsSources);
    m_sourcesTree->collapseAll();
    sourcesBoxLayout->addWidget(m_sourcesTree, 1);
    sourcesSplit->addWidget(sourcesBox);

    auto *activityBox = new QWidget(sourcesSplit);
    auto *activityBoxLayout = new QVBoxLayout(activityBox);
    activityBoxLayout->setContentsMargins(0, 0, 0, 0);
    activityBoxLayout->setSpacing(0);
    m_activityHeader = new QLabel(QStringLiteral("⚙  Activity"), activityBox);
    m_activityHeader->setObjectName(QStringLiteral("activityHeader"));
    m_activityHeader->setAlignment(Qt::AlignCenter);
    activityBoxLayout->addWidget(m_activityHeader);
    m_activityList = new QListWidget(activityBox);
    m_activityList->setObjectName(QStringLiteral("activityList"));
    m_activityList->setMinimumHeight(64);
    m_activityList->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    m_activityList->setSelectionMode(QAbstractItemView::NoSelection);
    m_activityList->setUniformItemSizes(false);
    activityBoxLayout->addWidget(m_activityList, 1);
    connect(&ActivityCenter::instance(), &ActivityCenter::changed, this, &MainWindow::refreshActivity, Qt::QueuedConnection);
    m_activityClock = new QTimer(this);
    m_activityClock->setInterval(1000);
    connect(m_activityClock, &QTimer::timeout, this, &MainWindow::refreshActivity);
    m_activityClock->start();
    refreshActivity();
    activityBox->setMinimumHeight(120);
    sourcesSplit->addWidget(activityBox);
    sourcesSplit->setStretchFactor(0, 1);
    sourcesSplit->setStretchFactor(1, 0);
    sourcesSplit->setStretchFactor(2, 0);
    connect(sourcesSplit, &QSplitter::splitterMoved, this, [this](int, int) { m_drawerUserSized = true; });
    connect(m_sourcesTree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *) { fitAlbumsDrawer(); });
    connect(m_sourcesTree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *) { fitAlbumsDrawer(); });
    QTimer::singleShot(0, this, &MainWindow::fitAlbumsDrawer);
    sourcesLayout->addWidget(sourcesSplit, 1);
    m_sourcesPanel->setMinimumWidth(168);
    m_sourcesPanel->setMaximumWidth(260);

    m_drawerSplit = new QSplitter(Qt::Horizontal, this);
    m_drawerSplit->setObjectName(QStringLiteral("drawerSplit"));
    m_drawerSplit->setChildrenCollapsible(true);
    m_drawerSplit->addWidget(m_sourcesPanel);
    m_drawerSplit->addWidget(verticalSplitter);
    m_drawerSplit->setStretchFactor(0, 0);
    m_drawerSplit->setStretchFactor(1, 1);
    m_drawerSplit->setSizes({196, 1100});

    auto *root = new QWidget(this);
    auto *rootLayout = new QVBoxLayout(root);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);
    rootLayout->addWidget(m_drawerSplit, 1);

    auto *bottomBar = new QWidget(root);
    bottomBar->setObjectName(QStringLiteral("databaseBottomBar"));
    bottomBar->setFixedHeight(22);
    auto *bottomLayout = new QHBoxLayout(bottomBar);
    bottomLayout->setContentsMargins(2, 1, 6, 1);
    bottomLayout->setSpacing(4);
    auto *drawerButton = new QToolButton(bottomBar);
    drawerButton->setObjectName(QStringLiteral("drawerToggle"));
    drawerButton->setIcon(QIcon(QStringLiteral(":/icons/List.png")));
    drawerButton->setToolTip(QStringLiteral("Albums, Sources and Activity"));
    drawerButton->setAutoRaise(true);
    drawerButton->setFixedSize(22, 18);
    connect(drawerButton, &QToolButton::clicked, this, [this]() {
        if (!m_drawerSplit || !m_sourcesPanel)
            return;
        const bool hide = m_sourcesPanel->isVisible() && m_drawerSplit->sizes().value(0) > 8;
        m_sourcesPanel->setVisible(!hide);
        if (!hide)
            m_drawerSplit->setSizes({196, std::max(400, width() - 196)});
    });
    bottomLayout->addWidget(drawerButton);
    m_databaseStatus = new QLabel(QStringLiteral("Local Database"), bottomBar);
    m_databaseStatus->setObjectName(QStringLiteral("databaseStatus"));
    bottomLayout->addWidget(m_databaseStatus, 1);
    m_previewSlider = new QSlider(Qt::Horizontal, bottomBar);
    m_previewSlider->setObjectName(QStringLiteral("databasePreviewSlider"));
    m_previewSlider->setMinimum(0);
    m_previewSlider->setMaximum(0);
    m_previewSlider->setFixedWidth(294);
    bottomLayout->addWidget(m_previewSlider);
    m_previewPlay = new QCheckBox(QStringLiteral("Play"), bottomBar);
    m_previewPlay->setObjectName(QStringLiteral("databasePreviewPlay"));
    bottomLayout->addWidget(m_previewPlay);
    m_previewTimer = new QTimer(this);
    m_previewTimer->setInterval(120);
    connect(m_previewPlay, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            m_previewTimer->start();
        else
            m_previewTimer->stop();
    });
    connect(m_previewTimer, &QTimer::timeout, this, [this]() {
        if (!m_previewSlider || m_previewSlider->maximum() <= 0)
            return;
        const int next = m_previewSlider->value() + 1;
        m_previewSlider->setValue(next > m_previewSlider->maximum() ? 0 : next);
    });
    rootLayout->addWidget(bottomBar);
    setCentralWidget(root);
    statusBar()->hide();

    connect(m_studyTable, &QTreeWidget::itemSelectionChanged, this, &MainWindow::updateSeriesPreview);
    connect(m_studyTable, &QTreeWidget::itemDoubleClicked, this, &MainWindow::studyItemActivated);
    connect(m_studyTable, &QTreeWidget::customContextMenuRequested, this, &MainWindow::showTableContextMenu);
    connect(m_albumsList, &QListWidget::itemClicked, this, &MainWindow::albumActivated);
    connect(m_albumsList, &QListWidget::customContextMenuRequested, this, &MainWindow::showAlbumsContextMenu);
    connect(m_sourcesTree, &QTreeWidget::itemClicked, this, &MainWindow::sourceTreeActivated);
    connect(m_thumbnailStrip, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if (!item || !m_studyTable)
            return;
        const QString seriesKey = item->data(Qt::UserRole).toString();
        for (int row = 0; row < m_studyTable->topLevelItemCount(); ++row) {
            QTreeWidgetItem *studyItem = m_studyTable->topLevelItem(row);
            if (!studyItem)
                continue;
            for (int child = 0; child < studyItem->childCount(); ++child) {
                QTreeWidgetItem *seriesItem = studyItem->child(child);
                if (seriesItem && seriesItem->data(0, Qt::UserRole).toString() == seriesKey) {
                    selectStudyItem(seriesItem);
                    return;
                }
            }
        }
    });
    connect(m_thumbnailStrip, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (!item) {
            openSelectedSeries();
            return;
        }
        const QString seriesKey = item->data(Qt::UserRole).toString();
        for (const StudyRecord &record : m_records) {
            if (record.seriesKey == seriesKey) {
                openStudyViewer(record, false);
                return;
            }
        }
        openSelectedSeries();
    });
    connect(m_previewSlider, &QSlider::valueChanged, this, &MainWindow::showPreviewFrame);
    connect(m_previewViewport, &ImageViewport::sliceDelta, this, [this](int delta) {
        if (m_previewSlider->maximum() > 0)
            m_previewSlider->setValue(std::clamp(m_previewSlider->value() + delta, 0, m_previewSlider->maximum()));
    });

    setStyleSheet(QStringLiteral(R"(
        QMainWindow { background: #f3f3f3; }
        QMenuBar { background: #f7f7f7; color: #1a1a1a; border-bottom: 1px solid #d0d0d0; }
        QMenuBar::item { padding: 5px 10px; background: transparent; }
        QMenuBar::item:selected { background: #e4eefb; }
        QMenu { background: #fbfbfb; color: #1a1a1a; border: 1px solid #bdbdbd; }
        QMenu::item { padding: 5px 24px 5px 22px; }
        QMenu::item:selected { background: #2f66c4; color: white; }
        QMenu::item:disabled { color: #8a8a8a; }
        QToolBar { background: #ececec; border: 0; border-bottom: 1px solid #c8c8c8; padding: 1px 2px; spacing: 0px; }
        QLabel#toolbarCaption { color: #2a2a2a; font-size: 9px; padding: 0; }
        QToolButton { color: #1a1a1a; background: transparent; border: 1px solid transparent; border-radius: 3px; padding: 1px 2px; font-size: 9px; }
        QToolButton:hover { background: #e2e8f0; border-color: #c5d0de; }
        QToolButton:pressed, QToolButton:checked { background: #d5e4f7; border-color: #8eadd4; }
        QToolButton:disabled { color: #909090; }
        QToolButton::menu-button { border: 0; border-left: 1px solid #c4c4c4; background: #e6e6e6; width: 12px; }
        QToolBar QLineEdit, QToolBar QComboBox { background: white; color: #1a1a1a; border: 1px solid #b7b7b7; border-radius: 3px; padding: 1px 6px; min-height: 18px; selection-background-color: #2f66c4; font-size: 11px; }
        QComboBox QAbstractItemView { background: #ffffff; color: #1a1a1a; border: 1px solid #8d8d8d; selection-background-color: #2f66c4; selection-color: #ffffff; outline: 0; font-size: 12px; }
        QComboBox QAbstractItemView::item { min-height: 20px; padding: 2px 8px; color: #1a1a1a; }
        QComboBox QAbstractItemView::item:selected { background: #2f66c4; color: #ffffff; }
        QWidget#sourcesPanel { background: #ececec; }
        QLabel#sourceHeader { background: #dcdcdc; border-top: 1px solid #c8c8c8; border-bottom: 1px solid #c8c8c8; color: #3a3a3a; padding: 3px 8px; font-size: 11px; font-weight: 600; }
        QLabel#activityHeader { background: #f4f4f4; border-top: 1px solid #c8c8c8; border-bottom: 1px solid #d8d8d8; color: #2a2a2a; padding: 4px 8px; font-size: 11px; font-weight: 600; }
        QListWidget#activityList { background: #ffffff; border: 0; color: #222222; font-size: 11px; outline: 0; }
        QListWidget#activityList::item { border-bottom: 1px solid #ececec; padding: 0; }
        QLabel#activityIdle { color: #6d6d6d; font-size: 11px; padding: 10px 8px; }
        QLabel#activityTitle { color: #1f1f1f; font-size: 11px; }
        QLabel#activityTitle[finished="true"] { color: #2e7d32; }
        QLabel#activityDetail { color: #5a5a5a; font-size: 10px; }
        QLabel#activityMeta { color: #6a6a6a; font-size: 10px; }
        QProgressBar#activityBar { background: #e4e4e4; border: 0; border-radius: 3px; text-align: center; color: #1a1a1a; font-size: 9px; min-height: 12px; max-height: 12px; }
        QProgressBar#activityBar::chunk { background: #2f66c4; border-radius: 3px; }
        QWidget#databaseBottomBar { background: #ececec; border-top: 1px solid #c8c8c8; }
        QLabel#databaseStatus { color: #333333; font-size: 11px; padding: 0 4px; }
        QCheckBox#databasePreviewPlay, QCheckBox#soundexCheck { font-size: 10px; color: #222222; spacing: 3px; }
        QPushButton#searchResultsButton { font-size: 9px; color: #333333; background: transparent; border: 1px solid #b0b0b0; border-radius: 7px; padding: 0 6px; min-height: 14px; }
        QListWidget#sourceList, QTreeWidget#sourceList { background: #ececec; border: 0; color: #222222; font-size: 11px; outline: 0; }
        QListWidget#sourceList::item, QTreeWidget#sourceList::item { padding: 3px 6px; }
        QListWidget#sourceList::item:selected, QTreeWidget#sourceList::item:selected { background: #2f66c4; color: white; }
        QTreeWidget#studyOutline { background: white; alternate-background-color: #f4f4f4; color: #161616; border: 0; font-size: 11px; outline: 0; selection-background-color: #2f66c4; selection-color: white; }
        QTreeWidget#studyOutline::item { padding: 1px 4px; min-height: 17px; }
        QTreeWidget#studyOutline::item:selected { background: #2f66c4; color: white; }
        QHeaderView::section { background: #ececec; color: #2a2a2a; border: 0; border-right: 1px solid #d4d4d4; border-bottom: 1px solid #c8c8c8; padding: 3px 6px; font-size: 10px; font-weight: 600; }
        QListWidget#databaseThumbnails { background: white; border: 0; border-right: 1px solid #d0d0d0; color: #222222; font-size: 10px; padding: 0; }
        QListWidget#databaseThumbnails::item { background: #111111; border: 1px solid #c7c7c7; margin: 1px; padding: 1px; }
        QListWidget#databaseThumbnails::item:selected { background: #1b1b1b; border: 2px solid #2f66c4; color: #f2f2f2; }
        QSlider#databasePreviewSlider { background: transparent; padding: 0 4px; }
        QSlider::groove:horizontal { height: 5px; background: #b7b7b7; border: 0; border-radius: 2px; }
        QSlider::handle:horizontal { width: 13px; margin: -5px 0; border-radius: 6px; background: #ffffff; border: 1px solid #6f6f6f; }
        QSlider::sub-page:horizontal { background: #5d86c4; border-radius: 2px; }
        QStatusBar { background: #ececec; color: #444444; border-top: 1px solid #d0d0d0; font-size: 10px; }
        QSplitter::handle { background: #d4d4d4; }
        QSplitter::handle:horizontal { width: 1px; }
        QSplitter::handle:vertical { height: 1px; }
        QScrollBar:vertical { background: #f0f0f0; width: 14px; margin: 0; border: 0; }
        QScrollBar:horizontal { background: #f0f0f0; height: 14px; margin: 0; border: 0; }
        QScrollBar::handle:vertical, QScrollBar::handle:horizontal { background: #b8b8b8; border-radius: 4px; min-height: 24px; min-width: 24px; }
        QScrollBar::handle:vertical:hover, QScrollBar::handle:horizontal:hover { background: #9a9a9a; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical, QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { height: 0; width: 0; background: none; border: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical, QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: #f0f0f0; }
    )"));
}

void MainWindow::buildMenusAndToolbar()
{
    // Horos Local Database default toolbar order (BrowserController.m).
    QToolBar *toolbar = addToolBar(QStringLiteral("Database"));
    m_databaseToolbar = toolbar;
    toolbar->setMovable(false);
    toolbar->setFloatable(false);
    toolbar->setIconSize(QSize(22, 22));
    toolbar->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    toolbar->setMinimumHeight(56);

    auto *importButton = new QToolButton(toolbar);
    importButton->setIcon(QIcon(QStringLiteral(":/icons/Import.png")));
    importButton->setText(QStringLiteral("Import"));
    importButton->setToolTip(QStringLiteral("Import a DICOM file or folder"));
    importButton->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    importButton->setPopupMode(QToolButton::MenuButtonPopup);
    auto *importMenu = new QMenu(importButton);
    QAction *importFilesAction = importMenu->addAction(QStringLiteral("Import Files..."));
    importFilesAction->setShortcut(QKeySequence::Open);
    connect(importFilesAction, &QAction::triggered, this, &MainWindow::importFiles);
    QAction *importFolderAction = importMenu->addAction(QStringLiteral("Import Folder..."));
    connect(importFolderAction, &QAction::triggered, this, &MainWindow::importFolder);
    importButton->setMenu(importMenu);
    connect(importButton, &QToolButton::clicked, this, &MainWindow::importFiles);
    toolbar->addWidget(importButton);

    QAction *exportAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/Export.png")), QStringLiteral("Export"));
    exportAction->setToolTip(QStringLiteral("Export selected studies"));
    connect(exportAction, &QAction::triggered, this, &MainWindow::exportSelectedRecords);
    QAction *mailAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/Mail.png")), QStringLiteral("Email"));
    connect(mailAction, &QAction::triggered, this, &MainWindow::emailSelectedImages);
    QAction *movieAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/QTExport.png")), QStringLiteral("Movie Export"));
    connect(movieAction, &QAction::triggered, this, &MainWindow::exportMovieSelected);
    QAction *queryAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/QueryRetrieve.png")), QStringLiteral("Query"));
    queryAction->setToolTip(QStringLiteral("Query / Retrieve Window"));
    connect(queryAction, &QAction::triggered, this, &MainWindow::showQueryRetrieve);
    QAction *sendAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/Send.png")), QStringLiteral("Send"));
    sendAction->setToolTip(QStringLiteral("Send selected studies to a DICOM network node"));
    connect(sendAction, &QAction::triggered, this, &MainWindow::sendSelectedToPacs);
    QAction *anonymizeAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/Anonymizer.png")), QStringLiteral("Anonymizer"));
    connect(anonymizeAction, &QAction::triggered, this, &MainWindow::anonymizeSelected);
    QAction *burnAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/Burner.png")), QStringLiteral("Burn"));
    burnAction->setToolTip(QStringLiteral("Create a DICOM media folder (DICOMDIR) from the selected studies"));
    connect(burnAction, &QAction::triggered, this, &MainWindow::burnSelectedToMedia);
    QAction *xmlAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/XML.png")), QStringLiteral("Meta-Data"));
    connect(xmlAction, &QAction::triggered, this, &MainWindow::showSelectedMetadata);
    QAction *deleteAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/Trash.png")), QStringLiteral("Delete"));
    deleteAction->setShortcut(QKeySequence::Delete);
    connect(deleteAction, &QAction::triggered, this, &MainWindow::deleteSelectedStudies);

    auto *leftSpacer = new QWidget(toolbar);
    leftSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(leftSpacer);

    QAction *viewersAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/windows.png")), QStringLiteral("Viewers"));
    viewersAction->setToolTip(QStringLiteral("Tile open viewer windows"));
    connect(viewersAction, &QAction::triggered, this, &MainWindow::tileViewerWindows);
    QAction *openViewerAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/Viewer.png")), QStringLiteral("2D Viewer"));
    connect(openViewerAction, &QAction::triggered, this, &MainWindow::openSelectedSeries);
    QAction *keysAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/ROIsAndKeys.png")), QStringLiteral("ROIs & Keys"));
    connect(keysAction, &QAction::triggered, this, &MainWindow::openKeyImagesAndRois);
    QAction *cineAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/Movie.png")), QStringLiteral("4D Viewer"));
    cineAction->setToolTip(QStringLiteral("Open the selected series and start cine"));
    connect(cineAction, &QAction::triggered, this, &MainWindow::playSelectedCine);
    QAction *reportAction = toolbar->addAction(QIcon(QStringLiteral(":/icons/Report.png")), QStringLiteral("Report"));
    connect(reportAction, &QAction::triggered, this, &MainWindow::createReport);

    auto *rightSpacer = new QWidget(toolbar);
    rightSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(rightSpacer);

    m_timeIntervalCombo = new QComboBox(toolbar);
    m_timeIntervalCombo->setToolTip(QStringLiteral("Time Interval"));
    m_timeIntervalCombo->addItem(QStringLiteral("None"), 0);
    m_timeIntervalCombo->addItem(QStringLiteral("1 hour"), 1);
    m_timeIntervalCombo->addItem(QStringLiteral("6 hours"), 2);
    m_timeIntervalCombo->addItem(QStringLiteral("12 hours"), 3);
    m_timeIntervalCombo->addItem(QStringLiteral("24 hours"), 7);
    m_timeIntervalCombo->addItem(QStringLiteral("48 hours"), 8);
    m_timeIntervalCombo->addItem(QStringLiteral("Today"), 4);
    m_timeIntervalCombo->addItem(QStringLiteral("Last 7 days"), 5);
    m_timeIntervalCombo->addItem(QStringLiteral("One month"), 6);
    m_timeIntervalCombo->insertSeparator(m_timeIntervalCombo->count());
    m_timeIntervalCombo->addItem(QStringLiteral("Custom"), 100);
    m_timeIntervalCombo->setFixedSize(100, 22);
    m_timeIntervalCombo->setMaxVisibleItems(12);
    m_timeIntervalCombo->view()->setMinimumWidth(120);
    toolbar->addWidget(labeledToolbarItem(toolbar, m_timeIntervalCombo, QStringLiteral("Time Interval")));
    connect(m_timeIntervalCombo, &QComboBox::currentIndexChanged, this, [this](int) {
        const int tag = m_timeIntervalCombo->currentData().toInt();
        if (tag == 100) {
            chooseCustomTimeInterval();
            return;
        }
        m_timeIntervalTag = tag;
        applyDatabaseFilters();
    });

    m_modalityFilterCombo = new QComboBox(toolbar);
    m_modalityFilterCombo->setToolTip(QStringLiteral("Modality"));
    m_modalityFilterCombo->addItem(QStringLiteral("All modalities"));
    m_modalityFilterCombo->insertSeparator(1);
    for (const QString &modality : {QStringLiteral("CR"), QStringLiteral("SC"), QStringLiteral("CT"), QStringLiteral("MR"),
                                    QStringLiteral("PT"), QStringLiteral("NM"), QStringLiteral("US"), QStringLiteral("XA"),
                                    QStringLiteral("MG"), QStringLiteral("DR"), QStringLiteral("RG"), QStringLiteral("DX"),
                                    QStringLiteral("AU"), QStringLiteral("OT"), QStringLiteral("RF"), QStringLiteral("XC"),
                                    QStringLiteral("ES"), QStringLiteral("VL"), QStringLiteral("SR")})
        m_modalityFilterCombo->addItem(modality);
    m_modalityFilterCombo->setFixedSize(100, 22);
    m_modalityFilterCombo->setMaxVisibleItems(24);
    m_modalityFilterCombo->view()->setMinimumWidth(140);
    toolbar->addWidget(labeledToolbarItem(toolbar, m_modalityFilterCombo, QStringLiteral("Modality")));
    connect(m_modalityFilterCombo, &QComboBox::currentIndexChanged, this, [this](int) { applyDatabaseFilters(); });

    auto *searchView = new QWidget;
    searchView->setFixedWidth(154);
    auto *searchLayout = new QVBoxLayout(searchView);
    searchLayout->setContentsMargins(2, 0, 2, 0);
    searchLayout->setSpacing(0);
    m_searchScope = new QComboBox(searchView);
    m_searchScope->hide();
    const QList<QPair<QString, int>> searchScopes = {
        {QStringLiteral("All fields"), 7},
        {QStringLiteral("Patient Name"), 0},
        {QStringLiteral("Patient ID"), 1},
        {QStringLiteral("Study ID"), 2},
        {QStringLiteral("Comments"), 3},
        {QStringLiteral("Comments 2"), 8},
        {QStringLiteral("Comments 3"), 9},
        {QStringLiteral("Comments 4"), 10},
        {QStringLiteral("Study Description"), 4},
        {QStringLiteral("Modality"), 5},
        {QStringLiteral("Accession Number"), 6}
    };
    for (const auto &scope : searchScopes)
        m_searchScope->addItem(scope.first, scope.second);
    m_searchField = new QLineEdit(searchView);
    m_searchField->setPlaceholderText(QStringLiteral("Search"));
    m_searchField->setClearButtonEnabled(true);
    m_searchField->setFixedHeight(20);
    auto *searchMenu = new QMenu(m_searchField);
    QAction *scopeMenuAction = m_searchField->addAction(searchFieldIcon(), QLineEdit::LeadingPosition);
    scopeMenuAction->setToolTip(QStringLiteral("Search"));
    for (int i = 0; i < m_searchScope->count(); ++i) {
        QAction *scopeAction = searchMenu->addAction(m_searchScope->itemText(i));
        scopeAction->setCheckable(true);
        scopeAction->setChecked(i == 0);
        connect(scopeAction, &QAction::triggered, this, [this, searchMenu, i]() {
            m_searchScope->setCurrentIndex(i);
            for (QAction *action : searchMenu->actions())
                action->setChecked(action == searchMenu->actions().at(i));
        });
    }
    connect(scopeMenuAction, &QAction::triggered, this, [this, searchMenu]() {
        searchMenu->exec(m_searchField->mapToGlobal(QPoint(0, m_searchField->height())));
    });
    searchLayout->addWidget(m_searchField);
    auto *soundexRow = new QHBoxLayout;
    soundexRow->setContentsMargins(0, 0, 0, 0);
    soundexRow->setSpacing(4);
    m_soundexCheck = new QCheckBox(QStringLiteral("Soundex"), searchView);
    m_soundexCheck->setObjectName(QStringLiteral("soundexCheck"));
    m_soundexCheck->setMinimumHeight(16);
    m_soundexCheck->setChecked(QSettings().value(QStringLiteral("search/useSoundexForName"), false).toBool());
    soundexRow->addWidget(m_soundexCheck);
    m_searchResultsButton = new QPushButton(searchView);
    m_searchResultsButton->setObjectName(QStringLiteral("searchResultsButton"));
    m_searchResultsButton->setFlat(true);
    m_searchResultsButton->hide();
    soundexRow->addWidget(m_searchResultsButton, 1, Qt::AlignRight);
    searchLayout->addLayout(soundexRow);
    toolbar->addWidget(labeledToolbarItem(toolbar, searchView, QStringLiteral("Search by All Fields"), &m_searchCaption));
    connect(m_searchField, &QLineEdit::textChanged, this, &MainWindow::filterTable);
    connect(m_searchScope, &QComboBox::currentIndexChanged, this, [this](int) {
        const int tag = m_searchScope->currentData().toInt();
        const QString label = tag == 7
            ? QStringLiteral("Search by All Fields")
            : QStringLiteral("Search by %1").arg(m_searchScope->currentText());
        if (m_searchCaption)
            m_searchCaption->setText(label);
        filterTable(m_searchField->text());
    });
    connect(m_soundexCheck, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("search/useSoundexForName"), on);
        filterTable(m_searchField ? m_searchField->text() : QString());
    });
    connect(m_searchResultsButton, &QPushButton::clicked, this, [this]() {
        clearSourceFilter();
    });

    QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("File"));
    fileMenu->addAction(QStringLiteral("Show Database Window"), this, &MainWindow::showDatabaseWindow)
        ->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
    fileMenu->addAction(QStringLiteral("Toggle Albums & Sources drawer"), this, [this]() {
        if (!m_drawerSplit || !m_sourcesPanel)
            return;
        const bool hide = m_sourcesPanel->isVisible() && m_drawerSplit->sizes().value(0) > 8;
        m_sourcesPanel->setVisible(!hide);
        if (!hide)
            m_drawerSplit->setSizes({196, std::max(400, width() - 196)});
    });
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("New Database Folder..."), this, &MainWindow::switchDatabaseRoot);
    QAction *openDatabase = fileMenu->addAction(QStringLiteral("Open Database Folder..."));
    connect(openDatabase, &QAction::triggered, this, &MainWindow::switchDatabaseRoot);
    fileMenu->addSeparator();
    QMenu *albumsMenu = fileMenu->addMenu(QStringLiteral("Albums"));
    albumsMenu->addAction(QStringLiteral("Add an album..."), this, &MainWindow::addAlbum);
    albumsMenu->addAction(QStringLiteral("Add a smart album..."), this, &MainWindow::addSmartAlbum);
    albumsMenu->addAction(QStringLiteral("Delete selected album"), this, &MainWindow::deleteSelectedAlbum);
    fileMenu->addSeparator();
    QMenu *reportMenu = fileMenu->addMenu(QStringLiteral("Report"));
    reportMenu->addAction(QStringLiteral("Open report"), this, &MainWindow::createReport);
    fileMenu->addSeparator();
    QMenu *importMenuBar = fileMenu->addMenu(QStringLiteral("Import"));
    importMenuBar->addAction(importFilesAction);
    importMenuBar->addAction(importFolderAction);
    QMenu *exportMenu = fileMenu->addMenu(QStringLiteral("Export"));
    exportMenu->addAction(QStringLiteral("Export to DICOM Network Node"), this, &MainWindow::sendSelectedToPacs)
        ->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
    exportMenu->addAction(QStringLiteral("Export to Movie"), this, &MainWindow::exportMovieSelected);
    exportMenu->addAction(QStringLiteral("Export to JPEG"), this, &MainWindow::exportSelectedRecords);
    exportMenu->addAction(QStringLiteral("Export to TIFF"), this, &MainWindow::exportSelectedRecords);
    exportMenu->addAction(QStringLiteral("Export to DICOM file(s)"), this, &MainWindow::exportSelectedRecords);
    exportMenu->addAction(QStringLiteral("Export to Email"), this, &MainWindow::emailSelectedImages);
    exportMenu->addAction(QStringLiteral("Export Displayed Database List as..."), this, &MainWindow::exportDisplayedList);
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("Burn..."), this, &MainWindow::burnSelectedToMedia);
    fileMenu->addAction(QStringLiteral("Anonymize..."), this, &MainWindow::anonymizeSelected);
    m_copyOnImportAction = fileMenu->addAction(QStringLiteral("Copy Linked Files to Database Folder"));
    m_copyOnImportAction->setCheckable(true);
    m_copyOnImportAction->setChecked(QSettings().value(QStringLiteral("import/copyToDatabaseFolder"), true).toBool());
    connect(m_copyOnImportAction, &QAction::toggled, this, [](bool checked) {
        QSettings().setValue(QStringLiteral("import/copyToDatabaseFolder"), checked);
    });
    fileMenu->addAction(QStringLiteral("Search"), this, [this]() {
        if (m_searchField)
            m_searchField->setFocus();
    })->setShortcut(QKeySequence::Find);
    fileMenu->addAction(QStringLiteral("Merge Selected Studies"), this, &MainWindow::mergeSelectedStudies);
    fileMenu->addAction(deleteAction);
    fileMenu->addAction(QStringLiteral("Meta-Data..."), this, &MainWindow::showSelectedMetadata);
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("Compress selected DICOM files"), this, [this] { compressSelectedStudies(true); });
    fileMenu->addAction(QStringLiteral("Decompress selected DICOM files"), this, [this] { compressSelectedStudies(false); });
    fileMenu->addSeparator();
    QAction *rebuildDb = fileMenu->addAction(QStringLiteral("Rebuild Entire Database..."));
    connect(rebuildDb, &QAction::triggered, this, &MainWindow::rebuildDatabase);
    QAction *rebuildThumbs = fileMenu->addAction(QStringLiteral("Rebuild Selected Thumbnails"));
    connect(rebuildThumbs, &QAction::triggered, this, &MainWindow::rebuildSelectedThumbnails);
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("DICOM Print..."), this, &MainWindow::printSelected);
    fileMenu->addSeparator();
    QAction *quit = fileMenu->addAction(QStringLiteral("Quit Radiova"));
    quit->setShortcut(QKeySequence::Quit);
    connect(quit, &QAction::triggered, this, &MainWindow::quitRadiova);

    QMenu *networkMenu = menuBar()->addMenu(QStringLiteral("Network"));
    networkMenu->addAction(QStringLiteral("Export to DICOM Network Node"), this, &MainWindow::sendSelectedToPacs)
        ->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
    networkMenu->addSeparator();
    networkMenu->addAction(QStringLiteral("Query / Retrieve Window..."), this, &MainWindow::showQueryRetrieve)
        ->setShortcut(QKeySequence(QStringLiteral("Ctrl+R")));
    networkMenu->addAction(QStringLiteral("Query Selected Patient from Q&R Window..."), this, &MainWindow::showQueryRetrieveForPatient)
        ->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+R")));
    networkMenu->addSeparator();
    networkMenu->addAction(QStringLiteral("Auto Query / Retrieve Window..."), this, &MainWindow::configureAutoQuery);
    networkMenu->addAction(QStringLiteral("Auto Query / Retrieve Refresh"), this, &MainWindow::refreshAutoQuery);
    networkMenu->addSeparator();
    networkMenu->addAction(QStringLiteral("Retrieve selected PACS On-Demand studies"), this, &MainWindow::retrievePacsOnDemand);
    networkMenu->addAction(QStringLiteral("Refresh PACS On-Demand results"), this, &MainWindow::retrievePacsOnDemand)
        ->setShortcut(QKeySequence(QStringLiteral("Ctrl+Y")));
    networkMenu->addSeparator();
    networkMenu->addAction(QStringLiteral("Abort Incoming DICOM Processes (Store-SCU)"), this, &MainWindow::abortIncomingTransfers);
    networkMenu->addSeparator();
    networkMenu->addAction(QStringLiteral("Network Logs"), this, &MainWindow::showTransferLog);

    QMenu *editMenu = menuBar()->addMenu(QStringLiteral("Edit"));
    editMenu->addAction(QStringLiteral("Undo"))->setShortcut(QKeySequence::Undo);
    editMenu->actions().last()->setEnabled(false);
    editMenu->addAction(QStringLiteral("Redo"))->setShortcut(QKeySequence::Redo);
    editMenu->actions().last()->setEnabled(false);
    editMenu->addSeparator();
    editMenu->addAction(QStringLiteral("Cut"))->setEnabled(false);
    editMenu->addAction(QStringLiteral("Copy"))->setEnabled(false);
    editMenu->addAction(QStringLiteral("Paste"))->setEnabled(false);
    editMenu->addAction(QStringLiteral("Select All"), this, [this]() {
        if (m_studyTable)
            m_studyTable->selectAll();
    })->setShortcut(QKeySequence::SelectAll);
    editMenu->addSeparator();
    QAction *editMetadataAction = editMenu->addAction(QStringLiteral("Edit DICOM Metadata..."));
    editMetadataAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
    connect(editMetadataAction, &QAction::triggered, this, &MainWindow::editSelectedMetadata);
    editMenu->addAction(QStringLiteral("Edit Comments..."), this, &MainWindow::editSelectedComment);
    editMenu->addAction(QStringLiteral("Unify Patient Identity..."), this, &MainWindow::unifyPatientIdentity);
    editMenu->addAction(QStringLiteral("Lock Selected Studies"), this, [this] { setSelectedStudiesLocked(true); });
    editMenu->addAction(QStringLiteral("Unlock Selected Studies"), this, [this] { setSelectedStudiesLocked(false); });
    editMenu->addAction(QStringLiteral("Reveal in File Manager"), this, &MainWindow::revealSelectedInFileManager);

    QMenu *formatMenu = menuBar()->addMenu(QStringLiteral("Format"));
    formatMenu->addAction(QStringLiteral("Customize Toolbar..."), this, [this]() {
        if (!m_databaseToolbar)
            return;
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("Customize Toolbar"));
        auto *layout = new QVBoxLayout(&dialog);
        QVector<QCheckBox *> boxes;
        for (QAction *action : m_databaseToolbar->actions()) {
            if (action->isSeparator() || action->text().isEmpty())
                continue;
            auto *box = new QCheckBox(action->text(), &dialog);
            box->setChecked(action->isVisible());
            layout->addWidget(box);
            boxes << box;
        }
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted)
            return;
        int boxIndex = 0;
        for (QAction *action : m_databaseToolbar->actions()) {
            if (action->isSeparator() || action->text().isEmpty())
                continue;
            action->setVisible(boxes[boxIndex++]->isChecked());
        }
    });
    formatMenu->addAction(QStringLiteral("Fullscreen"), this, [this]() {
        if (isFullScreen())
            showMaximized();
        else
            showFullScreen();
    })->setShortcut(QKeySequence(QStringLiteral("Ctrl+F")));

    QMenu *viewerMenu = menuBar()->addMenu(QStringLiteral("2D Viewer"));
    viewerMenu->addAction(openViewerAction);
    viewerMenu->addAction(QStringLiteral("Next Series"), this, [this]() { openViewerCommand(QStringLiteral("nextSeries")); });
    viewerMenu->addAction(QStringLiteral("Previous Series"), this, [this]() { openViewerCommand(QStringLiteral("prevSeries")); });
    viewerMenu->addSeparator();
    viewerMenu->addAction(QStringLiteral("Series List"), this, [this]() { openViewerCommand(QStringLiteral("seriesList")); });
    viewerMenu->addAction(QStringLiteral("Window Width & Level"), this, [this]() { openViewerCommand(QStringLiteral("wl")); });
    viewerMenu->addAction(QStringLiteral("Color Look Up Table"), this, [this]() { openViewerCommand(QStringLiteral("clut")); });
    viewerMenu->addAction(QStringLiteral("Image Tiling"), this, [this]() { openViewerCommand(QStringLiteral("tiling")); });
    viewerMenu->addAction(QStringLiteral("Reset Image View"), this, [this]() { openViewerCommand(QStringLiteral("reset")); });
    viewerMenu->addAction(QStringLiteral("3D Position Panel"), this, [this]() { openViewerCommand(QStringLiteral("threeD")); });
    viewerMenu->addAction(QStringLiteral("Calibrate Resolution"), this, [this]() { openViewerCommand(QStringLiteral("calibrate")); });
    viewerMenu->addAction(QStringLiteral("Thick Slab"), this, [this]() { openViewerCommand(QStringLiteral("thickSlab")); });
    viewerMenu->addAction(QStringLiteral("4D Viewer"), this, [this]() { openViewerCommand(QStringLiteral("fourD")); });
    viewerMenu->addAction(QStringLiteral("Calcium Scoring"), this, [this]() { openViewerCommand(QStringLiteral("calcium")); });
    viewerMenu->addAction(QStringLiteral("PET/CT Orthogonal Viewer"), this, [this]() { openViewerCommand(QStringLiteral("petct")); });
    viewerMenu->addAction(QStringLiteral("Fuse/De-Fuse PET/SPECT - CT"), this, [this]() { openViewerCommand(QStringLiteral("fusion")); });

    QMenu *threeDMenu = menuBar()->addMenu(QStringLiteral("3D Viewer"));
    threeDMenu->addAction(QStringLiteral("3D MPR"), this, [this]() { openSelectedMprMode(int(MprWindow::Mode::Volume)); });
    threeDMenu->addAction(QStringLiteral("3D Curved-MPR"), this, [this]() { openSelectedMprMode(int(MprWindow::Mode::Curved)); });
    threeDMenu->addAction(QStringLiteral("2D Orthogonal MPR"), this, [this]() { openSelectedMprMode(int(MprWindow::Mode::Orthogonal)); });
    threeDMenu->addSeparator();
    threeDMenu->addAction(QStringLiteral("3D MIP"), this, [this]() {
        StudyRecord *record = selectedRecord();
        if (!record) {
            showPlannedFeature(QStringLiteral("Open 3D MIP after importing DICOM data"));
            return;
        }
        openStudyViewer(*record, false);
        for (ViewerWindow *viewer : ViewerWindow::displayedViewers()) {
            if (viewer && viewer->record().seriesKey == record->seriesKey) {
                viewer->openVolumeRendering(4);
                return;
            }
        }
    });
    threeDMenu->addAction(QStringLiteral("3D Volume Rendering"), this, &MainWindow::openSelectedVolumeRendering);
    threeDMenu->addAction(QStringLiteral("3D Surface Rendering"), this, &MainWindow::openSelectedSurfaceRendering);
    threeDMenu->addAction(QStringLiteral("3D Endoscopy"), this, &MainWindow::openSelectedEndoscopy);
    threeDMenu->addSeparator();
    threeDMenu->addAction(QStringLiteral("Open Default 3D Viewer"), this, [this]() {
        const int mode = QSettings().value(QStringLiteral("viewer/default3d"), 0).toInt();
        if (mode == 1)
            openSelectedVolumeRendering();
        else if (mode == 2)
            openViewerCommand(QStringLiteral("mip"));
        else if (mode == 3)
            openSelectedSurfaceRendering();
        else
            openSelectedMprMode(int(MprWindow::Mode::Volume));
    });
    threeDMenu->addAction(QStringLiteral("Reset to Initial View"), this, [this]() { openViewerCommand(QStringLiteral("reset3d")); });
    threeDMenu->addAction(QStringLiteral("Revert Series"), this, [this]() { openViewerCommand(QStringLiteral("revert")); });
    threeDMenu->addSeparator();
    threeDMenu->addAction(QStringLiteral("Axial View"), this, [this]() { openViewerCommand(QStringLiteral("axial")); });
    threeDMenu->addAction(QStringLiteral("Coronal View"), this, [this]() { openViewerCommand(QStringLiteral("coronal")); });
    threeDMenu->addAction(QStringLiteral("Sagittal View"), this, [this]() { openViewerCommand(QStringLiteral("sagittal")); });
    threeDMenu->addSeparator();
    threeDMenu->addAction(QStringLiteral("PET/CT Orthogonal Viewer"), this, [this]() { openViewerCommand(QStringLiteral("petct")); });
    threeDMenu->addAction(QStringLiteral("Calcium Scoring"), this, [this]() { openViewerCommand(QStringLiteral("calcium")); });
    threeDMenu->addAction(QStringLiteral("Fly Thru"), this, [this]() { openViewerCommand(QStringLiteral("flyThru")); });

    QMenu *roiMenu = menuBar()->addMenu(QStringLiteral("ROI"));
    QAction *rtstructAction = roiMenu->addAction(QStringLiteral("Create ROIs from RTSTRUCT"));
    connect(rtstructAction, &QAction::triggered, this, &MainWindow::createRoisFromRtstruct);
    roiMenu->addSeparator();
    roiMenu->addAction(QStringLiteral("ROI Manager..."), this, [this]() { openViewerCommand(QStringLiteral("roi.manager")); });
    roiMenu->addAction(QStringLiteral("ROI Volume"), this, [this]() { openViewerCommand(QStringLiteral("roi.volume")); });
    roiMenu->addAction(QStringLiteral("Histogram of Selected ROI..."), this, [this]() { openViewerCommand(QStringLiteral("roi.histogram")); });
    roiMenu->addAction(QStringLiteral("Grow Region (2D/3D Segmentation)..."), this, [this]() { openViewerCommand(QStringLiteral("roi.grow")); });
    roiMenu->addAction(QStringLiteral("Brush ROIs"), this, [this]() { openViewerCommand(QStringLiteral("roi.brush")); });
    roiMenu->addAction(QStringLiteral("Import ROI(s)..."), this, [this]() { openViewerCommand(QStringLiteral("roi.import")); });
    roiMenu->addAction(QStringLiteral("Cobb Angle"), this, [this]() { openViewerCommand(QStringLiteral("roi.cobb")); });
    roiMenu->addAction(QStringLiteral("Display Cobb angle"), this, [this]() { openViewerCommand(QStringLiteral("roi.cobbDisplay")); });

    QMenu *pluginsMenu = menuBar()->addMenu(QStringLiteral("Plugins"));
    connect(pluginsMenu, &QMenu::aboutToShow, this, [this, pluginsMenu]() {
        PluginRunner::fillMenu(pluginsMenu, this, [this](const QString &path) { openViewerCommand(QStringLiteral("plugin:") + path); });
    });
    PluginRunner::fillMenu(pluginsMenu, this, {});

    m_recentStudiesMenu = menuBar()->addMenu(QStringLiteral("Recent Studies"));
    connect(m_recentStudiesMenu, &QMenu::aboutToShow, this, &MainWindow::populateRecentStudiesMenu);

    QMenu *windowMenu = menuBar()->addMenu(QStringLiteral("Window"));
    windowMenu->addAction(QStringLiteral("Tile Viewer Windows"), this, &MainWindow::tileViewerWindows);
    windowMenu->addAction(QStringLiteral("Close All Viewers"), this, &MainWindow::closeAllViewers);

    QMenu *helpMenu = menuBar()->addMenu(QStringLiteral("Help"));
    helpMenu->addAction(QStringLiteral("Preferences..."), this, &MainWindow::showPreferences)
        ->setShortcut(QKeySequence::Preferences);
    QAction *aboutAction = helpMenu->addAction(QStringLiteral("About Radiova"));
    connect(aboutAction, &QAction::triggered, this, &MainWindow::showAbout);
}

void MainWindow::importPaths(const QStringList &paths)
{
    if (!paths.isEmpty())
        importByUser(paths);
}

void MainWindow::importByUser(const QStringList &paths)
{
    QSet<QString> before;
    for (const StudyRecord &record : std::as_const(m_records))
        before.insert(record.seriesKey);
    const QStringList readable = convertForeignFiles(paths);
    if (readable.isEmpty())
        return;
    scanAndPopulate(readable);
    if (!QSettings().value(QStringLiteral("general/openViewerOnImport"), false).toBool())
        return;
    for (const StudyRecord &record : std::as_const(m_records)) {
        if (!before.contains(record.seriesKey) && record.imageCount() > 0) {
            openStudyViewer(record, true);
            return;
        }
    }
}

QStringList MainWindow::convertForeignFiles(const QStringList &paths)
{
    QStringList readable, foreign;
    for (const QString &path : paths)
        (QFileInfo(path).isFile() && FileConverter::kindOf(path) != FileConverter::Kind::None ? foreign : readable) << path;
    if (foreign.isEmpty())
        return readable;
    if (!m_database.isOpen()) {
        QMessageBox::warning(this, QStringLiteral("Import"), QStringLiteral("The database is not open, so these files cannot be converted."));
        return readable;
    }

    // These files do not say reliably whose they are.
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Whose Files Are These?"));
    auto *form = new QFormLayout(&dialog);
    auto *about = new QLabel(foreign.size() == 1 ? QStringLiteral("%1 is not a DICOM file. Radiova will make a DICOM copy for this patient.").arg(QFileInfo(foreign.first()).fileName())
                                                 : QStringLiteral("These %1 files are not DICOM files. Radiova will make DICOM copies for this patient.").arg(foreign.size()), &dialog);
    about->setTextFormat(Qt::PlainText);
    about->setWordWrap(true);
    form->addRow(about);
    auto *where = new QComboBox(&dialog);
    where->addItem(QStringLiteral("New study"));
    const StudyRecord *chosen = selectedRecord();
    const StudyRecord study = chosen ? *chosen : StudyRecord();
    if (chosen && !study.studyInstanceUid.isEmpty())
        where->addItem(QStringLiteral("Add to %1, %2").arg(study.displayPatient(), study.displayStudy()));
    auto *name = new QLineEdit(&dialog);
    auto *id = new QLineEdit(&dialog);
    auto *description = new QLineEdit(&dialog);
    auto *modality = new QComboBox(&dialog);
    modality->addItems({QStringLiteral("MR"), QStringLiteral("CT"), QStringLiteral("PT"), QStringLiteral("OT")});
    form->addRow(QStringLiteral("Study:"), where);
    form->addRow(QStringLiteral("Patient name:"), name);
    form->addRow(QStringLiteral("Patient ID:"), id);
    form->addRow(QStringLiteral("Study description:"), description);
    form->addRow(QStringLiteral("Volumes were made by:"), modality);
    const bool volumes = std::any_of(foreign.cbegin(), foreign.cend(), [](const QString &path) { return FileConverter::kindOf(path) == FileConverter::Kind::Nifti; });
    form->setRowVisible(modality, volumes);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    const auto refresh = [=]() {
        const bool fresh = where->currentIndex() == 0;
        for (QLineEdit *field : {name, id, description})
            field->setEnabled(fresh);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!fresh || (!name->text().trimmed().isEmpty() && !id->text().trimmed().isEmpty()));
    };
    connect(where, &QComboBox::currentIndexChanged, &dialog, refresh);
    connect(name, &QLineEdit::textChanged, &dialog, refresh);
    connect(id, &QLineEdit::textChanged, &dialog, refresh);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    refresh();
    if (dialog.exec() != QDialog::Accepted)
        return readable;

    FileConverter::Patient patient;
    int number = 9000;
    if (where->currentIndex() == 0) {
        patient.name = name->text().trimmed();
        patient.id = id->text().trimmed();
        patient.studyDescription = description->text().trimmed();
        patient.studyInstanceUid = FileConverter::newUid();
    } else {
        patient.name = study.patientName;
        patient.id = study.patientId;
        patient.birthDate = study.patientBirthDate;
        patient.studyInstanceUid = study.studyInstanceUid;
        patient.studyDescription = study.studyDescription;
        patient.studyDate = study.studyDate;
        patient.studyTime = study.studyTime;
        patient.accessionNumber = study.accessionNumber;
        for (const StudyRecord &record : std::as_const(m_records)) {
            if (record.studyInstanceUid == study.studyInstanceUid)
                number = std::max(number, record.seriesNumber.toInt());
        }
    }
    patient.modality = modality->currentText();
    QStringList failed;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (const QString &path : std::as_const(foreign)) {
        const QString folder = QDir(m_database.dataDirectory()).filePath(FileConverter::newUid());
        QString error;
        if (FileConverter::convert(path, patient, ++number, folder, &error).isEmpty()) {
            failed << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), error);
            QDir().rmdir(folder);
        } else {
            readable << folder;
        }
    }
    QApplication::restoreOverrideCursor();
    if (!failed.isEmpty())
        QMessageBox::warning(this, QStringLiteral("Import"), QStringLiteral("These files could not be imported:\n\n%1").arg(failed.join(QLatin1Char('\n'))));
    return readable;
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile())
            paths << url.toLocalFile();
    }
    if (!paths.isEmpty()) {
        event->acceptProposedAction();
        importByUser(paths);
    }
}

void MainWindow::importFiles()
{
    const QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("Import Files"), QString(), QStringLiteral("All files (*);;DICOM files (*.dcm *.ima);;NIfTI volumes (*.nii *.nii.gz *.hdr);;Pictures and PDF (*.jpg *.jpeg *.png *.gif *.bmp *.tif *.tiff *.webp *.pdf)"));
    if (!files.isEmpty())
        importByUser(files);
}

void MainWindow::importFolder()
{
    const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Import DICOM folder"));
    if (!folder.isEmpty())
        importByUser({folder});
}

void MainWindow::scanAndPopulate(const QStringList &paths, bool routeNewFiles)
{
    if (m_scanRunning) {
        m_pendingScanPaths << paths;
        m_pendingScanRoute = m_pendingScanRoute || routeNewFiles;
        return;
    }
    m_scanRunning = true;
    ViewerWindow *frontViewer = nullptr;
    for (ViewerWindow *viewer : ViewerWindow::displayedViewers()) {
        if (viewer && viewer->isVisible() && (!frontViewer || viewer->isActiveWindow()))
            frontViewer = viewer;
    }
    const bool keepViewerInFront = frontViewer != nullptr;
    auto restoreViewer = [frontViewer, keepViewerInFront]() {
        if (!keepViewerInFront || !frontViewer || !frontViewer->isVisible())
            return;
        frontViewer->raise();
        frontViewer->activateWindow();
    };

    const QString importActivity = ActivityCenter::instance().begin(QStringLiteral("Scanning DICOM images"));
    ActivityCenter::instance().setDetail(importActivity, QStringLiteral("Reading files"));

    QSet<QString> knownFiles;
    for (const StudyRecord &record : std::as_const(m_records)) {
        for (const QString &path : record.filePaths)
            knownFiles.insert(path);
    }

    // Scan and copy off the GUI thread. A study of a few hundred images
    // otherwise blocks the window long enough for Windows to mark it not responding.
    const bool copyIntoDatabase = m_copyOnImportAction && m_copyOnImportAction->isChecked() && m_database.isOpen();
    const QString dataDir = copyIntoDatabase ? m_database.dataDirectory() : QString();
    QFuture<QVector<StudyRecord>> future = QtConcurrent::run([paths, copyIntoDatabase, dataDir, importActivity]() {
        QVector<StudyRecord> records = DicomScanner::scanPaths(paths, [importActivity](int scanned, int total, const QString &) {
            if (total > 0)
                ActivityCenter::instance().setProgress(importActivity, scanned, total);
        });
        if (copyIntoDatabase) {
            ActivityCenter::instance().setDetail(importActivity, QStringLiteral("Copying into the database"));
            int totalFiles = 0;
            for (const StudyRecord &record : records)
                totalFiles += record.filePaths.size();
            int copied = 0;
            for (StudyRecord &record : records) {
                copyRecordIntoDatabase(record, dataDir);
                copied += record.filePaths.size();
                ActivityCenter::instance().setProgress(importActivity, copied, qMax(1, totalFiles));
            }
        }
        return records;
    });
    QFutureWatcher<QVector<StudyRecord>> watcher;
    QEventLoop loop;
    QObject::connect(&watcher, &QFutureWatcher<QVector<StudyRecord>>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(future);
    if (!future.isFinished())
        loop.exec();
    QVector<StudyRecord> scanned = future.result();
    restoreViewer();

    auto finishScan = [this]() {
        m_scanRunning = false;
        if (m_pendingScanPaths.isEmpty())
            return;
        const QStringList pending = m_pendingScanPaths;
        const bool routePending = m_pendingScanRoute;
        m_pendingScanPaths.clear();
        m_pendingScanRoute = false;
        scanAndPopulate(pending, routePending);
    };

    if (scanned.isEmpty()) {
        ActivityCenter::instance().end(importActivity);
        if (keepViewerInFront)
            statusBar()->showMessage(QStringLiteral("Radiova did not find readable DICOM image series in the selected input."), 6000);
        else
            QMessageBox::information(this, QStringLiteral("No DICOM series found"), QStringLiteral("Radiova did not find readable DICOM image series in the selected input."));
        restoreViewer();
        finishScan();
        return;
    }

    if (copyIntoDatabase)
        statusBar()->showMessage(QStringLiteral("Copied %1 series into %2").arg(scanned.size()).arg(dataDir), 6000);

    QVector<StudyRecord> dirty;
    for (const StudyRecord &record : scanned) {
        const auto existing = std::find_if(m_records.begin(), m_records.end(), [&record](const StudyRecord &candidate) {
            return candidate.seriesKey == record.seriesKey;
        });
        if (existing == m_records.end()) {
            m_records << record;
            dirty << record;
        } else {
            existing->filePaths = mergeSeriesFiles(
                existing->filePaths, record.filePaths,
                QSettings().value(QStringLiteral("listener/replaceExisting"), false).toBool());
            dirty << *existing;
        }
    }

    ActivityCenter::instance().setDetail(importActivity, QStringLiteral("Saving the catalog"));
    if (m_database.isOpen() && !dirty.isEmpty() && !m_database.saveSeries(dirty))
        statusBar()->showMessage(QStringLiteral("Warning: series index could not be saved: %1").arg(m_database.errorString()), 8000);
    ActivityCenter::instance().end(importActivity);

    populateTable();
    statusBar()->showMessage(QStringLiteral("Imported %1 series").arg(scanned.size()), 6000);

    QStringList freshFiles;
    for (const StudyRecord &record : scanned) {
        const auto existing = std::find_if(m_records.begin(), m_records.end(), [&record](const StudyRecord &candidate) {
            return candidate.seriesKey == record.seriesKey;
        });
        const QStringList pathsNow = existing == m_records.end() ? record.filePaths : existing->filePaths;
        for (const QString &path : pathsNow) {
            if (!knownFiles.contains(path))
                freshFiles << path;
        }
    }
    freshFiles.removeDuplicates();
    if (routeNewFiles && !freshFiles.isEmpty())
        RoutingRules::instance().routeFiles(freshFiles);
    restoreViewer();
    finishScan();
}

void MainWindow::populateTable()
{
    const QHash<QString, QStringList> albumNames = m_database.isOpen() ? m_database.seriesAlbumNames() : QHash<QString, QStringList>();

    QVector<QString> studyKeys;
    QVector<QVector<int>> groupedRows;
    for (int i = 0; i < m_records.size(); ++i) {
        const StudyRecord &record = m_records[i];
        const QString key = record.studyInstanceUid.isEmpty() ? record.seriesKey : record.studyInstanceUid;
        int group = static_cast<int>(studyKeys.indexOf(key));
        if (group < 0) {
            studyKeys << key;
            groupedRows << QVector<int>();
            group = studyKeys.size() - 1;
        }
        groupedRows[group] << i;
    }

    const QString previousStudyKey = studyKeyOf(m_studyTable->currentItem());
    QSet<QString> expandedStudies;
    for (int row = 0; row < m_studyTable->topLevelItemCount(); ++row) {
        QTreeWidgetItem *item = m_studyTable->topLevelItem(row);
        if (item && item->isExpanded())
            expandedStudies.insert(item->data(0, Qt::UserRole).toString());
    }
    const QSignalBlocker outlineBlocker(m_studyTable);
    m_studyTable->clear();
    QFont studyFont = m_studyTable->font();
    studyFont.setWeight(QFont::DemiBold);
    for (int row = 0; row < groupedRows.size(); ++row) {
        const QVector<int> &seriesRows = groupedRows[row];
        const StudyRecord &record = m_records[seriesRows.first()];
        int imageCount = 0;
        bool locked = false;
        QStringList modalities;
        QStringList albums;
        QString comments;
        QString dateAdded;
        QString dateOpened;
        for (int index : seriesRows) {
            const StudyRecord &series = m_records[index];
            imageCount += series.imageCount();
            locked = locked || series.locked;
            if (!series.modality.isEmpty() && !modalities.contains(series.modality))
                modalities << series.modality;
            const QStringList names = albumNames.value(series.seriesKey);
            for (const QString &name : names) {
                if (!albums.contains(name))
                    albums << name;
            }
            if (comments.isEmpty())
                comments = series.comments;
            if (dateAdded.isEmpty())
                dateAdded = series.dateAdded;
            if (dateOpened < series.dateOpened)
                dateOpened = series.dateOpened;
        }

        QStringList values(horosColumnTitles().size());
        values[0] = record.displayPatient();
        values[3] = record.patientId;
        values[4] = horosAgeText(record);
        values[5] = record.accessionNumber;
        values[6] = record.displayStudy();
        values[7] = modalities.join(QStringLiteral(" "));
        values[8] = record.studyId;
        values[9] = comments;
        values[11] = dicomDateTimeDisplay(record.studyDate, record.studyTime);
        values[12] = QString::number(imageCount);
        values[13] = QString::number(seriesRows.size());
        values[14] = isoToDisplay(dateAdded);
        values[15] = isoToDisplay(dateOpened);
        values[16] = record.referringPhysician;
        values[17] = record.performingPhysician;
        values[18] = record.institutionName;
        values[19] = albums.join(QStringLiteral(", "));
        const QDate birth = QDate::fromString(record.patientBirthDate, QStringLiteral("yyyyMMdd"));
        values[20] = birth.isValid() ? QLocale::system().toString(birth, QLocale::ShortFormat) : record.patientBirthDate;

        auto *studyItem = new QTreeWidgetItem(m_studyTable, values);
        studyItem->setData(0, Qt::UserRole, studyKeys[row]);
        studyItem->setData(0, Qt::UserRole + 1, QStringLiteral("study"));
        studyItem->setFont(0, studyFont);
        if (locked) {
            studyItem->setIcon(2, lockIcon());
            studyItem->setToolTip(2, QStringLiteral("Locked — cannot be deleted"));
            studyItem->setTextAlignment(2, Qt::AlignCenter);
        }
        for (int column : {4, 7, 8, 12, 13})
            studyItem->setTextAlignment(column, Qt::AlignCenter);

        for (int index : seriesRows) {
            const StudyRecord &series = m_records[index];
            auto *seriesItem = new QTreeWidgetItem(studyItem);
            seriesItem->setText(0, series.displaySeries());
            seriesItem->setText(6, series.displaySeries());
            seriesItem->setText(7, series.modality);
            seriesItem->setText(8, series.seriesNumber);
            seriesItem->setText(9, series.comments);
            seriesItem->setText(11, dicomDateTimeDisplay(series.seriesDate.isEmpty() ? series.studyDate : series.seriesDate,
                                                         series.seriesTime.isEmpty() ? series.studyTime : series.seriesTime));
            seriesItem->setText(12, QString::number(series.imageCount()));
            seriesItem->setText(14, isoToDisplay(series.dateAdded));
            seriesItem->setText(15, isoToDisplay(series.dateOpened));
            seriesItem->setText(19, albumNames.value(series.seriesKey).join(QStringLiteral(", ")));
            seriesItem->setData(0, Qt::UserRole, series.seriesKey);
            seriesItem->setData(0, Qt::UserRole + 1, QStringLiteral("series"));
            seriesItem->setToolTip(0, QStringLiteral("%1 · %2 images").arg(series.modality).arg(series.imageCount()));
            if (series.locked) {
                seriesItem->setIcon(2, lockIcon());
                seriesItem->setToolTip(2, QStringLiteral("Locked — cannot be deleted"));
                seriesItem->setTextAlignment(2, Qt::AlignCenter);
            }
            seriesItem->setTextAlignment(7, Qt::AlignCenter);
            seriesItem->setTextAlignment(8, Qt::AlignCenter);
            seriesItem->setTextAlignment(12, Qt::AlignCenter);
        }
        // Horos keeps studies collapsed until the user opens them.
        studyItem->setExpanded(expandedStudies.contains(studyKeys[row]));
    }
    m_databaseStatus->setText(QStringLiteral("Local Database: %1 studies, %2 series")
                                  .arg(groupedRows.size())
                                  .arg(m_records.size()));
    if (m_modalityFilterCombo) {
        const QString current = m_modalityFilterCombo->currentText();
        QStringList extra;
        for (const StudyRecord &record : std::as_const(m_records)) {
            const QString modality = record.modality.trimmed().toUpper();
            if (modality.isEmpty() || m_modalityFilterCombo->findText(modality) >= 0 || extra.contains(modality))
                continue;
            extra << modality;
        }
        extra.sort();
        if (!extra.isEmpty()) {
            const QSignalBlocker blocker(m_modalityFilterCombo);
            m_modalityFilterCombo->addItems(extra);
            const int index = m_modalityFilterCombo->findText(current);
            if (index >= 0)
                m_modalityFilterCombo->setCurrentIndex(index);
        }
    }
    if (m_searchField)
        filterTable(m_searchField->text());
    QTreeWidgetItem *restore = nullptr;
    QTreeWidgetItem *firstVisible = nullptr;
    for (int row = 0; row < m_studyTable->topLevelItemCount(); ++row) {
        QTreeWidgetItem *item = m_studyTable->topLevelItem(row);
        if (!item || item->isHidden())
            continue;
        if (!firstVisible)
            firstVisible = item;
        if (!previousStudyKey.isEmpty() && item->data(0, Qt::UserRole).toString() == previousStudyKey)
            restore = item;
    }
    if (restore || firstVisible)
        selectStudyItem(restore ? restore : firstVisible);
    updateSeriesPreview();
}

void MainWindow::fitDatabaseThumbnails()
{
    if (!m_thumbnailStrip)
        return;

    int viewport = m_thumbnailStrip->viewport()->width();
    if (viewport < 120)
        viewport = std::max(120, m_thumbnailStrip->width() - 18);

    // Two columns must fit inside the viewport. A cell of exactly half the
    // width spills onto the next row and leaves the strip half empty.
    const int columns = 2;
    const int usable = std::max(120, viewport - 8);
    const int cellWidth = std::max(96, usable / columns);
    const int icon = std::max(84, cellWidth - 10);
    const QSize iconSize(icon, icon);
    const QSize gridSize(cellWidth, icon + 30);
    m_thumbnailStrip->setIconSize(iconSize);
    m_thumbnailStrip->setGridSize(gridSize);
    m_thumbnailStrip->doItemsLayout();
}

void MainWindow::updateSeriesPreview()
{
    fitDatabaseThumbnails();
    m_thumbnailStrip->clear();
    m_previewSlider->setMaximum(0);
    m_previewViewport->setImage(QImage());
    m_previewViewport->setOverlayLines({});
    m_previewSeriesKey.clear();

    StudyRecord *record = selectedRecord();
    if (!record)
        return;

    if (!m_previewReader.loadSeries(record->filePaths)) {
        m_previewViewport->setOverlayLines({record->displayPatient(), QStringLiteral("Series could not be decoded")});
        return;
    }

    m_previewSeriesKey = record->seriesKey;
    const int frameCount = m_previewReader.frameCount();

    QVector<StudyRecord> relatedSeries;
    for (const StudyRecord &candidate : m_records) {
        if (!record->studyInstanceUid.isEmpty() && candidate.studyInstanceUid == record->studyInstanceUid)
            relatedSeries << candidate;
    }
    if (relatedSeries.isEmpty())
        relatedSeries << *record;

    for (const StudyRecord &series : relatedSeries) {
        const int version = m_thumbnailVersions.value(series.seriesKey, 0);
        // A versioned cache key forces a fresh decode after "Rebuild Thumbnails".
        const QString cacheKey = version > 0 ? series.seriesKey + QStringLiteral("@%1").arg(version) : series.seriesKey;
        const QSize iconSize = m_thumbnailStrip->iconSize();
        const QImage image = DicomImageReader::seriesThumbnail(cacheKey, series.filePaths, iconSize);
        auto *item = new QListWidgetItem(QStringLiteral("%1\n%2 im").arg(series.modality).arg(series.imageCount()));
        item->setToolTip(series.displaySeries());
        item->setData(Qt::UserRole, series.seriesKey);
        item->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
        if (!image.isNull())
            item->setIcon(QIcon(QPixmap::fromImage(image)));
        m_thumbnailStrip->addItem(item);
        if (series.seriesKey == m_previewSeriesKey)
            m_thumbnailStrip->setCurrentItem(item);
    }
    const QSize fittedIcon = m_thumbnailStrip->iconSize();
    fitDatabaseThumbnails();
    if (!m_fittingThumbnails && m_thumbnailStrip->iconSize() != fittedIcon) {
        m_fittingThumbnails = true;
        updateSeriesPreview();
        m_fittingThumbnails = false;
    }

    m_previewSlider->setMaximum(std::max(0, frameCount - 1));
    m_previewSlider->setValue(0);
    showPreviewFrame(0);
}

void MainWindow::showPreviewFrame(int index)
{
    if (m_previewReader.frameCount() <= 0)
        return;

    const int frame = std::clamp(index, 0, m_previewReader.frameCount() - 1);
    const QImage image = m_previewReader.frameAt(frame, m_previewReader.defaultWindowCenter(), m_previewReader.defaultWindowWidth());
    m_previewViewport->setImage(image);
    StudyRecord *record = selectedRecord();
    if (record) {
        m_previewViewport->setOverlayLines({
            record->displayPatient(),
            QStringLiteral("%1 · %2").arg(record->modality, record->displaySeries()),
            QStringLiteral("Image %1/%2 · WL %3 · WW %4")
                .arg(frame + 1)
                .arg(m_previewReader.frameCount())
                .arg(QString::number(m_previewReader.defaultWindowCenter(), 'f', 0),
                     QString::number(m_previewReader.defaultWindowWidth(), 'f', 0))
        });
    }
}

void MainWindow::filterTable(const QString &text)
{
    const QString needle = text.trimmed();
    const int scope = m_searchScope ? m_searchScope->currentData().toInt() : 7;
    const bool useSoundex = m_soundexCheck && m_soundexCheck->isChecked();

    for (int row = 0; row < m_studyTable->topLevelItemCount(); ++row) {
        QTreeWidgetItem *studyItem = m_studyTable->topLevelItem(row);
        const QString studyKey = studyItem ? studyItem->data(0, Qt::UserRole).toString() : QString();
        const QVector<int> indexes = seriesIndexesForStudyKey(studyKey);

        // Album / smart-source filter: the row passes if any of its series passes.
        bool sourceMatches = !m_useKeyFilter && !m_useSmartFilter;
        if (!sourceMatches) {
            for (int index : indexes) {
                if (recordMatchesSourceFilter(m_records[index])) {
                    sourceMatches = true;
                    break;
                }
            }
        }

        // Text filter
        bool textMatches = needle.isEmpty();
        if (!textMatches && scope == 7) {
            auto itemTextMatches = [&needle](const QTreeWidgetItem *item) {
                if (!item)
                    return false;
                for (int column = 0; column < item->columnCount(); ++column) {
                    if (item->text(column).contains(needle, Qt::CaseInsensitive))
                        return true;
                }
                return false;
            };
            textMatches = itemTextMatches(studyItem);
            if (!textMatches && studyItem) {
                for (int child = 0; child < studyItem->childCount(); ++child) {
                    if (itemTextMatches(studyItem->child(child))) {
                        textMatches = true;
                        break;
                    }
                }
            }
            if (!textMatches && useSoundex) {
                for (int index : indexes) {
                    if (soundexMatches(m_records[index].patientName, needle)
                        || soundexMatches(m_records[index].displayPatient(), needle)) {
                        textMatches = true;
                        break;
                    }
                }
            }
        } else if (!textMatches) {
            for (int index : indexes) {
                const StudyRecord &record = m_records[index];
                QString fieldValue;
                switch (scope) {
                case 0: fieldValue = record.patientName; break;
                case 1: fieldValue = record.patientId; break;
                case 2: fieldValue = record.studyId; break;
                case 3: fieldValue = record.comments; break;
                case 4: fieldValue = record.studyDescription; break;
                case 5: fieldValue = record.modality; break;
                case 6: fieldValue = record.accessionNumber; break;
                default: break;
                }
                const bool fieldHit = fieldValue.contains(needle, Qt::CaseInsensitive)
                    || (useSoundex && (scope == 0) && (soundexMatches(fieldValue, needle)
                                                       || soundexMatches(record.displayPatient(), needle)));
                if (fieldHit) {
                    textMatches = true;
                    break;
                }
            }
        }

        bool timeMatches = m_timeIntervalTag == 0;
        if (!timeMatches) {
            const QDateTime now = QDateTime::currentDateTime();
            QDateTime start;
            QDateTime end;
            switch (m_timeIntervalTag) {
            case 1: start = now.addSecs(-3600); break;
            case 2: start = now.addSecs(-6 * 3600); break;
            case 3: start = now.addSecs(-12 * 3600); break;
            case 7: start = now.addSecs(-24 * 3600); break;
            case 8: start = now.addSecs(-48 * 3600); break;
            case 4: start = QDateTime(QDate::currentDate(), QTime(0, 0)); break;
            case 5: start = now.addDays(-7); break;
            case 6: start = now.addMonths(-1); break;
            case 100:
                start = m_customIntervalStart;
                end = m_customIntervalEnd;
                break;
            default: break;
            }
            for (int index : indexes) {
                QDateTime dt = m_records[index].studyDateTime();
                if (!dt.isValid())
                    dt = QDateTime::fromString(m_records[index].dateAdded, Qt::ISODate);
                if (!dt.isValid())
                    continue;
                const bool afterStart = !start.isValid() || dt >= start;
                const bool beforeEnd = !end.isValid() || dt <= end;
                if (afterStart && beforeEnd) {
                    timeMatches = true;
                    break;
                }
            }
        }

        bool modalityMatches = true;
        if (m_modalityFilterCombo && m_modalityFilterCombo->currentIndex() > 0) {
            const QString wanted = m_modalityFilterCombo->currentText();
            modalityMatches = false;
            for (int index : indexes) {
                if (m_records[index].modality.compare(wanted, Qt::CaseInsensitive) == 0) {
                    modalityMatches = true;
                    break;
                }
            }
        }

        if (studyItem)
            studyItem->setHidden(!(sourceMatches && textMatches && timeMatches && modalityMatches));
    }

    if (m_searchResultsButton) {
        int visible = 0;
        int entireMatches = 0;
        const bool albumFilter = m_useKeyFilter || m_useSmartFilter;
        for (int row = 0; row < m_studyTable->topLevelItemCount(); ++row) {
            QTreeWidgetItem *studyItem = m_studyTable->topLevelItem(row);
            if (!studyItem)
                continue;
            if (!studyItem->isHidden())
                ++visible;
            const QString studyKey = studyItem->data(0, Qt::UserRole).toString();
            const QVector<int> indexes = seriesIndexesForStudyKey(studyKey);
            bool textMatches = needle.isEmpty();
            if (!textMatches && scope == 7) {
                auto itemTextMatches = [&needle](const QTreeWidgetItem *item) {
                    if (!item)
                        return false;
                    for (int column = 0; column < item->columnCount(); ++column) {
                        if (item->text(column).contains(needle, Qt::CaseInsensitive))
                            return true;
                    }
                    return false;
                };
                textMatches = itemTextMatches(studyItem);
                if (!textMatches) {
                    for (int child = 0; child < studyItem->childCount() && !textMatches; ++child)
                        textMatches = itemTextMatches(studyItem->child(child));
                }
                if (!textMatches && useSoundex) {
                    for (int index : indexes) {
                        if (soundexMatches(m_records[index].patientName, needle)
                            || soundexMatches(m_records[index].displayPatient(), needle)) {
                            textMatches = true;
                            break;
                        }
                    }
                }
            } else if (!textMatches) {
                for (int index : indexes) {
                    const StudyRecord &record = m_records[index];
                    QString fieldValue;
                    switch (scope) {
                    case 0: fieldValue = record.patientName; break;
                    case 1: fieldValue = record.patientId; break;
                    case 2: fieldValue = record.studyId; break;
                    case 3: fieldValue = record.comments; break;
                    case 4: fieldValue = record.studyDescription; break;
                    case 5: fieldValue = record.modality; break;
                    case 6: fieldValue = record.accessionNumber; break;
                    default: break;
                    }
                    if (fieldValue.contains(needle, Qt::CaseInsensitive)
                        || (useSoundex && scope == 0 && (soundexMatches(fieldValue, needle)
                                                         || soundexMatches(record.displayPatient(), needle)))) {
                        textMatches = true;
                        break;
                    }
                }
            }
            bool timeMatches = m_timeIntervalTag == 0;
            if (!timeMatches) {
                // Entire-DB count ignores album membership, matching Horos searchInEntireDBResult.
                timeMatches = true;
                for (int index : indexes) {
                    QDateTime dt = m_records[index].studyDateTime();
                    if (!dt.isValid())
                        dt = QDateTime::fromString(m_records[index].dateAdded, Qt::ISODate);
                    if (!dt.isValid())
                        continue;
                    const QDateTime now = QDateTime::currentDateTime();
                    QDateTime start;
                    QDateTime end;
                    switch (m_timeIntervalTag) {
                    case 1: start = now.addSecs(-3600); break;
                    case 2: start = now.addSecs(-6 * 3600); break;
                    case 3: start = now.addSecs(-12 * 3600); break;
                    case 7: start = now.addSecs(-24 * 3600); break;
                    case 8: start = now.addSecs(-48 * 3600); break;
                    case 4: start = QDateTime(QDate::currentDate(), QTime(0, 0)); break;
                    case 5: start = now.addDays(-7); break;
                    case 6: start = now.addMonths(-1); break;
                    case 100:
                        start = m_customIntervalStart;
                        end = m_customIntervalEnd;
                        break;
                    default: break;
                    }
                    const bool afterStart = !start.isValid() || dt >= start;
                    const bool beforeEnd = !end.isValid() || dt <= end;
                    if (afterStart && beforeEnd) {
                        timeMatches = true;
                        break;
                    }
                    timeMatches = false;
                }
            }
            bool modalityMatches = true;
            if (m_modalityFilterCombo && m_modalityFilterCombo->currentIndex() > 0) {
                const QString wanted = m_modalityFilterCombo->currentText();
                modalityMatches = false;
                for (int index : indexes) {
                    if (m_records[index].modality.compare(wanted, Qt::CaseInsensitive) == 0) {
                        modalityMatches = true;
                        break;
                    }
                }
            }
            if (textMatches && timeMatches && modalityMatches)
                ++entireMatches;
        }
        const bool showResults = albumFilter && !needle.isEmpty() && entireMatches > visible;
        m_searchResultsButton->setVisible(showResults);
        if (showResults) {
            m_searchResultsButton->setText(entireMatches == 1
                ? QStringLiteral("1 result in entire DB")
                : QStringLiteral("%1 results in entire DB").arg(entireMatches));
        }
    }

    QTreeWidgetItem *currentStudy = studyItemOf(m_studyTable->currentItem());
    if (!currentStudy || currentStudy->isHidden()) {
        for (int row = 0; row < m_studyTable->topLevelItemCount(); ++row) {
            QTreeWidgetItem *item = m_studyTable->topLevelItem(row);
            if (item && !item->isHidden()) {
                selectStudyItem(item);
                return;
            }
        }
        m_studyTable->clearSelection();
        updateSeriesPreview();
    }
}

void MainWindow::applyDatabaseFilters()
{
    filterTable(m_searchField ? m_searchField->text() : QString());
}

void MainWindow::chooseCustomTimeInterval()
{
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Custom Time Interval"));
    auto *form = new QFormLayout(&dialog);
    auto *fromEdit = new QDateTimeEdit(m_customIntervalStart.isValid() ? m_customIntervalStart : QDateTime::currentDateTime().addDays(-1), &dialog);
    auto *toEdit = new QDateTimeEdit(m_customIntervalEnd.isValid() ? m_customIntervalEnd : QDateTime::currentDateTime(), &dialog);
    fromEdit->setCalendarPopup(true);
    toEdit->setCalendarPopup(true);
    form->addRow(QStringLiteral("From"), fromEdit);
    form->addRow(QStringLiteral("To"), toEdit);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) {
        if (m_timeIntervalCombo) {
            const QSignalBlocker blocker(m_timeIntervalCombo);
            const int previous = m_timeIntervalCombo->findData(m_timeIntervalTag);
            m_timeIntervalCombo->setCurrentIndex(previous >= 0 ? previous : 0);
        }
        return;
    }
    m_customIntervalStart = fromEdit->dateTime();
    m_customIntervalEnd = toEdit->dateTime();
    m_timeIntervalTag = 100;
    applyDatabaseFilters();
}

void MainWindow::openSelectedSeries()
{
    StudyRecord *record = selectedRecord();
    if (!record) {
        showPlannedFeature(QStringLiteral("Open a series after importing DICOM data"));
        return;
    }
    QTreeWidgetItem *current = m_studyTable ? m_studyTable->currentItem() : nullptr;
    openStudyViewer(*record, current && !current->parent());
}

void MainWindow::openViewerCommand(const QString &command)
{
    openSelectedSeries();
    StudyRecord *record = selectedRecord();
    if (!record)
        return;
    for (ViewerWindow *viewer : ViewerWindow::displayedViewers()) {
        if (!viewer || viewer->record().seriesKey != record->seriesKey)
            continue;
        viewer->runCommand(command);
        return;
    }
}

void MainWindow::applyWebServerSettings()
{
    const QSettings settings;
    if (!m_webServer)
        m_webServer = new WebServer(this);
    m_webServer->stop();
    if (!settings.value(QStringLiteral("web/enabled"), false).toBool())
        return;
    WebServer::Settings web;
    web.port = quint16(settings.value(QStringLiteral("web/port"), 8080).toInt());
    web.network = settings.value(QStringLiteral("web/network"), false).toBool();
    web.databasePath = m_database.databasePath();
    QString error;
    if (!m_webServer->start(web, &error))
        statusBar()->showMessage(QStringLiteral("Web server: %1").arg(error), 10000);
}

void MainWindow::openSelectedMpr()
{
    openSelectedMprMode(int(MprWindow::Mode::Orthogonal));
}

void MainWindow::openSelectedMprMode(int mode)
{
    StudyRecord *record = selectedRecord();
    if (!record) {
        showPlannedFeature(QStringLiteral("Open MPR after importing DICOM data"));
        return;
    }
    openStudyViewer(*record, false);
    for (ViewerWindow *viewer : ViewerWindow::displayedViewers()) {
        if (viewer && viewer->record().seriesKey == record->seriesKey) {
            viewer->openMpr(mode);
            return;
        }
    }
}

void MainWindow::openSelectedVolumeRendering()
{
    StudyRecord *record = selectedRecord();
    if (!record) {
        showPlannedFeature(QStringLiteral("Open 3D volume rendering after importing DICOM data"));
        return;
    }
    openStudyViewer(*record, false);
    for (ViewerWindow *viewer : ViewerWindow::displayedViewers()) {
        if (viewer && viewer->record().seriesKey == record->seriesKey) {
            viewer->openVolumeRendering();
            return;
        }
    }
}

void MainWindow::editSelectedMetadata()
{
    StudyRecord *record = selectedRecord();
    if (!record) {
        showPlannedFeature(QStringLiteral("Edit DICOM metadata after importing DICOM data"));
        return;
    }

    QVector<StudyRecord> relatedSeries;
    for (const StudyRecord &candidate : m_records) {
        if (!record->studyInstanceUid.isEmpty() && candidate.studyInstanceUid == record->studyInstanceUid)
            relatedSeries << candidate;
    }
    if (relatedSeries.isEmpty())
        relatedSeries << *record;

    MetadataEditDialog dialog(relatedSeries, this);
    if (dialog.exec() != QDialog::Accepted || !dialog.changesApplied())
        return;

    QSet<QString> affectedKeys;
    for (const StudyRecord &series : relatedSeries)
        affectedKeys.insert(series.seriesKey);

    QVector<StudyRecord> dirty;
    for (StudyRecord &candidate : m_records) {
        if (affectedKeys.contains(candidate.seriesKey)) {
            reloadRecordMetadata(candidate);
            dirty << candidate;
        }
    }

    if (m_database.isOpen() && !dirty.isEmpty() && !m_database.saveSeries(dirty))
        statusBar()->showMessage(QStringLiteral("Warning: series index could not be saved: %1").arg(m_database.errorString()), 8000);

    const DicomTagEditor::TagEditResult result = dialog.lastResult();
    populateTable();
    updateSeriesPreview();
    statusBar()->showMessage(
        QStringLiteral("DICOM metadata updated — %1 files modified, %2 failed")
            .arg(result.tagsChanged).arg(result.filesFailed), 8000);
}

void MainWindow::ensureQueryRetrieveDialog()
{
    if (m_queryDialog)
        return;
    m_queryDialog = new QueryRetrieveDialog(this, m_listener);
    m_queryDialog->setAttribute(Qt::WA_DeleteOnClose, false);
    connect(m_queryDialog, &QueryRetrieveDialog::studiesRetrieved, this, [this](const QString &outputDirectory) {
        scanAndPopulate({outputDirectory});
    });
    connect(m_queryDialog, &QueryRetrieveDialog::queryPatientRequested, this, [this]() {
        if (StudyRecord *record = selectedRecord())
            m_queryDialog->setPatientFilter(record->patientName, record->patientId);
    });
    connect(m_queryDialog, &QueryRetrieveDialog::autoQuerySettingsRequested, this, &MainWindow::configureAutoQuery);
    connect(m_queryDialog, &QueryRetrieveDialog::autoQueryStartRequested, this, [this]() {
        const QSettings settings;
        if (settings.value(QStringLiteral("autoquery/node")).toString().isEmpty()) {
            configureAutoQuery();
        } else {
            startSavedAutoQuery();
            statusBar()->showMessage(QStringLiteral("Auto Pull started"), 4000);
        }
        if (m_queryDialog)
            m_queryDialog->refreshAutoPullPanel();
    });
    connect(m_queryDialog, &QueryRetrieveDialog::autoQueryStopRequested, this, [this]() {
        ensureAutoQuery();
        m_autoQuery->stop();
        QSettings().setValue(QStringLiteral("autoquery/running"), false);
        statusBar()->showMessage(QStringLiteral("Auto Pull stopped"), 4000);
        if (m_queryDialog)
            m_queryDialog->refreshAutoPullPanel();
    });
}

void MainWindow::showQueryRetrieve()
{
    showQueryRetrieveForNode(QString());
}

void MainWindow::showQueryRetrieveForPatient()
{
    ensureQueryRetrieveDialog();
    if (StudyRecord *record = selectedRecord())
        m_queryDialog->setPatientFilter(record->patientName, record->patientId);
    m_queryDialog->show();
    m_queryDialog->raise();
    m_queryDialog->activateWindow();
}

void MainWindow::showQueryRetrieveForNode(const QString &nodeName)
{
    ensureQueryRetrieveDialog();
    if (!nodeName.isEmpty())
        m_queryDialog->setPreferredNode(nodeName);
    m_queryDialog->show();
    m_queryDialog->raise();
    m_queryDialog->activateWindow();
}

void MainWindow::refreshActivity()
{
    if (!m_activityList)
        return;
    const QVector<ActivityItem> items = ActivityCenter::instance().items();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    int running = 0;
    for (const ActivityItem &activity : items) {
        if (!activity.finished)
            ++running;
    }
    if (m_activityHeader) {
        m_activityHeader->setText(running > 0
                                      ? QStringLiteral("⚙  Activity · %1 running").arg(running)
                                      : QStringLiteral("⚙  Activity"));
    }

    auto elapsedText = [](qint64 startedMs, qint64 endedMs) {
        if (startedMs <= 0)
            return QString();
        const qint64 seconds = qMax<qint64>(0, (endedMs - startedMs) / 1000);
        const qint64 hours = seconds / 3600;
        const qint64 minutes = (seconds % 3600) / 60;
        const qint64 secs = seconds % 60;
        if (hours > 0)
            return QStringLiteral("%1:%2:%3")
                .arg(hours)
                .arg(minutes, 2, 10, QLatin1Char('0'))
                .arg(secs, 2, 10, QLatin1Char('0'));
        return QStringLiteral("%1:%2").arg(minutes).arg(secs, 2, 10, QLatin1Char('0'));
    };

    auto paintActivity = [now, elapsedText](QWidget *row, const ActivityItem &activity) {
        if (!row)
            return;
        auto *title = row->findChild<QLabel *>(QStringLiteral("activityTitle"));
        auto *detail = row->findChild<QLabel *>(QStringLiteral("activityDetail"));
        auto *meta = row->findChild<QLabel *>(QStringLiteral("activityMeta"));
        auto *bar = row->findChild<QProgressBar *>(QStringLiteral("activityBar"));
        if (title) {
            title->setText(activity.finished ? QStringLiteral("%1 — done").arg(activity.title) : activity.title);
            title->setProperty("finished", activity.finished);
            title->style()->unpolish(title);
            title->style()->polish(title);
        }
        if (bar) {
            if (activity.finished && activity.total > 0) {
                bar->setRange(0, activity.total);
                bar->setValue(activity.total);
                bar->setTextVisible(true);
                bar->setFormat(QStringLiteral("%p%"));
            } else if (activity.total > 0) {
                bar->setRange(0, activity.total);
                bar->setValue(activity.done);
                bar->setTextVisible(true);
                bar->setFormat(QStringLiteral("%p%"));
            } else {
                bar->setRange(0, activity.finished ? 1 : 0);
                bar->setValue(activity.finished ? 1 : 0);
                bar->setTextVisible(false);
            }
        }
        if (detail) {
            const int remaining = activity.total > 0 ? qMax(0, activity.total - activity.done) : -1;
            QString counts;
            if (activity.transfer) {
                const bool autoPull = activity.title.startsWith(QLatin1String("Auto pull"));
                const QString pulled = autoPull ? QStringLiteral("Auto pulled") : QStringLiteral("Received");
                if (activity.total > 0)
                    counts = QStringLiteral("%1 %2 · Remaining %3").arg(pulled).arg(activity.done).arg(remaining);
                else if (activity.done > 0)
                    counts = QStringLiteral("%1 %2").arg(pulled).arg(activity.done);
                else
                    counts = activity.finished ? QStringLiteral("%1 %2 · Remaining 0").arg(pulled).arg(activity.done)
                                               : QStringLiteral("Waiting for images…");
            } else if (activity.finished) {
                counts = activity.total > 0
                             ? QStringLiteral("Done %1 · Remaining 0").arg(activity.done)
                             : QStringLiteral("Finished");
            } else if (activity.total > 0) {
                counts = QStringLiteral("Done %1 · Remaining %2").arg(activity.done).arg(remaining);
            } else {
                counts = QStringLiteral("Working…");
            }
            if (!activity.detail.isEmpty())
                detail->setText(QStringLiteral("%1 · %2").arg(activity.detail, counts));
            else
                detail->setText(counts);
        }
        if (meta) {
            const qint64 ended = activity.finished && activity.finishedMs > 0 ? activity.finishedMs : now;
            const QString elapsed = elapsedText(activity.startedMs, ended);
            QStringList bits;
            if (!elapsed.isEmpty())
                bits << (activity.finished ? QStringLiteral("Took %1").arg(elapsed)
                                           : QStringLiteral("Elapsed %1").arg(elapsed));
            const qint64 spanMs = qMax<qint64>(1, ended - activity.startedMs);
            if (activity.done > 0 && spanMs >= 1000) {
                const double perSecond = activity.done * 1000.0 / double(spanMs);
                bits << QStringLiteral("%1/s").arg(perSecond, 0, 'f', perSecond >= 10 ? 0 : 1);
            }
            if (activity.finished)
                bits << QStringLiteral("Kept for 20 sec");
            meta->setText(bits.join(QStringLiteral(" · ")));
            meta->setVisible(!bits.isEmpty());
        }
    };

    if (items.isEmpty()) {
        if (m_activityList->count() == 1 && m_activityList->item(0)
            && m_activityList->item(0)->data(Qt::UserRole).toString() == QLatin1String("idle"))
            return;
        m_activityList->clear();
        auto *idle = new QLabel(QStringLiteral("No jobs running. Finished jobs stay here for 20 seconds."), m_activityList);
        idle->setObjectName(QStringLiteral("activityIdle"));
        idle->setAlignment(Qt::AlignCenter);
        idle->setWordWrap(true);
        auto *item = new QListWidgetItem(m_activityList);
        item->setData(Qt::UserRole, QStringLiteral("idle"));
        item->setFlags(Qt::NoItemFlags);
        item->setSizeHint(QSize(160, 48));
        m_activityList->setItemWidget(item, idle);
        return;
    }

    const bool sameRows = m_activityList->count() == items.size()
        && m_activityList->item(0)
        && m_activityList->item(0)->data(Qt::UserRole).toString() != QLatin1String("idle");
    if (sameRows) {
        bool match = true;
        for (int i = 0; i < items.size(); ++i) {
            if (m_activityList->item(i)->data(Qt::UserRole).toString() != items[i].id) {
                match = false;
                break;
            }
        }
        if (match) {
            for (int i = 0; i < items.size(); ++i)
                paintActivity(m_activityList->itemWidget(m_activityList->item(i)), items[i]);
            return;
        }
    }

    m_activityList->clear();
    for (const ActivityItem &activity : items) {
        auto *row = new QWidget(m_activityList);
        row->setObjectName(QStringLiteral("activityRow"));
        auto *layout = new QVBoxLayout(row);
        layout->setContentsMargins(8, 6, 8, 6);
        layout->setSpacing(3);
        auto *title = new QLabel(row);
        title->setObjectName(QStringLiteral("activityTitle"));
        title->setWordWrap(true);
        auto *bar = new QProgressBar(row);
        bar->setObjectName(QStringLiteral("activityBar"));
        bar->setTextVisible(true);
        auto *detail = new QLabel(row);
        detail->setObjectName(QStringLiteral("activityDetail"));
        detail->setWordWrap(true);
        auto *meta = new QLabel(row);
        meta->setObjectName(QStringLiteral("activityMeta"));
        meta->setWordWrap(true);
        layout->addWidget(title);
        layout->addWidget(bar);
        layout->addWidget(detail);
        layout->addWidget(meta);
        paintActivity(row, activity);
        auto *item = new QListWidgetItem(m_activityList);
        item->setData(Qt::UserRole, activity.id);
        item->setSizeHint(QSize(160, 86));
        item->setFlags(Qt::NoItemFlags);
        m_activityList->setItemWidget(item, row);
    }
}

void MainWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    fitAlbumsDrawer();
    fitDatabaseThumbnails();
}

void MainWindow::showDatabaseWindow()
{
    if (isMinimized())
        showMaximized();
    else
        show();
    raise();
    activateWindow();
}

void MainWindow::quitRadiova()
{
    m_quitting = true;
    if (m_tray)
        m_tray->hide();
    qApp->quit();
}

bool MainWindow::listenForOtherLaunches()
{
    if (!m_launchServer)
        m_launchServer = new QLocalServer(this);
    QLocalServer::removeServer(QStringLiteral("radiova-local"));
    if (!m_launchServer->listen(QStringLiteral("radiova-local")))
        return false;
    connect(m_launchServer, &QLocalServer::newConnection, this, [this]() {
        while (QLocalSocket *socket = m_launchServer->nextPendingConnection()) {
            socket->waitForReadyRead(300);
            const QStringList lines = QString::fromUtf8(socket->readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            socket->deleteLater();
            showDatabaseWindow();
            QStringList paths;
            for (int i = 1; i < lines.size(); ++i)
                paths << lines.at(i);
            if (!paths.isEmpty())
                importPaths(paths);
        }
    });
    return true;
}

void MainWindow::setupBackgroundStay()
{
    if (m_tray || !QSystemTrayIcon::isSystemTrayAvailable())
        return;
    m_tray = new QSystemTrayIcon(windowIcon().isNull() ? QIcon(QStringLiteral(":/branding/radiova-icon.png")) : windowIcon(), this);
    m_tray->setToolTip(QStringLiteral("Radiova"));
    auto *menu = new QMenu(this);
    menu->addAction(QStringLiteral("Show Database Window"), this, &MainWindow::showDatabaseWindow);
    menu->addAction(QStringLiteral("Quit Radiova"), this, &MainWindow::quitRadiova);
    m_tray->setContextMenu(menu);
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
            showDatabaseWindow();
    });
    m_tray->show();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_quitting) {
        QMainWindow::closeEvent(event);
        return;
    }
    // Hide instead of quitting so the listener and timed retrieval keep running.
    event->ignore();
    hide();
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && isMinimized()) {
        // Minimizing leaves the process running. Timed retrieval stays on its own thread.
        if (m_autoQuery && m_autoQuery->isRunning())
            statusBar()->showMessage(QStringLiteral("Auto Query continues in the background"), 4000);
    }
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    fitAlbumsDrawer();
    const QSize previousIcon = m_thumbnailStrip ? m_thumbnailStrip->iconSize() : QSize();
    fitDatabaseThumbnails();
    if (m_thumbnailStrip && m_thumbnailStrip->iconSize() != previousIcon && m_thumbnailStrip->count() > 0)
        updateSeriesPreview();
}

void MainWindow::fitAlbumsDrawer()
{
    if (!m_albumsSplit || m_albumsSplit->count() != 3 || m_albumsSplit->height() < 160)
        return;

    const int total = m_albumsSplit->height();
    const int handles = m_albumsSplit->handleWidth() * 2;
    const QList<int> current = m_albumsSplit->sizes();
    int activity = 148;
    int sources = 0;
    if (m_drawerUserSized && current.size() == 3) {
        sources = current.at(1);
        activity = current.at(2);
    } else {
        int sourceRows = 0;
        if (m_sourcesTree) {
            for (int i = 0; i < m_sourcesTree->topLevelItemCount(); ++i) {
                QTreeWidgetItem *item = m_sourcesTree->topLevelItem(i);
                ++sourceRows;
                if (item && item->isExpanded())
                    sourceRows += item->childCount();
            }
        }
        const int rowHeight = m_sourcesTree && m_sourcesTree->sizeHintForRow(0) > 0
            ? m_sourcesTree->sizeHintForRow(0)
            : 20;
        sources = 26 + std::max(1, sourceRows) * rowHeight + 8;
        sources = std::clamp(sources, 120, 240);
    }

    activity = std::clamp(activity, 168, 280);
    sources = std::clamp(sources, 96, std::max(96, total - activity - handles - 140));
    const int albums = std::max(140, total - sources - activity - handles);
    m_albumsSplit->setSizes({albums, sources, activity});
}

void MainWindow::refreshPacsSources()
{
    if (!m_pacsNodesItem)
        return;
    const bool expanded = m_pacsNodesItem->isExpanded();
    while (m_pacsNodesItem->childCount() > 0)
        delete m_pacsNodesItem->takeChild(0);
    const QVector<PacsNode> nodes = PacsNodes::instance().nodes();
    if (nodes.isEmpty()) {
        new QTreeWidgetItem(m_pacsNodesItem, {QStringLiteral("No nodes configured yet")});
    } else {
        for (const PacsNode &node : nodes) {
            auto *item = new QTreeWidgetItem(m_pacsNodesItem, {node.name});
            item->setData(0, Qt::UserRole, node.name);
            item->setToolTip(0, QStringLiteral("%1@%2:%3").arg(node.aeTitle, node.host).arg(node.port));
            if (!node.activated)
                item->setForeground(0, QBrush(QColor(140, 140, 140)));
        }
    }
    m_pacsNodesItem->setExpanded(expanded);
    fitAlbumsDrawer();
}

void MainWindow::refreshAutoQuery()
{
    if (m_autoQuery && m_autoQuery->isRunning()) {
        m_autoQuery->triggerNow();
        statusBar()->showMessage(QStringLiteral("Auto Query / Retrieve refresh"), 4000);
        return;
    }
    if (QSettings().value(QStringLiteral("autoquery/running"), false).toBool()
        || !QSettings().value(QStringLiteral("autoquery/node")).toString().isEmpty()) {
        startSavedAutoQuery();
        if (m_autoQuery && m_autoQuery->isRunning()) {
            statusBar()->showMessage(QStringLiteral("Auto Query / Retrieve refresh"), 4000);
            return;
        }
    }
    configureAutoQuery();
}

void MainWindow::ensureAutoQuery()
{
    if (!m_autoQuery)
        m_autoQuery = new AutoQuery(this);
    if (m_autoQueryWired)
        return;
    m_autoQueryWired = true;
    connect(m_autoQuery, &AutoQuery::pollFinished, this, [this](int total, int newCount) {
        statusBar()->showMessage(QStringLiteral("Auto Q/R: %1 studies on PACS, %2 new").arg(total).arg(newCount), 5000);
    });
    connect(m_autoQuery, &AutoQuery::pullStarted, this, [this](int studies, bool usesListener) {
        if (!m_autoPullActivity.isEmpty())
            ActivityCenter::instance().end(m_autoPullActivity);
        m_autoPullActivity = ActivityCenter::instance().begin(
            QStringLiteral("Auto pull %1").arg(studies == 1 ? QStringLiteral("1 study") : QStringLiteral("%1 studies").arg(studies)),
            true);
        ActivityCenter::instance().setDetail(m_autoPullActivity,
            usesListener ? QStringLiteral("Waiting for the PACS to send")
                         : QStringLiteral("Pulling studies"));
        if (usesListener)
            ActivityCenter::instance().watchIncoming(m_autoPullActivity, false);
    });
    connect(m_autoQuery, &AutoQuery::pullProgress, this, [this](int received, int remaining) {
        if (m_autoPullActivity.isEmpty())
            return;
        ActivityCenter::instance().setCounts(m_autoPullActivity, qMax(0, received), remaining);
    });
    connect(m_autoQuery, &AutoQuery::studyRetrieveFinished, this, [this](const QString &, bool success, const QString &message) {
        TransferLog::instance().log(success ? QStringLiteral("info") : QStringLiteral("error"),
                                    message.isEmpty() ? QStringLiteral("Auto pull") : message,
                                    QStringLiteral("Auto pull"), QString(), success ? QStringLiteral("done") : QStringLiteral("failed"));
        if (success && m_listener)
            scanAndPopulate({m_listener->inboxDir()});
    });
    connect(m_autoQuery, &AutoQuery::pullFinished, this, [this]() {
        if (m_autoPullActivity.isEmpty())
            return;
        ActivityCenter::instance().clearIncoming(m_autoPullActivity);
        ActivityCenter::instance().end(m_autoPullActivity);
        m_autoPullActivity.clear();
    });
    connect(m_autoQuery, &AutoQuery::errorOccurred, this, [this](const QString &message) {
        TransferLog::instance().error(message, QStringLiteral("Auto Q/R"));
        statusBar()->showMessage(QStringLiteral("Auto Q/R: %1").arg(message), 6000);
    });
}

void MainWindow::startSavedAutoQuery()
{
    const QSettings autoSettings;
    const QString nodeName = autoSettings.value(QStringLiteral("autoquery/node")).toString();
    const PacsNode node = PacsNodes::instance().node(nodeName);
    if (node.name.isEmpty())
        return;
    ensureAutoQuery();
    AutoQuery::Options options;
    const QString calling = m_listener ? m_listener->settings().aeTitle : QStringLiteral("RADIOVA");
    options.pacs = node;
    options.node = node.toDicomNode(calling);
    options.filter.modality = autoSettings.value(QStringLiteral("autoquery/modality")).toString();
    options.filter.studyDate = autoSettings.value(QStringLiteral("autoquery/today"), true).toBool()
        ? QStringLiteral("today") : QString();
    options.intervalSeconds = autoSettings.value(QStringLiteral("autoquery/interval"), 300).toInt();
    options.autoRetrieve = autoSettings.value(QStringLiteral("autoquery/retrieve"), true).toBool();
    options.moveDestinationAeTitle = calling;
    options.listenerPort = m_listener ? m_listener->settings().port : 11112;
    options.outputDirectory = m_listener ? m_listener->inboxDir() : QString();
    m_autoQuery->start(options);
    QSettings().setValue(QStringLiteral("autoquery/running"), true);
}

void MainWindow::retrievePacsOnDemand()
{
    const QSettings settings;
    QString chosen;
    for (const PacsNode &node : PacsNodes::instance().queryNodes()) {
        if (settings.value(QStringLiteral("pod/%1").arg(node.name), false).toBool()) {
            chosen = node.name;
            break;
        }
    }
    if (chosen.isEmpty() && !PacsNodes::instance().queryNodes().isEmpty())
        chosen = PacsNodes::instance().queryNodes().first().name;
    if (chosen.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("PACS On-Demand"),
                                 QStringLiteral("Configure a DICOM node in Preferences → Locations first."));
        return;
    }
    showQueryRetrieveForNode(chosen);
}

void MainWindow::abortIncomingTransfers()
{
    RoutingRules::instance().cancelAll();
    if (m_autoQuery)
        m_autoQuery->stop();
    statusBar()->showMessage(QStringLiteral("Aborted incoming DICOM processes"), 4000);
}

// The chip OpenGL draws on, so a slow 3D view can be traced to the wrong one.
static QString graphicsCardName()
{
    QOffscreenSurface surface;
    surface.create();
    QOpenGLContext context;
    if (!context.create() || !context.makeCurrent(&surface))
        return QStringLiteral("not available");
    const QString name = QString::fromLatin1(reinterpret_cast<const char *>(context.functions()->glGetString(GL_RENDERER)));
    context.doneCurrent();
    return name;
}

void MainWindow::showAbout()
{
    QMessageBox about(this);
    about.setWindowTitle(QStringLiteral("About Radiova"));
    about.setIconPixmap(QPixmap(QStringLiteral(":/branding/radiova-logo.jpg")).scaledToWidth(320, Qt::SmoothTransformation));
    about.setText(QStringLiteral("Radiova 0.1.0\nGraphics: %1").arg(graphicsCardName()));
    about.setInformativeText(QStringLiteral("Cross-platform diagnostic imaging workstation prototype inspired by the Horos workflow.\n\nQt 6 technology preview — not yet validated for clinical diagnosis.\n\nContains toolbar artwork and workflow elements derived from the Horos project; Horos copyright and license notices are retained in this repository."));
    about.exec();
}

void MainWindow::showPlannedFeature(const QString &name)
{
    QMessageBox::information(this, QStringLiteral("Radiova roadmap"), QStringLiteral("%1 is planned in the Radiova feature-parity roadmap.").arg(name));
}

QTreeWidgetItem *MainWindow::studyItemOf(QTreeWidgetItem *item) const
{
    if (!item)
        return nullptr;
    while (item->parent())
        item = item->parent();
    return item;
}

QString MainWindow::studyKeyOf(const QTreeWidgetItem *item) const
{
    const QTreeWidgetItem *study = item;
    while (study && study->parent())
        study = study->parent();
    return study ? study->data(0, Qt::UserRole).toString() : QString();
}

void MainWindow::selectStudyItem(QTreeWidgetItem *item)
{
    if (!item || !m_studyTable)
        return;
    m_studyTable->clearSelection();
    item->setSelected(true);
    m_studyTable->setCurrentItem(item);
    m_studyTable->scrollToItem(item);
}

void MainWindow::studyItemActivated(QTreeWidgetItem *, int)
{
    openSelectedSeries();
}

StudyRecord *MainWindow::selectedRecord()
{
    QTreeWidgetItem *current = m_studyTable->currentItem();
    if (!current)
        return nullptr;
    if (current->parent()) {
        const QString seriesKey = current->data(0, Qt::UserRole).toString();
        for (StudyRecord &record : m_records) {
            if (record.seriesKey == seriesKey)
                return &record;
        }
    }
    const QString studyKey = studyKeyOf(current);
    for (StudyRecord &record : m_records) {
        const QString key = record.studyInstanceUid.isEmpty() ? record.seriesKey : record.studyInstanceUid;
        if (key == studyKey)
            return &record;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Selection helpers
// ---------------------------------------------------------------------------

QVector<int> MainWindow::seriesIndexesForStudyKey(const QString &studyKey) const
{
    QVector<int> indexes;
    for (int i = 0; i < m_records.size(); ++i) {
        const StudyRecord &record = m_records[i];
        const QString key = record.studyInstanceUid.isEmpty() ? record.seriesKey : record.studyInstanceUid;
        if (key == studyKey)
            indexes << i;
    }
    return indexes;
}

QVector<int> MainWindow::selectedStudyIndexes() const
{
    QVector<int> indexes;
    if (!m_studyTable)
        return indexes;
    QSet<QString> seen;
    for (QTreeWidgetItem *item : m_studyTable->selectedItems()) {
        const QString studyKey = studyKeyOf(item);
        if (studyKey.isEmpty() || seen.contains(studyKey))
            continue;
        seen.insert(studyKey);
        const QVector<int> series = seriesIndexesForStudyKey(studyKey);
        if (!series.isEmpty())
            indexes << series.first();
    }
    return indexes;
}

QStringList MainWindow::seriesKeysForStudyIndexes(const QVector<int> &studyIndexes) const
{
    QStringList keys;
    for (int index : studyIndexes) {
        const StudyRecord &rep = m_records[index];
        const QString studyKey = rep.studyInstanceUid.isEmpty() ? rep.seriesKey : rep.studyInstanceUid;
        for (int seriesIndex : seriesIndexesForStudyKey(studyKey))
            keys << m_records[seriesIndex].seriesKey;
    }
    keys.removeDuplicates();
    return keys;
}

// ---------------------------------------------------------------------------
// Albums, smart filters and source selection
// ---------------------------------------------------------------------------

void MainWindow::refreshAlbumsList()
{
    m_albumsList->clear();

    struct SmartEntry { const char *label; const char *kind; int value; const char *modality; };
    const SmartEntry smartEntries[] = {
        {"Cases with comments", "comments", 0, nullptr},
        {"Just Added", "justAdded", 0, nullptr},
        {"Just Acquired", "today", 0, nullptr},
        {"Just Opened", "justOpened", 0, nullptr},
        {"Acquired Last Hour", "lastHours", 1, nullptr},
        {"Acquired Last 4 Hours", "lastHours", 4, nullptr},
        {"Acquired Last 7 Days", "withinDays", 7, nullptr},
        {"Acquired Last 30 Days", "withinDays", 30, nullptr},
        {"Today CT", "todayModality", 0, "CT"},
        {"Today CR", "todayModality", 0, "CR"},
        {"Today DX", "todayModality", 0, "DX"},
        {"Today MG", "todayModality", 0, "MG"},
        {"Today MR", "todayModality", 0, "MR"},
        {"Today NM", "todayModality", 0, "NM"},
        {"Today OT", "todayModality", 0, "OT"},
        {"Today PT", "todayModality", 0, "PT"},
        {"Today US", "todayModality", 0, "US"},
        {"Today XA", "todayModality", 0, "XA"}
    };
    const QIcon smartIcon(QStringLiteral(":/icons/small_smartAlbum.png"));
    auto studyKey = [](const StudyRecord &record) {
        return record.studyInstanceUid.isEmpty()
            ? record.patientId + QLatin1Char('|') + record.studyDate + QLatin1Char('|') + record.studyDescription
            : record.studyInstanceUid;
    };
    auto countStudies = [this, &studyKey](const auto &pred) {
        QSet<QString> studies;
        for (const StudyRecord &record : m_records) {
            if (pred(record))
                studies.insert(studyKey(record));
        }
        return studies.size();
    };
    auto addBuiltin = [this, smartIcon, &countStudies](const SmartEntry &entry) {
        const QString kind = QString::fromLatin1(entry.kind);
        const int count = countStudies([&](const StudyRecord &record) {
            if (kind == QLatin1String("comments"))
                return !record.comments.trimmed().isEmpty();
            if (kind == QLatin1String("justAdded")) {
                const QDateTime added = QDateTime::fromString(record.dateAdded, Qt::ISODate);
                return added.isValid() && added.secsTo(QDateTime::currentDateTime()) <= 24 * 3600;
            }
            if (kind == QLatin1String("justOpened")) {
                const QDateTime opened = QDateTime::fromString(record.dateOpened, Qt::ISODate);
                return opened.isValid() && opened.secsTo(QDateTime::currentDateTime()) <= 24 * 3600;
            }
            if (kind == QLatin1String("today"))
                return record.studyDate == QDate::currentDate().toString(QStringLiteral("yyyyMMdd"));
            if (kind == QLatin1String("lastHours")) {
                const QDateTime dt = record.studyDateTime();
                const QDateTime now = QDateTime::currentDateTime();
                return dt.isValid() && dt <= now.addSecs(3600) && dt.secsTo(now) <= entry.value * 3600;
            }
            if (kind == QLatin1String("withinDays")) {
                const QDate date = QDate::fromString(record.studyDate, QStringLiteral("yyyyMMdd"));
                return date.isValid() && date <= QDate::currentDate().addDays(1) && date.daysTo(QDate::currentDate()) <= entry.value;
            }
            if (kind == QLatin1String("todayModality"))
                return record.studyDate == QDate::currentDate().toString(QStringLiteral("yyyyMMdd"))
                    && record.modality.compare(QString::fromLatin1(entry.modality), Qt::CaseInsensitive) == 0;
            return false;
        });
        auto *item = new QListWidgetItem(smartIcon, QStringLiteral("%1    %2").arg(QString::fromLatin1(entry.label)).arg(count), m_albumsList);
        item->setData(Qt::UserRole, -1);
        item->setData(Qt::UserRole + 1, QString());
        item->setData(Qt::UserRole + 2, QString::fromLatin1(entry.label));
        item->setData(Qt::UserRole + 3, QStringLiteral("builtin"));
        item->setData(Qt::UserRole + 4, QString::fromLatin1(entry.kind));
        item->setData(Qt::UserRole + 5, entry.value);
        if (entry.modality)
            item->setData(Qt::UserRole + 6, QString::fromLatin1(entry.modality));
        item->setToolTip(QStringLiteral("Smart album"));
    };

    addBuiltin(smartEntries[0]);
    if (m_database.isOpen()) {
        for (const DatabaseStore::Album &album : m_database.albums()) {
            const bool smart = !album.ruleJson.isEmpty();
            QSet<QString> albumStudies;
            const QSet<QString> keys = [&]() {
                QSet<QString> set;
                for (const QString &key : m_database.albumSeriesKeys(album.id))
                    set.insert(key);
                return set;
            }();
            for (const StudyRecord &record : m_records) {
                if (keys.contains(record.seriesKey))
                    albumStudies.insert(studyKey(record));
            }
            auto *item = new QListWidgetItem(
                QIcon(smart ? QStringLiteral(":/icons/small_smartAlbum.png") : QStringLiteral(":/icons/small_album.png")),
                QStringLiteral("%1    %2").arg(album.name).arg(albumStudies.size()), m_albumsList);
            item->setData(Qt::UserRole, album.id);
            item->setData(Qt::UserRole + 1, album.ruleJson);
            item->setData(Qt::UserRole + 2, album.name);
            item->setData(Qt::UserRole + 3, QStringLiteral("album"));
            item->setToolTip(smart ? QStringLiteral("Smart album — contents computed from its rule")
                                   : QStringLiteral("Album — right-click the table to add studies"));
        }
    }
    for (size_t i = 1; i < sizeof(smartEntries) / sizeof(smartEntries[0]); ++i)
        addBuiltin(smartEntries[i]);
}

void MainWindow::updateLocalDatabaseSource()
{
    if (m_localDatabaseItem && m_localDatabaseItem->childCount() > 0) {
        const QString root = m_database.rootDirectory();
        m_localDatabaseItem->child(0)->setText(0, root);
        m_localDatabaseItem->child(0)->setToolTip(0, root);
    }
}

void MainWindow::clearSourceFilter()
{
    m_useKeyFilter = false;
    m_useSmartFilter = false;
    m_activeAlbumId = -1;
    m_activeAlbumIsManual = false;
    m_activeSourceName.clear();
    m_albumSeriesFilter.clear();
    m_smartKind.clear();
    m_smartValue = 0;
    m_smartModality.clear();
    if (m_albumsList)
        m_albumsList->clearSelection();
    if (m_smartList)
        m_smartList->clearSelection();
    filterTable(m_searchField ? m_searchField->text() : QString());
}

bool MainWindow::recordMatchesSourceFilter(const StudyRecord &record) const
{
    if (m_useKeyFilter)
        return m_albumSeriesFilter.contains(record.seriesKey);
    if (!m_useSmartFilter)
        return true;

    const QDate today = QDate::currentDate();
    const QDateTime now = QDateTime::currentDateTime();
    if (m_smartKind == QLatin1String("comments"))
        return !record.comments.trimmed().isEmpty();
    if (m_smartKind == QLatin1String("justAdded")) {
        const QDateTime added = QDateTime::fromString(record.dateAdded, Qt::ISODate);
        return added.isValid() && added.secsTo(now) <= 24 * 3600;
    }
    if (m_smartKind == QLatin1String("justOpened")) {
        const QDateTime opened = QDateTime::fromString(record.dateOpened, Qt::ISODate);
        return opened.isValid() && opened.secsTo(now) <= 24 * 3600;
    }
    if (m_smartKind == QLatin1String("today"))
        return record.studyDate == today.toString(QStringLiteral("yyyyMMdd"));
    if (m_smartKind == QLatin1String("lastHours")) {
        const QDateTime dt = record.studyDateTime();
        return dt.isValid() && dt <= now.addSecs(3600) && dt.secsTo(now) <= m_smartValue * 3600;
    }
    if (m_smartKind == QLatin1String("withinDays")) {
        const QDate date = QDate::fromString(record.studyDate, QStringLiteral("yyyyMMdd"));
        return date.isValid() && date <= today.addDays(1) && date.daysTo(today) <= m_smartValue;
    }
    if (m_smartKind == QLatin1String("todayModality"))
        return record.studyDate == today.toString(QStringLiteral("yyyyMMdd"))
            && record.modality.compare(m_smartModality, Qt::CaseInsensitive) == 0;
    if (m_smartKind == QLatin1String("smartRule")) {
        bool matches = true;
        if (!m_smartModality.isEmpty())
            matches = record.modality.compare(m_smartModality, Qt::CaseInsensitive) == 0;
        if (matches && m_smartValue > 0) {
            const QDate date = QDate::fromString(record.studyDate, QStringLiteral("yyyyMMdd"));
            matches = date.isValid() && date <= today && date.daysTo(today) <= m_smartValue;
        }
        return matches;
    }
    return true;
}

void MainWindow::albumActivated(QListWidgetItem *item)
{
    if (!item) {
        clearSourceFilter();
        return;
    }

    if (item->data(Qt::UserRole + 3).toString() == QLatin1String("builtin")) {
        const QString kind = item->data(Qt::UserRole + 4).toString();
        if (kind == QLatin1String("all")) {
            clearSourceFilter();
            m_albumsList->setCurrentItem(item);
            return;
        }
        m_useKeyFilter = false;
        m_useSmartFilter = true;
        m_activeAlbumId = -1;
        m_activeAlbumIsManual = false;
        m_activeSourceName = item->data(Qt::UserRole + 2).toString();
        m_albumSeriesFilter.clear();
        m_smartKind = kind;
        m_smartValue = item->data(Qt::UserRole + 5).toInt();
        m_smartModality = item->data(Qt::UserRole + 6).toString();
        filterTable(m_searchField ? m_searchField->text() : QString());
        statusBar()->showMessage(QStringLiteral("Smart album: %1").arg(item->text()), 4000);
        return;
    }

    if (!m_database.isOpen()) {
        clearSourceFilter();
        return;
    }
    m_activeAlbumId = item->data(Qt::UserRole).toInt();
    const QString ruleJson = item->data(Qt::UserRole + 1).toString();
    m_activeSourceName = item->data(Qt::UserRole + 2).toString();

    if (ruleJson.isEmpty()) {
        m_useKeyFilter = true;
        m_useSmartFilter = false;
        m_activeAlbumIsManual = true;
        m_albumSeriesFilter.clear();
        for (const QString &key : m_database.albumSeriesKeys(m_activeAlbumId))
            m_albumSeriesFilter.insert(key);
    } else {
        m_useKeyFilter = false;
        m_useSmartFilter = true;
        m_activeAlbumIsManual = false;
        m_albumSeriesFilter.clear();
        const QJsonObject rule = QJsonDocument::fromJson(ruleJson.toUtf8()).object();
        m_smartKind = QStringLiteral("smartRule");
        m_smartModality = rule.value(QStringLiteral("modality")).toString();
        m_smartValue = rule.value(QStringLiteral("days")).toInt(0);
    }

    filterTable(m_searchField->text());
    statusBar()->showMessage(QStringLiteral("Album: %1").arg(item->text()), 4000);
}

void MainWindow::smartFilterActivated(QListWidgetItem *item)
{
    albumActivated(item);
}

void MainWindow::sourceTreeActivated(QTreeWidgetItem *item, int)
{
    if (!item)
        return;
    if (item == m_localDatabaseItem || item->parent() == m_localDatabaseItem) {
        clearSourceFilter();
        return;
    }
    if (item->parent() == m_pacsNodesItem) {
        const QString nodeName = item->data(0, Qt::UserRole).toString();
        if (!nodeName.isEmpty())
            showQueryRetrieveForNode(nodeName);
    }
}

void MainWindow::addAlbum()
{
    if (!m_database.isOpen()) {
        showPlannedFeature(QStringLiteral("Albums (database is not open)"));
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("New Album"),
                                               QStringLiteral("Album name:"), QLineEdit::Normal, {}, &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    if (m_database.createAlbum(name.trimmed()) < 0) {
        QMessageBox::warning(this, QStringLiteral("Album"), m_database.errorString());
        return;
    }
    refreshAlbumsList();
}

void MainWindow::addSmartAlbum()
{
    if (!m_database.isOpen()) {
        showPlannedFeature(QStringLiteral("Smart albums (database is not open)"));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("New Smart Album"));
    dialog.setModal(true);
    auto *layout = new QFormLayout(&dialog);

    auto *nameEdit = new QLineEdit(&dialog);
    layout->addRow(QStringLiteral("Name:"), nameEdit);

    auto *modalityCombo = new QComboBox(&dialog);
    modalityCombo->addItem(QStringLiteral("Any modality"), QString());
    for (const QString &modality : {QStringLiteral("CT"), QStringLiteral("MR"), QStringLiteral("US"),
                                    QStringLiteral("CR"), QStringLiteral("DX"), QStringLiteral("MG"),
                                    QStringLiteral("NM"), QStringLiteral("OT"), QStringLiteral("PT"),
                                    QStringLiteral("XA"), QStringLiteral("RF"), QStringLiteral("SC"),
                                    QStringLiteral("RTSTRUCT")})
        modalityCombo->addItem(modality, modality);
    layout->addRow(QStringLiteral("Modality:"), modalityCombo);

    auto *daysSpin = new QSpinBox(&dialog);
    daysSpin->setRange(0, 3650);
    daysSpin->setSpecialValueText(QStringLiteral("any date"));
    daysSpin->setSuffix(QStringLiteral(" days"));
    layout->addRow(QStringLiteral("Acquired within:"), daysSpin);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted || nameEdit->text().trimmed().isEmpty())
        return;

    QJsonObject rule;
    const QString modality = modalityCombo->currentData().toString();
    if (!modality.isEmpty())
        rule.insert(QStringLiteral("modality"), modality);
    if (daysSpin->value() > 0)
        rule.insert(QStringLiteral("days"), daysSpin->value());

    if (m_database.createAlbum(nameEdit->text().trimmed(),
                               QString::fromUtf8(QJsonDocument(rule).toJson(QJsonDocument::Compact))) < 0) {
        QMessageBox::warning(this, QStringLiteral("Smart album"), m_database.errorString());
        return;
    }
    refreshAlbumsList();
}

void MainWindow::renameSelectedAlbum()
{
    QListWidgetItem *item = m_albumsList->currentItem();
    if (!item || item->data(Qt::UserRole + 3).toString() == QLatin1String("builtin"))
        return;
    const int albumId = item->data(Qt::UserRole).toInt();
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("Rename Album"),
                                               QStringLiteral("Album name:"), QLineEdit::Normal,
                                               item->data(Qt::UserRole + 2).toString(), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    if (!m_database.renameAlbum(albumId, name.trimmed())) {
        QMessageBox::warning(this, QStringLiteral("Album"), m_database.errorString());
        return;
    }
    refreshAlbumsList();
}

void MainWindow::deleteSelectedAlbum()
{
    QListWidgetItem *item = m_albumsList->currentItem();
    if (!item || item->data(Qt::UserRole + 3).toString() == QLatin1String("builtin"))
        return;
    const int albumId = item->data(Qt::UserRole).toInt();
    const auto choice = QMessageBox::question(this, QStringLiteral("Delete Album"),
        QStringLiteral("Delete album “%1”? Studies stay in the database.").arg(item->data(Qt::UserRole + 2).toString()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes)
        return;
    if (!m_database.removeAlbum(albumId)) {
        QMessageBox::warning(this, QStringLiteral("Album"), m_database.errorString());
        return;
    }
    if (m_activeAlbumId == albumId)
        clearSourceFilter();
    refreshAlbumsList();
    populateTable(); // refresh the Albums column
}

void MainWindow::showAlbumsContextMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_albumsList->itemAt(pos);
    if (item)
        m_albumsList->setCurrentItem(item);

    QMenu menu(this);
    menu.addAction(QStringLiteral("Add Album…"), this, [this] { addAlbum(); });
    menu.addAction(QStringLiteral("Add Smart Album…"), this, [this] { addSmartAlbum(); });
    menu.addSeparator();
    QAction *rename = menu.addAction(QStringLiteral("Rename Album…"), this, [this] { renameSelectedAlbum(); });
    QAction *remove = menu.addAction(QStringLiteral("Delete Album"), this, [this] { deleteSelectedAlbum(); });
    const bool userAlbum = item && item->data(Qt::UserRole + 3).toString() != QLatin1String("builtin");
    rename->setEnabled(userAlbum);
    remove->setEnabled(userAlbum);
    menu.exec(m_albumsList->viewport()->mapToGlobal(pos));
}

// ---------------------------------------------------------------------------
// Study table context menu and batch actions
// ---------------------------------------------------------------------------

void MainWindow::showTableContextMenu(const QPoint &pos)
{
    QTreeWidgetItem *hit = m_studyTable->itemAt(pos);
    if (hit && !hit->isSelected())
        selectStudyItem(hit);

    const QVector<int> studyIndexes = selectedStudyIndexes();
    const bool hasSelection = !studyIndexes.isEmpty();

    QMenu menu(this);
    QAction *openAction = menu.addAction(QStringLiteral("Open in 2D Viewer"), this, [this] { openSelectedSeries(); });
    openAction->setEnabled(hasSelection);
    menu.addSeparator();

    // Add to Album -> (manual albums only)
    QMenu *albumMenu = menu.addMenu(QStringLiteral("Add to Album"));
    int manualCount = 0;
    if (m_database.isOpen()) {
        for (const DatabaseStore::Album &album : m_database.albums()) {
            if (!album.ruleJson.isEmpty())
                continue;
            ++manualCount;
            const int albumId = album.id;
            albumMenu->addAction(album.name, this, [this, albumId] { addSelectedToAlbum(albumId); });
        }
    }
    albumMenu->setEnabled(hasSelection && manualCount > 0);

    if (m_activeAlbumId >= 0 && m_activeAlbumIsManual) {
        QAction *removeAction = menu.addAction(
            QStringLiteral("Remove from Album “%1”").arg(m_activeSourceName),
            this, [this] { removeSelectedFromActiveAlbum(); });
        removeAction->setEnabled(hasSelection);
    }
    menu.addSeparator();

    QAction *metaAction = menu.addAction(QStringLiteral("Edit DICOM Metadata…"), this, [this] { editSelectedMetadata(); });
    metaAction->setEnabled(hasSelection);
    QAction *commentAction = menu.addAction(QStringLiteral("Edit Comments…"), this, [this] { editSelectedComment(); });
    commentAction->setEnabled(hasSelection);
    menu.addSeparator();

    QAction *mergeAction = menu.addAction(QStringLiteral("Merge Selected Studies"), this, [this] { mergeSelectedStudies(); });
    mergeAction->setEnabled(studyIndexes.size() >= 2);
    QAction *unifyAction = menu.addAction(QStringLiteral("Unify Patient Identity…"), this, [this] { unifyPatientIdentity(); });
    unifyAction->setEnabled(hasSelection);
    QAction *lockAction = menu.addAction(QStringLiteral("Lock Studies"), this, [this] { setSelectedStudiesLocked(true); });
    QAction *unlockAction = menu.addAction(QStringLiteral("Unlock Studies"), this, [this] { setSelectedStudiesLocked(false); });
    lockAction->setEnabled(hasSelection);
    unlockAction->setEnabled(hasSelection);
    menu.addSeparator();

    QAction *compressAction = menu.addAction(QStringLiteral("Compress DICOM Files (JPEG-LS)"), this, [this] { compressSelectedStudies(true); });
    QAction *decompressAction = menu.addAction(QStringLiteral("Decompress DICOM Files"), this, [this] { compressSelectedStudies(false); });
    compressAction->setEnabled(hasSelection);
    decompressAction->setEnabled(hasSelection);

    // ROIs from RTSTRUCT — enabled when a selected study contains an RTSTRUCT series
    bool hasRtStruct = false;
    for (int index : studyIndexes) {
        const StudyRecord &rep = m_records[index];
        const QString studyKey = rep.studyInstanceUid.isEmpty() ? rep.seriesKey : rep.studyInstanceUid;
        for (int seriesIndex : seriesIndexesForStudyKey(studyKey)) {
            if (m_records[seriesIndex].isRtStruct())
                hasRtStruct = true;
        }
    }
    QAction *rtAction = menu.addAction(QStringLiteral("Create ROIs from RTSTRUCT"), this, [this] { createRoisFromRtstruct(); });
    rtAction->setEnabled(hasRtStruct);

    QAction *revealAction = menu.addAction(QStringLiteral("Reveal in File Manager"), this, [this] { revealSelectedInFileManager(); });
    revealAction->setEnabled(hasSelection);
    QAction *thumbAction = menu.addAction(QStringLiteral("Rebuild Thumbnail(s)"), this, [this] { rebuildSelectedThumbnails(); });
    thumbAction->setEnabled(hasSelection);
    menu.addSeparator();

    QAction *deleteAction = menu.addAction(QStringLiteral("Delete Images…"), this, [this] { deleteSelectedStudies(); });
    deleteAction->setEnabled(hasSelection);

    menu.exec(m_studyTable->viewport()->mapToGlobal(pos));
}

void MainWindow::addSelectedToAlbum(int albumId)
{
    const QStringList keys = seriesKeysForStudyIndexes(selectedStudyIndexes());
    if (keys.isEmpty() || !m_database.isOpen())
        return;
    if (!m_database.addToAlbum(albumId, keys)) {
        QMessageBox::warning(this, QStringLiteral("Album"), m_database.errorString());
        return;
    }
    if (m_activeAlbumId == albumId) {
        for (const QString &key : keys)
            m_albumSeriesFilter.insert(key);
        filterTable(m_searchField->text());
    }
    populateTable(); // refresh the Albums column
    statusBar()->showMessage(QStringLiteral("Added %1 series to album").arg(keys.size()), 4000);
}

void MainWindow::removeSelectedFromActiveAlbum()
{
    const QStringList keys = seriesKeysForStudyIndexes(selectedStudyIndexes());
    if (keys.isEmpty() || m_activeAlbumId < 0 || !m_database.isOpen())
        return;
    if (!m_database.removeFromAlbum(m_activeAlbumId, keys)) {
        QMessageBox::warning(this, QStringLiteral("Album"), m_database.errorString());
        return;
    }
    for (const QString &key : keys)
        m_albumSeriesFilter.remove(key);
    populateTable();
    statusBar()->showMessage(QStringLiteral("Removed %1 series from album").arg(keys.size()), 4000);
}

namespace
{
// Other studies of the same patient, newest first. Both the ID and the name
// must agree (and the birth date where both have one), so that two patients
// are never shown together.
QVector<StudyRecord> earlierStudies(const QVector<StudyRecord> &records, const StudyRecord &current)
{
    QVector<StudyRecord> others;
    if (current.patientId.trimmed().isEmpty())
        return others;
    for (const StudyRecord &candidate : records) {
        if (candidate.studyInstanceUid != current.studyInstanceUid && candidate.patientId == current.patientId
            && candidate.patientName.compare(current.patientName, Qt::CaseInsensitive) == 0
            && (candidate.patientBirthDate.isEmpty() || current.patientBirthDate.isEmpty()
                || candidate.patientBirthDate == current.patientBirthDate))
            others << candidate;
    }
    std::stable_sort(others.begin(), others.end(), [](const StudyRecord &a, const StudyRecord &b) {
        return std::tie(b.studyDate, b.studyTime, a.studyInstanceUid) < std::tie(a.studyDate, a.studyTime, b.studyInstanceUid);
    });
    return others;
}
}

void MainWindow::openStudyViewer(const StudyRecord &requested, bool wholeStudy)
{
    // Reports and PDFs have no images; opening a whole study starts at its images.
    StudyRecord record = requested;
    if (record.rows <= 0 && wholeStudy) {
        for (const StudyRecord &series : std::as_const(m_records)) {
            if (series.rows > 0 && !record.studyInstanceUid.isEmpty() && series.studyInstanceUid == record.studyInstanceUid) {
                record = series;
                break;
            }
        }
    }
    if (record.rows <= 0 && DocumentWindow::open(record, this))
        return;
    QVector<StudyRecord> relatedSeries;
    QVector<int> relatedIndexes;
    for (int i = 0; i < m_records.size(); ++i) {
        if (!record.studyInstanceUid.isEmpty() && m_records[i].studyInstanceUid == record.studyInstanceUid
            && (m_records[i].rows > 0 || m_records[i].seriesKey == record.seriesKey)) {
            relatedSeries << m_records[i];
            relatedIndexes << i;
        }
    }
    if (relatedSeries.isEmpty()) {
        relatedSeries << record;
        for (int i = 0; i < m_records.size(); ++i) {
            if (m_records[i].seriesKey == record.seriesKey)
                relatedIndexes << i;
        }
    }
    markRecordsOpened(relatedIndexes);
    relatedSeries += earlierStudies(m_records, record);

    auto present = [](ViewerWindow *viewer) {
        if (!viewer)
            return;
        viewer->showMaximized();
        if (QScreen *screen = viewer->screen())
            viewer->setGeometry(screen->availableGeometry());
        viewer->raise();
        viewer->activateWindow();
    };

    ViewerWindow *sameSeries = nullptr;
    ViewerWindow *sameStudy = nullptr;
    ViewerWindow *front = nullptr;
    for (ViewerWindow *viewer : ViewerWindow::displayedViewers()) {
        if (!viewer)
            continue;
        if (!front || viewer->isActiveWindow())
            front = viewer;
        if (viewer->record().seriesKey == record.seriesKey)
            sameSeries = viewer;
        if (!record.studyInstanceUid.isEmpty() && viewer->record().studyInstanceUid == record.studyInstanceUid)
            sameStudy = viewer;
    }
    if (sameSeries) {
        present(sameSeries);
        return;
    }
    if (wholeStudy && sameStudy) {
        present(sameStudy);
        return;
    }
    const bool openBeside = QApplication::keyboardModifiers() & Qt::ShiftModifier;
    if (front && !openBeside) {
        front->loadRecord(record, relatedSeries);
        present(front);
        return;
    }

    auto *viewer = createViewerWindow(record, relatedSeries);
    viewer->showMaximized();
    if (QScreen *screen = viewer->screen())
        viewer->setGeometry(screen->availableGeometry());
}

void MainWindow::markRecordsOpened(const QVector<int> &indexes)
{
    if (indexes.isEmpty())
        return;
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    QStringList keys;
    for (int index : indexes) {
        m_records[index].dateOpened = now;
        keys << m_records[index].seriesKey;
    }
    if (m_database.isOpen())
        m_database.markSeriesOpened(keys, now);

    // Refresh the Date Opened cell of the affected study rows in place.
    QSet<QString> studyKeys;
    for (int index : indexes) {
        const StudyRecord &record = m_records[index];
        studyKeys.insert(record.studyInstanceUid.isEmpty() ? record.seriesKey : record.studyInstanceUid);
    }
    for (int row = 0; row < m_studyTable->topLevelItemCount(); ++row) {
        QTreeWidgetItem *studyItem = m_studyTable->topLevelItem(row);
        if (!studyItem || !studyKeys.contains(studyItem->data(0, Qt::UserRole).toString()))
            continue;
        studyItem->setText(15, isoToDisplay(now));
        for (int child = 0; child < studyItem->childCount(); ++child)
            studyItem->child(child)->setText(15, isoToDisplay(now));
    }
}

void MainWindow::mergeSelectedStudies()
{
    const QVector<int> studyIndexes = selectedStudyIndexes();
    if (studyIndexes.size() < 2) {
        QMessageBox::information(this, QStringLiteral("Merge studies"),
                                 QStringLiteral("Select at least two studies to merge."));
        return;
    }

    const StudyRecord &target = m_records[studyIndexes.first()];
    QString targetUid = target.studyInstanceUid;
    if (targetUid.isEmpty()) {
        gdcm::UIDGenerator uidGenerator;
        uidGenerator.SetRoot("2.25");
        targetUid = QString::fromLatin1(uidGenerator.Generate());
    }

    const auto choice = QMessageBox::question(this, QStringLiteral("Merge studies"),
        QStringLiteral("Re-tag %1 studies into “%2 — %3”?\n\nThe DICOM files are rewritten in place "
                       "(originals kept as .radiova-bak backups).")
            .arg(studyIndexes.size() - 1)
            .arg(target.displayPatient().toHtmlEscaped(), target.displayStudy().toHtmlEscaped()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes)
        return;

    QVector<FileTagEdit> edits = {{0x0020, 0x000d, targetUid}};
    const QVector<FileTagEdit> optionalEdits = {
        {0x0008, 0x0020, target.studyDate},
        {0x0008, 0x0030, target.studyTime},
        {0x0020, 0x0010, target.studyId},
        {0x0008, 0x0050, target.accessionNumber},
        {0x0008, 0x1030, target.studyDescription}
    };
    for (const FileTagEdit &edit : optionalEdits) {
        if (!edit.value.isEmpty())
            edits << edit;
    }

    QStringList allFiles;
    QVector<int> affectedIndexes;
    for (int i = 1; i < studyIndexes.size(); ++i) {
        const StudyRecord &rep = m_records[studyIndexes[i]];
        const QString studyKey = rep.studyInstanceUid.isEmpty() ? rep.seriesKey : rep.studyInstanceUid;
        for (int seriesIndex : seriesIndexesForStudyKey(studyKey)) {
            allFiles << m_records[seriesIndex].filePaths;
            affectedIndexes << seriesIndex;
        }
    }

    QProgressDialog progress(QStringLiteral("Merging studies…"), QString(), 0, allFiles.size(), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(250);
    const QString mergeActivity = ActivityCenter::instance().begin(QStringLiteral("Merging studies"));
    ActivityCenter::instance().setDetail(mergeActivity, QStringLiteral("Rewriting study tags"));
    ActivityCenter::instance().setProgress(mergeActivity, 0, allFiles.size());
    const FileWriteResult result = writeTagsToFiles(allFiles, edits,
        [&progress, mergeActivity](int done, int total) {
            progress.setValue(done);
            ActivityCenter::instance().setProgress(mergeActivity, done, total);
            QApplication::processEvents();
        });
    progress.close();
    ActivityCenter::instance().end(mergeActivity);

    QVector<StudyRecord> dirty;
    for (int index : affectedIndexes) {
        reloadRecordMetadata(m_records[index]);
        dirty << m_records[index];
    }

    if (m_database.isOpen() && !dirty.isEmpty() && !m_database.saveSeries(dirty))
        statusBar()->showMessage(QStringLiteral("Warning: series index could not be saved: %1").arg(m_database.errorString()), 8000);

    populateTable();
    statusBar()->showMessage(
        QStringLiteral("Merged — %1 files re-tagged, %2 failed").arg(result.filesOk).arg(result.filesFailed), 8000);
}

void MainWindow::unifyPatientIdentity()
{
    const QVector<int> studyIndexes = selectedStudyIndexes();
    if (studyIndexes.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Unify patient identity"),
                                 QStringLiteral("Select one or more studies first."));
        return;
    }

    const StudyRecord &first = m_records[studyIndexes.first()];

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Unify Patient Identity"));
    dialog.setModal(true);
    auto *layout = new QFormLayout(&dialog);
    layout->addRow(new QLabel(QStringLiteral("Apply the same identity to %1 selected stud(ies):")
                                .arg(studyIndexes.size()), &dialog));

    auto *nameEdit = new QLineEdit(first.patientName, &dialog);
    layout->addRow(QStringLiteral("Patient's name:"), nameEdit);
    auto *idEdit = new QLineEdit(first.patientId, &dialog);
    layout->addRow(QStringLiteral("Patient ID:"), idEdit);
    auto *birthEdit = new QLineEdit(first.displayBirthDate(), &dialog);
    birthEdit->setPlaceholderText(QStringLiteral("YYYY-MM-DD or YYYYMMDD"));
    layout->addRow(QStringLiteral("Birth date:"), birthEdit);
    auto *sexCombo = new QComboBox(&dialog);
    sexCombo->addItems({QString(), QStringLiteral("M"), QStringLiteral("F"), QStringLiteral("O")});
    sexCombo->setToolTip(QStringLiteral("Leave empty to keep the existing Patient's Sex tag"));
    layout->addRow(QStringLiteral("Sex:"), sexCombo);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QString birthDate = birthEdit->text().trimmed().remove(QLatin1Char('-')).remove(QLatin1Char('/'));
    const QDate parsed = QDate::fromString(birthDate, QStringLiteral("yyyyMMdd"));
    if (!parsed.isValid() && !birthDate.isEmpty())
        birthDate.clear(); // refuse to write garbage into a DA field

    QVector<FileTagEdit> edits;
    if (!nameEdit->text().isEmpty())  edits << FileTagEdit{0x0010, 0x0010, nameEdit->text().trimmed()};
    if (!idEdit->text().isEmpty())    edits << FileTagEdit{0x0010, 0x0020, idEdit->text().trimmed()};
    if (!birthDate.isEmpty())         edits << FileTagEdit{0x0010, 0x0030, birthDate};
    if (!sexCombo->currentText().isEmpty()) edits << FileTagEdit{0x0010, 0x0040, sexCombo->currentText()};
    if (edits.isEmpty())
        return;

    QStringList allFiles;
    QVector<int> affectedIndexes;
    for (int studyIndex : studyIndexes) {
        const StudyRecord &rep = m_records[studyIndex];
        const QString studyKey = rep.studyInstanceUid.isEmpty() ? rep.seriesKey : rep.studyInstanceUid;
        for (int seriesIndex : seriesIndexesForStudyKey(studyKey)) {
            allFiles << m_records[seriesIndex].filePaths;
            affectedIndexes << seriesIndex;
        }
    }

    const auto choice = QMessageBox::question(this, QStringLiteral("Unify patient identity"),
        QStringLiteral("Rewrite patient identity tags in %1 files?").arg(allFiles.size()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes)
        return;

    QProgressDialog progress(QStringLiteral("Updating patient identity…"), QString(), 0, allFiles.size(), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(250);
    const QString identityActivity = ActivityCenter::instance().begin(QStringLiteral("Updating patient identity"));
    ActivityCenter::instance().setDetail(identityActivity, QStringLiteral("Rewriting patient tags"));
    ActivityCenter::instance().setProgress(identityActivity, 0, allFiles.size());
    const FileWriteResult result = writeTagsToFiles(allFiles, edits,
        [&progress, identityActivity](int done, int total) {
            progress.setValue(done);
            ActivityCenter::instance().setProgress(identityActivity, done, total);
            QApplication::processEvents();
        });
    progress.close();
    ActivityCenter::instance().end(identityActivity);

    QVector<StudyRecord> dirty;
    for (int index : affectedIndexes) {
        reloadRecordMetadata(m_records[index]);
        dirty << m_records[index];
    }

    if (m_database.isOpen() && !dirty.isEmpty() && !m_database.saveSeries(dirty))
        statusBar()->showMessage(QStringLiteral("Warning: series index could not be saved: %1").arg(m_database.errorString()), 8000);

    populateTable();
    statusBar()->showMessage(
        QStringLiteral("Identity updated — %1 files modified, %2 failed").arg(result.filesOk).arg(result.filesFailed), 8000);
}

void MainWindow::setSelectedStudiesLocked(bool locked)
{
    const QStringList keys = seriesKeysForStudyIndexes(selectedStudyIndexes());
    if (keys.isEmpty())
        return;

    if (m_database.isOpen() && !m_database.setSeriesLocked(keys, locked))
        statusBar()->showMessage(QStringLiteral("Warning: lock state could not be saved: %1").arg(m_database.errorString()), 8000);

    for (StudyRecord &record : m_records) {
        if (keys.contains(record.seriesKey))
            record.locked = locked;
    }
    populateTable();
    statusBar()->showMessage(locked ? QStringLiteral("Locked %1 series").arg(keys.size())
                                    : QStringLiteral("Unlocked %1 series").arg(keys.size()), 4000);
}

void MainWindow::deleteSelectedStudies()
{
    const QVector<int> studyIndexes = selectedStudyIndexes();
    if (studyIndexes.isEmpty())
        return;

    QStringList lockedStudies;
    QStringList deletableKeys;
    QStringList filesToDelete;
    for (int studyIndex : studyIndexes) {
        const StudyRecord &rep = m_records[studyIndex];
        const QString studyKey = rep.studyInstanceUid.isEmpty() ? rep.seriesKey : rep.studyInstanceUid;
        const QVector<int> seriesIndexes = seriesIndexesForStudyKey(studyKey);

        bool locked = false;
        for (int seriesIndex : seriesIndexes)
            locked = locked || m_records[seriesIndex].locked;
        if (locked) {
            lockedStudies << QStringLiteral("%1 — %2").arg(rep.displayPatient(), rep.displayStudy());
            continue;
        }
        for (int seriesIndex : seriesIndexes) {
            deletableKeys << m_records[seriesIndex].seriesKey;
            filesToDelete << m_records[seriesIndex].filePaths;
        }
    }

    if (deletableKeys.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Delete images"),
            QStringLiteral("All selected studies are locked. Unlock them first.\n\n%1")
                .arg(lockedStudies.join(QLatin1Char('\n'))));
        return;
    }

    QString prompt = QStringLiteral("Permanently delete %1 file(s) from %2 stud(ies)?")
                         .arg(filesToDelete.size()).arg(deletableKeys.size());
    if (!lockedStudies.isEmpty())
        prompt += QStringLiteral("\n\nSkipped (locked):\n%1").arg(lockedStudies.join(QLatin1Char('\n')));
    const auto choice = QMessageBox::warning(this, QStringLiteral("Delete images"), prompt,
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes)
        return;

    int removed = 0;
    for (const QString &path : filesToDelete) {
        if (QFile::remove(path)) {
            ++removed;
            QFile::remove(path + QStringLiteral(".radiova-bak"));
        }
    }
    // Tidy up now-empty per-series folders under the data directory.
    const QString dataRoot = QDir(m_database.dataDirectory()).absolutePath();
    for (const QString &key : deletableKeys) {
        const StudyRecord *rec = nullptr;
        for (const StudyRecord &candidate : m_records) {
            if (candidate.seriesKey == key) { rec = &candidate; break; }
        }
        if (!rec)
            continue;
        const QString folderName = sanitizeFileComponent(
            !rec->seriesInstanceUid.isEmpty() ? rec->seriesInstanceUid : rec->seriesKey);
        const QString dirPath = QDir(dataRoot).filePath(folderName);
        QDir(dirPath).removeRecursively();
    }

    if (m_database.isOpen())
        m_database.removeSeries(deletableKeys);

    const QSet<QString> removedKeys(deletableKeys.begin(), deletableKeys.end());
    m_records.erase(std::remove_if(m_records.begin(), m_records.end(),
        [&removedKeys](const StudyRecord &record) { return removedKeys.contains(record.seriesKey); }),
        m_records.end());

    populateTable();
    updateSeriesPreview();
    statusBar()->showMessage(QStringLiteral("Deleted %1 files · %2 series removed from index")
                               .arg(removed).arg(deletableKeys.size()), 8000);
}

void MainWindow::editSelectedComment()
{
    StudyRecord *record = selectedRecord();
    if (!record)
        return;
    const QString studyKey = record->studyInstanceUid.isEmpty() ? record->seriesKey : record->studyInstanceUid;

    bool ok = false;
    const QString text = QInputDialog::getMultiLineText(this, QStringLiteral("Study comments"),
        QStringLiteral("Comments for “%1 — %2”:").arg(record->displayPatient(), record->displayStudy()),
        record->comments, &ok);
    if (!ok)
        return;

    const QVector<int> seriesIndexes = seriesIndexesForStudyKey(studyKey);
    for (int index : seriesIndexes) {
        m_records[index].comments = text;
        if (m_database.isOpen())
            m_database.setSeriesComments(m_records[index].seriesKey, text);
    }
    populateTable();
    refreshAlbumsList();
}

void MainWindow::rebuildSelectedThumbnails()
{
    const QVector<int> studyIndexes = selectedStudyIndexes();
    if (studyIndexes.isEmpty())
        return;

    int count = 0;
    for (int studyIndex : studyIndexes) {
        const StudyRecord &rep = m_records[studyIndex];
        const QString studyKey = rep.studyInstanceUid.isEmpty() ? rep.seriesKey : rep.studyInstanceUid;
        for (int seriesIndex : seriesIndexesForStudyKey(studyKey)) {
            m_thumbnailVersions[m_records[seriesIndex].seriesKey] += 1;
            ++count;
        }
    }
    updateSeriesPreview();
    statusBar()->showMessage(QStringLiteral("Rebuilt %1 thumbnail(s)").arg(count), 4000);
}

void MainWindow::compressSelectedStudies(bool compress)
{
    const QVector<int> studyIndexes = selectedStudyIndexes();
    if (studyIndexes.isEmpty())
        return;

    QStringList files;
    for (int studyIndex : studyIndexes) {
        const StudyRecord &rep = m_records[studyIndex];
        const QString studyKey = rep.studyInstanceUid.isEmpty() ? rep.seriesKey : rep.studyInstanceUid;
        for (int seriesIndex : seriesIndexesForStudyKey(studyKey))
            files << m_records[seriesIndex].filePaths;
    }
    if (files.isEmpty())
        return;

    const QString actionName = compress
        ? QStringLiteral("Compressing %1 %2").arg(files.size()).arg(files.size() == 1 ? QStringLiteral("file") : QStringLiteral("files"))
        : QStringLiteral("Decompressing %1 %2").arg(files.size()).arg(files.size() == 1 ? QStringLiteral("file") : QStringLiteral("files"));
    const auto choice = QMessageBox::question(this, compress ? QStringLiteral("Compress") : QStringLiteral("Decompress"),
        QStringLiteral("%1 in place?\n\nOriginals are kept as .radiova-bak backups.")
            .arg(actionName),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes)
        return;

    QProgressDialog progress(actionName + QStringLiteral("…"), QString(), 0, files.size(), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(250);
    const QString compressActivity = ActivityCenter::instance().begin(actionName);
    ActivityCenter::instance().setDetail(compressActivity, QStringLiteral("Rewriting files"));
    ActivityCenter::instance().setProgress(compressActivity, 0, files.size());

    int converted = 0, skipped = 0, failed = 0;
    QStringList errors;
    for (int i = 0; i < files.size(); ++i) {
        progress.setValue(i);
        ActivityCenter::instance().setProgress(compressActivity, i, files.size());
        QApplication::processEvents();
        QString error;
        const TsResult outcome = changeFileTransferSyntax(files.at(i),
            compress ? gdcm::TransferSyntax::JPEGLSLossless : gdcm::TransferSyntax::ExplicitVRLittleEndian,
            &error);
        switch (outcome) {
        case TsResult::Converted: ++converted; break;
        case TsResult::Skipped:   ++skipped; break;
        case TsResult::Failed:    ++failed; errors << error; break;
        }
    }
    progress.setValue(files.size());
    ActivityCenter::instance().setProgress(compressActivity, files.size(), files.size());
    progress.close();
    ActivityCenter::instance().end(compressActivity);

    QString summary = QStringLiteral("%1: %2 converted, %3 unchanged, %4 failed.")
                          .arg(actionName).arg(converted).arg(skipped).arg(failed);
    if (!errors.isEmpty())
        summary += QStringLiteral("\n\n%1").arg(errors.join(QLatin1Char('\n')));
    QMessageBox::information(this, actionName, summary);
}

void MainWindow::revealSelectedInFileManager()
{
    StudyRecord *record = selectedRecord();
    if (!record || record->filePaths.isEmpty())
        return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(record->filePaths.first()).absolutePath()));
}

void MainWindow::createRoisFromRtstruct()
{
    const QVector<int> studyIndexes = selectedStudyIndexes();

    // Gather RTSTRUCT files of the selected studies, grouped per directory.
    QHash<QString, QStringList> filesByDir;
    for (int studyIndex : studyIndexes) {
        const StudyRecord &rep = m_records[studyIndex];
        const QString studyKey = rep.studyInstanceUid.isEmpty() ? rep.seriesKey : rep.studyInstanceUid;
        for (int seriesIndex : seriesIndexesForStudyKey(studyKey)) {
            const StudyRecord &series = m_records[seriesIndex];
            if (!series.isRtStruct())
                continue;
            for (const QString &path : series.filePaths)
                filesByDir[QFileInfo(path).absolutePath()] << path;
        }
    }

    if (filesByDir.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("RTSTRUCT"),
            QStringLiteral("No RTSTRUCT series in the selected studies."));
        return;
    }

    int contourCount = 0;
    QStringList written;
    for (auto it = filesByDir.constBegin(); it != filesByDir.constEnd(); ++it) {
        QJsonArray rois;
        QJsonArray sources;
        for (const QString &path : it.value()) {
            sources << QFileInfo(path).fileName();
            const QVector<DicomScanner::RtContour> contours = DicomScanner::extractRtContours(path);
            for (const DicomScanner::RtContour &contour : contours) {
                QJsonArray points;
                for (int i = 0; i + 1 < contour.points.size(); i += 3)
                    points.append(QJsonArray{contour.points[i], contour.points[i + 1]});
                QJsonObject roi;
                roi.insert(QStringLiteral("type"), QStringLiteral("Polygon"));
                roi.insert(QStringLiteral("label"), contour.roiName);
                roi.insert(QStringLiteral("roiNumber"), contour.roiNumber);
                roi.insert(QStringLiteral("geometricType"), contour.geometricType);
                roi.insert(QStringLiteral("slice"), contour.points.size() >= 3 ? contour.points[2] : 0.0);
                roi.insert(QStringLiteral("points"), points);
                rois.append(roi);
                ++contourCount;
            }
        }
        QJsonObject root;
        root.insert(QStringLiteral("sources"), sources);
        root.insert(QStringLiteral("rois"), rois);

        const QString outPath = QDir(it.key()).filePath(QStringLiteral(".radiova-rois.json"));
        QFile out(outPath);
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
            written << outPath;
        }
    }

    if (written.isEmpty())
        QMessageBox::warning(this, QStringLiteral("RTSTRUCT"), QStringLiteral("No ROIs could be written."));
    else
        QMessageBox::information(this, QStringLiteral("RTSTRUCT"),
            QStringLiteral("Wrote %1 contour(s) to:\n%2").arg(contourCount).arg(written.join(QLatin1Char('\n'))));
}

// ---------------------------------------------------------------------------
// File menu actions
// ---------------------------------------------------------------------------

void MainWindow::switchDatabaseRoot()
{
    const QString folder = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Choose database root folder"), m_database.rootDirectory());
    if (folder.isEmpty())
        return;

    const QString dbPath = QDir(folder).filePath(QStringLiteral("radiova.sqlite"));
    if (!m_database.openAt(dbPath)) {
        QMessageBox::warning(this, QStringLiteral("Database"),
            QStringLiteral("Could not open the database at\n%1\n\n%2").arg(dbPath, m_database.errorString()));
        return;
    }

    if (m_listener)
        m_listener->setDatabasePath(m_database.databasePath());
    clearSourceFilter();
    refreshAlbumsList();
    updateLocalDatabaseSource();
    m_thumbnailVersions.clear();
    m_records = m_database.loadSeries();
    populateTable();
    setWindowTitle(QStringLiteral("Radiova — %1").arg(folder));

    if (m_records.isEmpty())
        scanAndPopulate({folder}); // fresh root — index whatever DICOM files it already holds
    else
        statusBar()->showMessage(QStringLiteral("Switched database to %1").arg(dbPath), 6000);
}

void MainWindow::rebuildDatabase()
{
    if (!m_database.isOpen()) {
        showPlannedFeature(QStringLiteral("Rebuild Database (database is not open)"));
        return;
    }
    const auto choice = QMessageBox::question(this, QStringLiteral("Rebuild Database"),
        QStringLiteral("Clear the series index and re-scan the database root folder?\n%1")
            .arg(m_database.rootDirectory()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (choice != QMessageBox::Yes)
        return;

    m_database.clearSeries();
    m_records.clear();
    m_thumbnailVersions.clear();
    clearSourceFilter();
    populateTable();
    updateSeriesPreview();
    scanAndPopulate({m_database.rootDirectory()}, false);
}

void MainWindow::exportDisplayedList()
{
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export displayed database list"),
        QStringLiteral("radiova-database.csv"), QStringLiteral("CSV files (*.csv)"));
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QMessageBox::warning(this, QStringLiteral("Export"), QStringLiteral("Could not write %1").arg(path));
        return;
    }

    auto csvField = [](const QString &value) {
        QString escaped = value;
        escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        return QStringLiteral("\"%1\"").arg(escaped);
    };

    QTextStream stream(&file);
    const QStringList headers = horosColumnTitles();
    QStringList headerLine;
    for (const QString &header : headers)
        headerLine << csvField(header);
    stream << headerLine.join(QLatin1Char(',')) << '\n';

    for (int row = 0; row < m_studyTable->topLevelItemCount(); ++row) {
        QTreeWidgetItem *item = m_studyTable->topLevelItem(row);
        if (!item || item->isHidden())
            continue;
        QStringList fields;
        for (int column = 0; column < m_studyTable->columnCount(); ++column)
            fields << csvField(item->text(column));
        stream << fields.join(QLatin1Char(',')) << '\n';
    }
    statusBar()->showMessage(QStringLiteral("Exported database list to %1").arg(path), 6000);
}

// ---------------------------------------------------------------------------
// Export / report / media
// ---------------------------------------------------------------------------

QVector<StudyRecord> MainWindow::selectedRecords() const
{
    QVector<StudyRecord> records;
    for (int index : selectedStudyIndexes()) {
        const QString studyUid = m_records[index].studyInstanceUid;
        for (const StudyRecord &record : m_records) {
            if (record.studyInstanceUid == studyUid)
                records << record;
        }
    }
    return records;
}

QStringList MainWindow::filePathsOf(const QVector<StudyRecord> &records) const
{
    QStringList files;
    for (const StudyRecord &record : records)
        files << record.filePaths;
    return files;
}

void MainWindow::exportSelectedRecords()
{
    const QVector<StudyRecord> records = selectedRecords();
    if (records.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Export"), QStringLiteral("Select a study first."));
        return;
    }
    ExportDialog dialog(records, this);
    dialog.exec();
}

void MainWindow::exportMovieSelected()
{
    StudyRecord *record = selectedRecord();
    if (!record) {
        QMessageBox::information(this, QStringLiteral("Movie Export"), QStringLiteral("Select a study first."));
        return;
    }
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Movie Export"),
                                                      QStringLiteral("%1.avi").arg(record->displaySeries()),
                                                      QStringLiteral("AVI movie (*.avi)"));
    if (path.isEmpty())
        return;
    const QString movieActivity = ActivityCenter::instance().begin(QStringLiteral("Exporting movie"));
    BatchExporter exporter;
    const QString error = exporter.exportMovie(*record, path, 12,
        [movieActivity](int done, int total, const QString &) {
            ActivityCenter::instance().setProgress(movieActivity, done, total);
            QApplication::processEvents();
        });
    ActivityCenter::instance().end(movieActivity);
    if (!error.isEmpty())
        QMessageBox::warning(this, QStringLiteral("Movie Export"), error);
    else
        statusBar()->showMessage(QStringLiteral("Movie exported to %1").arg(path), 6000);
}

void MainWindow::showSelectedMetadata()
{
    StudyRecord *record = selectedRecord();
    if (!record || record->filePaths.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Meta-Data"), QStringLiteral("Select a study first."));
        return;
    }
    showDicomMetadataDialog(this, record->filePaths.first());
}

void MainWindow::openKeyImagesAndRois()
{
    openSelectedSeries();
}

void MainWindow::playSelectedCine()
{
    openViewerCommand(QStringLiteral("fourD"));
}

void MainWindow::showPreferences()
{
    PreferencesDialog dialog(m_listener, &m_database, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (m_copyOnImportAction)
        m_copyOnImportAction->setChecked(QSettings().value(QStringLiteral("import/copyToDatabaseFolder"), true).toBool());
    applyWebServerSettings();
    refreshPacsSources();
    if (dialog.listenerSettingsChanged() && m_listener) {
        m_listener->stop();
        if (!QSettings().value(QStringLiteral("listener/activate"), true).toBool()) {
            statusBar()->showMessage(QStringLiteral("DICOM listener stopped"), 4000);
        } else {
            QString error;
            if (!m_listener->start(&error))
                statusBar()->showMessage(QStringLiteral("Listener restart failed: %1").arg(error), 8000);
            else
                statusBar()->showMessage(QStringLiteral("Preferences saved"), 4000);
        }
        if (m_listener)
            RoutingRules::instance().setCallingAeTitle(m_listener->settings().aeTitle);
    } else {
        statusBar()->showMessage(QStringLiteral("Preferences saved"), 4000);
    }
}

void MainWindow::populateRecentStudiesMenu()
{
    if (!m_recentStudiesMenu)
        return;
    m_recentStudiesMenu->clear();
    QVector<int> opened;
    for (int i = 0; i < m_records.size(); ++i) {
        if (!m_records[i].dateOpened.isEmpty())
            opened << i;
    }
    std::sort(opened.begin(), opened.end(), [this](int a, int b) {
        return m_records[a].dateOpened > m_records[b].dateOpened;
    });
    QSet<QString> seen;
    int added = 0;
    for (int index : opened) {
        const StudyRecord &record = m_records[index];
        const QString key = record.studyInstanceUid.isEmpty() ? record.seriesKey : record.studyInstanceUid;
        if (seen.contains(key))
            continue;
        seen.insert(key);
        QAction *action = m_recentStudiesMenu->addAction(
            QStringLiteral("%1 — %2").arg(record.displayPatient(), record.displayStudy()));
        connect(action, &QAction::triggered, this, [this, record]() { openStudyViewer(record, true); });
        if (++added >= 12)
            break;
    }
    if (added == 0)
        m_recentStudiesMenu->addAction(QStringLiteral("No recent studies"))->setEnabled(false);
}

void MainWindow::anonymizeSelected()
{
    const QVector<StudyRecord> records = selectedRecords();
    if (records.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Anonymize"), QStringLiteral("Select a study first."));
        return;
    }
    AnonymizeDialog dialog(records, this);
    dialog.exec();
}

void MainWindow::burnSelectedToMedia()
{
    const QVector<StudyRecord> records = selectedRecords();
    if (records.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Burn"), QStringLiteral("Select a study first."));
        return;
    }
    const QString destDir = QFileDialog::getExistingDirectory(this, QStringLiteral("Choose media output folder"));
    if (destDir.isEmpty())
        return;
    QProgressDialog progress(QStringLiteral("Burning..."), QString(), 0, 0, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.show();
    const QString burnActivity = ActivityCenter::instance().begin(QStringLiteral("Burning..."));
    MediaBurner burner;
    const QString error = burner.buildMediaFolder(records, destDir,
        [&progress, burnActivity](int done, int total, const QString &) {
            if (total > 0) {
                progress.setMaximum(total);
                progress.setValue(done);
                ActivityCenter::instance().setProgress(burnActivity, done, total);
            }
            QApplication::processEvents();
        });
    progress.close();
    ActivityCenter::instance().end(burnActivity);
    if (error.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Media folder written to %1").arg(destDir), 6000);
        TransferLog::instance().info(QStringLiteral("DICOMDIR media written to %1").arg(destDir));
    } else {
        QMessageBox::warning(this, QStringLiteral("Burn"), error);
    }
}

void MainWindow::printSelected()
{
    StudyRecord *record = selectedRecord();
    if (!record) {
        QMessageBox::information(this, QStringLiteral("Print"), QStringLiteral("Select a series first."));
        return;
    }
    printSeries(*record, m_listener ? m_listener->settings().aeTitle : QStringLiteral("RADIOVA"), this);
}

void MainWindow::emailSelectedImages()
{
    const QVector<StudyRecord> records = selectedRecords();
    if (records.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Email"), QStringLiteral("Select a study first."));
        return;
    }
    bool ok = false;
    const QString subject = QInputDialog::getText(this, QStringLiteral("Email Images"), QStringLiteral("Subject:"),
                                                  QLineEdit::Normal,
                                                  QStringLiteral("Radiova study — %1").arg(records.first().displayPatient()), &ok);
    if (!ok)
        return;
    EmailSender sender;
    QString error;
    const QString archive = sender.packageAndCompose(records, subject, QString(), {}, &error);
    if (archive.isEmpty())
        QMessageBox::warning(this, QStringLiteral("Email"), error);
    else
        statusBar()->showMessage(QStringLiteral("Image archive prepared: %1").arg(archive), 8000);
}

void MainWindow::createReport()
{
    StudyRecord *record = selectedRecord();
    if (!record) {
        QMessageBox::information(this, QStringLiteral("Report"), QStringLiteral("Select a series first."));
        return;
    }
    ReportDialog dialog(*record, this);
    dialog.exec();
}

// ---------------------------------------------------------------------------
// Networking
// ---------------------------------------------------------------------------

void MainWindow::startDicomListener()
{
    m_listener = new DicomListener(this);
    m_listener->setSettings(DicomListener::loadSettings());
    m_listener->setDatabasePath(m_database.databasePath());
    connect(m_listener, &DicomListener::studyReceived, this, [this](const QString &directory) {
        TransferLog::instance().info(QStringLiteral("Study received into %1").arg(directory),
                                     QStringLiteral("C-STORE in"), m_listener->settings().aeTitle);
        statusBar()->showMessage(QStringLiteral("DICOM study received — importing…"), 5000);
        scanAndPopulate({directory});
    });
    connect(m_listener, &DicomListener::instanceReceived, this, [this](const QString &filePath) {
        if (ActivityCenter::instance().noteIncoming())
            return;
        if (m_receiveActivity.isEmpty()) {
            m_receiveActivity = ActivityCenter::instance().begin(QStringLiteral("Receiving images"), true);
            ActivityCenter::instance().setDetail(m_receiveActivity, QStringLiteral("Incoming from the listener"));
            m_receiveCount = 0;
        }
        ++m_receiveCount;
        ActivityCenter::instance().setCounts(m_receiveActivity, m_receiveCount, -1);
    });
    connect(m_listener, &DicomListener::errorOccurred, this, [this](const QString &message) {
        TransferLog::instance().error(message, QStringLiteral("SCP"), QStringLiteral("listener"));
        statusBar()->showMessage(QStringLiteral("DICOM listener: %1").arg(message), 8000);
    });
    if (!QSettings().value(QStringLiteral("listener/activate"), true).toBool()) {
        statusBar()->showMessage(QStringLiteral("DICOM listener is off"), 4000);
        return;
    }
    QString error;
    if (!m_listener->start(&error)) {
        statusBar()->showMessage(QStringLiteral("DICOM listener failed on port %1: %2")
                                   .arg(m_listener->settings().port).arg(error), 8000);
        QTimer::singleShot(2000, this, [this]() {
            if (m_listener && !m_listener->isListening()
                && QSettings().value(QStringLiteral("listener/activate"), true).toBool()) {
                QString retryError;
                if (m_listener->start(&retryError))
                    statusBar()->showMessage(QStringLiteral("DICOM listener restarted on port %1")
                                                 .arg(m_listener->settings().port), 4000);
            }
        });
    } else {
        TransferLog::instance().info(QStringLiteral("Storage SCP started on port %1 (AE %2)")
                                         .arg(m_listener->settings().port).arg(m_listener->settings().aeTitle));
    }
    connect(m_listener, &DicomListener::stopped, this, [this]() {
        if (!QSettings().value(QStringLiteral("listener/activate"), true).toBool())
            return;
        QTimer::singleShot(1500, this, [this]() {
            if (!m_listener || m_listener->isListening())
                return;
            if (!QSettings().value(QStringLiteral("listener/activate"), true).toBool())
                return;
            QString error;
            m_listener->setSettings(DicomListener::loadSettings());
            if (m_listener->start(&error))
                statusBar()->showMessage(QStringLiteral("DICOM listener restarted on port %1")
                                             .arg(m_listener->settings().port), 4000);
        });
    });
    connect(m_listener, &DicomListener::studyReceived, this, [this](const QString &) {
        if (!m_receiveActivity.isEmpty()) {
            ActivityCenter::instance().setCounts(m_receiveActivity, m_receiveCount, 0);
            ActivityCenter::instance().end(m_receiveActivity);
            m_receiveActivity.clear();
            m_receiveCount = 0;
        }
    });
}

void MainWindow::sendSelectedToPacs()
{
    const QVector<StudyRecord> records = selectedRecords();
    if (records.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Send"), QStringLiteral("Select a study first."));
        return;
    }

    PacsNodes &nodes = PacsNodes::instance();
    if (nodes.sendNodes().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("DICOM Send"),
                                 QStringLiteral("Add a DICOM node in Preferences → Locations first."));
        PreferencesDialog prefs(m_listener, &m_database, this);
        prefs.showPane(QStringLiteral("Locations"));
        prefs.exec();
        refreshPacsSources();
        if (nodes.sendNodes().isEmpty())
            return;
    }

    const QStringList files = filePathsOf(records);
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("DICOM Send"));
    dialog.resize(460, 280);
    auto *form = new QFormLayout(&dialog);
    form->addRow(QStringLiteral("Number of files:"), new QLabel(QString::number(files.size()), &dialog));
    auto *nodeCombo = new QComboBox(&dialog);
    for (const PacsNode &sendNode : nodes.sendNodes())
        nodeCombo->addItem(sendNode.name, sendNode.name);
    form->addRow(QStringLiteral("Select destination:"), nodeCombo);
    auto *syntaxCombo = new QComboBox(&dialog);
    syntaxCombo->addItems({
        QStringLiteral("Explicit Little Endian"),
        QStringLiteral("Implicit Little Endian only"),
        QStringLiteral("JPEG 2000 Lossless"),
        QStringLiteral("JPEG 2000 Lossy - Good Quality"),
        QStringLiteral("JPEG 2000 Lossy - Medium Quality"),
        QStringLiteral("JPEG 2000 Lossy - Low Quality"),
        QStringLiteral("JPEG LS Lossless"),
        QStringLiteral("JPEG LS Lossy - Good Quality"),
        QStringLiteral("JPEG LS Lossy - Medium Quality"),
        QStringLiteral("JPEG LS Lossy - Low Quality"),
        QStringLiteral("JPEG Lossless")
    });
    form->addRow(QStringLiteral("Transfer Syntax:"), syntaxCombo);
    auto *allImages = new QRadioButton(QStringLiteral("All images"), &dialog);
    auto *keyImages = new QRadioButton(QStringLiteral("Only key images"), &dialog);
    auto *scImages = new QRadioButton(QStringLiteral("Only Secondary Captures (SC)"), &dialog);
    allImages->setChecked(true);
    auto *sendKind = new QVBoxLayout;
    sendKind->addWidget(allImages);
    sendKind->addWidget(keyImages);
    sendKind->addWidget(scImages);
    form->addRow(QStringLiteral("Send:"), sendKind);
    auto *addressLabel = new QLabel(&dialog);
    form->addRow(QString(), addressLabel);
    auto *roisCheck = new QCheckBox(QStringLiteral("Include ROIs, Comments, Reports, ..."), &dialog);
    form->addRow(QStringLiteral("ROIs:"), roisCheck);
    auto *assocCombo = new QComboBox(&dialog);
    assocCombo->addItems({QStringLiteral("Single association"), QStringLiteral("2 simultaneous associations"),
                          QStringLiteral("4 simultaneous associations")});
    form->addRow(QStringLiteral("Number of associations:"), assocCombo);
    auto updateAddress = [nodeCombo, addressLabel, syntaxCombo, &nodes]() {
        const PacsNode node = nodes.node(nodeCombo->currentData().toString());
        addressLabel->setText(QStringLiteral("%1 : %2").arg(node.host).arg(node.port));
        int syntaxIndex = 0;
        const int tags[] = {0, 9, 1, 2, 3, 4, 13, 15, 16, 14, 5};
        for (int i = 0; i < 11; ++i) {
            if (tags[i] == node.transferSyntax) {
                syntaxIndex = i;
                break;
            }
        }
        syntaxCombo->setCurrentIndex(syntaxIndex);
    };
    connect(nodeCombo, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, updateAddress);
    updateAddress();
    auto *buttons = new QDialogButtonBox(&dialog);
    auto *sendButton = buttons->addButton(QStringLiteral("Send"), QDialogButtonBox::AcceptRole);
    buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    Q_UNUSED(sendButton);
    if (dialog.exec() != QDialog::Accepted)
        return;

    PacsNode node = nodes.node(nodeCombo->currentData().toString());
    if (node.name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("DICOM Send"), QStringLiteral("Select a destination node."));
        return;
    }
    Q_UNUSED(keyImages);
    Q_UNUSED(scImages);
    Q_UNUSED(roisCheck);
    Q_UNUSED(assocCombo);
    const QString calling = m_listener ? m_listener->settings().aeTitle : QStringLiteral("RADIOVA");
    auto *job = new DicomSendJob(node.toDicomNode(calling), files, this);
    if (!m_transferLog)
        m_transferLog = new TransferLogDialog(this);
    m_transferLog->trackSendJob(job);
    const QString sendActivity = ActivityCenter::instance().begin(QStringLiteral("Sending to %1").arg(node.name), true);
    ActivityCenter::instance().setDetail(sendActivity, QStringLiteral("Sending files"));
    ActivityCenter::instance().setCounts(sendActivity, 0, files.size());
    connect(job, &DicomSendJob::progress, this, [sendActivity](int sent, int total, const QString &) {
        ActivityCenter::instance().setCounts(sendActivity, sent, qMax(0, total - sent));
    });
    connect(job, &DicomSendJob::finished, this, [this, node, sendActivity](const QVector<DicomSendResult> &results) {
        ActivityCenter::instance().end(sendActivity);
        int okCount = 0;
        for (const DicomSendResult &r : results)
            okCount += r.success ? 1 : 0;
        TransferLog::instance().info(QStringLiteral("C-STORE to %1: %2/%3 files succeeded")
                                         .arg(node.name).arg(okCount).arg(results.size()),
                                     QStringLiteral("C-STORE out"), node.aeTitle);
        statusBar()->showMessage(QStringLiteral("Send to %1 finished: %2/%3 files").arg(node.name).arg(okCount).arg(results.size()), 8000);
    });
    connect(job, &DicomSendJob::failed, this, [this, node, sendActivity](const QString &message) {
        ActivityCenter::instance().end(sendActivity);
        TransferLog::instance().error(QStringLiteral("C-STORE to %1 failed: %2").arg(node.name, message),
                                      QStringLiteral("C-STORE out"), node.aeTitle);
        QMessageBox::warning(this, QStringLiteral("Send"), message);
    });
    job->start();
    statusBar()->showMessage(QStringLiteral("Sending %1 files to %2…").arg(files.size()).arg(node.name), 5000);
}

void MainWindow::showTransferLog()
{
    if (!m_transferLog)
        m_transferLog = new TransferLogDialog(this);
    m_transferLog->show();
    m_transferLog->raise();
    m_transferLog->activateWindow();
}

void MainWindow::configureAutoQuery()
{
    ensureAutoQuery();

    PacsNodes &nodes = PacsNodes::instance();
    const QSettings saved;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Auto Query / Retrieve"));
    auto *layout = new QFormLayout(&dialog);
    auto *nodeCombo = new QComboBox(&dialog);
    for (const PacsNode &queryNode : nodes.queryNodes())
        nodeCombo->addItem(queryNode.name);
    const QString savedNode = saved.value(QStringLiteral("autoquery/node")).toString();
    const int savedIndex = nodeCombo->findText(savedNode);
    if (savedIndex >= 0)
        nodeCombo->setCurrentIndex(savedIndex);
    layout->addRow(QStringLiteral("PACS node:"), nodeCombo);
    auto *modalityEdit = new QLineEdit(&dialog);
    modalityEdit->setPlaceholderText(QStringLiteral("e.g. CT (empty = all)"));
    modalityEdit->setText(saved.value(QStringLiteral("autoquery/modality")).toString());
    layout->addRow(QStringLiteral("Modality filter:"), modalityEdit);
    auto *dateCombo = new QComboBox(&dialog);
    dateCombo->addItems({QStringLiteral("today"), QStringLiteral("all dates")});
    dateCombo->setCurrentIndex(saved.value(QStringLiteral("autoquery/today"), true).toBool() ? 0 : 1);
    layout->addRow(QStringLiteral("Study date:"), dateCombo);
    auto *intervalSpin = new QSpinBox(&dialog);
    intervalSpin->setRange(10, 86400);
    intervalSpin->setValue(saved.value(QStringLiteral("autoquery/interval"), 300).toInt());
    intervalSpin->setSuffix(QStringLiteral(" s"));
    layout->addRow(QStringLiteral("Poll interval:"), intervalSpin);
    auto *retrieveCheck = new QCheckBox(QStringLiteral("Auto-retrieve new studies to this workstation"), &dialog);
    retrieveCheck->setChecked(saved.value(QStringLiteral("autoquery/retrieve"), true).toBool());
    layout->addRow(retrieveCheck);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(m_autoQuery->isRunning() ? QStringLiteral("Restart") : QStringLiteral("Start"));
    auto *stopButton = buttons->addButton(QStringLiteral("Stop"), QDialogButtonBox::DestructiveRole);
    layout->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(stopButton, &QPushButton::clicked, &dialog, [this, &dialog]() {
        m_autoQuery->stop();
        QSettings().setValue(QStringLiteral("autoquery/running"), false);
        if (m_queryDialog)
            m_queryDialog->refreshAutoPullPanel();
        dialog.reject();
    });
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (nodeCombo->currentText().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Auto Q/R"), QStringLiteral("Configure a DICOM node first in Preferences → Locations."));
        return;
    }

    QSettings autoSettings;
    autoSettings.setValue(QStringLiteral("autoquery/node"), nodeCombo->currentText());
    autoSettings.setValue(QStringLiteral("autoquery/modality"), modalityEdit->text().trimmed().toUpper());
    autoSettings.setValue(QStringLiteral("autoquery/today"), dateCombo->currentIndex() == 0);
    autoSettings.setValue(QStringLiteral("autoquery/interval"), intervalSpin->value());
    autoSettings.setValue(QStringLiteral("autoquery/retrieve"), retrieveCheck->isChecked());
    autoSettings.setValue(QStringLiteral("autoquery/running"), true);
    startSavedAutoQuery();
    statusBar()->showMessage(QStringLiteral("Auto Q/R started — polling every %1 s").arg(intervalSpin->value()), 5000);
    if (m_queryDialog)
        m_queryDialog->refreshAutoPullPanel();
}

void MainWindow::configureListener()
{
    PreferencesDialog dialog(m_listener, &m_database, this);
    dialog.showPane(QStringLiteral("Listener"));
    if (dialog.exec() != QDialog::Accepted)
        return;
    refreshPacsSources();
    if (dialog.listenerSettingsChanged() && m_listener) {
        m_listener->stop();
        if (QSettings().value(QStringLiteral("listener/activate"), true).toBool()) {
            QString error;
            if (!m_listener->start(&error))
                QMessageBox::warning(this, QStringLiteral("DICOM Listener"), error);
        }
        RoutingRules::instance().setCallingAeTitle(m_listener->settings().aeTitle);
    }
}

void MainWindow::configureRoutingRules()
{
    RoutingRules &rules = RoutingRules::instance();
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Routing Rules — forward received DICOM to nodes"));
    dialog.resize(520, 320);
    auto *layout = new QVBoxLayout(&dialog);
    auto *table = new QTableWidget(0, 3, &dialog);
    table->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Modality"), QStringLiteral("Destination")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    auto reload = [&rules, table]() {
        table->setRowCount(0);
        for (const RoutingRule &rule : rules.rules()) {
            const int row = table->rowCount();
            table->insertRow(row);
            table->setItem(row, 0, new QTableWidgetItem(rule.name + (rule.enabled ? QString() : QStringLiteral(" (off)"))));
            table->setItem(row, 1, new QTableWidgetItem(rule.modalityFilter.isEmpty() ? QStringLiteral("Any") : rule.modalityFilter));
            table->setItem(row, 2, new QTableWidgetItem(rule.destinationNodeName));
        }
    };
    reload();
    layout->addWidget(table, 1);
    auto *row = new QHBoxLayout;
    auto *addButton = new QPushButton(QStringLiteral("Add…"), &dialog);
    auto *removeButton = new QPushButton(QStringLiteral("Remove"), &dialog);
    auto *closeButton = new QPushButton(QStringLiteral("Close"), &dialog);
    row->addWidget(addButton);
    row->addWidget(removeButton);
    row->addStretch(1);
    row->addWidget(closeButton);
    layout->addLayout(row);
    QObject::connect(closeButton, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(removeButton, &QPushButton::clicked, &dialog, [&rules, table, reload]() {
        const int rowIndex = table->currentRow();
        const QVector<RoutingRule> all = rules.rules();
        if (rowIndex >= 0 && rowIndex < all.size())
            rules.removeRule(all[rowIndex].name);
        reload();
    });
    QObject::connect(addButton, &QPushButton::clicked, &dialog, [this, &rules, reload]() {
        QDialog form(this);
        form.setWindowTitle(QStringLiteral("Add Routing Rule"));
        auto *formLayout = new QFormLayout(&form);
        auto *nameEdit = new QLineEdit(&form);
        formLayout->addRow(QStringLiteral("Name:"), nameEdit);
        auto *modalityEdit = new QLineEdit(&form);
        modalityEdit->setPlaceholderText(QStringLiteral("e.g. CT or CT,MR (empty = any)"));
        formLayout->addRow(QStringLiteral("Modality:"), modalityEdit);
        auto *destCombo = new QComboBox(&form);
        destCombo->addItems(PacsNodes::instance().nodeNames());
        formLayout->addRow(QStringLiteral("Destination:"), destCombo);
        auto *formButtons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &form);
        formLayout->addRow(formButtons);
        QObject::connect(formButtons, &QDialogButtonBox::accepted, &form, &QDialog::accept);
        QObject::connect(formButtons, &QDialogButtonBox::rejected, &form, &QDialog::reject);
        if (form.exec() != QDialog::Accepted)
            return;
        RoutingRule rule;
        rule.name = nameEdit->text().trimmed();
        rule.modalityFilter = modalityEdit->text().trimmed().toUpper();
        rule.destinationNodeName = destCombo->currentText();
        rule.enabled = true;
        QString error;
        if (!rules.addRule(rule, &error))
            QMessageBox::warning(this, QStringLiteral("Routing"), error);
        reload();
    });
    dialog.exec();
}

// ---------------------------------------------------------------------------
// 3D windows + window management
// ---------------------------------------------------------------------------

void MainWindow::openSelectedSurfaceRendering()
{
    StudyRecord *record = selectedRecord();
    if (!record) {
        QMessageBox::information(this, QStringLiteral("Surface Rendering"), QStringLiteral("Select a series first."));
        return;
    }
    openStudyViewer(*record, false);
    for (ViewerWindow *viewer : ViewerWindow::displayedViewers()) {
        if (viewer && viewer->record().seriesKey == record->seriesKey) {
            viewer->openSurfaceRendering();
            return;
        }
    }
}

void MainWindow::openSelectedEndoscopy()
{
    StudyRecord *record = selectedRecord();
    if (!record) {
        QMessageBox::information(this, QStringLiteral("Endoscopy"), QStringLiteral("Select a series first."));
        return;
    }
    openStudyViewer(*record, false);
    for (ViewerWindow *viewer : ViewerWindow::displayedViewers()) {
        if (viewer && viewer->record().seriesKey == record->seriesKey) {
            viewer->openEndoscopy();
            return;
        }
    }
}

ViewerWindow *MainWindow::createViewerWindow(const StudyRecord &record, const QVector<StudyRecord> &relatedSeries)
{
    auto *viewer = new ViewerWindow(record, relatedSeries, this);
    connect(viewer, &ViewerWindow::compareRequested, this, [this, viewer](const StudyRecord &other) {
        ViewerWindow *beside = createViewerWindow(other, viewer->relatedSeries());
        beside->show();
        int visible = 0;
        for (ViewerWindow *window : ViewerWindow::displayedViewers())
            visible += window && window->isVisible();
        viewer->activateWindow();
        tileViewerGrid(1, std::max(2, visible));
    });
    connect(viewer, &ViewerWindow::patientDeltaRequested, this, [this, viewer](int delta) {
        if (!m_studyTable)
            return;
        QVector<QTreeWidgetItem *> visibleItems;
        for (int row = 0; row < m_studyTable->topLevelItemCount(); ++row) {
            QTreeWidgetItem *item = m_studyTable->topLevelItem(row);
            if (item && !item->isHidden())
                visibleItems << item;
        }
        if (visibleItems.isEmpty())
            return;
        int currentVisible = 0;
        QTreeWidgetItem *currentStudy = studyItemOf(m_studyTable->currentItem());
        for (int i = 0; i < visibleItems.size(); ++i) {
            if (visibleItems[i] == currentStudy) {
                currentVisible = i;
                break;
            }
        }
        const int nextVisible = std::clamp(currentVisible + delta, 0, static_cast<int>(visibleItems.size()) - 1);
        selectStudyItem(visibleItems[nextVisible]);
        StudyRecord *nextRecord = selectedRecord();
        if (!nextRecord)
            return;
        QVector<StudyRecord> nextSeries;
        for (const StudyRecord &candidate : m_records) {
            if (!nextRecord->studyInstanceUid.isEmpty() && candidate.studyInstanceUid == nextRecord->studyInstanceUid)
                nextSeries << candidate;
        }
        if (nextSeries.isEmpty())
            nextSeries << *nextRecord;
        nextSeries += earlierStudies(m_records, *nextRecord);
        viewer->loadRecord(*nextRecord, nextSeries);
    });
    return viewer;
}

void MainWindow::tileViewerWindows()
{
    tileViewerGrid(0, 0);
}

void MainWindow::tileViewerGrid(int rows, int columns)
{
    // Horos SetWindowsTiling opens or closes 2D viewers until the count matches rows*columns, then tiles them.
    if (rows > 0 && columns > 0) {
        auto visibleViewers = []() {
            QVector<ViewerWindow *> viewers;
            for (ViewerWindow *viewer : ViewerWindow::displayedViewers()) {
                if (viewer && viewer->isVisible())
                    viewers << viewer;
            }
            return viewers;
        };

        QVector<ViewerWindow *> viewers = visibleViewers();
        ViewerWindow *source = qobject_cast<ViewerWindow *>(QApplication::activeWindow());
        if (!source || !viewers.contains(source))
            source = viewers.isEmpty() ? nullptr : viewers.first();
        if (!source)
            return;

        const int target = rows * columns;
        while (viewers.size() > target) {
            ViewerWindow *extra = viewers.last();
            if (extra == source)
                extra = viewers.first() == source ? nullptr : viewers.first();
            if (!extra || extra == source)
                break;
            extra->close();
            viewers = visibleViewers();
        }

        if (viewers.size() < target) {
            QVector<StudyRecord> series;
            for (const StudyRecord &candidate : source->relatedSeries()) {
                // Tiling fills with this study only; earlier ones are opened on request.
                if (candidate.imageCount() > 0 && !candidate.isRtStruct()
                    && candidate.studyInstanceUid == source->record().studyInstanceUid)
                    series << candidate;
            }
            if (series.isEmpty())
                series << source->record();

            int index = 0;
            for (int i = 0; i < series.size(); ++i) {
                if (series[i].seriesKey == source->record().seriesKey) {
                    index = i;
                    break;
                }
            }
            for (ViewerWindow *viewer : viewers) {
                for (int i = series.size() - 1; i >= 0; --i) {
                    if (series[i].seriesKey == viewer->record().seriesKey)
                        series.removeAt(i);
                }
            }

            while (visibleViewers().size() < target) {
                StudyRecord next = source->record();
                if (!series.isEmpty()) {
                    ++index;
                    if (index >= series.size())
                        index = 0;
                    next = series.at(index);
                    series.removeAt(index);
                }
                QVector<StudyRecord> related = source->relatedSeries();
                if (related.isEmpty())
                    related << next;
                ViewerWindow *created = createViewerWindow(next, related);
                created->show();
            }
        }

        viewers = visibleViewers();
        if (viewers.isEmpty())
            return;
        QScreen *tileScreen = source->screen() ? source->screen() : screen();
        const QRect area = tileScreen ? tileScreen->availableGeometry() : QRect(0, 0, 1280, 800);
        if (rows == 1 && columns == 1 && viewers.size() == 1) {
            viewers.first()->showMaximized();
            viewers.first()->setGeometry(area);
            viewers.first()->raise();
            viewers.first()->activateWindow();
            return;
        }
        const int w = std::max(1, area.width() / columns);
        const int h = std::max(1, area.height() / rows);
        for (int i = 0; i < viewers.size() && i < target; ++i) {
            viewers[i]->showNormal();
            viewers[i]->setGeometry(area.x() + (i % columns) * w, area.y() + (i / columns) * h, w, h);
            viewers[i]->raise();
        }
        source->raise();
        source->activateWindow();
        return;
    }

    QVector<QWidget *> viewers;
    const QWidgetList tops = QApplication::topLevelWidgets();
    for (QWidget *widget : tops) {
        if (qobject_cast<ViewerWindow *>(widget) || qobject_cast<MprWindow *>(widget)
            || qobject_cast<VolumeRenderWindow *>(widget) || qobject_cast<SurfaceRenderWindow *>(widget)
            || qobject_cast<EndoscopyWindow *>(widget)) {
            if (widget->isVisible())
                viewers << widget;
        }
    }
    if (viewers.isEmpty())
        return;
    if (columns <= 0)
        columns = std::max(1, static_cast<int>(std::ceil(std::sqrt(viewers.size()))));
    if (rows <= 0)
        rows = (viewers.size() + columns - 1) / columns;
    const QRect area = screen() ? screen()->availableGeometry() : QRect(0, 0, 1280, 800);
    const int w = area.width() / columns;
    const int h = area.height() / std::max(1, rows);
    for (int i = 0; i < viewers.size(); ++i) {
        viewers[i]->showNormal();
        viewers[i]->setGeometry(area.x() + (i % columns) * w, area.y() + (i / columns) * h, w, h);
    }
}

void MainWindow::closeAllViewers()
{
    const QWidgetList tops = QApplication::topLevelWidgets();
    for (QWidget *widget : tops) {
        if (qobject_cast<ViewerWindow *>(widget) || qobject_cast<MprWindow *>(widget)
            || qobject_cast<VolumeRenderWindow *>(widget) || qobject_cast<SurfaceRenderWindow *>(widget)
            || qobject_cast<EndoscopyWindow *>(widget))
            widget->close();
    }
}
