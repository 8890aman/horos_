#include "DicomNetworkClient.h"
#include "DicomText.h"
#include "net/DicomTls.h"

#include "net/DicomFailure.h"

#include <gdcmBaseRootQuery.h>
#include <gdcmByteValue.h>
#include <gdcmCompositeNetworkFunctions.h>
#include <gdcmDataElement.h>
#include <gdcmDataSet.h>
#include <gdcmTag.h>

#include <dcmtk/dcmdata/dcdeftag.h>
#include <dcmtk/dcmdata/dcuid.h>
#include <dcmtk/dcmnet/scu.h>

#include <QDir>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

namespace
{

QString readText(const gdcm::DataSet &dataSet, unsigned short group, unsigned short element)
{
    const gdcm::Tag tag(group, element);
    if (!dataSet.FindDataElement(tag))
        return {};

    const gdcm::DataElement &dataElement = dataSet.GetDataElement(tag);
    const gdcm::ByteValue *byteValue = dataElement.GetByteValue();
    if (!byteValue || !byteValue->GetPointer() || byteValue->GetLength() == 0)
        return {};

    QByteArray bytes(byteValue->GetPointer(), static_cast<int>(byteValue->GetLength()));
    while (bytes.endsWith('\0') || bytes.endsWith(' '))
        bytes.chop(1);
    QString value = QString::fromLatin1(bytes).trimmed();
    value.replace(QLatin1Char('^'), QStringLiteral(" "));
    return value.simplified();
}

void addKey(gdcm::CompositeNetworkFunctions::KeyValuePairArrayType &keys,
            unsigned short group, unsigned short element, const QString &value)
{
    keys.emplace_back(gdcm::Tag(group, element), value.toUtf8().toStdString());
}

void setError(QString *errorMessage, const QString &text)
{
    if (errorMessage)
        *errorMessage = text;
}

QString fromDataset(DcmDataset *dataset, const DcmTagKey &tag)
{
    if (!dataset)
        return {};
    OFString value;
    if (dataset->findAndGetOFStringArray(tag, value).bad())
        return {};
    OFString charset;
    dataset->findAndGetOFStringArray(DCM_SpecificCharacterSet, charset);
    const QString decoded = DicomText::decode(QByteArray(value.c_str(), qsizetype(value.length())), charset.c_str());
    return decoded.trimmed().replace(QLatin1Char('^'), QLatin1Char(' ')).simplified();
}

OFList<OFString> querySyntaxes();

// One Study Root C-FIND; `match` is called for every result.
bool runFind(const DicomNode &node, DcmDataset &query, const std::function<void(DcmDataset *)> &match, QString *errorMessage)
{
    if (node.host.trimmed().isEmpty() || node.port <= 0 || node.port > 65535) {
        setError(errorMessage, QStringLiteral("A valid PACS host and port are required."));
        return false;
    }
    std::unique_ptr<DcmTLSTransportLayer> tlsLayer;
    DcmSCU scu;
    scu.setAETitle(node.callingAeTitle.trimmed().toUtf8().constData());
    scu.setPeerHostName(node.host.trimmed().toUtf8().constData());
    scu.setPeerPort(static_cast<Uint16>(node.port));
    scu.setPeerAETitle(node.calledAeTitle.trimmed().toUtf8().constData());
    scu.setACSETimeout(15);
    scu.setDIMSETimeout(30);
    scu.setConnectionTimeout(15);
    scu.setMaxReceivePDULength(ASC_DEFAULTMAXPDU);
    if (scu.addPresentationContext(UID_FINDStudyRootQueryRetrieveInformationModel, querySyntaxes()).bad()) {
        setError(errorMessage, QStringLiteral("Radiova could not construct the DICOM query."));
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
        scu.findPresentationContextID(UID_FINDStudyRootQueryRetrieveInformationModel, OFString(""));
    if (presId == 0) {
        scu.releaseAssociation();
        scu.freeNetwork();
        setError(errorMessage, QStringLiteral("The PACS did not accept Study Root C-FIND."));
        return false;
    }
    OFList<QRResponse *> responses;
    const OFCondition cond = scu.sendFINDRequest(presId, &query, &responses);
    scu.releaseAssociation();
    scu.freeNetwork();

    bool ok = cond.good();
    if (!ok) {
        setError(errorMessage, QStringLiteral("C-FIND failed: %1").arg(QString::fromLatin1(cond.text())));
    } else if (!responses.empty()) {
        const Uint16 status = responses.back()->m_status;
        ok = status == STATUS_Success || (status & 0xf000) == 0xb000;
        if (!ok) {
            if (status == 0xc000)
                setError(errorMessage, QStringLiteral("The PACS could not process the query (DIMSE status 0xc000)."));
            else
                setError(errorMessage, QStringLiteral("C-FIND ended with DIMSE status 0x%1").arg(status, 4, 16, QLatin1Char('0')));
        }
    }
    for (QRResponse *response : responses) {
        if (ok && response->m_dataset)
            match(response->m_dataset);
        delete response;
    }
    return ok;
}

OFList<OFString> querySyntaxes()
{
    OFList<OFString> syntaxes;
    syntaxes.push_back(OFString(UID_LittleEndianExplicitTransferSyntax));
    syntaxes.push_back(OFString(UID_BigEndianExplicitTransferSyntax));
    syntaxes.push_back(OFString(UID_LittleEndianImplicitTransferSyntax));
    return syntaxes;
}

} // namespace

bool DicomNetworkClient::echo(const DicomNode &node, QString *errorMessage)
{
    if (node.host.trimmed().isEmpty() || node.port <= 0 || node.port > 65535) {
        setError(errorMessage, QStringLiteral("A valid PACS host and port are required."));
        return false;
    }

    const QByteArray host = node.host.trimmed().toUtf8();
    const QByteArray calling = node.callingAeTitle.trimmed().toUtf8();
    const QByteArray called = node.calledAeTitle.trimmed().toUtf8();

    std::unique_ptr<DcmTLSTransportLayer> tlsLayer;
    DcmSCU scu;
    scu.setAETitle(calling.constData());
    scu.setPeerHostName(host.constData());
    scu.setPeerPort(static_cast<Uint16>(node.port));
    scu.setPeerAETitle(called.constData());
    scu.setACSETimeout(15);
    scu.setDIMSETimeout(15);
    scu.setConnectionTimeout(15);
    scu.setMaxReceivePDULength(ASC_DEFAULTMAXPDU);
    OFCondition link = scu.addPresentationContext(UID_VerificationSOPClass, querySyntaxes());
    if (link.good())
        link = DicomTls::initNetwork(scu, node, tlsLayer);
    if (link.good())
        link = scu.negotiateAssociation();
    if (link.bad()) {
        scu.freeNetwork();
        setError(errorMessage, DicomFailure::association(node, link));
        return false;
    }
    const T_ASC_PresentationContextID presId =
        scu.findPresentationContextID(UID_VerificationSOPClass, OFString(""));
    const OFCondition cond = presId == 0 ? EC_IllegalCall : scu.sendECHORequest(presId);
    scu.releaseAssociation();
    scu.freeNetwork();
    if (cond.bad()) {
        setError(errorMessage, QStringLiteral("C-ECHO failed: %1").arg(QString::fromLatin1(cond.text())));
        return false;
    }
    return true;
}

bool DicomNetworkClient::findStudies(const DicomNode &node, const StudyQueryFilter &filter,
                                     QVector<RemoteStudy> &studies, QString *errorMessage)
{
    studies.clear();
    // The PACS must be told which letters these are. More of them know Latin-1.
    const QString typed = filter.patientName + filter.patientId + filter.accessionNumber + filter.patientBirthDate
                          + filter.studyDescription + filter.referringPhysician + filter.comments + filter.institution
                          + filter.studyInstanceUid;
    QByteArray set;
    if (typed.toUtf8().size() != typed.size())
        set = QString::fromLatin1(typed.toLatin1()) == typed ? "ISO_IR 100" : "ISO_IR 192";
    const auto put = [&set](DcmDataset &query, const DcmTagKey &tag, const QString &value) {
        query.putAndInsertString(tag, (set == "ISO_IR 100" ? value.trimmed().toLatin1() : value.trimmed().toUtf8()).constData());
    };
    DcmDataset query;
    if (!set.isEmpty())
        query.putAndInsertString(DCM_SpecificCharacterSet, set.constData());
    put(query, DCM_QueryRetrieveLevel, QStringLiteral("STUDY"));
    put(query, DCM_PatientName, filter.patientName);
    put(query, DCM_PatientID, filter.patientId);
    put(query, DCM_AccessionNumber, filter.accessionNumber);
    put(query, DCM_PatientBirthDate, filter.patientBirthDate);
    put(query, DCM_StudyDescription, filter.studyDescription);
    put(query, DCM_ReferringPhysicianName, filter.referringPhysician);
    put(query, DCM_RETIRED_StudyComments, filter.comments);
    put(query, DCM_InstitutionName, filter.institution);
    put(query, DCM_StudyInstanceUID, filter.studyInstanceUid);
    put(query, DCM_StudyDate, filter.studyDate);
    const bool oneModality = !filter.modality.isEmpty() && filter.modality != QStringLiteral("Any")
                             && !filter.modality.contains(QLatin1Char('\\'));
    put(query, DCM_ModalitiesInStudy, oneModality ? filter.modality : QString());
    const auto keepOrEmpty = [&](const DcmTagKey &tag, const QString &value) {
        if (value.trimmed().isEmpty())
            put(query, tag, QString());
    };
    keepOrEmpty(DCM_PatientBirthDate, filter.patientBirthDate);
    keepOrEmpty(DCM_StudyDescription, filter.studyDescription);
    keepOrEmpty(DCM_StudyInstanceUID, filter.studyInstanceUid);
    keepOrEmpty(DCM_AccessionNumber, filter.accessionNumber);
    keepOrEmpty(DCM_ReferringPhysicianName, filter.referringPhysician);
    keepOrEmpty(DCM_InstitutionName, filter.institution);
    if (filter.comments.trimmed().isEmpty())
        put(query, DCM_RETIRED_StudyComments, QString());
    for (const DcmTagKey &tag : {DCM_StudyTime, DCM_PatientAge,
                                 DCM_NumberOfStudyRelatedSeries, DCM_NumberOfStudyRelatedInstances})
        put(query, tag, QString());
    return runFind(node, query, [&studies](DcmDataset *match) {
        RemoteStudy study;
        study.patientName = fromDataset(match, DCM_PatientName);
        study.patientId = fromDataset(match, DCM_PatientID);
        study.accessionNumber = fromDataset(match, DCM_AccessionNumber);
        study.studyDate = fromDataset(match, DCM_StudyDate);
        study.studyTime = fromDataset(match, DCM_StudyTime);
        study.patientBirthDate = fromDataset(match, DCM_PatientBirthDate);
        study.patientAge = fromDataset(match, DCM_PatientAge);
        study.modalities = fromDataset(match, DCM_ModalitiesInStudy);
        study.studyDescription = fromDataset(match, DCM_StudyDescription);
        study.studyInstanceUid = fromDataset(match, DCM_StudyInstanceUID);
        study.seriesCount = fromDataset(match, DCM_NumberOfStudyRelatedSeries);
        study.instanceCount = fromDataset(match, DCM_NumberOfStudyRelatedInstances);
        if (!study.studyInstanceUid.isEmpty())
            studies << study;
    }, errorMessage);
}

bool DicomNetworkClient::findSeries(const DicomNode &node, const QString &studyInstanceUid,
                                    QVector<RemoteSeries> &series, QString *errorMessage)
{
    series.clear();
    DcmDataset query;
    query.putAndInsertString(DCM_QueryRetrieveLevel, "SERIES");
    query.putAndInsertString(DCM_StudyInstanceUID, studyInstanceUid.trimmed().toUtf8().constData());
    for (const DcmTagKey &tag : {DCM_SeriesInstanceUID, DCM_SeriesNumber, DCM_SeriesDescription, DCM_Modality,
                                 DCM_SeriesDate, DCM_NumberOfSeriesRelatedInstances})
        query.putAndInsertString(tag, "");
    const bool ok = runFind(node, query, [&series](DcmDataset *match) {
        RemoteSeries one;
        one.seriesInstanceUid = fromDataset(match, DCM_SeriesInstanceUID);
        one.seriesNumber = fromDataset(match, DCM_SeriesNumber);
        one.description = fromDataset(match, DCM_SeriesDescription);
        one.modality = fromDataset(match, DCM_Modality);
        one.date = fromDataset(match, DCM_SeriesDate);
        one.instanceCount = fromDataset(match, DCM_NumberOfSeriesRelatedInstances);
        if (!one.seriesInstanceUid.isEmpty())
            series << one;
    }, errorMessage);
    std::stable_sort(series.begin(), series.end(), [](const RemoteSeries &a, const RemoteSeries &b) {
        return a.seriesNumber.toInt() < b.seriesNumber.toInt();
    });
    return ok;
}

bool DicomNetworkClient::findInstances(const DicomNode &node, const QString &studyInstanceUid, const QString &seriesInstanceUid,
                                       QVector<RemoteInstance> &instances, QString *errorMessage)
{
    instances.clear();
    DcmDataset query;
    query.putAndInsertString(DCM_QueryRetrieveLevel, "IMAGE");
    query.putAndInsertString(DCM_StudyInstanceUID, studyInstanceUid.trimmed().toUtf8().constData());
    query.putAndInsertString(DCM_SeriesInstanceUID, seriesInstanceUid.trimmed().toUtf8().constData());
    query.putAndInsertString(DCM_SOPInstanceUID, "");
    query.putAndInsertString(DCM_InstanceNumber, "");
    const bool ok = runFind(node, query, [&instances](DcmDataset *match) {
        const RemoteInstance one{fromDataset(match, DCM_SOPInstanceUID), fromDataset(match, DCM_InstanceNumber)};
        if (!one.sopInstanceUid.isEmpty())
            instances << one;
    }, errorMessage);
    std::stable_sort(instances.begin(), instances.end(), [](const RemoteInstance &a, const RemoteInstance &b) {
        return a.instanceNumber.toInt() < b.instanceNumber.toInt();
    });
    return ok;
}

bool DicomNetworkClient::moveStudy(const DicomNode &node, const RetrieveTarget &target, int localScpPort,
                                   const QString &outputDirectory, QString *errorMessage)
{
    if (node.host.trimmed().isEmpty() || node.port <= 0 || node.port > 65535 || localScpPort <= 0 || localScpPort > 65535) {
        setError(errorMessage, QStringLiteral("Valid PACS and local storage SCP ports are required."));
        return false;
    }
    if (!target.valid()) {
        setError(errorMessage, QStringLiteral("A study instance UID is required for C-MOVE retrieval."));
        return false;
    }
    if (!QDir().mkpath(outputDirectory)) {
        setError(errorMessage, QStringLiteral("Radiova could not create the retrieval output directory."));
        return false;
    }

    gdcm::CompositeNetworkFunctions::KeyValuePairArrayType keys;
    addKey(keys, 0x0020, 0x000d, target.study);
    gdcm::EQueryLevel level = gdcm::eStudy;
    if (!target.series.isEmpty()) {
        addKey(keys, 0x0020, 0x000e, target.series);
        level = gdcm::eSeries;
    }
    if (!target.instances.isEmpty()) {
        addKey(keys, 0x0008, 0x0018, target.instances.join(QLatin1Char('\\')));
        level = gdcm::eImage;
    }

    std::unique_ptr<gdcm::BaseRootQuery> query(
        gdcm::CompositeNetworkFunctions::ConstructQuery(gdcm::eStudyRootType, level, keys, gdcm::eMove));
    if (!query || !query->ValidateQuery(false)) {
        setError(errorMessage, QStringLiteral("Radiova could not construct a valid DICOM C-MOVE study query."));
        return false;
    }

    const QByteArray host = node.host.trimmed().toUtf8();
    const QByteArray calling = node.callingAeTitle.trimmed().toUtf8();
    const QByteArray called = node.calledAeTitle.trimmed().toUtf8();
    const QByteArray output = outputDirectory.toUtf8();
    const bool ok = gdcm::CompositeNetworkFunctions::CMove(host.constData(), static_cast<uint16_t>(node.port),
                                                           query.get(), static_cast<uint16_t>(localScpPort),
                                                           calling.constData(), called.constData(), output.constData());
    if (!ok)
        setError(errorMessage, QStringLiteral("C-MOVE failed. Confirm that the PACS is configured to send to Radiova's local AE title and storage SCP port."));
    return ok;
}
