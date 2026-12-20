// The scene assistant exposed to QML as `assistant`: turns a plain-language description
// ("smallest file that still looks great on YouTube") into Quick settings. It asks a free,
// keyless online model (OVHcloud's and Kilo's free models, smartest first) when the user allowed
// that, and falls back to the offline keyword rules in AiSpec otherwise or when all are busy.
#pragma once

#include "AiSpec.h"

#include <QFuture>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

namespace studio {

class HttpAbort;

class AiAssistant : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY changed)  // idle thinking question done error
    Q_PROPERTY(QString question READ question NOTIFY changed)
    Q_PROPERTY(QStringList options READ options NOTIFY changed)
    Q_PROPERTY(QString explanation READ explanation NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString provider READ provider NOTIFY changed)  // OVHcloud | Kilo | offline
    Q_PROPERTY(QVariantMap result READ result NOTIFY changed)  // see AiSpec replyToMap()
    Q_PROPERTY(int questionsAsked READ questionsAsked NOTIFY changed)
    Q_PROPERTY(QVariantList transcript READ transcript NOTIFY changed)  // [{role: user|assistant, text}]
    Q_PROPERTY(bool onlineEnabled READ onlineEnabled WRITE setOnlineEnabled NOTIFY settingsChanged)
    Q_PROPERTY(bool consentAsked READ consentAsked WRITE setConsentAsked NOTIFY settingsChanged)
    Q_PROPERTY(bool offlineForced READ offlineForced CONSTANT)  // self-test, --measure, REFLEKT_AI_OFFLINE=1

public:
    // gpus: Studio's system info "gpus"; usableEncoders: encoder names that run on this PC.
    AiAssistant(const QVariantList& gpus, const QSet<QString>& usableEncoders, bool offlineForced, QObject* parent = nullptr);
    ~AiAssistant() override;

    // One link of the online chain: who runs it, the model, and how long it may take.
    struct Service {
        const char* provider;  // shown as "via <provider>"
        const char* model;
        bool kilo;             // Kilo's gateway, else OVHcloud's
        int timeoutMs;
    };
    static QList<Service> chain();

    // Tests point these at a local server (https, or http to this machine only).
    void setEndpoints(const QUrl& ovh, const QUrl& kilo);
    // How long the whole chain may take before the offline rules answer.
    void setTimeBudgetMs(int ms) { budgetMs_ = ms; }

    QString state() const { return state_; }
    QString question() const { return question_; }
    QStringList options() const { return options_; }
    QString explanation() const { return explanation_; }
    QString error() const { return error_; }
    QString provider() const { return provider_; }
    QVariantMap result() const { return result_; }
    int questionsAsked() const { return questions_; }
    QVariantList transcript() const;
    bool onlineEnabled() const;
    void setOnlineEnabled(bool on);
    bool consentAsked() const;
    void setConsentAsked(bool asked);
    bool offlineForced() const { return offlineForced_; }

    Q_INVOKABLE void ask(const QString& description);  // starts a new conversation
    Q_INVOKABLE void answer(const QString& text);       // replies to the current question
    Q_INVOKABLE void cancel();                          // stops waiting; back to idle
    Q_INVOKABLE void reset();
    // Screenshots: a canned "question" or "done" state, no network.
    Q_INVOKABLE void showDemo(const QString& kind);

    // One online round: the reply text of the first provider that gave a usable answer.
    struct Round {
        AiReply reply;
        QString provider;  // empty when no provider answered
        QString model;
        QString raw;       // the model's text, kept for the next turn of the conversation
        QStringList errors;
    };
    // Live checks: one service alone, with this description, synchronously.
    Round askService(int index, const QString& description, int timeoutMs) const;

signals:
    void changed();
    void settingsChanged();
    void resultReady(const QVariantMap& result);

private:
    struct Turn {
        QString role;  // user | assistant
        QString text;  // user words, or the model's raw JSON
        QString shown; // what the transcript shows (the question, for the assistant)
    };
    void run();
    void finish(const Round& round, int generation);
    void applyOffline(const QString& note);
    void setState(const QString& s);
    QString allUserText() const;

    QString hardwareText_;
    QStringList families_;
    bool offlineForced_;
    QUrl ovh_, kilo_;
    int budgetMs_ = 90000;

    QString state_ = "idle", question_, explanation_, error_, provider_;
    QStringList options_;
    QVariantMap result_;
    int questions_ = 0;
    QList<Turn> turns_;

    int generation_ = 0;  // bumped by cancel/reset: a late answer of an older request is dropped
    std::shared_ptr<HttpAbort> abort_;
    QFuture<void> work_;
};

}  // namespace studio
