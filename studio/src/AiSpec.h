// The scene assistant's pure parts (no network, unit-tested): the instructions sent to the
// online model, strict checking of what comes back (it is untrusted text), and the offline
// keyword rules used when no online AI is available.
#pragma once

#include "QuickGen.h"

#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

namespace studio {

struct AiReply {
    enum Kind { Invalid, Ask, Apply } kind = Invalid;
    QString question;     // Ask
    QStringList options;  // Ask: 0..4 short answers
    QuickSettings settings;                // Apply
    QString name, description, explanation;  // Apply
};

// The first complete {...} in the text that parses as a JSON object (models wrap their
// answer in code fences or prose now and then). {} if there is none.
QJsonObject extractJsonObject(const QString& text);

// The model's answer, checked against the reply contract: enums whitelisted, numbers
// clamped (numeric strings accepted), missing fields defaulted, strings cleaned and capped.
AiReply parseReply(const QString& modelText);

// Keyword rules (English and Turkish) over everything the user wrote. Always an Apply.
// usableHwFamilies: "nvenc", "amf", "qsv" (see hardwareFamilies()).
AiReply offlineRules(const QString& allUserText, const QStringList& usableHwFamilies);

// GPU encoder families with a usable HEVC or H.264 encoder, in Quick's order of preference.
QStringList hardwareFamilies(const QSet<QString>& usableEncoders);

// One paragraph for the model: GPU names and vendors (studio system info "gpus") and the
// hardware encoders that work. Nothing else about the PC (no paths, no user names).
QString describeHardware(const QVariantList& gpus, const QSet<QString>& usableEncoders);

QString buildSystemPrompt(const QString& hardwareText);

// {settings: {platform, quality, speedVsSize, hdr, preferHardware, audio}, name, description, explanation}
QVariantMap replyToMap(const AiReply& r);

// Control and bidi-override characters removed, whitespace collapsed, at most maxLen characters.
QString cleanText(const QString& s, int maxLen);

}  // namespace studio
