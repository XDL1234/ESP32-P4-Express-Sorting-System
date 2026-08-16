#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

class DeepSeekClient : public QObject
{
    Q_OBJECT

public:
    explicit DeepSeekClient(QObject *parent = nullptr);

    bool configured() const;
    bool busy() const;
    QString model() const;
    QString apiKey() const;
    QString apiUrl() const;

    bool configure(const QString &apiKey, const QString &apiUrl, QString *error = nullptr);
    void sendChat(const QJsonArray &messages, const QJsonArray &tools);
    void cancel();

signals:
    void completed(const QJsonObject &response);
    void failed(const QString &message);

private:
    void finishWithError(const QString &message);

    QNetworkAccessManager *m_network = nullptr;
    QPointer<QNetworkReply> m_reply;
    QTimer m_timeout;
    QByteArray m_apiKey;
    QUrl m_endpoint;
    bool m_timedOut = false;
};
