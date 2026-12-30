#pragma once

#include "StudyRecord.h"

#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

// "Export to Email": renders the selected records to JPEG, packs them into a
// ZIP archive inside a temp folder, opens the user's mail composer via
// mailto: (subject/body prefilled — attachments must be added manually since
// no mail client accepts attachments over mailto:) and reveals the archive
// folder so the ZIP can be dragged into the message.
class EmailSender : public QObject
{
    Q_OBJECT

public:
    using ProgressCallback = std::function<void(int done, int total, const QString &path)>;

    explicit EmailSender(QObject *parent = nullptr);

    // Returns the archive path on success; on failure returns empty and
    // sets *error when provided.
    QString packageAndCompose(const QVector<StudyRecord> &records,
                              const QString &subject, const QString &body,
                              const ProgressCallback &progress = {},
                              QString *error = nullptr);

    // Store-mode (uncompressed) ZIP of every regular file in dirPath.
    static QString zipDirectory(const QString &dirPath, const QString &zipPath);

signals:
    void progress(int done, int total, const QString &path);
    void finished(const QString &archivePath);
    void failed(const QString &error);
};
