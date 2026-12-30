#pragma once

#include "core/DicomNetworkClient.h"
#include <QSettings>

#include <dcmtk/config/osconfig.h>
#include <dcmtk/dcmnet/assoc.h>
#include <dcmtk/dcmnet/scu.h>
#include <dcmtk/dcmtls/tlslayer.h>

#include <QFile>
#include <QRegularExpression>
#include <QString>

#include <memory>

// DICOM over TLS for every connection Radiova makes or accepts.
namespace DicomTls
{
// Builds the TLS layer for one connection, or returns nullptr and says why.
inline std::unique_ptr<DcmTLSTransportLayer> layer(T_ASC_NetworkRole role, const DicomNode &node, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = QStringLiteral("TLS: %1").arg(why);
        return std::unique_ptr<DcmTLSTransportLayer>();
    };
    auto tls = std::make_unique<DcmTLSTransportLayer>(role, nullptr, OFTrue);
    // Never stop to ask for a key passphrase on a console nobody is watching.
    tls->setPrivateKeyPasswd("");

    const QStringList suites = node.tlsCiphers.split(QRegularExpression(QStringLiteral("[\\s,:]+")), Qt::SkipEmptyParts);
    if (tls->setTLSProfile(suites.isEmpty() ? TSP_Profile_BCP_195_RFC_8996 : TSP_Profile_None).bad())
        return fail(QStringLiteral("could not set up the cipher suites."));
    int added = 0;
    for (const QString &suite : suites)
        added += tls->addCipherSuite(suite.toLatin1().constData()).good();
    if (!suites.isEmpty() && added == 0)
        return fail(QStringLiteral("none of the chosen cipher suites is available."));
    if (tls->activateCipherSuites().bad())
        return fail(QStringLiteral("could not activate the cipher suites."));
    if (!node.tlsDhFile.isEmpty() && !tls->setTempDHParameters(QFile::encodeName(node.tlsDhFile).constData()))
        return fail(QStringLiteral("could not read the DH parameter file %1.").arg(node.tlsDhFile));

    if (!node.tlsCertificate.isEmpty()) {
        const QByteArray file = QFile::encodeName(node.tlsCertificate);
        if (tls->setPrivateKeyFile(file.constData(), DCF_Filetype_PEM).bad()
            || tls->setCertificateFile(file.constData(), DCF_Filetype_PEM, tls->getTLSProfile()).bad()
            || !tls->checkPrivateKeyMatchesCertificate())
            return fail(QStringLiteral("%1 must be a PEM file holding a certificate and its unencrypted private key.")
                            .arg(node.tlsCertificate));
    } else if (role == NET_ACCEPTOR) {
        return fail(QStringLiteral("the listener needs a certificate (Preferences > Listener > TLS Settings)."));
    }

    if (node.tlsVerify > 0) {
        if (node.tlsTrusted.isEmpty()
            || tls->addTrustedCertificateFile(QFile::encodeName(node.tlsTrusted).constData(), DCF_Filetype_PEM).bad())
            return fail(QStringLiteral("checking the other side's certificate needs a readable file of trusted certificates."));
        tls->setCertificateVerification(node.tlsVerify > 1 ? DCV_requireCertificate : DCV_checkCertificate);
    } else {
        tls->setCertificateVerification(DCV_ignoreCertificate);
    }
    return tls;
}

// scu.initNetwork(), then switches the connection to TLS if the node asks for
// it. Declare `holder` before the SCU so that it outlives it.
inline OFCondition initNetwork(DcmSCU &scu, const DicomNode &node, std::unique_ptr<DcmTLSTransportLayer> &holder)
{
    // Time-outs from Preferences > Listener. A DIMSE time-out of 0 means the
    // caller waits as long as a large retrieve takes; leave that alone.
    const QSettings settings;
    scu.setConnectionTimeout(qBound(1, settings.value(QStringLiteral("listener/connectTimeout"), 15).toInt(), 600));
    if (scu.getDIMSETimeout() > 0)
        scu.setDIMSETimeout(qBound(5, settings.value(QStringLiteral("listener/timeout"), 60).toInt(), 3600));
    OFCondition cond = scu.initNetwork();
    if (cond.bad() || !node.tls)
        return cond;
    QString error;
    holder = layer(NET_REQUESTOR, node, &error);
    if (!holder)
        return OFCondition(OFM_dcmtls, 1000, OF_error, error.toUtf8().constData());
    return scu.useSecureConnection(holder.get());
}
}
