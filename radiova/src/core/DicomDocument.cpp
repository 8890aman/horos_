#include "DicomDocument.h"

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmdata/dctk.h>
#include <dcmtk/dcmsr/dsrdoc.h>

#include <QRegularExpression>

#include <sstream>

namespace
{
QString failed(QString *errorMessage, const QString &text)
{
    if (errorMessage)
        *errorMessage = text;
    return {};
}
}

DicomDocument::Kind DicomDocument::kindOf(const QString &path)
{
    DcmFileFormat file;
    if (file.loadFileUntilTag(OFFilename(path.toUtf8().constData()), EXS_Unknown, EGL_noChange, DCM_MaxReadLength,
                              ERM_autoDetect, DCM_Modality).bad())
        return Kind::None;
    OFString uid;
    file.getDataset()->findAndGetOFString(DCM_SOPClassUID, uid);
    if (uid == UID_EncapsulatedPDFStorage)
        return Kind::Pdf;
    return DSRTypes::sopClassUIDToDocumentType(uid) != DSRTypes::DT_invalid ? Kind::StructuredReport : Kind::None;
}

QString DicomDocument::reportHtml(const QString &path, QString *errorMessage)
{
    DcmFileFormat file;
    if (file.loadFile(OFFilename(path.toUtf8().constData())).bad())
        return failed(errorMessage, QStringLiteral("The report file cannot be read."));
    file.getDataset()->convertToUTF8();
    DSRDocument document;
    const size_t lenient = DSRTypes::RF_acceptUnknownRelationshipType | DSRTypes::RF_ignoreRelationshipConstraints
        | DSRTypes::RF_ignoreContentItemErrors | DSRTypes::RF_skipInvalidContentItems | DSRTypes::RF_acceptInvalidContentItemValue;
    OFCondition status = document.read(*file.getDataset(), lenient);
    if (status.bad())
        return failed(errorMessage, QStringLiteral("The report cannot be understood: %1").arg(QString::fromUtf8(status.text())));
    std::ostringstream out;
    status = document.renderHTML(out, DSRTypes::HF_renderFullData | DSRTypes::HF_renderSectionTitlesInline, nullptr);
    if (status.bad())
        return failed(errorMessage, QStringLiteral("The report cannot be shown: %1").arg(QString::fromUtf8(status.text())));
    QString html = QString::fromStdString(out.str());
    // The generated links point at a web service that is not there.
    static const QRegularExpression outside(QStringLiteral("<a href=\"(?!#)[^\"]*\"[^>]*>(.*?)</a>"), QRegularExpression::DotMatchesEverythingOption);
    return html.replace(outside, QStringLiteral("\\1"));
}

QByteArray DicomDocument::pdf(const QString &path, QString *errorMessage)
{
    DcmFileFormat file;
    const Uint8 *bytes = nullptr;
    unsigned long length = 0;
    if (file.loadFile(OFFilename(path.toUtf8().constData())).bad()
        || file.getDataset()->findAndGetUint8Array(DCM_EncapsulatedDocument, bytes, &length).bad() || !bytes) {
        failed(errorMessage, QStringLiteral("The PDF inside this file cannot be read."));
        return {};
    }
    QByteArray pdf(reinterpret_cast<const char *>(bytes), qsizetype(length));
    if (!pdf.startsWith("%PDF")) {
        failed(errorMessage, QStringLiteral("This file does not contain a PDF."));
        return {};
    }
    return pdf;
}
