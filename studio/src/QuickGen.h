// Quick mode: plain-language settings -> a complete, valid scene graph.
// The graph stays the source of truth; the "quick" block only records the intent.
#pragma once

#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>

namespace studio {

struct QuickSettings {
    QString platform = "youtube";  // youtube | twitch-archive | discord | vertical-shorts | gameplay-archive | master-intermediate | audio-master
    int quality = 80;              // 0..100
    int speedVsSize = 30;          // 0 = fastest encode .. 100 = smallest file
    QString hdr = "off";           // off | pq | hlg
    bool preferHardware = true;

    static QuickSettings fromJson(const QJsonObject& q);
    QJsonObject toJson(bool detached) const;
};

struct QuickResult {
    QJsonObject scene;       // nodes + links + quick block (caller keeps id/name/description)
    QStringList notes;       // human-readable choices made ("No usable NVENC: using libx265")
};

// availableEncoders: names that exist AND are usable on this machine.
QuickResult generateQuick(const QuickSettings& s, const QSet<QString>& availableEncoders);

// Platform ids with display names, in UI order.
QStringList quickPlatforms();
QString quickPlatformName(const QString& id);

}  // namespace studio
