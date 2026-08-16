#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QVariantList>

class DeepSeekClient;
class HistoryRepository;

class AiConversationService : public QObject
{
    Q_OBJECT

public:
    explicit AiConversationService(HistoryRepository *repository, QObject *parent = nullptr);

    bool loading() const;
    bool configured() const;
    QString errorText() const;
    QString statusText() const;
    QString currentSessionId() const;
    QString model() const;
    QString apiKey() const;
    QString apiUrl() const;
    QVariantList sessions() const;
    QVariantList currentConversation() const;

    bool configure(const QString &apiKey, const QString &apiUrl);
    void ask(const QString &question, const QJsonObject &currentSnapshot);
    void cancel();
    void startNewConversation();
    void resumeSession(const QString &sessionId);
    void clearHistory();

signals:
    void stateChanged();
    void historyChanged();
    void currentConversationChanged();

private:
    friend class AiConversationServiceTests;

    void sendNextRequest();
    void handleResponse(const QJsonObject &response);
    void handleFailure(const QString &message);
    void complete(const QString &answer);
    void refreshHistory();
    QJsonObject executeTool(const QString &name, const QJsonObject &arguments) const;
    QJsonArray toolDefinitions() const;
    QJsonArray initialMessages(const QString &question) const;
    bool parseDateRange(const QJsonObject &arguments, QDate *startDate, QDate *endDate,
                        QString *error) const;
    void setState(bool loading, const QString &status, const QString &error = {});

    HistoryRepository *m_repository = nullptr;
    DeepSeekClient *m_client = nullptr;
    bool m_loading = false;
    QString m_errorText;
    QString m_statusText = QStringLiteral("等待提问");
    QString m_currentSessionId;
    QString m_pendingQuestion;
    QDateTime m_pendingAskedAt;
    QJsonObject m_pendingSnapshot;
    QJsonArray m_messages;
    QVariantList m_sessions;
    QVariantList m_currentConversation;
    int m_toolRounds = 0;
};
