#include "UpdateCheck.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <windows.h>
#include <bcrypt.h>

#include <memory>
#include <vector>

namespace studio {

namespace {

struct AlgCloser { void operator()(void* h) const { if (h) BCryptCloseAlgorithmProvider(h, 0); } };
struct KeyCloser { void operator()(void* h) const { if (h) BCryptDestroyKey(h); } };
struct HashCloser { void operator()(void* h) const { if (h) BCryptDestroyHash(h); } };

class Sha256 {
public:
    Sha256() {
        BCRYPT_ALG_HANDLE a = nullptr;
        if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) alg_.reset(a);
        BCRYPT_HASH_HANDLE h = nullptr;
        if (alg_ && BCryptCreateHash(alg_.get(), &h, nullptr, 0, nullptr, 0, 0) == 0) hash_.reset(h);
    }
    bool ok() const { return hash_ != nullptr; }
    bool add(const char* p, qint64 n) { return BCryptHashData(hash_.get(), (PUCHAR)p, (ULONG)n, 0) == 0; }
    QByteArray result() {
        QByteArray out(32, '\0');
        if (BCryptFinishHash(hash_.get(), (PUCHAR)out.data(), 32, 0) != 0) return {};
        return out;
    }

private:
    std::unique_ptr<void, AlgCloser> alg_;
    std::unique_ptr<void, HashCloser> hash_;
};

}  // namespace

QByteArray sha256(const QByteArray& data) {
    Sha256 h;
    if (!h.ok() || !h.add(data.constData(), data.size())) return {};
    return h.result();
}

QByteArray sha256File(const QString& path, QString* err) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = QObject::tr("Cannot read %1").arg(path);
        return {};
    }
    Sha256 h;
    if (!h.ok()) {
        if (err) *err = QObject::tr("SHA-256 is unavailable.");
        return {};
    }
    QByteArray buf(1 << 20, '\0');
    while (true) {
        qint64 n = f.read(buf.data(), buf.size());
        if (n < 0) {
            if (err) *err = QObject::tr("Cannot read %1").arg(path);
            return {};
        }
        if (n == 0) break;
        if (!h.add(buf.constData(), n)) {
            if (err) *err = QObject::tr("SHA-256 is unavailable.");
            return {};
        }
    }
    const QByteArray digest = h.result();
    if (digest.isEmpty() && err) *err = QObject::tr("SHA-256 is unavailable.");
    return digest;
}

bool verifySignature(const QByteArray& message, const QByteArray& signatureBase64, const QByteArray& publicKeyBase64, QString* err) {
    auto fail = [&](const QString& m) {
        if (err) *err = m;
        return false;
    };
    QByteArray sig = QByteArray::fromBase64(signatureBase64.trimmed());
    QByteArray pub = QByteArray::fromBase64(publicKeyBase64.trimmed());
    if (pub.size() != 64) return fail(QObject::tr("This build has no valid update key."));
    if (sig.size() != 64) return fail(QObject::tr("The update signature is missing or malformed."));

    BCRYPT_ALG_HANDLE a = nullptr;
    if (BCryptOpenAlgorithmProvider(&a, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) != 0) return fail("ECDSA unavailable");
    std::unique_ptr<void, AlgCloser> alg(a);
    std::vector<unsigned char> blob(sizeof(BCRYPT_ECCKEY_BLOB) + 64);
    auto* hdr = reinterpret_cast<BCRYPT_ECCKEY_BLOB*>(blob.data());
    hdr->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    hdr->cbKey = 32;
    memcpy(blob.data() + sizeof(BCRYPT_ECCKEY_BLOB), pub.constData(), 64);
    BCRYPT_KEY_HANDLE k = nullptr;
    if (BCryptImportKeyPair(alg.get(), nullptr, BCRYPT_ECCPUBLIC_BLOB, &k, blob.data(), (ULONG)blob.size(), 0) != 0)
        return fail(QObject::tr("This build has no valid update key."));
    std::unique_ptr<void, KeyCloser> key(k);
    QByteArray digest = sha256(message);
    if (digest.isEmpty()) return fail(QObject::tr("SHA-256 is unavailable."));
    NTSTATUS st = BCryptVerifySignature(key.get(), nullptr, (PUCHAR)digest.data(), (ULONG)digest.size(), (PUCHAR)sig.data(), (ULONG)sig.size(), 0);
    if (st != 0) return fail(QObject::tr("The update is not signed by Reflekt's key; it was ignored."));
    return true;
}

UpdateManifest parseManifest(const QByteArray& json) {
    UpdateManifest m;
    QJsonParseError pe;
    QJsonObject o = QJsonDocument::fromJson(json, &pe).object();
    if (pe.error != QJsonParseError::NoError || o.isEmpty()) {
        m.error = QObject::tr("The update information is not readable.");
        return m;
    }
    m.version = o["version"].toString();
    m.released = o["released"].toString();
    m.notes = o["notes"].toString();
    m.url = QUrl(o["url"].toString());
    const QByteArray shaHex = o["sha256"].toString().trimmed().toLatin1();
    m.sha256 = shaHex.size() == 64 ? QByteArray::fromHex(shaHex) : QByteArray();
    m.size = o["size"].toInteger();
    // fromHex skips invalid characters and pads an odd number of digits.
    if (m.version.isEmpty() || !m.url.isValid() || m.sha256.size() != 32 || m.sha256.toHex() != shaHex.toLower()) {
        m.error = QObject::tr("The update information is incomplete.");
        return m;
    }
    if (!allowedUrl(m.url)) {
        m.error = QObject::tr("The update download must use HTTPS.");
        return m;
    }
    m.valid = true;
    return m;
}

int compareVersions(const QString& a, const QString& b) {
    const QStringList pa = a.split('.'), pb = b.split('.');
    for (int i = 0; i < std::max(pa.size(), pb.size()); ++i) {
        int x = i < pa.size() ? pa[i].toInt() : 0, y = i < pb.size() ? pb[i].toInt() : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

bool allowedUrl(const QUrl& url) {
    if (url.scheme() == "https") return !url.host().isEmpty();
    const QString host = url.host();
    return url.scheme() == "http" && (host == "127.0.0.1" || host == "localhost");
}

}  // namespace studio
