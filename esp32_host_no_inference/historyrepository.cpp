#include "historyrepository.h"

#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

namespace {

QJsonObject parseJsonObject(const QString &text)
{
    const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8());
    return document.isObject() ? document.object() : QJsonObject();
}

}

HistoryRepository::HistoryRepository()
    : m_connectionName(QStringLiteral("ai-history-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)))
{
}

HistoryRepository::~HistoryRepository()
{
    if (m_database.isValid()) {
        m_database.close();
        m_database = QSqlDatabase();
    }
    QSqlDatabase::removeDatabase(m_connectionName);
}

bool HistoryRepository::open(const QString &databasePath, QString *error)
{
    if (m_database.isOpen()) {
        return true;
    }
    m_databasePath = databasePath;
    m_database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    m_database.setDatabaseName(databasePath);
    if (!m_database.open()) {
        setError(error, m_database.lastError().text());
        return false;
    }
    return createSchema(error);
}

bool HistoryRepository::isOpen() const
{
    return m_database.isOpen();
}

QString HistoryRepository::databasePath() const
{
    return m_databasePath;
}

bool HistoryRepository::recordSortingResult(const QDateTime &recordedAt, const QString &category,
                                             int confidence, QString *error)
{
    if (!isOpen()) {
        setError(error, QStringLiteral("历史数据库未打开。"));
        return false;
    }

    const int jt = category == QStringLiteral("极兔") ? 1 : 0;
    const int yd = category == QStringLiteral("韵达") ? 1 : 0;
    const int zt = category == QStringLiteral("中通") ? 1 : 0;
    const QDateTime local = recordedAt.toLocalTime();

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT INTO daily_sorting_stats "
        "(date, total_count, jt_count, yd_count, zt_count, confidence_sum, confidence_count, first_recorded_at, last_recorded_at) "
        "VALUES (?, 1, ?, ?, ?, ?, 1, ?, ?) "
        "ON CONFLICT(date) DO UPDATE SET "
        "total_count = total_count + 1, jt_count = jt_count + excluded.jt_count, "
        "yd_count = yd_count + excluded.yd_count, zt_count = zt_count + excluded.zt_count, "
        "confidence_sum = confidence_sum + excluded.confidence_sum, "
        "confidence_count = confidence_count + 1, last_recorded_at = excluded.last_recorded_at"));
    query.addBindValue(local.date().toString(Qt::ISODate));
    query.addBindValue(jt);
    query.addBindValue(yd);
    query.addBindValue(zt);
    query.addBindValue(qBound(0, confidence, 100));
    query.addBindValue(local.toString(Qt::ISODateWithMs));
    query.addBindValue(local.toString(Qt::ISODateWithMs));
    if (!query.exec()) {
        setError(error, query.lastError().text());
        return false;
    }
    return true;
}

bool HistoryRepository::saveConversationTurn(const QString &sessionId, const QDateTime &askedAt,
                                              const QString &question, const QString &answer,
                                              const QString &model, const QString &status,
                                              const QString &errorMessage, const QJsonObject &snapshot,
                                              QString *error)
{
    if (!isOpen()) {
        setError(error, QStringLiteral("历史数据库未打开。"));
        return false;
    }

    const QDateTime local = askedAt.toLocalTime();
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "INSERT INTO conversation_turns "
        "(session_id, created_at_utc, created_at_local, local_date, question, answer, model, status, error_message, snapshot_json) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(sessionId);
    query.addBindValue(askedAt.toUTC().toString(Qt::ISODateWithMs));
    query.addBindValue(local.toString(Qt::ISODateWithMs));
    query.addBindValue(local.date().toString(Qt::ISODate));
    query.addBindValue(question);
    query.addBindValue(answer.isNull() ? QStringLiteral("") : answer);
    query.addBindValue(model);
    query.addBindValue(status);
    query.addBindValue(errorMessage.isNull() ? QStringLiteral("") : errorMessage);
    query.addBindValue(QString::fromUtf8(QJsonDocument(snapshot).toJson(QJsonDocument::Compact)));
    if (!query.exec()) {
        setError(error, query.lastError().text());
        return false;
    }
    return true;
}

QVariantList HistoryRepository::conversationSessions(int limit) const
{
    QVariantList sessions;
    if (!isOpen()) {
        return sessions;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "SELECT session_id, MIN(created_at_local), MAX(created_at_local), COUNT(*) "
        "FROM conversation_turns GROUP BY session_id ORDER BY MAX(created_at_local) DESC LIMIT ?"));
    query.addBindValue(qBound(1, limit, 500));
    if (!query.exec()) {
        return sessions;
    }

    while (query.next()) {
        const QString sessionId = query.value(0).toString();
        QSqlQuery titleQuery(m_database);
        titleQuery.prepare(QStringLiteral(
            "SELECT question FROM conversation_turns WHERE session_id = ? ORDER BY id ASC LIMIT 1"));
        titleQuery.addBindValue(sessionId);
        titleQuery.exec();
        const QString title = titleQuery.next() ? titleQuery.value(0).toString() : QStringLiteral("未命名会话");
        const QDateTime updated = QDateTime::fromString(query.value(2).toString(), Qt::ISODateWithMs);
        sessions.append(QVariantMap{
            {QStringLiteral("sessionId"), sessionId},
            {QStringLiteral("title"), title},
            {QStringLiteral("createdAt"), query.value(1).toString()},
            {QStringLiteral("updatedAt"), query.value(2).toString()},
            {QStringLiteral("displayTime"), updated.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("date"), updated.date().toString(Qt::ISODate)},
            {QStringLiteral("turnCount"), query.value(3).toInt()},
        });
    }
    return sessions;
}

QVariantList HistoryRepository::conversationForSession(const QString &sessionId, int limit) const
{
    QVariantList turns;
    if (!isOpen() || sessionId.isEmpty()) {
        return turns;
    }

    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "SELECT id, created_at_local, question, answer, model, status, error_message, snapshot_json FROM ("
        "SELECT id, created_at_local, question, answer, model, status, error_message, snapshot_json "
        "FROM conversation_turns WHERE session_id = ? ORDER BY id DESC LIMIT ?) ORDER BY id ASC"));
    query.addBindValue(sessionId);
    query.addBindValue(qBound(1, limit, 500));
    if (!query.exec()) {
        return turns;
    }
    while (query.next()) {
        const QDateTime created = QDateTime::fromString(query.value(1).toString(), Qt::ISODateWithMs);
        turns.append(QVariantMap{
            {QStringLiteral("id"), query.value(0).toLongLong()},
            {QStringLiteral("timestamp"), created.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("question"), query.value(2).toString()},
            {QStringLiteral("answer"), query.value(3).toString()},
            {QStringLiteral("model"), query.value(4).toString()},
            {QStringLiteral("status"), query.value(5).toString()},
            {QStringLiteral("error"), query.value(6).toString()},
            {QStringLiteral("snapshot"), parseJsonObject(query.value(7).toString()).toVariantMap()},
        });
    }
    return turns;
}

QJsonArray HistoryRepository::availableHistoryDates(int limit) const
{
    QJsonArray dates;
    if (!isOpen()) {
        return dates;
    }
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "SELECT date FROM daily_sorting_stats UNION SELECT local_date FROM conversation_turns "
        "ORDER BY date DESC LIMIT ?"));
    query.addBindValue(qBound(1, limit, 366));
    if (query.exec()) {
        while (query.next()) {
            dates.append(query.value(0).toString());
        }
    }
    return dates;
}

QJsonArray HistoryRepository::sortingSummary(const QDate &startDate, const QDate &endDate) const
{
    QJsonArray rows;
    if (!isOpen() || !startDate.isValid() || !endDate.isValid()) {
        return rows;
    }
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "SELECT date, total_count, jt_count, yd_count, zt_count, confidence_sum, confidence_count, "
        "first_recorded_at, last_recorded_at FROM daily_sorting_stats "
        "WHERE date BETWEEN ? AND ? ORDER BY date ASC"));
    query.addBindValue(startDate.toString(Qt::ISODate));
    query.addBindValue(endDate.toString(Qt::ISODate));
    if (!query.exec()) {
        return rows;
    }
    while (query.next()) {
        const int confidenceCount = query.value(6).toInt();
        const double average = confidenceCount > 0
            ? double(query.value(5).toLongLong()) / double(confidenceCount)
            : 0.0;
        rows.append(QJsonObject{
            {QStringLiteral("date"), query.value(0).toString()},
            {QStringLiteral("total"), query.value(1).toInt()},
            {QStringLiteral("jt_count"), query.value(2).toInt()},
            {QStringLiteral("yd_count"), query.value(3).toInt()},
            {QStringLiteral("zt_count"), query.value(4).toInt()},
            {QStringLiteral("average_confidence"), qRound(average)},
            {QStringLiteral("first_recorded_at"), query.value(7).toString()},
            {QStringLiteral("last_recorded_at"), query.value(8).toString()},
        });
    }
    return rows;
}

QJsonArray HistoryRepository::conversationHistory(const QDate &startDate, const QDate &endDate,
                                                   int limit) const
{
    QJsonArray rows;
    if (!isOpen() || !startDate.isValid() || !endDate.isValid()) {
        return rows;
    }
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "SELECT created_at_local, question, answer, status, snapshot_json "
        "FROM conversation_turns WHERE local_date BETWEEN ? AND ? "
        "ORDER BY created_at_local DESC LIMIT ?"));
    query.addBindValue(startDate.toString(Qt::ISODate));
    query.addBindValue(endDate.toString(Qt::ISODate));
    query.addBindValue(qBound(1, limit, 100));
    if (!query.exec()) {
        return rows;
    }
    while (query.next()) {
        rows.append(QJsonObject{
            {QStringLiteral("timestamp"), query.value(0).toString()},
            {QStringLiteral("question"), query.value(1).toString()},
            {QStringLiteral("answer"), query.value(2).toString()},
            {QStringLiteral("status"), query.value(3).toString()},
            {QStringLiteral("snapshot"), parseJsonObject(query.value(4).toString())},
        });
    }
    return rows;
}

bool HistoryRepository::clearConversationHistory(QString *error)
{
    if (!isOpen()) {
        setError(error, QStringLiteral("历史数据库未打开。"));
        return false;
    }
    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral("DELETE FROM conversation_turns"))) {
        setError(error, query.lastError().text());
        return false;
    }
    return true;
}

bool HistoryRepository::createSchema(QString *error)
{
    QSqlQuery query(m_database);
    const QStringList statements = {
        QStringLiteral("PRAGMA journal_mode=WAL"),
        QStringLiteral("PRAGMA foreign_keys=ON"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS conversation_turns ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT, session_id TEXT NOT NULL, "
            "created_at_utc TEXT NOT NULL, created_at_local TEXT NOT NULL, local_date TEXT NOT NULL, "
            "question TEXT NOT NULL, answer TEXT NOT NULL, model TEXT NOT NULL, status TEXT NOT NULL, "
            "error_message TEXT NOT NULL DEFAULT '', snapshot_json TEXT NOT NULL DEFAULT '{}')"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_conversation_session ON conversation_turns(session_id, id)"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_conversation_date ON conversation_turns(local_date, created_at_local)"),
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS daily_sorting_stats ("
            "date TEXT PRIMARY KEY, total_count INTEGER NOT NULL DEFAULT 0, "
            "jt_count INTEGER NOT NULL DEFAULT 0, yd_count INTEGER NOT NULL DEFAULT 0, "
            "zt_count INTEGER NOT NULL DEFAULT 0, confidence_sum INTEGER NOT NULL DEFAULT 0, "
            "confidence_count INTEGER NOT NULL DEFAULT 0, first_recorded_at TEXT NOT NULL, "
            "last_recorded_at TEXT NOT NULL)"),
    };
    for (const QString &statement : statements) {
        if (!query.exec(statement)) {
            setError(error, query.lastError().text());
            return false;
        }
    }
    return true;
}

void HistoryRepository::setError(QString *target, const QString &message)
{
    if (target) {
        *target = message;
    }
}
