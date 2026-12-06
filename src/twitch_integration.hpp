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

#include "viewer_effects.hpp"

class QNetworkReply;

class TwitchIntegration final : public QObject {
    Q_OBJECT
public:
    explicit TwitchIntegration(QObject* parent = nullptr);
    QString overlayUrl() const;
    QString status() const { return status_; }
    /* Costs and enable switches come from settings, one entry per effect in the
     * catalogue. Passing the catalogue in rather than reading QSettings here
     * keeps this class testable and keeps the settings UI the single owner of
     * what a streamer configured. */
    void connectAccount(const QString& clientId, const QHash<QString, int>& costs,
                        const QSet<QString>& enabled,
                        const QSet<QString>& bitsActions,
                        const QHash<QString, QString>& titles);
    void disconnectAccount();
    /* Shutdown: stop delivering alerts and take the rewards out of service.
     *
     * Called when Retro Roulette is closing. Dropping the connection alone was
     * not enough -- the OBS browser source keeps its EventSource open and the
     * widget it loaded keeps painting, so the last alert sat on stream after the
     * app was gone. This tells every connected overlay to clear itself and then
     * closes the server, so a scene that is still live shows nothing rather than
     * a stale banner.
     *
     * Rewards are disabled on Twitch too (not deleted): a viewer who redeems one
     * while the app is closed would otherwise pay Points for an action nothing
     * can perform. They are re-enabled on the next connect, so this costs the
     * streamer nothing.
     */
    void shutDownAtExit();
    /* Finish a viewer redemption: FULFILLED when the effect ran, CANCELED
     * (which refunds the points) when it could not be applied. Safe to call
     * with an empty redemption id or while disconnected; it then does nothing. */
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
    /* Ensure the effect at `index` exists and is configured, then move to the
     * next one. The chain is index-driven because the catalogue is data: adding
     * an effect must not mean editing four places in this file. */
    void ensureRewardAt(int index);
    void rewardReady(const QString& action, const QString& rewardId);
    bool wantsChannelPoints(const QString& action) const;
    /* Twitch's own explanation for a failed Helix call, falling back to Qt's. */
    QString helixError(QNetworkReply* reply) const;
    int costFor(const QString& action) const;
    /* The streamer's reward name for an action, or the catalogue name. */
    QString titleFor(const QString& action) const;
    /* Remember which reward an action owns, so a rename updates it in place. */
    void rememberRewardId(const QString& action, const QString& rewardId);
    void openEventSub(const QUrl& url = QUrl());
    void handleEventSubMessage(QWebSocket* socket, const QString& message);
    void reportSubscriptionState();
    void subscribeToRedemptions(const QString& sessionId);
    void subscribeToReward(const QString& sessionId, const QString& rewardId);
    void subscribeToCheers(const QString& sessionId);
    void handleCheer(const QString& messageId, const QJsonObject& event);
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
    QHash<QString, QString> rewardIdByAction_;
    QString oauthState_;
    QHash<QString, QString> existingRewards_;
    QHash<QString, QString> redemptionRewardIds_;
    QString status_ = "Not connected";
    QString overlayHost_ = "127.0.0.1";
    quint16 overlayPort_ = 0;
    /* Reward ids already assigned to an effect during this setup pass. */
    QSet<QString> claimedRewardIds_;
    QHash<QString, int> costs_;
    /* Streamer-chosen reward names, keyed by action. Missing means use the
     * catalogue title. */
    QHash<QString, QString> titles_;
    QSet<QString> enabled_;
    QSet<QString> bitsActions_;
    bool cheersSubscribed_ = false;
    /* Whether the token carries bits:read. Set by validateToken, because the
     * cheer subscription needs it and fails with 403 without it. */
    bool hasBitsRead_ = false;
    bool disconnecting_ = false;
    bool authorized_ = false;
    QSet<QString> seenMessageIds_;
    QList<QString> seenMessageOrder_;
    QSet<QString> subscribedRewardIds_;
};
