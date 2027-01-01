#include "DicomRetrieve.h"
#include "net/DicomTls.h"
#include "DicomFailure.h"

#include <dcmtk/dcmdata/dcdeftag.h>
#include <dcmtk/dcmdata/dcuid.h>
#include <dcmtk/dcmnet/scu.h>

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>

namespace
{
void setError(QString *errorMessage, const QString &text)
{
    if (errorMessage)
        *errorMessage = text;
}

QString fromOF(const OFCondition &cond)
{
    return QString::fromLatin1(cond.text());
}

OFList<OFString> uncompressedSyntaxes()
{
    OFList<OFString> syntaxes;
    syntaxes.push_back(UID_LittleEndianExplicitTransferSyntax);
    syntaxes.push_back(UID_BigEndianExplicitTransferSyntax);
    syntaxes.push_back(UID_LittleEndianImplicitTransferSyntax);
    return syntaxes;
}

// C-GET delivers over this association, so a server that cannot transcode
// only sends compressed images if their syntax was offered. Each syntax gets
// its own context; an association holds 128.
void addStorageContexts(DcmSCU &scu)
{
    const char *images[] = {
        UID_CTImageStorage, UID_MRImageStorage, UID_ComputedRadiographyImageStorage,
        UID_DigitalXRayImageStorageForPresentation, UID_UltrasoundImageStorage,
        UID_UltrasoundMultiframeImageStorage, UID_XRayAngiographicImageStorage,
        UID_SecondaryCaptureImageStorage, UID_PositronEmissionTomographyImageStorage,
        UID_NuclearMedicineImageStorage, UID_DigitalMammographyXRayImageStorageForPresentation};
    const char *compressed[] = {
        UID_JPEGProcess1TransferSyntax, UID_JPEGProcess2_4TransferSyntax,
        UID_JPEGProcess14SV1TransferSyntax, UID_JPEGLSLosslessTransferSyntax,
        UID_JPEGLSLossyTransferSyntax, UID_JPEG2000LosslessOnlyTransferSyntax,
        UID_JPEG2000TransferSyntax, UID_RLELosslessTransferSyntax};
    const OFList<OFString> plain = uncompressedSyntaxes();
    int contexts = 1; // the C-GET model itself
    for (const char *sopClass : images) {
        for (const char *syntax : compressed) {
            OFList<OFString> only;
            only.push_back(syntax);
            scu.addPresentationContext(sopClass, only, ASC_SC_ROLE_SCP);
            ++contexts;
        }
    }
    QStringList added;
    auto addPlain = [&](const char *sopClass) {
        if (contexts >= 128 || added.contains(QLatin1String(sopClass)))
            return;
        scu.addPresentationContext(sopClass, plain, ASC_SC_ROLE_SCP);
        added << QLatin1String(sopClass);
        ++contexts;
    };
    for (const char *sopClass : images)
        addPlain(sopClass);
    for (const char *sopClass : {
             UID_EnhancedCTImageStorage, UID_EnhancedMRImageStorage, UID_GrayscaleSoftcopyPresentationStateStorage,
             UID_KeyObjectSelectionDocumentStorage, UID_BasicTextSRStorage, UID_EnhancedSRStorage,
             UID_ComprehensiveSRStorage, UID_XRayRadiationDoseSRStorage, UID_EncapsulatedPDFStorage,
             UID_SegmentationStorage, UID_RTImageStorage, UID_RTDoseStorage, UID_RTStructureSetStorage,
             UID_RTPlanStorage, UID_XRayRadiofluoroscopicImageStorage, UID_VLPhotographicImageStorage,
             UID_MultiframeTrueColorSecondaryCaptureImageStorage, UID_BreastTomosynthesisImageStorage})
        addPlain(sopClass);
    for (int i = 0; i < numberOfDcmLongSCUStorageSOPClassUIDs; ++i)
        addPlain(dcmLongSCUStorageSOPClassUIDs[i]);
}

// A warning status with nothing delivered is a failed retrieve.
bool retrieved(const RetrieveResponse &last)
{
    if (last.m_status == STATUS_Success)
        return true;
    return (last.m_status & 0xf000) == 0xb000
        && (last.m_numberOfCompletedSubops > 0 || last.m_numberOfWarningSubops > 0
            || last.m_numberOfFailedSubops == 0);
}

class ProgressScu : public DcmSCU
{
public:
    RetrieveProgress progress;
    int stored = 0;

    void report(int received, int remaining)
    {
        if (progress)
            progress(received, remaining);
    }

    OFCondition handleMOVEResponse(const T_ASC_PresentationContextID presID, RetrieveResponse *response,
                                   OFBool &waitForNextResponse) override
    {
        if (response)
            report(int(response->m_numberOfCompletedSubops), int(response->m_numberOfRemainingSubops));
        return DcmSCU::handleMOVEResponse(presID, response, waitForNextResponse);
    }

    OFCondition handleCGETResponse(const T_ASC_PresentationContextID presID, RetrieveResponse *response,
                                   OFBool &continueCGETSession) override
    {
        if (response) {
            const int completed = int(response->m_numberOfCompletedSubops);
            report(qMax(stored, completed), int(response->m_numberOfRemainingSubops));
        }
        return DcmSCU::handleCGETResponse(presID, response, continueCGETSession);
    }

    OFCondition handleSTORERequest(const T_ASC_PresentationContextID presID, DcmDataset *incomingObject,
                                   OFBool &continueCGETSession, Uint16 &cStoreReturnStatus) override
    {
        const OFCondition cond = DcmSCU::handleSTORERequest(presID, incomingObject, continueCGETSession, cStoreReturnStatus);
        if (cond.good()) {
            ++stored;
            report(stored, -1);
        }
        return cond;
    }
};

void fillIdentifier(DcmDataset &identifier, const RetrieveTarget &target)
{
    identifier.putAndInsertString(DCM_QueryRetrieveLevel, target.level());
    identifier.putAndInsertString(DCM_StudyInstanceUID, target.study.toUtf8().constData());
    if (!target.series.isEmpty())
        identifier.putAndInsertString(DCM_SeriesInstanceUID, target.series.toUtf8().constData());
    if (!target.instances.isEmpty())
        identifier.putAndInsertString(DCM_SOPInstanceUID, target.instances.join(QLatin1Char('\\')).toUtf8().constData());
}

bool prepareOutput(const QString &outputDirectory, QString *errorMessage)
{
    if (!QDir().mkpath(outputDirectory)) {
        setError(errorMessage, QStringLiteral("Radiova could not create the retrieval output directory."));
        return false;
    }
    return true;
}

int writeMultipartDicom(const QByteArray &body, const QByteArray &contentType, const QString &outputDirectory)
{
    const int boundaryAt = contentType.indexOf("boundary=");
    if (boundaryAt < 0)
        return 0;
    QByteArray boundary = contentType.mid(boundaryAt + 9).trimmed();
    if (boundary.startsWith('"') && boundary.endsWith('"') && boundary.size() >= 2)
        boundary = boundary.mid(1, boundary.size() - 2);
    const QByteArray marker = "--" + boundary;
    int written = 0;
    int cursor = 0;
    while (true) {
        const int start = body.indexOf(marker, cursor);
        if (start < 0)
            break;
        int partStart = start + marker.size();
        if (body.mid(partStart, 2) == "--")
            break;
        if (body.mid(partStart, 2) == "\r\n")
            partStart += 2;
        const int next = body.indexOf(marker, partStart);
        if (next < 0)
            break;
        QByteArray part = body.mid(partStart, next - partStart);
        if (part.endsWith("\r\n"))
            part.chop(2);
        const int split = part.indexOf("\r\n\r\n");
        QByteArray payload = split >= 0 ? part.mid(split + 4) : part;
        if (payload.endsWith("\r\n"))
            payload.chop(2);
        if (payload.size() > 132) {
            const QString path = QDir(outputDirectory).filePath(QStringLiteral("wado-%1.dcm").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
            QFile file(path);
            if (file.open(QIODevice::WriteOnly)) {
                file.write(payload);
                ++written;
            }
        }
        cursor = next;
    }
    return written;
}
}

bool DicomRetrieve::moveStudyToAe(const DicomNode &node, const RetrieveTarget &target,
                                  const QString &destinationAe, QString *errorMessage, int localPort,
                                  const RetrieveProgress &progress)
{
    if (node.host.trimmed().isEmpty() || node.port <= 0 || node.port > 65535) {
        setError(errorMessage, QStringLiteral("A valid PACS host and port are required."));
        return false;
    }
    if (!target.valid() || destinationAe.trimmed().isEmpty()) {
        setError(errorMessage, QStringLiteral("C-MOVE needs a study UID and the local listener AE title."));
        return false;
    }

    std::unique_ptr<DcmTLSTransportLayer> tlsLayer;
    ProgressScu scu;
    scu.progress = progress;
    scu.setAETitle(node.callingAeTitle.trimmed().toUtf8().constData());
    scu.setPeerHostName(node.host.trimmed().toUtf8().constData());
    scu.setPeerPort(static_cast<Uint16>(node.port));
    scu.setPeerAETitle(node.calledAeTitle.trimmed().toUtf8().constData());
    scu.setACSETimeout(15);
    scu.setDIMSETimeout(0);
    scu.setConnectionTimeout(15);
    scu.setMaxReceivePDULength(ASC_DEFAULTMAXPDU);
    if (scu.addPresentationContext(UID_MOVEStudyRootQueryRetrieveInformationModel, uncompressedSyntaxes()).bad()) {
        setError(errorMessage, QStringLiteral("Cannot build the C-MOVE presentation context."));
        return false;
    }
    OFCondition link = DicomTls::initNetwork(scu, node, tlsLayer);
    if (link.good())
        link = scu.negotiateAssociation();
    if (link.bad()) {
        scu.freeNetwork();
        setError(errorMessage, DicomFailure::association(node, link));
        return false;
    }
    const T_ASC_PresentationContextID presId =
        scu.findPresentationContextID(UID_MOVEStudyRootQueryRetrieveInformationModel, OFString(""));
    if (presId == 0) {
        scu.releaseAssociation();
        scu.freeNetwork();
        setError(errorMessage, QStringLiteral("The PACS did not accept Study Root C-MOVE."));
        return false;
    }

    DcmDataset identifier;
    fillIdentifier(identifier, target);
    OFList<RetrieveResponse *> responses;
    const OFCondition cond = scu.sendMOVERequest(
        presId, OFString(destinationAe.trimmed().toUtf8().constData()), &identifier, &responses);
    scu.releaseAssociation();
    scu.freeNetwork();

    bool ok = cond.good() && !responses.empty();
    if (ok) {
        ok = retrieved(*responses.back());
        if (!ok)
            setError(errorMessage, DicomFailure::move(responses.back()->m_status, destinationAe.trimmed(), localPort));
    } else {
        setError(errorMessage, cond.bad()
                                   ? QStringLiteral("C-MOVE failed: %1").arg(fromOF(cond))
                                   : QStringLiteral("C-MOVE returned no response. Confirm the PACS can send to the Radiova listener AE title."));
    }
    for (RetrieveResponse *response : responses)
        delete response;
    return ok;
}

bool DicomRetrieve::getStudy(const DicomNode &node, const RetrieveTarget &target,
                             const QString &outputDirectory, QString *errorMessage,
                             const RetrieveProgress &progress)
{
    if (!prepareOutput(outputDirectory, errorMessage))
        return false;
    if (node.host.trimmed().isEmpty() || node.port <= 0 || node.port > 65535 || !target.valid()) {
        setError(errorMessage, QStringLiteral("C-GET needs a PACS host, port, and study UID."));
        return false;
    }

    std::unique_ptr<DcmTLSTransportLayer> tlsLayer;
    ProgressScu scu;
    scu.progress = progress;
    scu.setAETitle(node.callingAeTitle.trimmed().toUtf8().constData());
    scu.setPeerHostName(node.host.trimmed().toUtf8().constData());
    scu.setPeerPort(static_cast<Uint16>(node.port));
    scu.setPeerAETitle(node.calledAeTitle.trimmed().toUtf8().constData());
    scu.setACSETimeout(15);
    scu.setDIMSETimeout(0);
    scu.setConnectionTimeout(15);
    scu.setMaxReceivePDULength(ASC_DEFAULTMAXPDU);
    scu.setStorageDir(outputDirectory.toUtf8().constData());
    scu.setStorageMode(DCMSCU_STORAGE_DISK);

    const OFList<OFString> syntaxes = uncompressedSyntaxes();
    addStorageContexts(scu);
    if (scu.addPresentationContext(UID_GETStudyRootQueryRetrieveInformationModel, syntaxes).bad()) {
        setError(errorMessage, QStringLiteral("Cannot build the C-GET presentation context."));
        return false;
    }
    OFCondition link = DicomTls::initNetwork(scu, node, tlsLayer);
    if (link.good())
        link = scu.negotiateAssociation();
    if (link.bad()) {
        scu.freeNetwork();
        setError(errorMessage, DicomFailure::association(node, link));
        return false;
    }
    const T_ASC_PresentationContextID presId =
        scu.findPresentationContextID(UID_GETStudyRootQueryRetrieveInformationModel, OFString(""));
    if (presId == 0) {
        scu.releaseAssociation();
        scu.freeNetwork();
        setError(errorMessage, QStringLiteral("The PACS did not accept Study Root C-GET."));
        return false;
    }

    DcmDataset identifier;
    fillIdentifier(identifier, target);
    OFList<RetrieveResponse *> responses;
    const OFCondition cond = scu.sendCGETRequest(presId, &identifier, &responses);
    scu.releaseAssociation();
    scu.freeNetwork();

    bool ok = cond.good() && !responses.empty();
    if (ok) {
        const Uint16 status = responses.back()->m_status;
        ok = retrieved(*responses.back());
        if (!ok)
            setError(errorMessage, QStringLiteral("The server could not send the images (C-GET status 0x%1). "
                                                  "Try C-MOVE for this node.")
                                       .arg(status, 4, 16, QLatin1Char('0')));
    } else {
        setError(errorMessage, cond.bad()
                                   ? QStringLiteral("C-GET failed: %1").arg(fromOF(cond))
                                   : QStringLiteral("C-GET returned no response."));
    }
    for (RetrieveResponse *response : responses)
        delete response;
    return ok;
}

bool DicomRetrieve::retrieveWado(const PacsNode &node, const RetrieveTarget &target,
                                 const QString &outputDirectory, QString *errorMessage,
                                 const RetrieveProgress &progress)
{
    if (target.instances.size() > 1) {
        // DICOMweb names one instance per address.
        int received = 0;
        const int total = target.instances.size();
        for (const QString &instance : target.instances) {
            if (!retrieveWado(node, RetrieveTarget(target.study, target.series, {instance}), outputDirectory, errorMessage))
                return false;
            ++received;
            if (progress)
                progress(received, total - received);
        }
        return true;
    }
    if (!prepareOutput(outputDirectory, errorMessage))
        return false;
    if (node.host.trimmed().isEmpty() || !target.valid()) {
        setError(errorMessage, QStringLiteral("WADO needs a host and a study UID."));
        return false;
    }

    QUrl url;
    url.setScheme(node.wadoHttps ? QStringLiteral("https") : QStringLiteral("http"));
    url.setHost(node.host.trimmed());
    url.setPort(node.wadoPort > 0 ? node.wadoPort : 8080);
    QString path = node.wadoPath.trimmed();
    if (path.isEmpty())
        path = QStringLiteral("wado");
    if (!path.startsWith(QLatin1Char('/')))
        path.prepend(QLatin1Char('/'));
    if (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    url.setPath(path + QStringLiteral("/studies/") + target.study
                + (target.series.isEmpty() ? QString() : QStringLiteral("/series/") + target.series)
                + (target.instances.isEmpty() ? QString() : QStringLiteral("/instances/") + target.instances.first()));

    QNetworkRequest request(url);
    request.setRawHeader("Accept", "multipart/related; type=\"application/dicom\"");
    if (!node.wadoUsername.isEmpty()) {
        const QByteArray token = (node.wadoUsername + QLatin1Char(':') + node.wadoPassword).toUtf8().toBase64();
        request.setRawHeader("Authorization", "Basic " + token);
    }

    QNetworkAccessManager manager;
    QNetworkReply *reply = manager.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();

    const QByteArray body = reply->readAll();
    const QByteArray contentType = reply->header(QNetworkRequest::ContentTypeHeader).toByteArray();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString networkError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
    reply->deleteLater();

    if (!networkError.isEmpty() || status >= 400 || body.isEmpty()) {
        setError(errorMessage, networkError.isEmpty()
                                   ? QStringLiteral("WADO retrieve failed with HTTP %1.").arg(status)
                                   : networkError);
        return false;
    }

    int written = 0;
    if (contentType.contains("multipart")) {
        written = writeMultipartDicom(body, contentType, outputDirectory);
    } else if (body.size() > 132) {
        QFile file(QDir(outputDirectory).filePath(QStringLiteral("wado-%1.dcm").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))));
        if (file.open(QIODevice::WriteOnly)) {
            file.write(body);
            written = 1;
        }
    }
    if (written <= 0) {
        setError(errorMessage, QStringLiteral("WADO returned no DICOM instances."));
        return false;
    }
    if (progress)
        progress(written, 0);
    return true;
}
