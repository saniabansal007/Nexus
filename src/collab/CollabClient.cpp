#include "collab/CollabClient.hpp"

#include "collab/CollabSessionManager.hpp"

#include <QByteArray>
#include <QWebSocket>
#include <algorithm>
#include <nlohmann/json.hpp>

namespace forge::collab {
namespace {

std::string encodeBase64(const std::vector<std::uint8_t>& bytes) {
    if (bytes.empty()) {
        return {};
    }
    const QByteArray raw(reinterpret_cast<const char*>(bytes.data()),
                         static_cast<qsizetype>(bytes.size()));
    return raw.toBase64().toStdString();
}

std::vector<std::uint8_t> decodeBase64(const std::string& b64) {
    if (b64.empty()) {
        return {};
    }
    const QByteArray decoded =
        QByteArray::fromBase64(QByteArray(b64.data(), static_cast<qsizetype>(b64.size())));
    return std::vector<std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(decoded.constData()),
        reinterpret_cast<const std::uint8_t*>(decoded.constData() + decoded.size()));
}

} // namespace

CollabClient::CollabClient(QObject* parent)
    : QObject(parent),
      socket_(std::make_unique<QWebSocket>()) {
    reconnectTimer_.setSingleShot(true);
    connect(&reconnectTimer_, &QTimer::timeout, this, &CollabClient::attemptReconnect);

    connect(socket_.get(), &QWebSocket::connected, this, &CollabClient::onConnected);
    connect(socket_.get(), &QWebSocket::disconnected, this, &CollabClient::onDisconnected);
    connect(socket_.get(), &QWebSocket::textMessageReceived,
            this, &CollabClient::onTextMessageReceived);
}

CollabClient::~CollabClient() {
    manualDisconnect_ = true;
    reconnectTimer_.stop();
    if (socket_) {
        socket_->disconnect(this);
        socket_->close();
    }
}

void CollabClient::setAutoReconnect(bool enabled) {
    autoReconnect_ = enabled;
    if (!enabled) {
        reconnectTimer_.stop();
    }
}

void CollabClient::connectAndJoin(const QUrl& serverUrl,
                                  const std::string& workspaceId,
                                  const std::string& inviteToken,
                                  const std::string& displayName) {
    manualDisconnect_ = false;
    reconnectTimer_.stop();
    reconnectAttempt_ = 0;

    serverUrl_ = serverUrl;
    workspaceId_ = workspaceId;
    inviteToken_ = inviteToken;
    displayName_ = displayName;
    authenticated_ = false;

    if (socket_->state() != QAbstractSocket::UnconnectedState) {
        socket_->abort();
    }
    socket_->open(serverUrl_);
}

void CollabClient::disconnectFromSession() {
    manualDisconnect_ = true;
    authenticated_ = false;
    reconnectTimer_.stop();
    if (socket_->state() != QAbstractSocket::UnconnectedState) {
        socket_->close();
    }
}

void CollabClient::openDocument(const std::string& docId, const std::string& initialContent) {
    if (docId.empty()) {
        return;
    }
    if (!docs_.contains(docId)) {
        docs_.emplace(docId, std::make_shared<CrdtDocument>());
        pendingInitialContent_[docId] = initialContent;
    }
    if (!authenticated_) {
        return;
    }
    sendJson(nlohmann::json{
        {"type", "DOC_OPEN"},
        {"docId", docId},
        {"initialContent", initialContent}
    }.dump());
}

void CollabClient::submitLocalTextChange(const std::string& docId, const std::string& newText) {
    auto it = docs_.find(docId);
    if (it == docs_.end()) {
        it = docs_.emplace(docId, std::make_shared<CrdtDocument>()).first;
    }

    const auto delta = it->second->applyLocalTextReplace(newText);
    if (delta.empty()) {
        return;
    }

    if (!authenticated_) {
        // Offline edit remains in local CrdtDocument for reconnect state-vector recovery.
        return;
    }

    const std::string payload = nlohmann::json{
        {"type", "DOC_UPDATE"},
        {"docId", docId},
        {"updateBase64", encodeBase64(delta)}
    }.dump();

    if (payload.size() > CollabSessionManager::kMaxMessageBytes) {
        emit errorReceived(QStringLiteral("MESSAGE_TOO_LARGE"),
                           QStringLiteral("Local update exceeds maximum collaboration message size."));
        return;
    }
    sendJson(payload);
}

void CollabClient::sendPresence(const CursorPresence& presence) {
    if (!authenticated_) {
        return;
    }
    sendJson(nlohmann::json{
        {"type", "PRESENCE_UPDATE"},
        {"docId", presence.docId},
        {"line", presence.line},
        {"column", presence.column},
        {"selStartLine", presence.selStartLine},
        {"selStartColumn", presence.selStartColumn},
        {"selEndLine", presence.selEndLine},
        {"selEndColumn", presence.selEndColumn}
    }.dump());
}

bool CollabClient::isAuthenticated() const noexcept {
    return authenticated_;
}

std::string CollabClient::userId() const {
    return userId_;
}

ParticipantRole CollabClient::role() const noexcept {
    return role_;
}

std::string CollabClient::documentText(const std::string& docId) const {
    auto it = docs_.find(docId);
    return it == docs_.end() ? std::string{} : it->second->text();
}

std::shared_ptr<CrdtDocument> CollabClient::document(const std::string& docId) const {
    auto it = docs_.find(docId);
    return it == docs_.end() ? nullptr : it->second;
}

void CollabClient::onConnected() {
    reconnectAttempt_ = 0;
    nlohmann::json auth{
        {"type", "AUTH_JOIN"},
        {"workspaceId", workspaceId_},
        {"inviteToken", inviteToken_},
        {"displayName", displayName_}
    };
    if (!userId_.empty()) {
        auth["userIdHint"] = userId_;
    }
    sendJson(auth.dump());
}

void CollabClient::onDisconnected() {
    authenticated_ = false;
    emit disconnected();
    if (!manualDisconnect_ && autoReconnect_ && !serverUrl_.isEmpty()) {
        ++reconnectAttempt_;
        const int delayMs = std::min(500 * (1 << std::min(reconnectAttempt_ - 1, 4)), 8000);
        emit reconnecting(reconnectAttempt_);
        reconnectTimer_.start(delayMs);
    }
}

void CollabClient::attemptReconnect() {
    if (manualDisconnect_ || serverUrl_.isEmpty()) {
        return;
    }
    socket_->open(serverUrl_);
}

void CollabClient::onTextMessageReceived(const QString& message) {
    const auto j = nlohmann::json::parse(message.toStdString(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        return;
    }
    const std::string type = j.value("type", std::string{});

    if (type == "AUTH_OK") {
        authenticated_ = true;
        userId_ = j.value("userId", std::string{});
        const std::string roleStr = j.value("role", std::string{"viewer"});
        role_ = parseRole(roleStr).value_or(ParticipantRole::Viewer);
        emit authenticated(QString::fromStdString(userId_), QString::fromStdString(roleStr));

        // Re-sync any previously opened documents (reconnect recovery).
        for (const auto& [docId, doc] : docs_) {
            const auto sv = doc->stateVector();
            if (sv.empty()) {
                sendJson(nlohmann::json{
                    {"type", "DOC_OPEN"},
                    {"docId", docId},
                    {"initialContent", pendingInitialContent_[docId]}
                }.dump());
            } else {
                sendJson(nlohmann::json{
                    {"type", "DOC_SYNC_SV"},
                    {"docId", docId},
                    {"stateVectorBase64", encodeBase64(sv)}
                }.dump());
            }
        }
        return;
    }

    if (type == "AUTH_ERROR" || type == "ERROR") {
        emit errorReceived(QString::fromStdString(j.value("code", std::string{})),
                           QString::fromStdString(j.value("message", std::string{})));
        return;
    }

    if (type == "ROLE_CHANGED") {
        if (j.value("targetUserId", std::string{}) == userId_) {
            role_ = parseRole(j.value("role", std::string{"viewer"})).value_or(role_);
        }
        return;
    }

    if (type == "DOC_SYNC_STATE" || type == "DOC_UPDATE") {
        const std::string docId = j.value("docId", std::string{});
        const std::string updateB64 = j.value("updateBase64", std::string{});
        const auto updateBytes = decodeBase64(updateB64);

        auto it = docs_.find(docId);
        if (it == docs_.end()) {
            it = docs_.emplace(docId, std::make_shared<CrdtDocument>()).first;
        }
        std::string err;
        if (!it->second->applyRemoteUpdate(updateBytes, err)) {
            emit errorReceived(QStringLiteral("CRDT_APPLY_FAILED"), QString::fromStdString(err));
            return;
        }
        emit documentTextUpdated(QString::fromStdString(docId),
                                 QString::fromStdString(it->second->text()));
        return;
    }

    if (type == "DOC_SYNC_NEEDED") {
        const std::string docId = j.value("docId", std::string{});
        const std::string serverSvB64 = j.value("stateVectorBase64", std::string{});
        auto it = docs_.find(docId);
        if (it == docs_.end()) {
            return;
        }
        if (role_ == ParticipantRole::Viewer) {
            return;
        }
        const auto serverSv = decodeBase64(serverSvB64);
        const auto diffForServer = it->second->encodeDiffSince(serverSv);
        if (!diffForServer.empty()) {
            sendJson(nlohmann::json{
                {"type", "DOC_UPDATE"},
                {"docId", docId},
                {"updateBase64", encodeBase64(diffForServer)}
            }.dump());
        }
        return;
    }

    if (type == "PRESENCE_UPDATE") {
        CursorPresence pres;
        pres.userId = j.value("userId", std::string{});
        pres.displayName = j.value("displayName", std::string{});
        pres.docId = j.value("docId", std::string{});
        pres.line = j.value("line", 1);
        pres.column = j.value("column", 1);
        pres.selStartLine = j.value("selStartLine", pres.line);
        pres.selStartColumn = j.value("selStartColumn", pres.column);
        pres.selEndLine = j.value("selEndLine", pres.line);
        pres.selEndColumn = j.value("selEndColumn", pres.column);
        emit presenceUpdated(pres);
        return;
    }

    if (type == "PEER_JOINED") {
        emit peerJoined(QString::fromStdString(j.value("userId", std::string{})),
                        QString::fromStdString(j.value("displayName", std::string{})),
                        QString::fromStdString(j.value("role", std::string{})));
        return;
    }

    if (type == "PEER_LEFT") {
        emit peerLeft(QString::fromStdString(j.value("userId", std::string{})),
                      QString::fromStdString(j.value("displayName", std::string{})));
        return;
    }
}

void CollabClient::sendJson(const std::string& jsonText) {
    if (socket_ && socket_->isValid()) {
        socket_->sendTextMessage(QString::fromStdString(jsonText));
    }
}

} // namespace forge::collab
