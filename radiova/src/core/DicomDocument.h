#pragma once

#include <QByteArray>
#include <QString>

// Reads the DICOM objects that hold a document instead of images.
class DicomDocument
{
public:
    enum class Kind { None, StructuredReport, Pdf };

    static Kind kindOf(const QString &path);
    // A structured report as HTML for QTextBrowser. Works for reports written
    // by other systems, including ones with small mistakes.
    static QString reportHtml(const QString &path, QString *errorMessage = nullptr);
    static QByteArray pdf(const QString &path, QString *errorMessage = nullptr);
};
