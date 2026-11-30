#include "AiAssistant.h"

#include "Updater.h"  // httpPost, HttpAbort

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSettings>
#include <QtConcurrent>

namespace studio {

namespace {

const QUrl kPollinations("https://text.pollinations.ai/openai");
const QUrl kKilo("https://ai-gateway.kilo.ai/api/v1/chat/completions");
// The fastest of Kilo's free models in testing (about 7 s); its free list changes now and
// then, and a missing model only means falling through to the offline rules.
const char* kKiloModel = "nvidia/nemotron-3.5-lightning:free";

QString contentOf(const QByteArray& body) {
    const QJsonValue msg = QJsonDocument::fromJson(body).object()["choices"][0]["message"];
    return msg["content"].toString();  // null when a reasoning model ran out of tokens
}

// Ask the providers in order until one gives a reply that passes the checks.
AiAssistant::Round onlineRound(const QUrl& primary, const QUrl& fallback, bool tryPrimary, const QJsonArray& messages,
                               const std::shared_ptr<HttpAbort>& abort) {
    AiAssistant::Round out;
    const QList<QPair<QByteArray, QByteArray>> headers{{"Content-Type", "application/json"}};  // never an Authorization header
    struct Provider { QString name; QUrl url; QJsonObject body; int timeoutMs; };
    QList<Provider> providers;
    if (tryPrimary)
        providers << Provider{"Pollinations", primary,
                              {{"model", "openai"}, {"messages", messages}, {"response_format", QJsonObject{{"type", "json_object"}}}}, 25000};
    providers << Provider{"Kilo", fallback,
                          {{"model", kKiloModel}, {"messages", messages}, {"max_tokens", 6000},
                           {"reasoning", QJsonObject{{"effort", "low"}}}, {"response_format", QJsonObject{{"type", "json_object"}}}}, 50000};
    for (const Provider& p : providers) {
        if (abort->aborted()) break;
        if (p.name == "Pollinations") out.usedPrimary = true;
        int status = 0;
        QString err;
        const QByteArray body = httpPost(p.url, QJsonDocument(p.body).toJson(QJsonDocument::Compact), headers, p.timeoutMs, &status, &err, abort.get());
        if (status != 200) {
            out.errors << QString("%1: %2").arg(p.name, status ? QString("HTTP %1").arg(status) : err);
            continue;
        }
        const QString text = contentOf(body);
        const AiReply reply = parseReply(text);
        if (reply.kind == AiReply::Invalid) {
            out.errors << QString("%1: unusable answer").arg(p.name);
            continue;
        }
        out.reply = reply;
        out.provider = p.name;
        out.raw = text;
        break;
    }
    return out;
}

}  // namespace

AiAssistant::AiAssistant(const QVariantList& gpus, const QSet<QString>& usable, bool offlineForced, QObject* parent)
    : QObject(parent),
      hardwareText_(describeHardware(gpus, usable)),
      families_(hardwareFamilies(usable)),
      offlineForced_(offlineForced || qEnvironmentVariable("REFLEKT_AI_OFFLINE") == "1"),
      primary_(kPollinations),
      fallback_(kKilo) {
    // Development: a local stand-in for the services (only https, or http to this machine).
    if (const QString p = qEnvironmentVariable("REFLEKT_AI_URL_PRIMARY"); !p.isEmpty()) primary_ = QUrl(p);
    if (const QString f = qEnvironmentVariable("REFLEKT_AI_URL_FALLBACK"); !f.isEmpty()) fallback_ = QUrl(f);
}

AiAssistant::~AiAssistant() {
    ++generation_;
    if (abort_) abort_->abort();
    work_.waitForFinished();
}

void AiAssistant::setEndpoints(const QUrl& primary, const QUrl& fallback) {
    primary_ = primary;
    fallback_ = fallback;
}

QVariantList AiAssistant::transcript() const {
    QVariantList out;
    for (const Turn& t : turns_)
        if (!t.shown.isEmpty()) out << QVariantMap{{"role", t.role}, {"text", t.shown}};
    return out;
}

bool AiAssistant::onlineEnabled() const { return QSettings().value("ai/online", false).toBool(); }
void AiAssistant::setOnlineEnabled(bool on) {
    if (on == onlineEnabled()) return;
    QSettings().setValue("ai/online", on);
    emit settingsChanged();
}
bool AiAssistant::consentAsked() const { return QSettings().value("ai/consentAsked", false).toBool(); }
void AiAssistant::setConsentAsked(bool asked) {
    if (asked == consentAsked()) return;
    QSettings().setValue("ai/consentAsked", asked);
    emit settingsChanged();
}

void AiAssistant::setState(const QString& s) {
    state_ = s;
    emit changed();
}

QString AiAssistant::allUserText() const {
    QStringList parts;
    for (const Turn& t : turns_)
        if (t.role == "user") parts << t.text;
    return parts.join('\n');
}

void AiAssistant::ask(const QString& description) {
    const QString text = cleanText(description, 1000);
    if (text.isEmpty()) return;
    reset();
    turns_ << Turn{"user", text, text};
    run();
}

void AiAssistant::answer(const QString& text) {
    const QString t = cleanText(text, 500);
    if (t.isEmpty() || state_ != "question") return;
    turns_ << Turn{"user", t, t};
    run();
}

void AiAssistant::cancel() {
    if (state_ != "thinking") return;
    ++generation_;
    if (abort_) abort_->abort();
    turns_.clear();
    questions_ = 0;
    setState("idle");
}

void AiAssistant::reset() {
    ++generation_;
    if (abort_) abort_->abort();
    turns_.clear();
    question_.clear();
    options_.clear();
    explanation_.clear();
    error_.clear();
    provider_.clear();
    result_.clear();
    questions_ = 0;
    setState("idle");
}

void AiAssistant::run() {
    question_.clear();
    options_.clear();
    error_.clear();
    if (offlineForced_ || !onlineEnabled()) {
        applyOffline({});
        return;
    }
    setState("thinking");

    QJsonArray messages{QJsonObject{{"role", "system"}, {"content", buildSystemPrompt(hardwareText_)}}};
    for (const Turn& t : turns_) messages << QJsonObject{{"role", t.role}, {"content", t.text}};
    // Pollinations' free tier takes one request per 45 s from this address: go straight to
    // Kilo instead of waiting for a refusal.
    const bool tryPrimary = !lastPrimary_.isValid() || lastPrimary_.msecsTo(QDateTime::currentDateTimeUtc()) >= primarySpacingMs_;
    if (tryPrimary) lastPrimary_ = QDateTime::currentDateTimeUtc();

    const int generation = ++generation_;
    abort_ = std::make_shared<HttpAbort>();
    QPointer<AiAssistant> self(this);
    const QUrl primary = primary_, fallback = fallback_;
    const auto abort = abort_;
    work_ = QtConcurrent::run([self, primary, fallback, tryPrimary, messages, abort, generation] {
        const Round round = onlineRound(primary, fallback, tryPrimary, messages, abort);
        QMetaObject::invokeMethod(qApp, [self, round, generation] {
            if (self) self->finish(round, generation);
        });
    });
}

void AiAssistant::finish(const Round& round, int generation) {
    if (generation != generation_) return;  // cancelled, or a newer request is running
    if (round.provider.isEmpty()) {
        for (const QString& e : round.errors) qInfo("assistant: %s", qPrintable(e));
        applyOffline(QCoreApplication::translate("AiAssistant", "The online AI couldn't be reached, so Reflekt used its built-in rules."));
        return;
    }
    provider_ = round.provider;
    if (round.reply.kind == AiReply::Ask && questions_ < 2) {
        ++questions_;
        question_ = round.reply.question;
        options_ = round.reply.options;
        turns_ << Turn{"assistant", round.raw, question_};
        setState("question");
        return;
    }
    if (round.reply.kind == AiReply::Ask) {  // a third question: settle it with the rules
        applyOffline({});
        return;
    }
    AiReply r = round.reply;
    if (r.explanation.isEmpty()) r.explanation = offlineRules(allUserText(), families_).explanation;
    if (r.description.isEmpty()) r.description = QCoreApplication::translate("AiSpec", "Made by the scene assistant from: %1").arg(cleanText(allUserText(), 120));
    explanation_ = r.explanation;
    result_ = replyToMap(r);
    turns_ << Turn{"assistant", round.raw, explanation_};
    setState("done");
    emit resultReady(result_);
}

void AiAssistant::applyOffline(const QString& note) {
    AiReply r = offlineRules(allUserText(), families_);
    if (!note.isEmpty()) r.explanation = note + ' ' + r.explanation;
    provider_ = "offline";
    explanation_ = r.explanation;
    result_ = replyToMap(r);
    turns_ << Turn{"assistant", {}, explanation_};
    setState("done");
    emit resultReady(result_);
}

void AiAssistant::showDemo(const QString& kind) {
    reset();
    const QString text = QCoreApplication::translate("AiAssistant", "Smallest file that still looks great on YouTube");
    turns_ << Turn{"user", text, text};
    if (kind == "question") {
        provider_ = "Pollinations";
        questions_ = 1;
        question_ = QCoreApplication::translate("AiAssistant", "How important is the sound in this video?");
        options_ = {QCoreApplication::translate("AiAssistant", "Normal is fine"), QCoreApplication::translate("AiAssistant", "High quality"),
                    QCoreApplication::translate("AiAssistant", "Lossless")};
        turns_ << Turn{"assistant", {}, question_};
        setState("question");
        return;
    }
    AiReply r = offlineRules(text, families_);
    provider_ = "Pollinations";
    explanation_ = r.explanation;
    result_ = replyToMap(r);
    turns_ << Turn{"assistant", {}, explanation_};
    setState("done");
}

}  // namespace studio
