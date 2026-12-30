#pragma once

#include "core/DicomNetworkClient.h"
#include "net/DicomTls.h"

#include <dcmtk/dcmdata/dcuid.h>
#include <dcmtk/dcmnet/assoc.h>
#include <dcmtk/dcmnet/diutil.h>

#include <QHostAddress>
#include <QNetworkInterface>
#include <QStringList>

// Turns DICOM network failures into text that says what to change.
namespace DicomFailure
{
// DcmSCU keeps the reject reason private, so ask the server again with the
// lower-level API and read it from the refusal.
inline bool rejectReason(const DicomNode &node, T_ASC_RejectParameters &reject)
{
    T_ASC_Network *network = nullptr;
    T_ASC_Parameters *params = nullptr;
    T_ASC_Association *association = nullptr;
    if (ASC_initializeNetwork(NET_REQUESTOR, 0, 10, &network).bad())
        return false;
    const char *syntaxes[] = {UID_LittleEndianImplicitTransferSyntax};
    const QByteArray peer = QStringLiteral("%1:%2").arg(node.host.trimmed()).arg(node.port).toUtf8();
    bool rejected = false;
    std::unique_ptr<DcmTLSTransportLayer> tlsLayer;
    if (node.tls) {
        tlsLayer = DicomTls::layer(NET_REQUESTOR, node, nullptr);
        if (!tlsLayer || ASC_setTransportLayer(network, tlsLayer.get(), 0).bad()) {
            ASC_dropNetwork(&network);
            return false;
        }
    }
    if (ASC_createAssociationParameters(&params, ASC_DEFAULTMAXPDU, 10).good()) {
        if (node.tls)
            ASC_setTransportLayerType(params, OFTrue);
        ASC_setAPTitles(params, node.callingAeTitle.trimmed().toUtf8().constData(),
                        node.calledAeTitle.trimmed().toUtf8().constData(), nullptr);
        ASC_setPresentationAddresses(params, "localhost", peer.constData());
        ASC_addPresentationContext(params, 1, UID_VerificationSOPClass, syntaxes, 1);
        const OFCondition cond = ASC_requestAssociation(network, params, &association);
        if (cond == DUL_ASSOCIATIONREJECTED) {
            ASC_getRejectParameters(params, &reject);
            rejected = true;
        } else if (cond.good()) {
            ASC_releaseAssociation(association);
        }
        if (association)
            ASC_destroyAssociation(&association); // also frees params
        else
            ASC_destroyAssociationParameters(&params);
    }
    ASC_dropNetwork(&network);
    return rejected;
}

inline QString association(const DicomNode &node, const OFCondition &cond)
{
    if (cond != DUL_ASSOCIATIONREJECTED)
        return QStringLiteral("Could not connect to %1 port %2: %3")
            .arg(node.host.trimmed()).arg(node.port).arg(QString::fromLatin1(cond.text()));
    T_ASC_RejectParameters reject{};
    if (rejectReason(node, reject)) {
        if (reject.reason == ASC_REASON_SU_CALLINGAETITLENOTRECOGNIZED)
            return QStringLiteral("The server refused the connection because it does not know this computer's AE title \"%1\". "
                                  "Add \"%1\" (same capitals) to the server's DICOM nodes.")
                .arg(node.callingAeTitle.trimmed());
        if (reject.reason == ASC_REASON_SU_CALLEDAETITLENOTRECOGNIZED)
            return QStringLiteral("The server does not answer to the AE title \"%1\". "
                                  "Correct the node's AE title (capitals matter). If it is right, "
                                  "check that the server allows \"%2\" from this computer.")
                .arg(node.calledAeTitle.trimmed(), node.callingAeTitle.trimmed());
    }
    return QStringLiteral("The server at %1 port %2 refused the association. "
                          "Check that it allows the AE title \"%3\" and accepts this request.")
        .arg(node.host.trimmed()).arg(node.port).arg(node.callingAeTitle.trimmed());
}

inline QString localAddresses()
{
    QStringList addresses;
    for (const QHostAddress &address : QNetworkInterface::allAddresses()) {
        if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback() && !address.isLinkLocal())
            addresses << address.toString();
    }
    return addresses.isEmpty() ? QStringLiteral("this computer's IP") : addresses.join(QStringLiteral(" or "));
}

inline QString move(unsigned int status, const QString &destinationAe, int localPort)
{
    const QString target = QStringLiteral("AE title \"%1\", address %2, port %3")
                               .arg(destinationAe, localAddresses()).arg(localPort);
    if (status == 0xa801)
        return QStringLiteral("The server does not know where to send the images. On the server, add a DICOM node with %1.")
            .arg(target);
    if (status == 0xa701 || status == 0xa702 || (status & 0xf000) == 0xb000)
        return QStringLiteral("The server could not send the images back to this computer. Check that its node has %1, "
                              "and that the firewall here allows Radiova.")
            .arg(target);
    return QStringLiteral("C-MOVE ended with DIMSE status 0x%1").arg(status, 4, 16, QLatin1Char('0'));
}
}
