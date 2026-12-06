#include "twitch_integration.hpp"

#include <QDesktopServices>
#include <QEventLoop>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QUrlQuery>
#include <QUuid>
#include <QWebSocketProtocol>

namespace {
constexpr quint16 OAuthPort = 43870;
constexpr quint16 OverlayPort = 43871;
QString oauthRedirectUri() { return QStringLiteral("http://localhost:%1/twitch-auth/").arg(OAuthPort); }

const QByteArray overlayHtml = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<style>
html,body{margin:0;width:100%;height:100%;background:transparent;overflow:hidden;font-family:Arial,sans-serif;color:#fff}
/* Centre banner: the big, unmissable one. */
#alert{position:absolute;left:50%;top:12%;transform:translate(-50%,-20px) scale(.96);opacity:0;transition:opacity .25s,transform .25s;background:rgba(13,20,31,.94);border:2px solid #c5f36b;box-shadow:0 8px 40px #0008;padding:20px 34px;min-width:340px;text-align:center}
#alert.show{opacity:1;transform:translate(-50%,0) scale(1)}
#action{font-weight:800;font-size:25px;color:#c5f36b;letter-spacing:1px}
#detail{font-size:18px;margin-top:8px;text-shadow:0 2px 4px #000}
/* Bottom-right toasts: a short, persistent record of who bought what. The
   container is anchored bottom-right and grows upward, so the newest entry is
   always the one closest to the corner. */
#toasts{position:absolute;right:18px;bottom:18px;display:flex;flex-direction:column;align-items:flex-end;gap:8px;max-width:360px}
.toast{background:rgba(13,20,31,.92);border-left:4px solid #c5f36b;box-shadow:0 6px 24px #000a;padding:10px 14px;min-width:200px;transform:translateX(24px);opacity:0;transition:opacity .2s,transform .2s}
.toast.in{transform:translateX(0);opacity:1}
.toast .who{font-weight:800;font-size:14px;color:#fff}
.toast .what{font-size:13px;color:#c5f36b;margin-top:2px;letter-spacing:.4px}
</style></head><body>
<div id="alert"><div id="action"></div><div id="detail"></div></div>
<div id="toasts"></div>
<script>
const box=document.getElementById('alert'),action=document.getElementById('action'),detail=document.getElementById('detail'),toasts=document.getElementById('toasts');
let timer;
/* Every effect gets a label and a colour. Keyed by the catalogue's action
   string, which is what the launcher sends; an unknown action still shows,
   just with its raw name, so adding an effect cannot silently render
   nothing. */
const EFFECTS={
  reset:{label:'GAME RESET',color:'#c5f36b'},
  rewind:{label:'TIME REWIND',color:'#7fd1ff'},
  skip:{label:'SKIP THIS GAME',color:'#ffb86b'},
  invincible:{label:'INVINCIBILITY',color:'#ffe066'},
  slowmo:{label:'SLOW MOTION',color:'#9d8bff'},
  chaos:{label:'CONTROLLER CHAOS',color:'#ff6b9d'},
  pixelate:{label:'PIXELATE',color:'#6bffd1'},
  ink:{label:'INK SPLAT',color:'#8b6bff'},
  zoom:{label:'ZOOM AND SHAKE',color:'#ff9a6b'}
};
/* The action may carry a validated value, e.g. "rewind:15". */
function lookup(action){
  const name=String(action||'').split(':')[0];
  return EFFECTS[name]||{label:String(name||'EFFECT').toUpperCase(),color:'#c5f36b'};
}
function toast(data){
  const e=lookup(data.action);
  const el=document.createElement('div');
  el.className='toast';
  el.style.borderLeftColor=e.color;
  const who=document.createElement('div');who.className='who';who.textContent=data.viewer||'viewer';
  const what=document.createElement('div');what.className='what';what.textContent=e.label;
  what.style.color=e.color;
  el.appendChild(who);el.appendChild(what);
  toasts.appendChild(el);
  requestAnimationFrame(()=>el.classList.add('in'));
  setTimeout(()=>{el.classList.remove('in');setTimeout(()=>el.remove(),220);},8000);
  while(toasts.children.length>5)toasts.removeChild(toasts.firstChild);
}
const events=new EventSource('/events');
events.addEventListener('alert',ev=>{
  try{
    const d=JSON.parse(ev.data),e=lookup(d.action);
    action.textContent=e.label;
    action.style.color=e.color;
    box.style.borderColor=e.color;
    detail.textContent=`${d.viewer} redeemed ${d.reward}`;
    box.classList.add('show');
    clearTimeout(timer);timer=setTimeout(()=>box.classList.remove('show'),7000);
    toast(d);
  }catch(_){}
});
/* Retro Roulette is closing: hide everything and stop reconnecting.
   The server is about to go away, so EventSource will error; without the flag
   the browser would retry against a closed port and, in the meantime, keep the
   last alert on screen over the stream. */
events.addEventListener('clear',()=>{
  clearTimeout(timer);
  box.classList.remove('show');
  while(toasts.firstChild)toasts.removeChild(toasts.firstChild);
});
events.onerror=()=>{
  clearTimeout(timer);
  box.classList.remove('show');
  while(toasts.firstChild)toasts.removeChild(toasts.firstChild);
};
</script></body></html>)HTML";

QByteArray reasonForStatus(int status) {
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 500: return "Internal Server Error";
    default: return "OK";
    }
}
}

TwitchIntegration::TwitchIntegration(QObject* parent)
    : QObject(parent), network_(), oauthServer_(), overlayServer_(), reconnectTimer_(), overlayHeartbeat_() {
    connect(&oauthServer_, &QTcpServer::newConnection, this, &TwitchIntegration::acceptOAuthConnections);
    connect(&overlayServer_, &QTcpServer::newConnection, this, &TwitchIntegration::acceptOverlayConnections);
    connect(&reconnectTimer_, &QTimer::timeout, this, [this] { if (authorized_ && !socket_) openEventSub(); });
    reconnectTimer_.setSingleShot(true);
    connect(&overlayHeartbeat_, &QTimer::timeout, this, [this] {
        for (auto it = overlayClients_.begin(); it != overlayClients_.end();) {
            if (!*it || (*it)->state() != QAbstractSocket::ConnectedState) it = overlayClients_.erase(it);
            else { (*it)->write(": heartbeat\n\n"); ++it; }
        }
    });
    overlayHeartbeat_.start(20000);
    startOverlayServer();
}

QString TwitchIntegration::overlayUrl() const {
    return overlayPort_ ? QString("http://%1:%2/overlay").arg(overlayHost_).arg(overlayPort_) : QString();
}

void TwitchIntegration::setStatus(const QString& status) {
    if (status_ == status) return;
    status_ = status;
    emit statusChanged(status_);
}

void TwitchIntegration::connectAccount(const QString& clientId, const QHash<QString, int>& costs,
                                      const QSet<QString>& enabled,
                                      const QSet<QString>& bitsActions,
                                      const QHash<QString, QString>& titles) {
    const QString trimmed = clientId.trimmed();
    if (trimmed.isEmpty()) { setStatus("Enter a Twitch Developer Application Client ID first."); return; }
    disconnectAccount();
    clientId_ = trimmed;
    costs_ = costs;
    enabled_ = enabled;
    bitsActions_ = bitsActions;
    titles_ = titles;
    /* Reward ids survive a restart so a rename updates its own reward instead
     * of creating a second one beside it. Keyed by action, which is stable. */
    rewardIdByAction_.clear();
    QSettings settings;
    for (const auto& effect : rr::viewerEffects()) {
        const QString saved = settings.value(QStringLiteral("twitch/%1.rewardId").arg(effect.action)).toString();
        if (!saved.isEmpty()) rewardIdByAction_.insert(effect.action, saved);
    }
    disconnecting_ = false;
    startAuthorization();
}

/* Twitch explains itself in the response body; Qt only reports the transport.
 * "server replied with status code 403" tells a streamer nothing, while
 * "The broadcaster is not a partner or affiliate" tells them what to do. */
QString TwitchIntegration::helixError(QNetworkReply* reply) const {
    /* The caller must not have drained the body: readAll() here is what makes
     * Twitch's message available, and Qt keeps it buffered for a failed reply. */
    const QByteArray payload = reply->readAll();
    QString detail;
    const auto document = QJsonDocument::fromJson(payload);
    if (document.isObject()) {
        detail = document.object().value("message").toString();
        /* EventSub puts the useful part in a nested error object. */
        if (detail.isEmpty())
            detail = document.object().value("error").toString();
    }
    if (detail.isEmpty()) detail = reply->errorString();
    if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403)
        return detail + QStringLiteral(" (403: the channel is not an Affiliate or Partner, "
                                       "or the token lacks the required scope)");
    return detail;
}

bool TwitchIntegration::wantsChannelPoints(const QString& action) const {
    /* Bits actions are cheered, not redeemed: they must not get a custom reward,
     * or the streamer would be offering the same effect for sale twice. */
    return !bitsActions_.contains(action);
}

int TwitchIntegration::costFor(const QString& action) const {
    const int configured = costs_.value(action, 0);
    const auto* effect = rr::findViewerEffect(action);
    const int fallback = effect ? effect->defaultCost : 1000;
    return qBound(1, configured > 0 ? configured : fallback, 1000000);
}

/* Record the reward an action owns, in memory and in settings so the next run
 * can update it rather than creating a duplicate after a rename. */
void TwitchIntegration::rememberRewardId(const QString& action, const QString& rewardId) {
    if (action.isEmpty()) return;
    if (rewardId.isEmpty()) {
        /* Forget, rather than storing an empty id that the next run would load
         * and then fail to PATCH. */
        rewardIdByAction_.remove(action);
        QSettings settings;
        settings.remove(QStringLiteral("twitch/%1.rewardId").arg(action));
        return;
    }
    rewardIdByAction_.insert(action, rewardId);
    /* Claim it too: a reward created during this pass must not be adopted by a
     * later effect that happens to share its title. */
    claimedRewardIds_.insert(rewardId);
    QSettings settings;
    settings.setValue(QStringLiteral("twitch/%1.rewardId").arg(action), rewardId);
}

/* The reward name the streamer chose, clamped to what Twitch accepts: a
 * custom reward title must be 1-45 characters. Trailing and leading space is
 * trimmed because Twitch rejects a title that is only whitespace, and an empty
 * result falls back to the catalogue name rather than failing the whole setup. */
QString TwitchIntegration::titleFor(const QString& action) const {
    const auto* effect = rr::findViewerEffect(action);
    const QString fallback = effect ? effect->title : action;
    QString chosen = titles_.value(action).trimmed();
    if (chosen.isEmpty()) chosen = fallback;
    if (chosen.size() > 45) chosen = chosen.left(45).trimmed();
    return chosen.isEmpty() ? fallback : chosen;
}

void TwitchIntegration::disconnectAccount() {
    disconnecting_ = true;
    authorized_ = false;
    reconnectTimer_.stop();
    oauthServer_.close();
    if (socket_) { socket_->close(); socket_->deleteLater(); socket_ = nullptr; }
    if (reconnectSocket_) { reconnectSocket_->close(); reconnectSocket_->deleteLater(); reconnectSocket_ = nullptr; }
    accessToken_.clear(); broadcasterId_.clear(); broadcasterName_.clear();
    rewardIdByAction_.clear(); oauthState_.clear();
    existingRewards_.clear(); seenMessageIds_.clear(); seenMessageOrder_.clear(); redemptionRewardIds_.clear();
    emit connectedChanged(false);
    setStatus("Not connected");
}

void TwitchIntegration::shutDownAtExit() {
    /* 1. Tell the OBS overlay to clear, and let it.
     *
     * The overlay is a browser source: closing the server makes its EventSource
     * fail, but it reconnects and, until it does, it keeps whatever it was last
     * showing. So an explicit "clear" event is sent FIRST and the sockets are
     * flushed before the server goes away. That is the difference between a
     * scene that goes quiet and a banner that sits on stream after the app has
     * exited. */
    const QByteArray bye = "event: clear\ndata: {}\n\n";
    for (auto it = overlayClients_.begin(); it != overlayClients_.end(); ++it) {
        if (*it && (*it)->state() == QAbstractSocket::ConnectedState) {
            (*it)->write(bye);
            (*it)->flush();
            (*it)->disconnectFromHost();
        }
    }
    overlayClients_.clear();
    overlayHeartbeat_.stop();
    overlayServer_.close();
    overlayBuffers_.clear();

    /* 2. Take the rewards out of service while nothing is listening.
     *
     * Disabling is not deleting: the ids and settings survive, and the next
     * connect sends is_enabled true again. A redemption that arrives while the
     * app is closed cannot be fulfilled by anything, so leaving the rewards
     * live means a viewer pays for nothing.
     *
     * Only rewards this app created are touched -- the ids in rewardIdByAction_
     * are ones it saw returned by Helix -- so a streamer's own rewards are not
     * affected. The requests are fired without waiting: this runs during
     * shutdown, and Qt's event loop is about to stop, so the reply is abandoned
     * on purpose rather than blocking the close. */
    if (authorized_ && !broadcasterId_.isEmpty()) {
        for (auto it = rewardIdByAction_.cbegin(); it != rewardIdByAction_.cend(); ++it) {
            if (it.value().isEmpty()) continue;
            QUrl url("https://api.twitch.tv/helix/channel_points/custom_rewards");
            QUrlQuery query;
            query.addQueryItem("broadcaster_id", broadcasterId_);
            query.addQueryItem("id", it.value());
            url.setQuery(query);
            QNetworkRequest request(url);
            request.setRawHeader("Authorization", "Bearer " + accessToken_.toUtf8());
            request.setRawHeader("Client-Id", clientId_.toUtf8());
            request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
            network_.sendCustomRequest(request, "PATCH", QJsonDocument(QJsonObject{{"is_enabled", false}}).toJson(QJsonDocument::Compact));
        }
        /* Give the event loop one turn so the requests reach the socket before
         * the process tears the network stack down. Bounded: a hung DNS lookup
         * must not stop the app from closing. */
        QEventLoop wait;
        QTimer::singleShot(250, &wait, &QEventLoop::quit);
        wait.exec();
    }

    disconnectAccount();
}

void TwitchIntegration::startAuthorization() {
    if (!oauthServer_.listen(QHostAddress::LocalHost, OAuthPort)) {
        setStatus(QString("Could not listen on localhost:%1 for Twitch OAuth. Close another Retro Roulette instance and retry.").arg(OAuthPort));
        return;
    }
    oauthState_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QUrl authorize("https://id.twitch.tv/oauth2/authorize");
    QUrlQuery query;
    query.addQueryItem("client_id", clientId_);
    query.addQueryItem("redirect_uri", oauthRedirectUri());
    query.addQueryItem("response_type", "token");
    /* channel.cheer needs bits:read and will answer 403 without it, so the two
     * scopes are requested together. Both are needed for any configuration that
     * offers an effect for both currencies. */
    query.addQueryItem("scope", QStringLiteral("%1 %2")
        .arg(QStringLiteral("channel:manage:redemptions"), QStringLiteral("bits:read")));
    query.addQueryItem("state", oauthState_);
    query.addQueryItem("force_verify", "true");
    authorize.setQuery(query);
    setStatus("Opening Twitch authorization in your browser…");
    if (!QDesktopServices::openUrl(authorize))
        setStatus("Could not open the browser. Check the registered redirect URI: " + oauthRedirectUri());
}

void TwitchIntegration::acceptOAuthConnections() {
    while (oauthServer_.hasPendingConnections()) {
        auto* socket = oauthServer_.nextPendingConnection();
        if (!socket) continue;
        oauthBuffers_.insert(socket, {});
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { handleOAuthSocket(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            oauthBuffers_.remove(socket);
            socket->deleteLater();
        });
    }
}

QByteArray TwitchIntegration::httpResponse(int status, const QByteArray& contentType, const QByteArray& body, bool keepAlive) {
    QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " " + reasonForStatus(status) + "\r\n";
    response += "Content-Type: " + contentType + "\r\n";
    response += "Cache-Control: no-store\r\n";
    response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    response += keepAlive ? "Connection: keep-alive\r\n\r\n" : "Connection: close\r\n\r\n";
    response += body;
    return response;
}

void TwitchIntegration::handleOAuthSocket(QTcpSocket* socket) {
    if (!socket || !oauthBuffers_.contains(socket)) return;
    QByteArray& buffer = oauthBuffers_[socket];
    buffer += socket->readAll();
    if (buffer.size() > 16384) { socket->disconnectFromHost(); return; }
    const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) return;
    const QByteArray headers = buffer.left(headerEnd);
    const auto lines = headers.split('\n');
    if (lines.isEmpty()) { socket->disconnectFromHost(); return; }
    const QByteArray requestLine = lines.front().trimmed();
    const auto parts = requestLine.split(' ');
    if (parts.size() < 2) { socket->disconnectFromHost(); return; }
    const QByteArray method = parts[0];
    const QByteArray target = parts[1];
    if (method == "GET" && target.startsWith("/twitch-auth")) {
        const QByteArray page = R"HTML(<!doctype html><meta charset="utf-8"><title>Retro Roulette Twitch</title>
<p id="m">Completing Twitch authorization…</p><script>
const p=new URLSearchParams(location.hash.slice(1));const data={access_token:p.get('access_token')||'',state:p.get('state')||'',error:p.get('error')||''};
fetch('/twitch-auth/token',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(data)}).then(r=>r.text()).then(t=>document.getElementById('m').textContent=t).catch(()=>document.getElementById('m').textContent='Authorization could not reach Retro Roulette. Return to the app and retry.');
</script>)HTML";
        socket->write(httpResponse(200, "text/html; charset=utf-8", page));
        socket->disconnectFromHost();
        return;
    }
    if (method != "POST" || target != "/twitch-auth/token") {
        socket->write(httpResponse(404, "text/plain; charset=utf-8", "Not found"));
        socket->disconnectFromHost();
        return;
    }
    qsizetype contentLength = 0;
    for (const auto& line : lines) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.toLower().startsWith("content-length:")) contentLength = trimmed.mid(15).trimmed().toLongLong();
    }
    const qsizetype bodyStart = headerEnd + 4;
    if (buffer.size() < bodyStart + contentLength) return;
    const QJsonObject data = QJsonDocument::fromJson(buffer.mid(bodyStart, contentLength)).object();
    const QString token = data.value("access_token").toString();
    const QString state = data.value("state").toString();
    const QString authError = data.value("error").toString();
    const bool validState = !oauthState_.isEmpty() && state == oauthState_;
    if (!authError.isEmpty() || token.isEmpty() || !validState) {
        const QString why = !authError.isEmpty() ? "Twitch authorization was denied." : "Twitch authorization state did not match.";
        socket->write(httpResponse(400, "text/plain; charset=utf-8", why.toUtf8()));
        socket->disconnectFromHost();
        setStatus(why);
        return;
    }
    socket->write(httpResponse(200, "text/plain; charset=utf-8", "Twitch authorized. You can return to Retro Roulette."));
    socket->disconnectFromHost();
    oauthServer_.close();
    finishAuthorization(token, state);
}

void TwitchIntegration::finishAuthorization(const QString& token, const QString& state) {
    if (state != oauthState_) return;
    accessToken_ = token;
    oauthState_.clear();
    setStatus("Checking Twitch authorization…");
    validateToken();
}

void TwitchIntegration::apiRequest(const QByteArray& method, const QUrl& url, const QJsonObject& body,
                                   std::function<void(QNetworkReply*)> completion) {
    QNetworkRequest request(url);
    request.setRawHeader("Client-Id", clientId_.toUtf8());
    request.setRawHeader("Authorization", "Bearer " + accessToken_.toUtf8());
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    QNetworkReply* reply = nullptr;
    if (method == "GET") reply = network_.get(request);
    else reply = network_.sendCustomRequest(request, method, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [reply, completion = std::move(completion)]() mutable {
        completion(reply);
        reply->deleteLater();
    });
}

void TwitchIntegration::validateToken() {
    QNetworkRequest request(QUrl("https://id.twitch.tv/oauth2/validate"));
    request.setRawHeader("Authorization", "OAuth " + accessToken_.toUtf8());
    auto* reply = network_.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        const auto document = QJsonDocument::fromJson(reply->readAll());
        const auto object = document.object();
        const QString error = reply->errorString();
        const QJsonArray scopes = object.value("scopes").toArray();
        bool hasManageScope = false;
        hasBitsRead_ = false;
        for (const auto& scope : scopes) {
            if (scope.toString() == "channel:manage:redemptions") hasManageScope = true;
            if (scope.toString() == "bits:read") hasBitsRead_ = true;
        }
        if (reply->error() != QNetworkReply::NoError || object.value("client_id").toString() != clientId_ ||
            object.value("user_id").toString().isEmpty() || !hasManageScope) {
            setStatus("Twitch token validation failed or the channel:manage:redemptions scope was not granted: " + error);
            accessToken_.clear();
            reply->deleteLater();
            emit connectedChanged(false);
            return;
        }
        broadcasterId_ = object.value("user_id").toString();
        broadcasterName_ = object.value("login").toString();
        authorized_ = true;
        emit connectedChanged(true);
        setStatus("Connected as @" + broadcasterName_ + " · preparing channel-point rewards…");
        reply->deleteLater();
        loadOrCreateRewards();
    });
}

void TwitchIntegration::loadOrCreateRewards() {
    QUrl url("https://api.twitch.tv/helix/channel_points/custom_rewards");
    QUrlQuery query; query.addQueryItem("broadcaster_id", broadcasterId_); url.setQuery(query);
    apiRequest("GET", url, {}, [this](QNetworkReply* reply) {
        if (reply->error() != QNetworkReply::NoError) {
            setStatus("Could not load channel-point rewards: " + helixError(reply));
            return;
        }
        const auto data = QJsonDocument::fromJson(reply->readAll()).object().value("data").toArray();
        QSet<QString> liveIds;
        for (const auto& value : data) {
            const auto reward = value.toObject();
            const QString id = reward.value("id").toString();
            existingRewards_.insert(reward.value("title").toString(), id);
            liveIds.insert(id);
        }
        /* A saved id that is no longer in the channel means the reward was
         * deleted in the Twitch dashboard. Keeping it would make every run try
         * to PATCH a reward that no longer exists and never recreate it. */
        for (auto it = rewardIdByAction_.begin(); it != rewardIdByAction_.end();) {
            if (liveIds.contains(it.value())) { ++it; continue; }
            QSettings settings;
            settings.remove(QStringLiteral("twitch/%1.rewardId").arg(it.key()));
            it = rewardIdByAction_.erase(it);
        }
        /* Adopt rewards that already carry a default name -- an existing channel
         * from before names were editable owns them, and adopting by title is
         * how the earlier version found them. */
        for (const auto& effect : rr::viewerEffects()) {
            if (rewardIdByAction_.contains(effect.action)) continue;
            const QString byTitle = existingRewards_.value(effect.title);
            if (!byTitle.isEmpty()) rememberRewardId(effect.action, byTitle);
        }
        /* Seed the claim set with every id already bound to an action, so the
         * title fallback cannot hand out one of them a second time. */
        claimedRewardIds_.clear();
        for (auto it = rewardIdByAction_.cbegin(); it != rewardIdByAction_.cend(); ++it) {
            if (!it.value().isEmpty()) claimedRewardIds_.insert(it.value());
        }
        ensureRewardAt(0);
    });
}

void TwitchIntegration::ensureRewardAt(int index) {
    /* Walk the catalogue. An effect the streamer disabled, or one they chose to
     * sell for Bits, is skipped without being created -- so turning an effect
     * off actually removes it from the channel rather than leaving a reward that
     * points at nothing. */
    const auto& catalogue = rr::viewerEffects();
    while (index < catalogue.size()) {
        const auto& effect = catalogue.at(index);
        if (!enabled_.contains(effect.action) || !wantsChannelPoints(effect.action)) {
            ++index;
            continue;
        }
        break;
    }
    if (index >= catalogue.size()) {
        setStatus("Retro Roulette rewards ready · connecting EventSub…");
        openEventSub();
        return;
    }

    const auto& effect = catalogue.at(index);
    const QString title = titleFor(effect.action);
    const int cost = costFor(effect.action);
    /* Resolve by id where this action already has a reward. Titles are the
     * streamer's now, so two effects can end up with the same one -- looking up
     * by title alone then let the second effect PATCH the first one's reward,
     * silently leaving the channel with a single reward for both. An id, once
     * known, is unambiguous. */
    QString existing = rewardIdByAction_.value(effect.action);
    if (existing.isEmpty()) {
        /* Falling back to the title is how a pre-existing channel is adopted,
         * but an id already given to another effect must not be taken twice:
         * two effects with the same name would otherwise share one reward, and
         * the second would silently overwrite the first's price. */
        const QString byTitle = existingRewards_.value(title);
        if (!byTitle.isEmpty() && !claimedRewardIds_.contains(byTitle)) existing = byTitle;
    }
    if (!existing.isEmpty()) claimedRewardIds_.insert(existing);

    if (!existing.isEmpty()) {
        QUrl url("https://api.twitch.tv/helix/channel_points/custom_rewards");
        QUrlQuery query;
        query.addQueryItem("broadcaster_id", broadcasterId_);
        query.addQueryItem("id", existing);
        url.setQuery(query);
        /* is_user_input_required follows the catalogue: only a reward whose
         * effect reads a viewer-supplied value may prompt for one, or Twitch
         * will collect text nobody looks at. */
        /* The title is part of the update: a rename must reach Twitch, or the
         * reward keeps its old name and the new one appears as a second reward. */
        const QJsonObject body{{"title", title}, {"cost", cost}, {"is_enabled", true},
                               {"is_user_input_required", effect.takesViewerInput},
                               {"should_redemptions_skip_request_queue", false}};
        setStatus("Configuring Twitch reward: " + title + "…");
        apiRequest("PATCH", url, body, [this, effect, title, existing, index](QNetworkReply* reply) {
            /* The error is taken before the body is parsed: helixError needs
             * the body, and readAll() consumes it. */
            if (reply->error() != QNetworkReply::NoError) {
                setStatus("Could not configure " + title + ": " + helixError(reply));
                ensureRewardAt(index + 1);
                return;
            }
            const auto data = QJsonDocument::fromJson(reply->readAll()).object().value("data").toArray();
            if (data.isEmpty()) {
                /* One reward failing must not strand the rest: report it and
                 * carry on, so a channel left in a half-configured state still
                 * gets every reward it can. */
                setStatus("Could not configure " + title + ": Twitch returned no reward.");
                ensureRewardAt(index + 1);
                return;
            }
            rememberRewardId(effect.action, existing);
            rewardReady(effect.action, existing);
        });
        return;
    }

    QUrl url("https://api.twitch.tv/helix/channel_points/custom_rewards");
    QUrlQuery query; query.addQueryItem("broadcaster_id", broadcasterId_); url.setQuery(query);
    QJsonObject body{{"title", title}, {"cost", cost}, {"prompt", effect.prompt},
        {"is_enabled", true}, {"is_user_input_required", effect.takesViewerInput},
        {"should_redemptions_skip_request_queue", false}};
    setStatus("Creating Twitch reward: " + title + "…");
    apiRequest("POST", url, body, [this, effect, title, index](QNetworkReply* reply) {
        if (reply->error() != QNetworkReply::NoError) {
            setStatus("Could not create " + title + ": " + helixError(reply));
            ensureRewardAt(index + 1);
            return;
        }
        const auto object = QJsonDocument::fromJson(reply->readAll()).object();
        const auto data = object.value("data").toArray();
        if (data.isEmpty()) {
            setStatus("Could not create " + title + ": Twitch returned no reward.");
            ensureRewardAt(index + 1);
            return;
        }
        const QString id = data.first().toObject().value("id").toString();
        existingRewards_.insert(title, id);
        rememberRewardId(effect.action, id);
        rewardReady(effect.action, id);
    });
}

void TwitchIntegration::rewardReady(const QString& action, const QString& rewardId) {
    rewardIdByAction_.insert(action, rewardId);
    /* Find where we are in the catalogue and continue from the next entry. */
    const auto& catalogue = rr::viewerEffects();
    int next = catalogue.size();
    for (int i = 0; i < catalogue.size(); ++i) {
        if (catalogue.at(i).action == action) { next = i + 1; break; }
    }
    ensureRewardAt(next);
}

void TwitchIntegration::openEventSub(const QUrl& url) {
    if (!authorized_) return;
    const bool reconnecting = url.isValid() && !url.isEmpty();
    if (reconnecting) {
        if (reconnectSocket_) { reconnectSocket_->abort(); reconnectSocket_->deleteLater(); }
        reconnectSocket_ = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    } else {
        if (socket_) { socket_->abort(); socket_->deleteLater(); }
        socket_ = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    }
    QWebSocket* active = reconnecting ? reconnectSocket_ : socket_;
    connect(active, &QWebSocket::textMessageReceived, this,
            [this, active](const QString& text) { handleEventSubMessage(active, text); });
    connect(active, &QWebSocket::disconnected, this, [this, active] {
        if (active == reconnectSocket_) { reconnectSocket_ = nullptr; active->deleteLater(); return; }
        if (active == socket_) {
            socket_ = nullptr;
            active->deleteLater();
            if (authorized_ && !disconnecting_) {
                setStatus("Twitch EventSub disconnected · reconnecting…");
                reconnectTimer_.start(3000);
            }
        }
    });
    active->open(reconnecting ? url : QUrl("wss://eventsub.wss.twitch.tv/ws"));
    setStatus(reconnecting ? "Following Twitch EventSub reconnect…" : "Connecting to Twitch EventSub…");
}

void TwitchIntegration::handleEventSubMessage(QWebSocket* socket, const QString& message) {
    const QJsonObject root = QJsonDocument::fromJson(message.toUtf8()).object();
    const QJsonObject metadata = root.value("metadata").toObject();
    const QJsonObject payload = root.value("payload").toObject();
    const QString type = metadata.value("message_type").toString();
    if (type == "session_welcome") {
        if (socket == reconnectSocket_) {
            QWebSocket* old = socket_;
            socket_ = reconnectSocket_;
            reconnectSocket_ = nullptr;
            if (old) { old->close(); old->deleteLater(); }
            setStatus("Twitch EventSub reconnected.");
        } else {
            setStatus("Twitch EventSub connected · subscribing to channel-point redemptions…");
            subscribeToRedemptions(payload.value("session").toObject().value("id").toString());
        }
    } else if (type == "session_reconnect") {
        const QUrl reconnectUrl(payload.value("session").toObject().value("reconnect_url").toString());
        if (reconnectUrl.isValid()) openEventSub(reconnectUrl);
    } else if (type == "notification") {
        const QString messageId = metadata.value("message_id").toString();
        const auto subscription = payload.value("subscription").toObject();
        const QString subscriptionType = subscription.value("type").toString();
        if (subscriptionType == "channel.channel_points_custom_reward_redemption.add")
            handleRedemption(messageId, payload.value("event").toObject());
        else if (subscriptionType == "channel.cheer")
            handleCheer(messageId, payload.value("event").toObject());
    } else if (type == "revocation") {
        setStatus("Twitch revoked a channel-point subscription. Reconnect your account in settings.");
    }
}

/* One report of what Twitch will actually deliver. The old test was
 * `subscribedRewardIds_.size() >= rewardIdByAction_.size()`, which silently
 * failed whenever the two disagreed -- and they disagree constantly, because
 * rewardIdByAction_ also holds every reward created by an earlier run, and
 * effects that are now disabled or sold for Bits are never subscribed. The
 * status then stayed on "connecting EventSub" forever even though the
 * subscriptions that did succeed were working. */
void TwitchIntegration::reportSubscriptionState() {
    int expected = 0;
    for (auto it = rewardIdByAction_.cbegin(); it != rewardIdByAction_.cend(); ++it) {
        if (enabled_.contains(it.key()) && wantsChannelPoints(it.key())) ++expected;
    }
    if (subscribedRewardIds_.size() < expected) return;
    const bool bitsPending = !bitsActions_.isEmpty() && !hasBitsRead_;
    if (bitsPending) {
        setStatus("Connected to Twitch as @" + broadcasterName_
            + " · Channel Points rewards are active. Bits effects need bits:read: reconnect to grant it.");
    } else if (!bitsActions_.isEmpty() && !cheersSubscribed_) {
        setStatus("Connected to Twitch as @" + broadcasterName_
            + " · Channel Points rewards are active. Bits effects are not subscribed yet.");
    } else {
        setStatus("Connected to Twitch as @" + broadcasterName_ + " · Retro Roulette rewards are active.");
    }
}

void TwitchIntegration::subscribeToRedemptions(const QString& sessionId) {
    if (sessionId.isEmpty() || !authorized_) return;
    subscribedRewardIds_.clear();
    for (auto it = rewardIdByAction_.cbegin(); it != rewardIdByAction_.cend(); ++it) {
        /* An action can carry no id when its reward was not created this run. */
        if (it.value().isEmpty()) continue;
        subscribeToReward(sessionId, it.value());
    }
    /* Cheers are one subscription for the whole channel, not one per effect:
     * Twitch scopes channel.cheer by broadcaster, and the effect is chosen from
     * the message text. */
    if (!bitsActions_.isEmpty()) subscribeToCheers(sessionId);
}

void TwitchIntegration::subscribeToReward(const QString& sessionId, const QString& rewardId) {
    if (sessionId.isEmpty() || rewardId.isEmpty() || !authorized_) return;
    QUrl url("https://api.twitch.tv/helix/eventsub/subscriptions");
    QJsonObject body{{"type", "channel.channel_points_custom_reward_redemption.add"}, {"version", "1"},
        {"condition", QJsonObject{{"broadcaster_user_id", broadcasterId_}, {"reward_id", rewardId}}},
        {"transport", QJsonObject{{"method", "websocket"}, {"session_id", sessionId}}}};
    apiRequest("POST", url, body, [this, rewardId](QNetworkReply* reply) {
        if (reply->error() != QNetworkReply::NoError) {
            setStatus("Could not subscribe to a Retro Roulette reward: " + helixError(reply));
            return;
        }
        subscribedRewardIds_.insert(rewardId);
        reportSubscriptionState();
    });
}

void TwitchIntegration::subscribeToCheers(const QString& sessionId) {
    if (sessionId.isEmpty() || !authorized_) return;
    /* Without bits:read Twitch refuses this subscription with 403, and nothing
     * the app does can change that -- the token was minted without it. Report
     * the actual remedy once instead of attempting a request that cannot
     * succeed. Disconnecting and reconnecting grants it, because the authorize
     * URL now asks for both scopes. */
    if (!hasBitsRead_) {
        setStatus(QStringLiteral("Bits effects need the bits:read permission. "
                                 "Press DISCONNECT, then CONNECT & CREATE REWARDS to grant it."));
        return;
    }
    QUrl url("https://api.twitch.tv/helix/eventsub/subscriptions");
    QJsonObject body{{"type", "channel.cheer"}, {"version", "1"},
        {"condition", QJsonObject{{"broadcaster_user_id", broadcasterId_}}},
        {"transport", QJsonObject{{"method", "websocket"}, {"session_id", sessionId}}}};
    apiRequest("POST", url, body, [this](QNetworkReply* reply) {
        if (reply->error() != QNetworkReply::NoError) {
            setStatus("Could not subscribe to cheers: " + helixError(reply));
            return;
        }
        cheersSubscribed_ = true;
        reportSubscriptionState();
    });
}

void TwitchIntegration::handleCheer(const QString& messageId, const QJsonObject& event) {
    if (messageId.isEmpty() || seenMessageIds_.contains(messageId)) return;
    seenMessageIds_.insert(messageId);
    seenMessageOrder_.append(messageId);
    while (seenMessageOrder_.size() > 2048) {
        seenMessageIds_.remove(seenMessageOrder_.takeFirst());
    }
    /* channel.cheer carries `message` as an OBJECT ({"text":...}), not a string.
     * toString() on it returns an empty QString, so reading it directly made
     * every cheer parse to no effect and every Bits purchase silently vanish.
     * Fall back to the object's text and then to the old flat form. */
    const QJsonValue messageValue = event.value("message");
    const QString message = messageValue.isObject()
        ? messageValue.toObject().value("text").toString()
        : messageValue.toString();
    const int bits = event.value("bits").toInt();
    if (bits <= 0) return;
    const QString action = rr::effectForCheer(message);
    /* bitsActions_ records the currency only, so the On switch has to be
     * checked separately: without this, a streamer who turned an effect off
     * but left its currency on Bits would still be selling it by cheer, while
     * the same effect was correctly withheld from the reward list. */
    if (action.isEmpty() || !bitsActions_.contains(action) || !enabled_.contains(action)) {
        /* A cheer that names no effect, or names one that is off or sold for
         * Channel Points, is not a purchase. Say so rather than leaving the
         * viewer wondering why their Bits did nothing. */
        if (!action.isEmpty() && enabled_.contains(action))
            setStatus(QStringLiteral("Ignored a cheer for %1: that effect is sold for Channel Points, not Bits.")
                          .arg(action));
        else if (!action.isEmpty())
            setStatus(QStringLiteral("Ignored a cheer for %1: that effect is switched off.").arg(action));
        return;
    }
    /* Cheers cannot be refunded: Twitch has no "give bits back" API, and a cheer
     * is already public. So the cost is checked before anything happens, and a
     * cheer that is too small buys nothing rather than half an effect. */
    const int price = costFor(action);
    if (bits < price) {
        setStatus(QString("A %1-bit cheer for %2 was below its %3-bit price; nothing applied.")
            .arg(bits).arg(action).arg(price));
        return;
    }
    const QString viewer = event.value("user_name").toString(event.value("user_login").toString("viewer"));
    broadcastOverlayAlert(action, viewer, QString("%1 bits").arg(bits));
    /* Bits purchases have no redemption id: there is nothing to fulfil or cancel,
     * so the empty id tells the handler not to call completeAction. */
    emit redemptionReceived(action, viewer, QString("%1 bits").arg(bits), QString());
}

void TwitchIntegration::handleRedemption(const QString& messageId, const QJsonObject& event) {
    if (messageId.isEmpty() || seenMessageIds_.contains(messageId)) return;
    seenMessageIds_.insert(messageId);
    seenMessageOrder_.append(messageId);
    while (seenMessageOrder_.size() > 2048) {
        seenMessageIds_.remove(seenMessageOrder_.takeFirst());
    }
    const QJsonObject reward = event.value("reward").toObject();
    const QString rewardId = reward.value("id").toString();
    const QString title = reward.value("title").toString();
    QString action;
    /* Only non-empty ids can match: an effect whose reward was not created yet
     * stores an empty id, and "" == "" would hand the redemption to whichever
     * effect happened to be first in the hash. */
    if (!rewardId.isEmpty()) {
        for (auto it = rewardIdByAction_.cbegin(); it != rewardIdByAction_.cend(); ++it) {
            if (it.value() == rewardId) { action = it.key(); break; }
        }
    }
    if (action.isEmpty()) {
        /* The reward exists in the channel but no action maps to it: it was
         * disabled or never created by this session. Never leave a viewer's
         * points hanging on a redemption nobody will act on. */
        const QString orphanId = event.value("id").toString();
        if (!orphanId.isEmpty()) {
            redemptionRewardIds_.insert(orphanId, rewardId);
            completeAction(orphanId, QStringLiteral("unknown reward"), false);
        }
        setStatus(QStringLiteral("Refunded a redemption for \"%1\": no Retro Roulette effect matches it.").arg(title));
        return;
    }
    const QString redemptionId = event.value("id").toString();
    if (!redemptionId.isEmpty()) redemptionRewardIds_.insert(redemptionId, rewardId);

    /* No Retro Roulette reward prompts for viewer input: the duration is the
     * streamer's, and every viewer gets the same one. A streamer's own reward
     * may still be configured to ask, so any text is dropped rather than
     * validated -- refusing a redemption over input the app never asked for
     * would refund a viewer for typing something harmless.
     */

    const QString viewer = event.value("user_name").toString(event.value("user_login").toString("viewer"));
    broadcastOverlayAlert(action, viewer, title);
    emit redemptionReceived(action, viewer, title, redemptionId);
}

void TwitchIntegration::completeAction(const QString& redemptionId, const QString& action, bool success) {
    if (redemptionId.isEmpty() || !authorized_) return;
    const QString rewardId = redemptionRewardIds_.take(redemptionId);
    if (rewardId.isEmpty()) return;
    QUrl url("https://api.twitch.tv/helix/channel_points/custom_rewards/redemptions");
    QUrlQuery query;
    query.addQueryItem("broadcaster_id", broadcasterId_);
    query.addQueryItem("reward_id", rewardId);
    query.addQueryItem("id", redemptionId);
    url.setQuery(query);
    const QString status = success ? QStringLiteral("FULFILLED") : QStringLiteral("CANCELED");
    apiRequest("PATCH", url, QJsonObject{{"status", status}}, [this, action, success](QNetworkReply* reply) {
        if (reply->error() != QNetworkReply::NoError) {
            setStatus(success
                ? "Twitch action ran, but its redemption could not be fulfilled: " + reply->errorString()
                : "Twitch action was unavailable and its reward could not be refunded: " + reply->errorString());
        } else if (!success) {
            setStatus("Twitch " + action + " action was unavailable; the redemption was canceled and points refunded.");
        }
    });
}

void TwitchIntegration::startOverlayServer() {
    if (!overlayServer_.listen(QHostAddress::LocalHost, OverlayPort)) {
        setStatus("OBS overlay server could not start: " + overlayServer_.errorString());
        return;
    }
    overlayPort_ = overlayServer_.serverPort();
}

void TwitchIntegration::acceptOverlayConnections() {
    while (overlayServer_.hasPendingConnections()) {
        auto* socket = overlayServer_.nextPendingConnection();
        if (!socket) continue;
        overlayBuffers_.insert(socket, {});
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { handleOverlaySocket(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            overlayBuffers_.remove(socket);
            for (auto it = overlayClients_.begin(); it != overlayClients_.end();) {
                if (!*it || it->data() == socket) it = overlayClients_.erase(it);
                else ++it;
            }
            socket->deleteLater();
        });
    }
}

void TwitchIntegration::handleOverlaySocket(QTcpSocket* socket) {
    if (!socket || !overlayBuffers_.contains(socket)) return;
    QByteArray& buffer = overlayBuffers_[socket];
    buffer += socket->readAll();
    if (buffer.size() > 16384) { socket->disconnectFromHost(); return; }
    const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) return;
    const QByteArray line = buffer.left(buffer.indexOf("\r\n")).trimmed();
    overlayBuffers_.remove(socket);
    const auto parts = line.split(' ');
    if (parts.size() < 2 || parts[0] != "GET") {
        socket->write(httpResponse(400, "text/plain", "Bad request")); socket->disconnectFromHost(); return;
    }
    if (parts[1] == "/events") {
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\nAccess-Control-Allow-Origin: *\r\n\r\n: connected\n\n");
        socket->flush();
        overlayClients_.append(QPointer<QTcpSocket>(socket));
    } else if (parts[1] == "/" || parts[1] == "/overlay") {
        socket->write(httpResponse(200, "text/html; charset=utf-8", overlayHtml));
        socket->disconnectFromHost();
    } else {
        socket->write(httpResponse(404, "text/plain; charset=utf-8", "Not found")); socket->disconnectFromHost();
    }
}

void TwitchIntegration::broadcastOverlayAlert(const QString& action, const QString& viewer, const QString& reward) {
    QJsonObject event{{"action", action}, {"viewer", viewer}, {"reward", reward}};
    const QByteArray data = "event: alert\ndata: " + QJsonDocument(event).toJson(QJsonDocument::Compact) + "\n\n";
    for (auto it = overlayClients_.begin(); it != overlayClients_.end();) {
        if (!*it || (*it)->state() != QAbstractSocket::ConnectedState) it = overlayClients_.erase(it);
        else { (*it)->write(data); ++it; }
    }
}
