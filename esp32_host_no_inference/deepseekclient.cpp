#include "deepseekclient.h"

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QUrl>

namespace {

constexpr int kRequestTimeoutMs = 30000;

QByteArray environmentValue(const char *name, const QByteArray &fallback = {})
{
    const QByteArray value = qgetenv(name).trimmed();
    return value.isEmpty() ? fallback : value;
}

}

DeepSeekClient::DeepSeekClient(QObject *parent)
    : QObject(parent),
      m_network(new QNetworkAccessManager(this))
{
    QSettings settings;
    m_apiKey = settings.value(QStringLiteral("ai/apiKey"),
                              environmentValue("DEEPSEEK_API_KEY")).toByteArray().trimmed();
    const QString defaultUrl = QString::fromUtf8(environmentValue(
        "DEEPSEEK_API_URL", "https://api.deepseek.com/chat/completions"));
    m_endpoint = QUrl(settings.value(QStringLiteral("ai/apiUrl"), defaultUrl).toString());
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this]() {
        if (!m_reply) {
            return;
        }
        m_timedOut = true;
        m_reply->abort();
    });
}

bool DeepSeekClient::configured() const
{
    return !m_apiKey.isEmpty() && m_endpoint.isValid()
        && m_endpoint.scheme() == QStringLiteral("https");
}

bool DeepSeekClient::busy() const
{
    return !m_reply.isNull();
}

QString DeepSeekClient::model() const
{
    return QString::fromUtf8(environmentValue("DEEPSEEK_MODEL", "deepseek-chat"));
}

QString DeepSeekClient::apiKey() const
{
    return QString::fromUtf8(m_apiKey);
}

QString DeepSeekClient::apiUrl() const
{
    return m_endpoint.toString();
}

bool DeepSeekClient::configure(const QString &apiKey, const QString &apiUrl, QString *error)
{
    if (busy()) {
        if (error) {
            *error = QStringLiteral("请求进行中，暂时不能修改配置。");
        }
        return false;
    }

    const QUrl endpoint(apiUrl.trimmed());
    if (!endpoint.isValid() || endpoint.scheme() != QStringLiteral("https")
        || endpoint.host().isEmpty()) {
        if (error) {
            *error = QStringLiteral("请求地址必须是有效的 HTTPS 地址。");
        }
        return false;
    }

    const QByteArray nextApiKey = apiKey.trimmed().toUtf8();
    if (nextApiKey.isEmpty()) {
        if (error) {
            *error = QStringLiteral("请输入 DeepSeek API Key。");
        }
        return false;
    }

    QSettings settings;
    settings.setValue(QStringLiteral("ai/apiKey"), nextApiKey);
    settings.setValue(QStringLiteral("ai/apiUrl"), endpoint.toString());
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        if (error) {
            *error = QStringLiteral("无法保存 DeepSeek 配置，请检查本机设置写入权限。");
        }
        return false;
    }

    m_apiKey = nextApiKey;
    m_endpoint = endpoint;
    return true;
}

void DeepSeekClient::sendChat(const QJsonArray &messages, const QJsonArray &tools)
{
    if (busy()) {
        emit failed(QStringLiteral("已有 DeepSeek 请求正在进行。"));
        return;
    }

    if (m_apiKey.isEmpty()) {
        emit failed(QStringLiteral("未配置 DeepSeek API Key。"));
        return;
    }

    if (!m_endpoint.isValid() || m_endpoint.scheme() != QStringLiteral("https")) {
        emit failed(QStringLiteral("DeepSeek 请求地址必须是有效的 HTTPS 地址。"));
        return;
    }

    QJsonObject body;
    body.insert(QStringLiteral("model"), model());
    body.insert(QStringLiteral("messages"), messages);
    body.insert(QStringLiteral("stream"), false);
    body.insert(QStringLiteral("temperature"), 0.2);
    if (!tools.isEmpty()) {
        body.insert(QStringLiteral("tools"), tools);
        body.insert(QStringLiteral("tool_choice"), QStringLiteral("auto"));
    }

    QNetworkRequest request(m_endpoint);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + m_apiKey);
    request.setRawHeader("Accept", "application/json");

    m_timedOut = false;
    m_reply = m_network->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_timeout.start(kRequestTimeoutMs);

    connect(m_reply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply *reply = m_reply.data();
        m_reply.clear();
        m_timeout.stop();
        if (!reply) {
            return;
        }

        const QByteArray payload = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError networkError = reply->error();
        const QString networkErrorText = reply->errorString();
        reply->deleteLater();

        if (m_timedOut) {
            finishWithError(QStringLiteral("DeepSeek 请求超时，请检查网络后重试。"));
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
        const QJsonObject object = document.isObject() ? document.object() : QJsonObject();
        if (networkError != QNetworkReply::NoError || status < 200 || status >= 300) {
            const QString apiMessage = object.value(QStringLiteral("error"))
                                           .toObject()
                                           .value(QStringLiteral("message"))
                                           .toString();
            const QString detail = !apiMessage.isEmpty() ? apiMessage : networkErrorText;
            finishWithError(QStringLiteral("DeepSeek 请求失败（HTTP %1）：%2")
                                .arg(status > 0 ? QString::number(status) : QStringLiteral("--"), detail));
            return;
        }
        if (parseError.error != QJsonParseError::NoError || object.isEmpty()) {
            finishWithError(QStringLiteral("DeepSeek 返回了无效的 JSON 数据。"));
            return;
        }

        emit completed(object);
    });
}

void DeepSeekClient::cancel()
{
    if (!m_reply) {
        return;
    }
    m_timeout.stop();
    QNetworkReply *reply = m_reply.data();
    m_reply.clear();
    disconnect(reply, nullptr, this, nullptr);
    reply->abort();
    reply->deleteLater();
}

void DeepSeekClient::finishWithError(const QString &message)
{
    emit failed(message);
}
