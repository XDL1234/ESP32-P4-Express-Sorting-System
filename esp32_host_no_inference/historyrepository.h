#pragma once

#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QString>
#include <QVariantList>

class HistoryRepository
{
public:
    HistoryRepository();
    ~HistoryRepository();

    bool open(const QString &databasePath, QString *error = nullptr);
    bool isOpen() const;
    QString databasePath() const;

    bool recordSortingResult(const QDateTime &recordedAt, const QString &category,
                             int confidence, QString *error = nullptr);
    bool saveConversationTurn(const QString &sessionId, const QDateTime &askedAt,
                              const QString &question, const QString &answer,
                              const QString &model, const QString &status,
                              const QString &errorMessage, const QJsonObject &snapshot,
                              QString *error = nullptr);

    QVariantList conversationSessions(int limit = 100) const;
    QVariantList conversationForSession(const QString &sessionId, int limit = 200) const;
    QJsonArray availableHistoryDates(int limit = 100) const;
    QJsonArray sortingSummary(const QDate &startDate, const QDate &endDate) const;
    QJsonArray conversationHistory(const QDate &startDate, const QDate &endDate,
                                   int limit) const;
    bool clearConversationHistory(QString *error = nullptr);

private:
    bool createSchema(QString *error);
    static void setError(QString *target, const QString &message);

    QString m_connectionName;
    QString m_databasePath;
    QSqlDatabase m_database;
};
