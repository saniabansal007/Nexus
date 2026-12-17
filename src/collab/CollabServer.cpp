#include "collab/CollabServer.hpp"

#include <QWebSocket>
#include <QWebSocketProtocol>
#include <QWebSocketServer>

namespace forge::collab {

CollabServer::CollabServer(QObject* parent)
    : QObject(parent),
      wsServer_(std::make_unique<QWebSocketServer>(QStringLiteral("FORGE Collab Server"),
                                                   QWebSocketServer::NonSecureMode, this)) {
    sessionManager_.setLogCallback([this](const CollabLogEntry& entry) {
        emit logRecorded(entry);
    });
    connect(wsServer_.get(), &QWebSocketServer::newConnection,
            this, &CollabServer::onNewConnection);
}

CollabServer::~CollabServer() {
    stop();
}

bool CollabServer::start(const QHostAddress& address, quint16 port) {
    if (wsServer_->isListening()) {
        return true;
    }
    if (!wsServer_->listen(address, port)) {
        sessionManager_.recordLog("ERROR", "server_listen_failed", "", "",
                                  wsServer_->errorString().toStdString());
        return false;
    }
    sessionManager_.recordLog("INFO", "server_started", "", "",
                              "Listening on " + url().toString().toStdString());
    return true;
}

void CollabServer::stop() {
    if (!wsServer_->isListening() && clients_.empty()) {
        return;
    }
    auto localClients = std::move(clients_);
    clients_.clear();
    for (const auto& [sock, _] : localClients) {
        if (sock) {
            sock->disconnect(this);
            sock->close();
            sock->deleteLater();
        }
    }
    wsServer_->close();
    sessionManager_.recordLog("INFO", "server_stopped", "", "", "Collaboration server stopped");
}

bool CollabServer::isListening() const noexcept {
    return wsServer_->isListening();
}

quint16 CollabServer::port() const noexcept {
    return wsServer_->serverPort();
}

QUrl CollabServer::url() const {
    return wsServer_->serverUrl();
}

std::size_t CollabServer::connectedClientCount() const noexcept {
    return clients_.size();
}

CollabSessionManager& CollabServer::sessionManager() noexcept {
    return sessionManager_;
}

const CollabSessionManager& CollabServer::sessionManager() const noexcept {
    return sessionManager_;
}

void CollabServer::onNewConnection() {
    while (wsServer_->hasPendingConnections()) {
        QWebSocket* socket = wsServer_->nextPendingConnection();
        if (!socket) {
            continue;
        }
        clients_.emplace(socket, ClientConnection{socket, false, "", "", "",
                                                  ParticipantRole::Viewer});

        connect(socket, &QWebSocket::textMessageReceived,
                this, &CollabServer::onTextMessageReceived);
        connect(socket, &QWebSocket::binaryMessageReceived,
                this, &CollabServer::onBinaryMessageReceived);
        connect(socket, &QWebSocket::disconnected,
                this, &CollabServer::onClientDisconnected);

        sessionManager_.recordLog("INFO", "socket_connected", "", "",
                                  socket->peerAddress().toString().toStdString());
    }
}

void CollabServer::onTextMessageReceived(const QString& message) {
    auto* socket = qobject_cast<QWebSocket*>(sender());
    if (!socket) {
        return;
    }
    auto clientIt = clients_.find(socket);
    if (clientIt == clients_.end()) {
        return;
    }

    nlohmann::json payload;
    std::string valErr;
    const std::string raw = message.toStdString();
    if (!CollabSessionManager::validateIncomingMessage(raw, payload, valErr)) {
        sessionManager_.recordLog("WARN", "invalid_message",
                                  clientIt->second.workspaceId,
                                  clientIt->second.userId, valErr);
        sendError(socket, "INVALID_MESSAGE", valErr);
        return;
    }

    const std::string type = payload["type"].get<std::string>();

    if (!clientIt->second.authenticated) {
        if (type != "AUTH_JOIN") {
            sessionManager_.recordLog("WARN", "unauthenticated_message", "", "",
                                      "Rejected unauthenticated message of type " + type);
            sendError(socket, "UNAUTHENTICATED", "Authenticate with AUTH_JOIN first.");
            return;
        }

        const std::string wsId = payload.value("workspaceId", std::string{});
        const std::string token = payload.value("inviteToken", std::string{});
        const std::string name = payload.value("displayName", std::string{});
        const std::string hint = payload.value("userIdHint", std::string{});

        const auto auth = sessionManager_.authenticateJoin(wsId, token, name, hint);
        if (!auth.ok) {
            sendJson(socket, {
                {"type", "AUTH_ERROR"},
                {"code", auth.errorCode},
                {"message", auth.error}
            });
            socket->close(QWebSocketProtocol::CloseCodePolicyViolated,
                          QString::fromStdString(auth.error));
            return;
        }

        clientIt->second.authenticated = true;
        clientIt->second.workspaceId = auth.workspaceId;
        clientIt->second.userId = auth.userId;
        clientIt->second.displayName = auth.displayName;
        clientIt->second.role = auth.role;

        sendJson(socket, {
            {"type", "AUTH_OK"},
            {"workspaceId", auth.workspaceId},
            {"userId", auth.userId},
            {"displayName", auth.displayName},
            {"role", toString(auth.role)}
        });

        broadcastToWorkspace(auth.workspaceId, {
            {"type", "PEER_JOINED"},
            {"workspaceId", auth.workspaceId},
            {"userId", auth.userId},
            {"displayName", auth.displayName},
            {"role", toString(auth.role)}
        }, socket);
        return;
    }

    auto& conn = clientIt->second;
    if (type == "PING") {
        sendJson(socket, {{"type", "PONG"}});
        return;
    }

    if (type == "ACTION_REQUEST") {
        const std::string actionStr = payload.value("action", std::string{});
        const auto action = parseAction(actionStr);
        if (!action.has_value()) {
            sendError(socket, "INVALID_ACTION", "Unknown action: " + actionStr);
            return;
        }

        std::string authErr;
        if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId, *action, authErr)) {
            sendError(socket, "PERMISSION_DENIED", authErr);
            return;
        }

        sendJson(socket, {
            {"type", "ACTION_ACK"},
            {"action", toString(*action)},
            {"userId", conn.userId}
        });
        return;
    }

    if (type == "CREATE_INVITE") {
        const std::string roleStr = payload.value("role", std::string{"viewer"});
        const auto roleOpt = parseRole(roleStr);
        if (!roleOpt.has_value()) {
            sendError(socket, "INVALID_ROLE", "Invalid role: " + roleStr);
            return;
        }
        const int ttlSeconds = payload.value("ttlSeconds", 300);
        const bool singleUse = payload.value("singleUse", false);
        const auto inv = sessionManager_.createInvitation(
            conn.workspaceId, conn.userId, *roleOpt, std::chrono::seconds(ttlSeconds), singleUse);
        if (!inv.ok) {
            sendError(socket, "PERMISSION_DENIED", inv.error);
            return;
        }
        sendJson(socket, {
            {"type", "INVITE_CREATED"},
            {"token", inv.invitation.token},
            {"role", toString(inv.invitation.role)}
        });
        return;
    }

    if (type == "CHANGE_ROLE") {
        const std::string targetUserId = payload.value("targetUserId", std::string{});
        const std::string roleStr = payload.value("role", std::string{});
        const auto roleOpt = parseRole(roleStr);
        if (!roleOpt.has_value()) {
            sendError(socket, "INVALID_ROLE", "Invalid role: " + roleStr);
            return;
        }
        std::string err;
        if (!sessionManager_.changeRole(conn.workspaceId, conn.userId, targetUserId,
                                        *roleOpt, err)) {
            sendError(socket, "PERMISSION_DENIED", err);
            return;
        }
        for (auto& [_, peer] : clients_) {
            if (peer.authenticated && peer.workspaceId == conn.workspaceId &&
                peer.userId == targetUserId) {
                peer.role = *roleOpt;
            }
        }
        broadcastToWorkspace(conn.workspaceId, {
            {"type", "ROLE_CHANGED"},
            {"workspaceId", conn.workspaceId},
            {"targetUserId", targetUserId},
            {"role", toString(*roleOpt)}
        });
        return;
    }

    sendError(socket, "UNSUPPORTED_MESSAGE", "Unsupported message type: " + type);
}

void CollabServer::onBinaryMessageReceived(const QByteArray&) {
    auto* socket = qobject_cast<QWebSocket*>(sender());
    if (!socket) {
        return;
    }
    sendError(socket, "BINARY_NOT_SUPPORTED",
              "Binary CRDT editing frames are not enabled in this phase.");
}

void CollabServer::onClientDisconnected() {
    auto* socket = qobject_cast<QWebSocket*>(sender());
    if (!socket) {
        return;
    }
    auto it = clients_.find(socket);
    if (it != clients_.end()) {
        const ClientConnection conn = it->second;
        clients_.erase(it);
        if (conn.authenticated) {
            sessionManager_.markDisconnected(conn.workspaceId, conn.userId);
            broadcastToWorkspace(conn.workspaceId, {
                {"type", "PEER_LEFT"},
                {"workspaceId", conn.workspaceId},
                {"userId", conn.userId},
                {"displayName", conn.displayName}
            });
        } else {
            sessionManager_.recordLog("INFO", "unauthenticated_disconnected", "", "",
                                      "Unauthenticated socket closed");
        }
    }
    socket->deleteLater();
}

void CollabServer::sendJson(QWebSocket* socket, const nlohmann::json& payload) {
    if (socket && socket->isValid()) {
        socket->sendTextMessage(QString::fromStdString(payload.dump()));
    }
}

void CollabServer::sendError(QWebSocket* socket, const std::string& code,
                             const std::string& message) {
    sendJson(socket, {
        {"type", "ERROR"},
        {"code", code},
        {"message", message}
    });
}

void CollabServer::broadcastToWorkspace(const std::string& workspaceId,
                                        const nlohmann::json& payload,
                                        QWebSocket* exclude) {
    const QString text = QString::fromStdString(payload.dump());
    for (const auto& [sock, conn] : clients_) {
        if (sock != exclude && conn.authenticated && conn.workspaceId == workspaceId &&
            sock->isValid()) {
            sock->sendTextMessage(text);
        }
    }
}

} // namespace forge::collab
