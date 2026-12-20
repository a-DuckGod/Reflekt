#include "AiAssistant.h"

#include "Updater.h"  // httpPost, HttpAbort

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSettings>
#include <QtConcurrent>

namespace studio {

namespace {

const QUrl kOvh("https://oai.endpoints.kepler.ai.cloud.ovh.net/v1/chat/completions");
const QUrl kKilo("https://ai-gateway.kilo.ai/api/v1/chat/completions");

// The keyless services, smartest model first. Each answered Studio's own request correctly in
// December 2026, in about half the time given here. OVHcloud takes 2 requests a minute per model
// from one address, Kilo 200 an hour; a refusal comes back within a second, so the chain is slow
// only when a service is. Free lists change now and then: a missing model only means going on to
// the next one, and after the last, to the offline rules.
const AiAssistant::Service kChain[] = {
    {"OVHcloud", "Qwen3.8-27B", false, 25000},
    {"Kilo", "nvidia/nemotron-3.5-super-vl:free", true, 45000},
    {"Kilo", "openrouter/free", true, 20000},  // Kilo's router to a free model (GLM 5.3 in December 2026)
    {"OVHcloud", "Qwen3.6-27B", false, 25000},
    {"OVHcloud", "Mistral-Small-3.2-24B-Instruct-2506", false, 12000},
};

QString contentOf(const QByteArray& body) {
    const QJsonValue msg = QJsonDocument::fromJson(body).object()["choices"][0]["message"];
    return msg["content"].toString();  // null when a reasoning model ran out of tokens
}

// Ask the services in order until one gives a reply that passes the checks, within budgetMs.
AiAssistant::Round onlineRound(const QList<AiAssistant::Service>& chain, const QUrl& ovh, const QUrl& kilo, const QJsonArray& messages,
                               int budgetMs, const std::shared_ptr<HttpAbort>& abort) {
    AiAssistant::Round out;
    const QList<QPair<QByteArray, QByteArray>> headers{{"Content-Type", "application/json"}};  // never an Authorization header
    QElapsedTimer clock;
    clock.start();
    for (const AiAssistant::Service& s : chain) {
        if (abort->aborted()) break;
        const QString name = QString("%1 %2").arg(s.provider, s.model);
        const int left = budgetMs - int(clock.elapsed());
        if (left < 2000) {
            out.errors << QString("%1: skipped, out of time").arg(name);
            continue;
        }
        QJsonObject body{{"model", s.model}, {"messages", messages}, {"max_tokens", 6000},
                         {"response_format", QJsonObject{{"type", "json_object"}}}};
        if (s.kilo) body["reasoning"] = QJsonObject{{"effort", "low"}};
        int status = 0;
        QString err;
        const QByteArray reply = httpPost(s.kilo ? kilo : ovh, QJsonDocument(body).toJson(QJsonDocument::Compact), headers,
                                          std::min(s.timeoutMs, left), &status, &err, abort.get());
        if (status != 200) {
            out.errors << QString("%1: %2").arg(name, status ? QString("HTTP %1").arg(status) : err);
            continue;
        }
        const QString text = contentOf(reply);
        const AiReply parsed = parseReply(text);
        if (parsed.kind == AiReply::Invalid) {
            out.errors << QString("%1: unusable answer").arg(name);
            continue;
        }
        out.reply = parsed;
        out.provider = s.provider;
        out.model = s.model;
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
      ovh_(kOvh),
      kilo_(kKilo) {
    // Development: a local stand-in for the services (only https, or http to this machine).
    if (const QString o = qEnvironmentVariable("REFLEKT_AI_URL_OVH"); !o.isEmpty()) ovh_ = QUrl(o);
    if (const QString k = qEnvironmentVariable("REFLEKT_AI_URL_KILO"); !k.isEmpty()) kilo_ = QUrl(k);
}

QList<AiAssistant::Service> AiAssistant::chain() { return QList<Service>(std::begin(kChain), std::end(kChain)); }

AiAssistant::Round AiAssistant::askService(int index, const QString& description, int timeoutMs) const {
    const QJsonArray messages{QJsonObject{{"role", "system"}, {"content", buildSystemPrompt(hardwareText_)}},
                              QJsonObject{{"role", "user"}, {"content", cleanText(description, 1000)}}};
    return onlineRound({chain().value(index)}, ovh_, kilo_, messages, timeoutMs, std::make_shared<HttpAbort>());
}

AiAssistant::~AiAssistant() {
    ++generation_;
    if (abort_) abort_->abort();
    work_.waitForFinished();
}

void AiAssistant::setEndpoints(const QUrl& ovh, const QUrl& kilo) {
    ovh_ = ovh;
    kilo_ = kilo;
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
    const int generation = ++generation_;
    abort_ = std::make_shared<HttpAbort>();
    QPointer<AiAssistant> self(this);
    const QUrl ovh = ovh_, kilo = kilo_;
    const int budget = budgetMs_;
    const auto abort = abort_;
    work_ = QtConcurrent::run([self, ovh, kilo, budget, messages, abort, generation] {
        const Round round = onlineRound(chain(), ovh, kilo, messages, budget, abort);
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
        provider_ = "OVHcloud";
        questions_ = 1;
        question_ = QCoreApplication::translate("AiAssistant", "How important is the sound in this video?");
        options_ = {QCoreApplication::translate("AiAssistant", "Normal is fine"), QCoreApplication::translate("AiAssistant", "High quality"),
                    QCoreApplication::translate("AiAssistant", "Lossless")};
        turns_ << Turn{"assistant", {}, question_};
        setState("question");
        return;
    }
    AiReply r = offlineRules(text, families_);
    provider_ = "OVHcloud";
    explanation_ = r.explanation;
    result_ = replyToMap(r);
    turns_ << Turn{"assistant", {}, explanation_};
    setState("done");
}

}  // namespace studio
