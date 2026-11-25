#pragma once

#include <QObject>
#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QWebSocket>
#include <functional>

class QNetworkReply;

class TwitchIntegration final : public QObject {
    Q_OBJECT
public:
    explicit TwitchIntegration(QObject* parent = nullptr);
    QString overlayUrl() const;
    QString status() const { return status_; }
    void connectAccount(const QString& clientId, int resetCost, int rewindCost);
    void disconnectAccount();
    void completeAction(const QString& redemptionId, const QString& action, bool success);

signals:
    void statusChanged(const QString& status);
    void connectedChanged(bool connected);
    void redemptionReceived(const QString& action, const QString& viewer, const QString& reward, const QString& redemptionId);

private:
    void setStatus(const QString& status);
    void startAuthorization();
    void acceptOAuthConnections();
    void handleOAuthSocket(QTcpSocket* socket);
    void finishAuthorization(const QString& token, const QString& state);
    void validateToken();
    void loadOrCreateRewards();
    void ensureReward(const QString& title, int cost, const QString& action);
    void rewardReady(const QString& action, const QString& rewardId);
    void openEventSub(const QUrl& url = QUrl());
    void handleEventSubMessage(QWebSocket* socket, const QString& message);
    void subscribeToRedemptions(const QString& sessionId);
    void subscribeToReward(const QString& sessionId, const QString& rewardId);
    void apiRequest(const QByteArray& method, const QUrl& url, const QJsonObject& body,
                    std::function<void(QNetworkReply*)> completion);
    void handleRedemption(const QString& messageId, const QJsonObject& event);
    void startOverlayServer();
    void acceptOverlayConnections();
    void handleOverlaySocket(QTcpSocket* socket);
    void broadcastOverlayAlert(const QString& action, const QString& viewer, const QString& reward);
    static QByteArray httpResponse(int status, const QByteArray& contentType, const QByteArray& body,
                                   bool keepAlive = false);

    QNetworkAccessManager network_;
    QTcpServer oauthServer_;
    QTcpServer overlayServer_;
    QHash<QTcpSocket*, QByteArray> oauthBuffers_;
    QHash<QTcpSocket*, QByteArray> overlayBuffers_;
    QList<QPointer<QTcpSocket>> overlayClients_;
    QWebSocket* socket_ = nullptr;
    QWebSocket* reconnectSocket_ = nullptr;
    QTimer reconnectTimer_;
    QTimer overlayHeartbeat_;
    QString clientId_;
    QString accessToken_;
    QString broadcasterId_;
    QString broadcasterName_;
    QString resetRewardId_;
    QString rewindRewardId_;
    QString oauthState_;
    QHash<QString, QString> existingRewards_;
    QHash<QString, QString> redemptionRewardIds_;
    QString status_ = "Not connected";
    QString overlayHost_ = "127.0.0.1";
    quint16 overlayPort_ = 0;
    int resetCost_ = 1000;
    int rewindCost_ = 1000;
    bool disconnecting_ = false;
    bool authorized_ = false;
    QSet<QString> seenMessageIds_;
    QList<QString> seenMessageOrder_;
    QSet<QString> subscribedRewardIds_;
};
