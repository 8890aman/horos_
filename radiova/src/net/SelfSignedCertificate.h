#pragma once

#include <QString>
#include <QStringList>

// Writes a new RSA key and a certificate for these host names and IP
// addresses to one PEM file that only the current user can read.
bool writeSelfSignedCertificate(const QString &path, const QStringList &hostNames, const QStringList &ipAddresses,
                                QString *errorMessage);
