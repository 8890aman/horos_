#include "SelfSignedCertificate.h"

#include <QFile>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <memory>

bool writeSelfSignedCertificate(const QString &path, const QStringList &hostNames, const QStringList &ipAddresses,
                                QString *errorMessage)
{
    const auto fail = [errorMessage](const QString &text) {
        if (errorMessage)
            *errorMessage = text;
        return false;
    };
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(EVP_RSA_gen(2048), &EVP_PKEY_free);
    const std::unique_ptr<X509, decltype(&X509_free)> certificate(X509_new(), &X509_free);
    const std::unique_ptr<BIO, decltype(&BIO_free)> pem(BIO_new(BIO_s_mem()), &BIO_free);
    if (!key || !certificate || !pem)
        return fail(QStringLiteral("The web server certificate could not be made."));

    X509 *x = certificate.get();
    X509_set_version(x, 2);
    unsigned char serial[16];
    if (RAND_bytes(serial, sizeof serial) != 1)
        return fail(QStringLiteral("The web server certificate could not be made."));
    serial[0] &= 0x7f;
    const std::unique_ptr<BIGNUM, decltype(&BN_free)> number(BN_bin2bn(serial, sizeof serial, nullptr), &BN_free);
    BN_to_ASN1_INTEGER(number.get(), X509_get_serialNumber(x));
    X509_gmtime_adj(X509_getm_notBefore(x), -3600);
    X509_gmtime_adj(X509_getm_notAfter(x), 800L * 24 * 3600);
    X509_set_pubkey(x, key.get());
    X509_NAME *name = X509_get_subject_name(x);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("Radiova"), -1, -1, 0);
    X509_set_issuer_name(x, name);

    QStringList alternatives;
    for (const QString &host : hostNames) {
        if (!host.isEmpty() && !host.contains(QLatin1Char(',')))
            alternatives << QStringLiteral("DNS:") + host;
    }
    for (const QString &address : ipAddresses)
        alternatives << QStringLiteral("IP:") + address;
    const QByteArray names = alternatives.join(QLatin1Char(',')).toLatin1();
    X509V3_CTX context;
    X509V3_set_ctx_nodb(&context);
    X509V3_set_ctx(&context, x, x, nullptr, nullptr, 0);
    const std::pair<int, const char *> extensions[] = {{NID_subject_alt_name, names.constData()},
                                                       {NID_basic_constraints, "critical,CA:FALSE"},
                                                       {NID_ext_key_usage, "serverAuth"}};
    for (const auto &[id, value] : extensions) {
        X509_EXTENSION *extension = X509V3_EXT_conf_nid(nullptr, &context, id, value);
        if (!extension)
            return fail(QStringLiteral("The web server certificate could not be made."));
        X509_add_ext(x, extension, -1);
        X509_EXTENSION_free(extension);
    }
    if (!X509_sign(x, key.get(), EVP_sha256()) || !PEM_write_bio_X509(pem.get(), x)
        || !PEM_write_bio_PrivateKey_traditional(pem.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr))
        return fail(QStringLiteral("The web server certificate could not be made."));

    char *data = nullptr;
    const long size = BIO_get_mem_data(pem.get(), &data);
    QFile::remove(path);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || file.write(data, size) != size)
        return fail(QStringLiteral("The web server certificate could not be saved."));
    return true;
}
