#include "aiconversationservice.h"

#include "deepseekclient.h"
#include "historyrepository.h"

#include <QJsonDocument>
#include <QUuid>

namespace {

constexpr int kMaxToolRounds = 3;
constexpr int kConversationContextTurns = 12;

QJsonObject functionTool(const QString &name, const QString &description,
                         const QJsonObject &properties, const QJsonArray &required = {})
{
    QJsonObject parameters{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), properties},
        {QStringLiteral("additionalProperties"), false},
    };
    if (!required.isEmpty()) {
        parameters.insert(QStringLiteral("required"), required);
    }
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("function")},
        {QStringLiteral("function"), QJsonObject{
             {QStringLiteral("name"), name},
             {QStringLiteral("description"), description},
             {QStringLiteral("parameters"), parameters},
         }},
    };
}

QJsonObject stringProperty(const QString &description)
{
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"), description},
    };
}

}

AiConversationService::AiConversationService(HistoryRepository *repository, QObject *parent)
    : QObject(parent),
      m_repository(repository),
      m_client(new DeepSeekClient(this)),
      m_currentSessionId(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    connect(m_client, &DeepSeekClient::completed, this, &AiConversationService::handleResponse);
    connect(m_client, &DeepSeekClient::failed, this, &AiConversationService::handleFailure);
    refreshHistory();
}

bool AiConversationService::loading() const { return m_loading; }
bool AiConversationService::configured() const { return m_client->configured(); }
QString AiConversationService::errorText() const { return m_errorText; }
QString AiConversationService::statusText() const { return m_statusText; }
QString AiConversationService::currentSessionId() const { return m_currentSessionId; }
QString AiConversationService::model() const { return m_client->model(); }
QString AiConversationService::apiKey() const { return m_client->apiKey(); }
QString AiConversationService::apiUrl() const { return m_client->apiUrl(); }
QVariantList AiConversationService::sessions() const { return m_sessions; }
QVariantList AiConversationService::currentConversation() const { return m_currentConversation; }

bool AiConversationService::configure(const QString &apiKey, const QString &apiUrl)
{
    QString error;
    if (!m_client->configure(apiKey, apiUrl, &error)) {
        setState(false, QStringLiteral("配置失败"), error);
        return false;
    }
    setState(false, QStringLiteral("配置完成"));
    return true;
}

void AiConversationService::ask(const QString &question, const QJsonObject &currentSnapshot)
{
    const QString trimmedQuestion = question.trimmed();
    if (m_loading || trimmedQuestion.isEmpty()) {
        return;
    }
    if (!m_repository || !m_repository->isOpen()) {
        setState(false, QStringLiteral("历史库不可用"), QStringLiteral("无法打开本地历史数据库。"));
        return;
    }
    if (!configured()) {
        setState(false, QStringLiteral("等待配置"), QStringLiteral("请先配置 DeepSeek API Key。"));
        return;
    }

    m_pendingQuestion = trimmedQuestion;
    m_pendingAskedAt = QDateTime::currentDateTime();
    m_pendingSnapshot = currentSnapshot;
    m_toolRounds = 0;
    m_messages = initialMessages(trimmedQuestion);
    setState(true, QStringLiteral("正在连接 DeepSeek"));
    sendNextRequest();
}

void AiConversationService::cancel()
{
    if (!m_loading) {
        return;
    }
    m_client->cancel();
    const QString message = QStringLiteral("请求已取消。" );
    m_repository->saveConversationTurn(m_currentSessionId, m_pendingAskedAt, m_pendingQuestion,
                                       QString(), model(), QStringLiteral("cancelled"), message,
                                       m_pendingSnapshot);
    setState(false, QStringLiteral("已取消"), message);
    refreshHistory();
}

void AiConversationService::startNewConversation()
{
    if (m_loading) {
        return;
    }
    m_currentSessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_currentConversation.clear();
    m_errorText.clear();
    m_statusText = QStringLiteral("新会话");
    emit stateChanged();
    emit currentConversationChanged();
}

void AiConversationService::resumeSession(const QString &sessionId)
{
    if (m_loading || sessionId.trimmed().isEmpty()) {
        return;
    }
    m_currentSessionId = sessionId;
    m_currentConversation = m_repository->conversationForSession(sessionId);
    m_errorText.clear();
    m_statusText = QStringLiteral("历史会话");
    emit stateChanged();
    emit currentConversationChanged();
}

void AiConversationService::clearHistory()
{
    if (m_loading || !m_repository) {
        return;
    }
    QString error;
    if (!m_repository->clearConversationHistory(&error)) {
        setState(false, QStringLiteral("清理失败"), error);
        return;
    }
    m_sessions.clear();
    startNewConversation();
    emit historyChanged();
}

void AiConversationService::sendNextRequest()
{
    m_client->sendChat(m_messages, toolDefinitions());
}

void AiConversationService::handleResponse(const QJsonObject &response)
{
    const QJsonArray choices = response.value(QStringLiteral("choices")).toArray();
    if (choices.isEmpty()) {
        handleFailure(QStringLiteral("DeepSeek 响应缺少 choices。"));
        return;
    }
    const QJsonObject message = choices.first().toObject().value(QStringLiteral("message")).toObject();
    if (message.isEmpty()) {
        handleFailure(QStringLiteral("DeepSeek 响应缺少 message。"));
        return;
    }

    const QJsonArray toolCalls = message.value(QStringLiteral("tool_calls")).toArray();
    if (toolCalls.isEmpty()) {
        const QString answer = message.value(QStringLiteral("content")).toString().trimmed();
        if (answer.isEmpty()) {
            handleFailure(QStringLiteral("DeepSeek 未返回回答内容。"));
            return;
        }
        complete(answer);
        return;
    }
    if (++m_toolRounds > kMaxToolRounds) {
        handleFailure(QStringLiteral("DeepSeek 工具调用轮次超过限制。"));
        return;
    }

    m_messages.append(message);
    for (const QJsonValue &value : toolCalls) {
        const QJsonObject call = value.toObject();
        const QString callId = call.value(QStringLiteral("id")).toString();
        const QJsonObject function = call.value(QStringLiteral("function")).toObject();
        const QString name = function.value(QStringLiteral("name")).toString();
        const QByteArray argumentBytes = function.value(QStringLiteral("arguments")).toString().toUtf8();
        QJsonParseError parseError;
        const QJsonDocument argumentDocument = QJsonDocument::fromJson(argumentBytes, &parseError);
        QJsonObject result;
        if (callId.isEmpty() || parseError.error != QJsonParseError::NoError || !argumentDocument.isObject()) {
            result = QJsonObject{
                {QStringLiteral("ok"), false},
                {QStringLiteral("error"), QStringLiteral("工具调用参数不是有效的 JSON 对象。")},
            };
        } else {
            result = executeTool(name, argumentDocument.object());
        }
        m_messages.append(QJsonObject{
            {QStringLiteral("role"), QStringLiteral("tool")},
            {QStringLiteral("tool_call_id"), callId},
            {QStringLiteral("content"), QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact))},
        });
    }
    setState(true, QStringLiteral("正在分析查询结果"));
    sendNextRequest();
}

void AiConversationService::handleFailure(const QString &message)
{
    if (!m_loading) {
        setState(false, QStringLiteral("请求失败"), message);
        return;
    }
    m_repository->saveConversationTurn(m_currentSessionId, m_pendingAskedAt, m_pendingQuestion,
                                       QString(), model(), QStringLiteral("error"), message,
                                       m_pendingSnapshot);
    setState(false, QStringLiteral("请求失败"), message);
    refreshHistory();
}

void AiConversationService::complete(const QString &answer)
{
    QString saveError;
    if (!m_repository->saveConversationTurn(m_currentSessionId, m_pendingAskedAt, m_pendingQuestion,
                                            answer, model(), QStringLiteral("success"), QString(),
                                            m_pendingSnapshot, &saveError)) {
        setState(false, QStringLiteral("回答完成"), QStringLiteral("回答已生成，但历史保存失败：%1").arg(saveError));
    } else {
        setState(false, QStringLiteral("回答完成"));
    }
    refreshHistory();
}

void AiConversationService::refreshHistory()
{
    if (!m_repository || !m_repository->isOpen()) {
        return;
    }
    m_sessions = m_repository->conversationSessions();
    m_currentConversation = m_repository->conversationForSession(m_currentSessionId);
    emit historyChanged();
    emit currentConversationChanged();
}

QJsonObject AiConversationService::executeTool(const QString &name, const QJsonObject &arguments) const
{
    if (name == QStringLiteral("get_current_sorting_data")) {
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("data"), m_pendingSnapshot},
        };
    }
    if (name == QStringLiteral("list_history_dates")) {
        const int limit = qBound(1, arguments.value(QStringLiteral("limit")).toInt(30), 100);
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("dates"), m_repository->availableHistoryDates(limit)},
        };
    }

    QDate startDate;
    QDate endDate;
    QString dateError;
    if (!parseDateRange(arguments, &startDate, &endDate, &dateError)) {
        return QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), dateError}};
    }
    if (name == QStringLiteral("get_sorting_summary")) {
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("start_date"), startDate.toString(Qt::ISODate)},
            {QStringLiteral("end_date"), endDate.toString(Qt::ISODate)},
            {QStringLiteral("records"), m_repository->sortingSummary(startDate, endDate)},
        };
    }
    if (name == QStringLiteral("get_conversation_history")) {
        const int limit = qBound(1, arguments.value(QStringLiteral("limit")).toInt(20), 50);
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("start_date"), startDate.toString(Qt::ISODate)},
            {QStringLiteral("end_date"), endDate.toString(Qt::ISODate)},
            {QStringLiteral("records"), m_repository->conversationHistory(startDate, endDate, limit)},
        };
    }
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("error"), QStringLiteral("不允许调用工具：%1").arg(name)},
    };
}

QJsonArray AiConversationService::toolDefinitions() const
{
    const QJsonObject dateProperties{
        {QStringLiteral("start_date"), stringProperty(QStringLiteral("开始日期，格式 YYYY-MM-DD"))},
        {QStringLiteral("end_date"), stringProperty(QStringLiteral("结束日期，格式 YYYY-MM-DD"))},
    };
    return QJsonArray{
        functionTool(QStringLiteral("get_current_sorting_data"),
                     QStringLiteral("读取上位机当前连接状态、分拣计数、置信度和运行指标。"), {}),
        functionTool(QStringLiteral("list_history_dates"),
                     QStringLiteral("列出本地存在分拣数据或会话记录的日期。"),
                     QJsonObject{{QStringLiteral("limit"), QJsonObject{
                         {QStringLiteral("type"), QStringLiteral("integer")},
                         {QStringLiteral("minimum"), 1}, {QStringLiteral("maximum"), 100},
                     }}}),
        functionTool(QStringLiteral("get_sorting_summary"),
                     QStringLiteral("查询指定日期范围内按天汇总的真实分拣数据。"), dateProperties,
                     QJsonArray{QStringLiteral("start_date"), QStringLiteral("end_date")}),
        functionTool(QStringLiteral("get_conversation_history"),
                     QStringLiteral("查询指定日期范围内以前的用户问题、模型回答和提问时数据快照。"),
                     QJsonObject{
                         {QStringLiteral("start_date"), dateProperties.value(QStringLiteral("start_date"))},
                         {QStringLiteral("end_date"), dateProperties.value(QStringLiteral("end_date"))},
                         {QStringLiteral("limit"), QJsonObject{
                              {QStringLiteral("type"), QStringLiteral("integer")},
                              {QStringLiteral("minimum"), 1}, {QStringLiteral("maximum"), 50},
                          }},
                     },
                     QJsonArray{QStringLiteral("start_date"), QStringLiteral("end_date")}),
    };
}

QJsonArray AiConversationService::initialMessages(const QString &question) const
{
    const QString now = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss t"));
    QJsonArray messages{
        QJsonObject{
            {QStringLiteral("role"), QStringLiteral("system")},
            {QStringLiteral("content"), QStringLiteral(
                 "你是ESP32视觉分拣上位机的数据分析助手。当前本地时间是%1。"
                 "涉及当前状态、历史日期、历史会话或数据比较时，必须调用提供的工具获取事实；"
                 "不要凭空推测不存在的数据。日期参数必须使用YYYY-MM-DD。"
                 "工具返回空记录时要明确说明数据不足。回答使用简体中文，结论优先，区分识别置信度与正确率。")
                 .arg(now)},
        },
    };

    const QVariantList previous = m_repository->conversationForSession(m_currentSessionId, kConversationContextTurns);
    for (const QVariant &value : previous) {
        const QVariantMap turn = value.toMap();
        if (turn.value(QStringLiteral("status")).toString() != QStringLiteral("success")) {
            continue;
        }
        messages.append(QJsonObject{
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("content"), turn.value(QStringLiteral("question")).toString()},
        });
        messages.append(QJsonObject{
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("content"), turn.value(QStringLiteral("answer")).toString()},
        });
    }
    messages.append(QJsonObject{
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("content"), question},
    });
    return messages;
}

bool AiConversationService::parseDateRange(const QJsonObject &arguments, QDate *startDate,
                                           QDate *endDate, QString *error) const
{
    const QDate start = QDate::fromString(arguments.value(QStringLiteral("start_date")).toString(), Qt::ISODate);
    const QDate end = QDate::fromString(arguments.value(QStringLiteral("end_date")).toString(), Qt::ISODate);
    if (!start.isValid() || !end.isValid()) {
        if (error) {
            *error = QStringLiteral("日期必须使用有效的 YYYY-MM-DD 格式。" );
        }
        return false;
    }
    if (end < start) {
        if (error) {
            *error = QStringLiteral("结束日期不能早于开始日期。" );
        }
        return false;
    }
    if (start.daysTo(end) > 366) {
        if (error) {
            *error = QStringLiteral("单次查询日期范围不能超过366天。" );
        }
        return false;
    }
    *startDate = start;
    *endDate = end;
    return true;
}

void AiConversationService::setState(bool loading, const QString &status, const QString &error)
{
    m_loading = loading;
    m_statusText = status;
    m_errorText = error;
    emit stateChanged();
}
