#include "DicomListener.h"
#include "core/DicomTranscode.h"

#include "DicomQueryServer.h"
#include "DicomSender.h"
#include "PacsNodes.h"
#include "TransferLog.h"
#include "DicomTls.h"

#include <dcmtk/dcmdata/dcdeftag.h>
#include <dcmtk/dcmdata/dcfilefo.h>

#include <dcmtk/dcmdata/dcuid.h>
#include <dcmtk/dcmnet/dimse.h>
#include <dcmtk/dcmnet/scp.h>

#include <QScopeGuard>
#include <QSemaphore>
#include <QDateTime>
#include <QDir>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>

#include <functional>

namespace
{

QString fromOF(const OFCondition &cond)
{
    return QString::fromLatin1(cond.text());
}

// Transfer syntaxes accepted for received objects. Since received datasets
// are written bit-preserving, every transfer syntax can be accepted without
// needing the codec registration modules (dcmjpeg/dcmjpls/...).
OFList<OFString> everyTransferSyntax()
{
    // Prefer the syntax the sender proposes for compressed studies. Putting
    // uncompressed syntaxes first made C-MOVE peers convert JPEG-LS to
    // Little Endian, which fails when the peer has no JPEG-LS decoder.
    static const char *const uids[] = {
        UID_JPEGLSLosslessTransferSyntax,
        UID_JPEGLSLossyTransferSyntax,
        UID_JPEG2000LosslessOnlyTransferSyntax,
        UID_JPEG2000TransferSyntax,
        UID_JPEG2000Part2MulticomponentImageCompressionLosslessOnlyTransferSyntax,
        UID_JPEG2000Part2MulticomponentImageCompressionTransferSyntax,
        UID_JPEGProcess14SV1TransferSyntax,
        UID_JPEGProcess14TransferSyntax,
        UID_JPEGProcess2_4TransferSyntax,
        UID_JPEGProcess1TransferSyntax,
        UID_RLELosslessTransferSyntax,
        UID_DeflatedExplicitVRLittleEndianTransferSyntax,
        UID_EncapsulatedUncompressedExplicitVRLittleEndianTransferSyntax,
        UID_LittleEndianExplicitTransferSyntax,
        UID_BigEndianExplicitTransferSyntax,
        UID_LittleEndianImplicitTransferSyntax,
        UID_MPEG2MainProfileAtMainLevelTransferSyntax,
        UID_MPEG2MainProfileAtHighLevelTransferSyntax,
        UID_MPEG4HighProfileLevel4_1TransferSyntax,
        UID_MPEG4BDcompatibleHighProfileLevel4_1TransferSyntax,
        UID_MPEG4HighProfileLevel4_2_For2DVideoTransferSyntax,
        UID_MPEG4HighProfileLevel4_2_For3DVideoTransferSyntax,
        UID_MPEG4StereoHighProfileLevel4_2TransferSyntax,
        UID_HEVCMainProfileLevel5_1TransferSyntax,
        UID_HEVCMain10ProfileLevel5_1TransferSyntax,
    };
    OFList<OFString> list;
    for (const char *uid : uids)
        list.push_back(OFString(uid));
    return list;
}

// Preferences > Listener > Preferred Syntax: which encoding to ask a sender
// for when it offers a choice. The "- Only" entries refuse the others.
OFList<OFString> acceptedTransferSyntaxes()
{
    const int choice = QSettings().value(QStringLiteral("listener/preferredSyntax"), 3).toInt();
    OFList<OFString> preferred;
    switch (choice) {
    case 0: preferred.push_back(UID_LittleEndianExplicitTransferSyntax); break;
    case 1: preferred.push_back(UID_JPEG2000LosslessOnlyTransferSyntax);
            preferred.push_back(UID_JPEG2000TransferSyntax); break;
    case 2: preferred.push_back(UID_JPEGLSLosslessTransferSyntax);
            preferred.push_back(UID_JPEGLSLossyTransferSyntax); break;
    case 4: preferred.push_back(UID_JPEGProcess1TransferSyntax); break;
    case 5: preferred.push_back(UID_JPEGProcess2_4TransferSyntax); break;
    case 6: preferred.push_back(UID_RLELosslessTransferSyntax); break;
    case 7: preferred.push_back(UID_LittleEndianImplicitTransferSyntax); return preferred;
    case 8: preferred.push_back(UID_JPEG2000LosslessOnlyTransferSyntax);
            preferred.push_back(UID_LittleEndianImplicitTransferSyntax); return preferred;
    case 9: preferred.push_back(UID_JPEGLSLosslessTransferSyntax);
            preferred.push_back(UID_LittleEndianImplicitTransferSyntax); return preferred;
    default: break; // 3, the default: keep the order below, the sender's own encoding
    }
    for (const OFString &uid : everyTransferSyntax()) {
        if (std::find(preferred.begin(), preferred.end(), uid) == preferred.end())
            preferred.push_back(uid);
    }
    return preferred;
}

struct ListenerCallbacks
{
    std::function<void(const QString &file)> onInstance;
    std::function<void(const QString &dir)> onStudyDone;
    std::function<void(const QString &peer)> onAssociation;
};

struct QueryOptions
{
    bool find = false; // C-FIND and C-MOVE
    bool get = false;  // C-GET
    QString aeTitle;
    std::function<QString()> databasePath;
};

// Storage SCP accepting every storage SOP class, writing each received
// object directly to file (bit-preserving), grouped per association.
class RadiovaStorageSCP : public DcmSCP
{
public:
    RadiovaStorageSCP(std::atomic_bool *stopFlag, const QString &inboxDir,
                      bool acceptAnyCalledAe, const ListenerCallbacks &callbacks, const QueryOptions &query)
        : m_stop(stopFlag)
        , m_inboxDir(inboxDir)
        , m_acceptAnyCalledAe(acceptAnyCalledAe)
        , m_cb(callbacks)
        , m_query(query)
    {
    }

    OFCondition setup()
    {
        OFCondition cond = setEnableVerification();
        if (cond.bad())
            return cond;

        const OFList<OFString> syntaxes = acceptedTransferSyntaxes();
        // C-GET returns images on the caller's own association, so the
        // caller must be allowed to take the storage SCP role.
        const T_ASC_SC_ROLE role = m_query.get ? ASC_SC_ROLE_SCUSCP : ASC_SC_ROLE_DEFAULT;
        for (int i = 0; i < numberOfDcmAllStorageSOPClassUIDs; ++i) {
            cond = addPresentationContext(dcmAllStorageSOPClassUIDs[i], syntaxes, role);
            if (cond.bad())
                return cond;
        }
        OFList<OFString> plain;
        plain.push_back(UID_LittleEndianExplicitTransferSyntax);
        plain.push_back(UID_LittleEndianImplicitTransferSyntax);
        QList<const char *> models;
        if (m_query.find)
            models << UID_FINDPatientRootQueryRetrieveInformationModel << UID_FINDStudyRootQueryRetrieveInformationModel
                   << UID_MOVEPatientRootQueryRetrieveInformationModel << UID_MOVEStudyRootQueryRetrieveInformationModel;
        if (m_query.get)
            models << UID_GETPatientRootQueryRetrieveInformationModel << UID_GETStudyRootQueryRetrieveInformationModel;
        for (const char *model : std::as_const(models)) {
            cond = addPresentationContext(model, plain);
            if (cond.bad())
                return cond;
        }
        return setAndCheckAssociationProfile(OFString("DEFAULT"));
    }

protected:
    // DcmSCP's default dispatcher only knows C-ECHO; route C-STORE-RQ to
    // our store handler ourselves.
    OFCondition handleIncomingCommand(T_DIMSE_Message *incomingMsg,
                                      const DcmPresentationContextInfo &presInfo) override
    {
        switch (incomingMsg->CommandField) {
        case DIMSE_C_STORE_RQ: {
            DcmDataset *dataset = nullptr; // dataset is read straight to file, stays null
            return handleSTORERequest(incomingMsg->msg.CStoreRQ,
                                      presInfo.presentationContextID,
                                      dataset);
        }
        case DIMSE_C_FIND_RQ:
            return handleFind(incomingMsg->msg.CFindRQ, presInfo.presentationContextID);
        case DIMSE_C_MOVE_RQ:
            return handleMove(incomingMsg->msg.CMoveRQ, presInfo.presentationContextID);
        case DIMSE_C_GET_RQ:
            return handleGet(incomingMsg->msg.CGetRQ, presInfo.presentationContextID);
        default:
            return DcmSCP::handleIncomingCommand(incomingMsg, presInfo);
        }
    }

    // Note which contexts the caller offered to receive images on (C-GET).
    void notifyAssociationRequest(const T_ASC_Parameters &params, DcmSCPActionType &desiredAction) override
    {
        DcmSCP::notifyAssociationRequest(params, desiredAction);
        m_getContexts.clear();
        auto *proposed = const_cast<T_ASC_Parameters *>(&params);
        const int count = ASC_countPresentationContexts(proposed);
        for (int i = 0; i < count; ++i) {
            T_ASC_PresentationContext context;
            if (ASC_getPresentationContext(proposed, i, &context).good()
                && (context.proposedRole == ASC_SC_ROLE_SCP || context.proposedRole == ASC_SC_ROLE_SCUSCP))
                m_getContexts.push_back(context.presentationContextID);
        }
    }

    OFCondition handleFind(T_DIMSE_C_FindRQ &request, T_ASC_PresentationContextID presId)
    {
        DcmDataset *received = nullptr;
        const OFCondition cond = receiveFINDRequest(request, presId, received);
        const std::unique_ptr<DcmDataset> query(received);
        if (cond.bad() || !query)
            return cond;
        const auto replies = DicomQueryServer(m_query.databasePath(), m_query.aeTitle).find(*query);
        for (const auto &reply : replies) {
            if (m_stop->load() || checkForCANCEL(presId, request.MessageID).good())
                return sendFINDResponse(presId, request.MessageID, request.AffectedSOPClassUID, nullptr,
                                        STATUS_FIND_Cancel_MatchingTerminatedDueToCancelRequest);
            const OFCondition sent = sendFINDResponse(presId, request.MessageID, request.AffectedSOPClassUID,
                                                      reply.get(), STATUS_FIND_Pending_MatchesAreContinuing);
            if (sent.bad())
                return sent;
        }
        log(QStringLiteral("Answered a query from %1 with %2 match(es)").arg(peer()).arg(replies.size()));
        return sendFINDResponse(presId, request.MessageID, request.AffectedSOPClassUID, nullptr, STATUS_Success);
    }

    OFCondition handleMove(T_DIMSE_C_MoveRQ &request, T_ASC_PresentationContextID presId)
    {
        DcmDataset *received = nullptr;
        OFString destination;
        const OFCondition cond = receiveMOVERequest(request, presId, received, destination);
        const std::unique_ptr<DcmDataset> query(received);
        if (cond.bad() || !query)
            return cond;
        const QString target = QString::fromLatin1(destination.c_str()).trimmed();
        const auto respond = [&](Uint16 status, int remaining, int done, int failed) {
            return sendMOVEResponse(presId, request.MessageID, request.AffectedSOPClassUID, nullptr, status, nullptr,
                                    Uint16(remaining), Uint16(done), Uint16(failed), 0);
        };
        // Images only ever go to a node saved in Locations.
        PacsNode node;
        for (const PacsNode &candidate : PacsNodes::storedNodes()) {
            if (candidate.activated && candidate.aeTitle.trimmed() == target) {
                node = candidate;
                break;
            }
        }
        if (node.host.trimmed().isEmpty()) {
            log(QStringLiteral("Refused C-MOVE from %1: \"%2\" is not a saved node").arg(peer(), target), true);
            return respond(STATUS_MOVE_Failed_MoveDestinationUnknown, 0, 0, 0);
        }
        const QStringList files = DicomQueryServer(m_query.databasePath(), m_query.aeTitle).files(*query);
        if (files.isEmpty())
            return respond(STATUS_Success, 0, 0, 0);

        const DicomNode dicomNode = node.toDicomNode(m_query.aeTitle);
        const int total = files.size();
        QVector<DicomSendResult> results = DicomSender::sendFiles(
            dicomNode, files,
            [&](int sent, int, const QString &) {
                respond(STATUS_MOVE_Pending_SubOperationsAreContinuing, total - sent, sent, 0);
            },
            m_stop);

        const int sent = int(std::count_if(results.cbegin(), results.cend(),
                                           [](const DicomSendResult &r) { return r.success; }));
        log(QStringLiteral("C-MOVE for %1: sent %2 of %3 to %4").arg(peer()).arg(sent).arg(total).arg(target), sent != total);
        const Uint16 status = sent == total ? Uint16(STATUS_Success)
            : sent > 0 ? Uint16(STATUS_MOVE_Warning_SubOperationsCompleteOneOrMoreFailures)
                       : Uint16(STATUS_MOVE_Refused_OutOfResourcesSubOperations);
        return respond(status, 0, sent, total - sent);
    }

    OFCondition handleGet(T_DIMSE_C_GetRQ &request, T_ASC_PresentationContextID presId)
    {
        T_ASC_PresentationContextID dataId = presId;
        DcmDataset *received = nullptr;
        OFCondition cond = receiveDIMSEDataset(&dataId, &received);
        const std::unique_ptr<DcmDataset> query(received);
        if (cond.bad() || !query)
            return cond;

        const QStringList files = DicomQueryServer(m_query.databasePath(), m_query.aeTitle).files(*query);
        const int total = files.size();
        int done = 0;
        int failed = 0;
        bool cancelled = false;
        const auto respond = [&](Uint16 status) {
            T_DIMSE_Message message;
            memset(&message, 0, sizeof(message));
            message.CommandField = DIMSE_C_GET_RSP;
            T_DIMSE_C_GetRSP &rsp = message.msg.CGetRSP;
            rsp.MessageIDBeingRespondedTo = request.MessageID;
            OFStandard::strlcpy(rsp.AffectedSOPClassUID, request.AffectedSOPClassUID, sizeof(rsp.AffectedSOPClassUID));
            rsp.DataSetType = DIMSE_DATASET_NULL;
            rsp.DimseStatus = status;
            rsp.NumberOfRemainingSubOperations = Uint16(total - done - failed);
            rsp.NumberOfCompletedSubOperations = Uint16(done);
            rsp.NumberOfFailedSubOperations = Uint16(failed);
            rsp.opts = O_GET_AFFECTEDSOPCLASSUID | O_GET_NUMBEROFCOMPLETEDSUBOPERATIONS
                | O_GET_NUMBEROFFAILEDSUBOPERATIONS | O_GET_NUMBEROFWARNINGSUBOPERATIONS;
            if (status == STATUS_GET_Pending_SubOperationsAreContinuing)
                rsp.opts |= O_GET_NUMBEROFREMAININGSUBOPERATIONS;
            return sendDIMSEMessage(presId, &message, nullptr);
        };

        QTemporaryDir scratch;
        Uint16 messageId = 1;
        for (const QString &file : files) {
            if (m_stop->load() || cancelled)
                break;
            if (!sendOnThisAssociation(file, scratch.path(), messageId++, cancelled))
                ++failed;
            else
                ++done;
            cond = respond(STATUS_GET_Pending_SubOperationsAreContinuing);
            if (cond.bad())
                return cond;
        }
        log(QStringLiteral("C-GET for %1: sent %2 of %3").arg(peer()).arg(done).arg(total), done != total);
        if (cancelled)
            return respond(STATUS_GET_Cancel_SubOperationsTerminatedDueToCancelIndication);
        return respond(done == total ? Uint16(STATUS_Success)
                       : done > 0 ? Uint16(STATUS_GET_Warning_SubOperationsCompleteOneOrMoreFailures)
                                  : Uint16(STATUS_GET_Refused_OutOfResourcesSubOperations));
    }

    // C-STORE sub-operation of a C-GET, on the requesting association.
    bool sendOnThisAssociation(const QString &file, const QString &scratch, Uint16 messageId, bool &cancelled)
    {
        DcmFileFormat format;
        if (format.loadFile(OFFilename(file.toUtf8().constData())).bad())
            return false;
        OFString sopClass;
        OFString sopInstance;
        format.getDataset()->findAndGetOFString(DCM_SOPClassUID, sopClass);
        format.getDataset()->findAndGetOFString(DCM_SOPInstanceUID, sopInstance);
        const OFString native = DcmXfer(format.getDataset()->getOriginalXfer()).getXferID();

        T_ASC_PresentationContextID chosen = 0;
        OFString chosenSyntax;
        for (const T_ASC_PresentationContextID id : m_getContexts) {
            OFString abstractSyntax;
            OFString transferSyntax;
            findPresentationContext(id, abstractSyntax, transferSyntax);
            if (abstractSyntax != sopClass || transferSyntax.empty())
                continue;
            if (chosen == 0 || transferSyntax == native) {
                chosen = id;
                chosenSyntax = transferSyntax;
            }
        }
        if (chosen == 0)
            return false;
        if (chosenSyntax != native && DcmXfer(native.c_str()).usesEncapsulatedFormat()) {
            const QString copy = DicomTranscode::uncompressedCopy(file, scratch);
            if (copy.isEmpty() || DcmXfer(chosenSyntax.c_str()).usesEncapsulatedFormat()
                || format.loadFile(OFFilename(copy.toUtf8().constData())).bad())
                return false;
        }

        T_DIMSE_Message message;
        memset(&message, 0, sizeof(message));
        message.CommandField = DIMSE_C_STORE_RQ;
        T_DIMSE_C_StoreRQ &store = message.msg.CStoreRQ;
        store.MessageID = messageId;
        OFStandard::strlcpy(store.AffectedSOPClassUID, sopClass.c_str(), sizeof(store.AffectedSOPClassUID));
        OFStandard::strlcpy(store.AffectedSOPInstanceUID, sopInstance.c_str(), sizeof(store.AffectedSOPInstanceUID));
        store.DataSetType = DIMSE_DATASET_PRESENT;
        store.Priority = DIMSE_PRIORITY_MEDIUM;
        if (sendDIMSEMessage(chosen, &message, format.getDataset()).bad())
            return false;

        for (;;) {
            T_ASC_PresentationContextID replyId = 0;
            T_DIMSE_Message reply;
            DcmDataset *detail = nullptr;
            const OFCondition cond = receiveDIMSECommand(&replyId, &reply, &detail, nullptr, 60);
            delete detail;
            if (cond.bad())
                return false;
            if (reply.CommandField == DIMSE_C_CANCEL_RQ) {
                cancelled = true;
                continue;
            }
            if (reply.CommandField != DIMSE_C_STORE_RSP)
                return false;
            const Uint16 status = reply.msg.CStoreRSP.DimseStatus;
            return status == STATUS_Success || (status & 0xf000) == 0xb000;
        }
    }

    OFBool checkCalledAETitleAccepted(const OFString &calledAE) override
    {
        return m_acceptAnyCalledAe ? OFTrue : DcmSCP::checkCalledAETitleAccepted(calledAE);
    }

    OFBool stopAfterConnectionTimeout() override
    {
        return m_stop->load() ? OFTrue : OFFalse;
    }

    OFBool stopAfterCurrentAssociation() override
    {
        return m_stop->load() ? OFTrue : OFFalse;
    }

    void notifyAssociationAcknowledge() override
    {
        // Fresh subdirectory per association so the caller can import a
        // complete set of instances once the association ends.
        m_receivedInAssoc = 0;
        m_currentDir = QStringLiteral("%1/%2-%3")
                           .arg(m_inboxDir,
                                QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss-zzz")),
                                QString::number(++m_assocCounter));
        QDir().mkpath(m_currentDir);
        if (m_cb.onAssociation)
            m_cb.onAssociation(QString::fromLatin1(getPeerAETitle().c_str()));
    }

    void notifyAssociationTermination() override
    {
        if (m_receivedInAssoc > 0 && !m_currentDir.isEmpty()) {
            if (m_cb.onStudyDone)
                m_cb.onStudyDone(m_currentDir);
        } else if (!m_currentDir.isEmpty()) {
            QDir(m_currentDir).removeRecursively(); // empty association
        }
        m_currentDir.clear();
        m_receivedInAssoc = 0;
    }

    OFCondition handleSTORERequest(T_DIMSE_C_StoreRQ &reqMessage,
                                   const T_ASC_PresentationContextID presID,
                                   DcmDataset *&reqDataset) override
    {
        reqDataset = nullptr;
        if (m_currentDir.isEmpty()) {
            notifyAssociationAcknowledge(); // paranoia: no dir yet
        }

        QString base = QString::fromLatin1(reqMessage.AffectedSOPInstanceUID);
        base.replace(QRegularExpression(QStringLiteral("[^0-9A-Za-z.]")), QStringLiteral("_"));
        if (base.isEmpty())
            base = QStringLiteral("instance");
        const QString filePath = QStringLiteral("%1/%2.dcm").arg(m_currentDir, base);

        OFCondition cond = receiveSTORERequest(reqMessage, presID, OFString(filePath.toUtf8().constData()));
        const Uint16 rspStatus = cond.good() ? STATUS_Success : STATUS_STORE_Refused_OutOfResources;
        if (cond.good()) {
            ++m_receivedInAssoc;
            convertIncoming(filePath);
            if (m_cb.onInstance)
                m_cb.onInstance(filePath);
        }
        return sendSTOREResponse(presID, reqMessage, rspStatus);
    }

private:
    // Preferences > Listener > Incoming files: keep, decompress or compress.
    static void convertIncoming(const QString &filePath)
    {
        const int mode = QSettings().value(QStringLiteral("listener/incomingMode"), 0).toInt();
        if (mode != 1 && mode != 2)
            return;
        QTemporaryDir scratch;
        const QString converted = mode == 1 ? DicomTranscode::uncompressedCopy(filePath, scratch.path())
                                            : DicomTranscode::compressedCopy(filePath, scratch.path());
        // The received file stays as it is unless the new one is complete.
        const QString staged = filePath + QStringLiteral(".new");
        if (!converted.isEmpty() && QFile::copy(converted, staged)) {
            QFile::remove(filePath);
            QFile::rename(staged, filePath);
        }
    }

    QString peer() const { return QString::fromLatin1(getPeerAETitle().c_str()).trimmed(); }

    void log(const QString &message, bool failed = false) const
    {
        if (failed)
            TransferLog::instance().warning(message, QStringLiteral("Query"), peer(), QStringLiteral("Failed"));
        else
            TransferLog::instance().info(message, QStringLiteral("Query"), peer(), QStringLiteral("Success"));
    }

    std::atomic_bool *m_stop;
    QString m_inboxDir;
    bool m_acceptAnyCalledAe;
    ListenerCallbacks m_cb;
    QueryOptions m_query;
    std::vector<T_ASC_PresentationContextID> m_getContexts;
    QString m_currentDir;
    int m_receivedInAssoc = 0;
    int m_assocCounter = 0;
};

} // namespace

// ---------------------------------------------------------------------------

class DicomListener::ListenerThread : public QThread
{
    Q_OBJECT

public:
    ListenerThread(const DicomListener::Settings &settings, QString inboxDir,
                   std::atomic_bool *stopFlag, std::function<QString()> databasePath)
        : m_databasePath(std::move(databasePath))
        , m_settings(settings)
        , m_inboxDir(std::move(inboxDir))
        , m_stop(stopFlag)
    {
    }

    QString error() const { return m_error; }

    // Opening the port interrupts the network calls of every other thread on
    // Linux: DCMTK calls setuid(), which signals them all. Let it finish before
    // anything connects.
    void waitUntilOpen() { m_open.tryAcquire(1, 5000); }
    bool isListening() const { return m_listening.load(); }

    void run() override
    {
        const auto opened = qScopeGuard([this]() { m_open.release(); }); // also when it fails
        ListenerCallbacks cb;
        cb.onInstance = [this](const QString &f) { emit instanceReceived(f); };
        cb.onStudyDone = [this](const QString &d) { emit studyReceived(d); };
        cb.onAssociation = [this](const QString &p) {
            TransferLog::instance().info(QStringLiteral("Association from %1 accepted").arg(p),
                                         QStringLiteral("Receive"), p, QStringLiteral("In progress"));
        };

        const QueryOptions query{m_settings.cfind, m_settings.cget, m_settings.aeTitle.trimmed(), m_databasePath};
        std::unique_ptr<DcmTLSTransportLayer> tlsLayer; // outlives the SCP
        if (m_settings.security.tls) {
            QString why;
            tlsLayer = DicomTls::layer(NET_ACCEPTOR, m_settings.security, &why);
            if (!tlsLayer) {
                m_error = why;
                TransferLog::instance().error(why, QStringLiteral("Receive"), QString(), QStringLiteral("Failed"));
                return;
            }
        }
        RadiovaStorageSCP scp(m_stop, m_inboxDir, m_settings.acceptAnyCalledAETitle, cb, query);
        scp.setPort(static_cast<Uint16>(m_settings.port));
        scp.setAETitle(OFString(m_settings.aeTitle.trimmed().toUtf8().constData()));
        if (m_settings.acceptAnyCalledAETitle)
            scp.setRespondWithCalledAETitle(OFTrue);
        scp.setConnectionBlockingMode(DUL_NOBLOCK);
        scp.setConnectionTimeout(1); // poll the stop flag once per second
        scp.setDIMSEBlockingMode(DIMSE_BLOCKING);
        scp.setDIMSETimeout(qBound(5, QSettings().value(QStringLiteral("listener/timeout"), 60).toInt(), 3600));
        scp.setACSETimeout(30);
        scp.setMaxReceivePDULength(ASC_DEFAULTMAXPDU);
        if (tlsLayer)
            scp.getConfig().setTransportLayer(tlsLayer.get());

        OFCondition cond = scp.setup();
        if (cond.bad()) {
            m_error = QStringLiteral("Cannot configure the storage SCP: %1").arg(fromOF(cond));
            return;
        }

        TransferLog::instance().info(
            QStringLiteral("Storage SCP listening on port %1 (AE title %2, inbox %3)")
                .arg(m_settings.port)
                .arg(m_settings.aeTitle, m_inboxDir),
            QStringLiteral("Receive"), QString(), QStringLiteral("In progress"));

        cond = scp.openListenPort();
        m_listening.store(cond.good());
        m_open.release();
        if (cond.good())
            cond = scp.acceptAssociations(); // returns once the stop flag is set
        m_listening.store(false);
        if (cond.bad() && !m_stop->load()) {
            m_error = QStringLiteral("Storage SCP stopped: %1").arg(fromOF(cond));
            TransferLog::instance().error(m_error, QStringLiteral("Receive"),
                                          QString(), QStringLiteral("Failed"));
        } else {
            TransferLog::instance().info(QStringLiteral("Storage SCP on port %1 stopped")
                                             .arg(m_settings.port),
                                         QStringLiteral("Receive"));
        }
    }

signals:
    void instanceReceived(const QString &filePath);
    void studyReceived(const QString &directory);

private:
    std::function<QString()> m_databasePath;
    DicomListener::Settings m_settings;
    QString m_inboxDir;
    std::atomic_bool *m_stop;
    QSemaphore m_open;
    std::atomic_bool m_listening{false};
    QString m_error;
};

// ---------------------------------------------------------------------------

DicomListener::DicomListener(QObject *parent)
    : QObject(parent)
    , m_settings(loadSettings())
{
}

DicomListener::~DicomListener()
{
    stop();
    // If the object is destroyed while the queued "finished" handler has
    // not run yet, m_thread is still owned here.
    delete m_thread;
    m_thread = nullptr;
    delete m_secureThread;
    m_secureThread = nullptr;
}

DicomListener::Settings DicomListener::defaultSettings()
{
    Settings settings;
    settings.inboxDir = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                            .filePath(QStringLiteral("incoming"));
    return settings;
}

DicomListener::Settings DicomListener::loadSettings()
{
    Settings settings = defaultSettings();
    QSettings stored;
    settings.port = stored.value(QStringLiteral("listener/port"), settings.port).toInt();
    settings.aeTitle = stored.value(QStringLiteral("listener/aeTitle"), settings.aeTitle).toString();
    settings.acceptAnyCalledAETitle =
        stored.value(QStringLiteral("listener/acceptAnyCalledAETitle"), settings.acceptAnyCalledAETitle).toBool();
    settings.inboxDir =
        stored.value(QStringLiteral("listener/inboxDir"), settings.inboxDir).toString();
    if (settings.inboxDir.trimmed().isEmpty())
        settings.inboxDir = defaultSettings().inboxDir;
    settings.cfind = stored.value(QStringLiteral("listener/cfind"), false).toBool();
    settings.cget = stored.value(QStringLiteral("listener/cget"), false).toBool();
    settings.tls = stored.value(QStringLiteral("listener/tls"), false).toBool();
    settings.tlsPort = stored.value(QStringLiteral("listener/tlsPort"), 2762).toInt();
    settings.tlsAeTitle = stored.value(QStringLiteral("listener/tlsAe"), settings.aeTitle).toString();
    DicomNode &security = settings.security;
    security.tls = true;
    security.tlsCertificate = stored.value(QStringLiteral("listener/tlsCertificate")).toString();
    security.tlsTrusted = stored.value(QStringLiteral("listener/tlsTrusted")).toString();
    security.tlsCiphers = stored.value(QStringLiteral("listener/tlsCiphers")).toString();
    security.tlsVerify = stored.value(QStringLiteral("listener/tlsVerify"), 0).toInt();
    if (stored.value(QStringLiteral("listener/tlsUseDh"), false).toBool())
        security.tlsDhFile = stored.value(QStringLiteral("listener/tlsDhFile")).toString();
    return settings;
}

void DicomListener::saveSettings() const
{
    QSettings stored;
    stored.setValue(QStringLiteral("listener/port"), m_settings.port);
    stored.setValue(QStringLiteral("listener/aeTitle"), m_settings.aeTitle);
    stored.setValue(QStringLiteral("listener/acceptAnyCalledAETitle"), m_settings.acceptAnyCalledAETitle);
    stored.setValue(QStringLiteral("listener/inboxDir"), m_settings.inboxDir);
    stored.setValue(QStringLiteral("listener/cfind"), m_settings.cfind);
    stored.setValue(QStringLiteral("listener/cget"), m_settings.cget);
}

DicomListener::Settings DicomListener::settings() const
{
    return m_settings;
}

void DicomListener::setSettings(const Settings &settings)
{
    m_settings = settings;
}

void DicomListener::setDatabasePath(const QString &path)
{
    QMutexLocker lock(&m_databaseMutex);
    m_databasePath = path;
}

QString DicomListener::inboxDir() const
{
    if (!m_settings.inboxDir.trimmed().isEmpty())
        return m_settings.inboxDir;
    return defaultSettings().inboxDir;
}

bool DicomListener::isRunning() const
{
    return m_running.load();
}

bool DicomListener::isListening() const
{
    if (!m_running.load() || !m_thread)
        return false;
    if (!m_thread->isListening())
        return false;
    return !m_secureThread || m_secureThread->isListening();
}

bool DicomListener::start(QString *errorMessage)
{
    return start(m_settings, errorMessage);
}

bool DicomListener::start(const Settings &settings, QString *errorMessage)
{
    if (m_running.load()) {
        if (isListening())
            return true;
        stop();
    }
    if (settings.port <= 0 || settings.port > 65535) {
        if (errorMessage)
            *errorMessage = QStringLiteral("A valid listener port (1-65535) is required.");
        return false;
    }
    if (settings.aeTitle.trimmed().isEmpty()) {
        if (errorMessage)
            *errorMessage = QStringLiteral("A local AE title is required for the storage SCP.");
        return false;
    }

    const QString inbox = settings.inboxDir.trimmed().isEmpty()
                              ? defaultSettings().inboxDir
                              : settings.inboxDir;
    if (!QDir().mkpath(inbox)) {
        if (errorMessage)
            *errorMessage = QStringLiteral("Cannot create the inbox directory %1.").arg(inbox);
        return false;
    }

    m_settings = settings;
    m_stopRequested.store(false);
    Settings plain = settings;
    plain.security.tls = false; // only the second port is encrypted
    m_thread = createThread(plain, inbox);
    connect(m_thread, &QThread::finished, this, [this]() {
        if (m_thread && !m_thread->error().isEmpty())
            emit errorOccurred(m_thread->error());
        m_running.store(false);
        emit stopped();
        m_thread->deleteLater();
        m_thread = nullptr;
    });

    if (settings.tls) {
        Settings secure = settings;
        secure.port = settings.tlsPort;
        if (!settings.tlsAeTitle.trimmed().isEmpty())
            secure.aeTitle = settings.tlsAeTitle;
        secure.security.tls = true;
        m_secureThread = createThread(secure, inbox);
        connect(m_secureThread, &QThread::finished, this, [this]() {
            if (!m_secureThread)
                return;
            if (!m_secureThread->error().isEmpty())
                emit errorOccurred(m_secureThread->error());
            m_secureThread->deleteLater();
            m_secureThread = nullptr;
        });
    }

    m_running.store(true);
    emit started();
    m_thread->start();
    if (m_secureThread)
        m_secureThread->start();
    m_thread->waitUntilOpen();
    if (m_secureThread)
        m_secureThread->waitUntilOpen();
    if (!m_thread->isListening() || (m_secureThread && !m_secureThread->isListening())) {
        const QString why = !m_thread->error().isEmpty()
                                ? m_thread->error()
                                : (m_secureThread && !m_secureThread->error().isEmpty()
                                       ? m_secureThread->error()
                                       : QStringLiteral("The DICOM listener did not open its port."));
        stop();
        if (errorMessage)
            *errorMessage = why;
        return false;
    }
    return true;
}

DicomListener::ListenerThread *DicomListener::createThread(const Settings &settings, const QString &inbox)
{
    ListenerThread *thread = new ListenerThread(settings, inbox, &m_stopRequested, [this]() {
        QMutexLocker lock(&m_databaseMutex);
        return m_databasePath;
    });
    connect(thread, &ListenerThread::instanceReceived, this, [this](const QString &file) {
        TransferLog::instance().info(QStringLiteral("Received %1").arg(QFileInfo(file).fileName()),
                                     QStringLiteral("Receive"), QString(), QStringLiteral("Success"));
        emit instanceReceived(file);
    });
    connect(thread, &ListenerThread::studyReceived, this, &DicomListener::studyReceived);
    return thread;
}

void DicomListener::stop()
{
    if (!m_thread && !m_secureThread)
        return;
    m_stopRequested.store(true);
    // The accept loop polls the flag at least once per connection timeout
    // (1 s). terminate() is a last resort for a hung blocking DIMSE read.
    for (ListenerThread *thread : {m_thread, m_secureThread}) {
        if (thread && !thread->wait(8000)) {
            thread->terminate();
            thread->wait(2000);
        }
    }
    // The queued finished-handler also clears the flag and emits stopped();
    // clear it here as well so isRunning() is accurate right after stop().
    m_running.store(false);
}

#include "DicomListener.moc"
