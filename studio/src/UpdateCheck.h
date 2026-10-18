// Update trust checks (no UI, unit-tested):
//   - the manifest must carry an ECDSA P-256 / SHA-256 signature from the key
//     built into Reflekt (REFLEKT_UPDATE_PUBKEY), so a taken-over update server
//     can't push its own installer;
//   - the installer must match the SHA-256 in that signed manifest;
//   - only HTTPS (plain HTTP only on this machine, for tests).
#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

namespace studio {

struct UpdateManifest {
    bool valid = false;
    QString error;
    QString version;   // "0.3.0"
    QString released;  // ISO date
    QString notes;     // plain text
    QUrl url;          // setup.exe
    QByteArray sha256; // 32 bytes
    qint64 size = 0;
};

// signature: base64 of the 64-byte IEEE P1363 (r||s) signature over the exact manifest bytes.
// publicKey: base64 of the raw 64-byte X||Y.
bool verifySignature(const QByteArray& message, const QByteArray& signatureBase64, const QByteArray& publicKeyBase64, QString* err);

UpdateManifest parseManifest(const QByteArray& json);

// -1, 0, 1 by dotted numeric parts ("0.10.0" > "0.9.3"; a missing part counts as 0).
int compareVersions(const QString& a, const QString& b);

bool allowedUrl(const QUrl& url);  // https, or http to localhost / 127.0.0.1

QByteArray sha256(const QByteArray& data);
QByteArray sha256File(const QString& path, QString* err);

}  // namespace studio
