#include "collab/CollabServer.hpp"

#include <QByteArray>
#include <QWebSocket>
#include <QWebSocketProtocol>
#include <QWebSocketServer>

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
        clients_.emplace(socket, ClientConnection{socket, false, "", "", "", "",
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

    const std::string raw = message.toStdString();
    if (raw.size() > CollabSessionManager::kMaxMessageBytes) {
        sessionManager_.recordLog("WARN", "message_too_large",
                                  clientIt->second.workspaceId,
                                  clientIt->second.userId,
                                  "Rejected oversized WebSocket message");
        sendError(socket, "MESSAGE_TOO_LARGE", "Message exceeds maximum allowed size.");
        return;
    }

    nlohmann::json payload;
    std::string valErr;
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
        clientIt->second.colorHex = auth.colorHex;
        clientIt->second.role = auth.role;

        nlohmann::json membersJson = nlohmann::json::array();
        nlohmann::json manifestJson = nlohmann::json::array();
        if (const auto* wsPtr = sessionManager_.findWorkspace(auth.workspaceId)) {
            for (const auto& [_, member] : wsPtr->members) {
                membersJson.push_back({
                    {"userId", member.userId},
                    {"displayName", member.displayName},
                    {"role", toString(member.role)},
                    {"connected", member.connected},
                    {"colorHex", member.colorHex},
                    {"activeDocId", member.activeDocId}
                });
            }
            for (const auto& [_, entry] : wsPtr->manifestByPath) {
                manifestJson.push_back({
                    {"docId", entry.docId},
                    {"path", entry.path},
                    {"isDirectory", entry.isDirectory},
                    {"version", entry.version}
                });
            }
        }

        sendJson(socket, {
            {"type", "AUTH_OK"},
            {"workspaceId", auth.workspaceId},
            {"userId", auth.userId},
            {"displayName", auth.displayName},
            {"colorHex", auth.colorHex},
            {"role", toString(auth.role)},
            {"members", membersJson},
            {"manifest", manifestJson}
        });

        broadcastToWorkspace(auth.workspaceId, {
            {"type", "PEER_JOINED"},
            {"workspaceId", auth.workspaceId},
            {"userId", auth.userId},
            {"displayName", auth.displayName},
            {"colorHex", auth.colorHex},
            {"connected", true},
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

    if (type == "DOC_OPEN") {
        const std::string docId = payload.value("docId", std::string{});
        const std::string initialContent = payload.value("initialContent", std::string{});
        std::string err;
        const auto doc = sessionManager_.getOrCreateDocument(
            conn.workspaceId, conn.userId, docId, initialContent, err);
        if (!doc) {
            sendError(socket, "PERMISSION_DENIED", err);
            return;
        }
        const auto snapshot = doc->encodeSnapshot();
        const auto sv = doc->stateVector();
        sendJson(socket, {
            {"type", "DOC_SYNC_STATE"},
            {"docId", docId},
            {"updateBase64", encodeBase64(snapshot)},
            {"stateVectorBase64", encodeBase64(sv)}
        });
        for (const auto& [key, pres] : presences_) {
            if (pres.userId != conn.userId && pres.docId == docId &&
                key.rfind(conn.workspaceId + ":", 0) == 0) {
                sendJson(socket, {
                    {"type", "PRESENCE_UPDATE"},
                    {"userId", pres.userId},
                    {"displayName", pres.displayName},
                    {"docId", pres.docId},
                    {"line", pres.line},
                    {"column", pres.column},
                    {"selStartLine", pres.selStartLine},
                    {"selStartColumn", pres.selStartColumn},
                    {"selEndLine", pres.selEndLine},
                    {"selEndColumn", pres.selEndColumn}
                });
            }
        }
        return;
    }

    if (type == "DOC_SYNC_SV") {
        const std::string docId = payload.value("docId", std::string{});
        const std::string clientSvB64 = payload.value("stateVectorBase64", std::string{});
        std::string err;
        if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId,
                                             CollabAction::ReadWorkspace, err)) {
            sendError(socket, "PERMISSION_DENIED", err);
            return;
        }
        const auto doc = sessionManager_.findDocument(conn.workspaceId, docId);
        if (!doc) {
            sendError(socket, "DOC_NOT_FOUND", "Document not open in workspace: " + docId);
            return;
        }
        const auto clientSv = decodeBase64(clientSvB64);
        const auto missingForClient = doc->encodeDiffSince(clientSv);
        const auto serverSv = doc->stateVector();
        if (!missingForClient.empty()) {
            sendJson(socket, {
                {"type", "DOC_UPDATE"},
                {"docId", docId},
                {"updateBase64", encodeBase64(missingForClient)},
                {"authorUserId", "server"}
            });
        }
        sendJson(socket, {
            {"type", "DOC_SYNC_NEEDED"},
            {"docId", docId},
            {"stateVectorBase64", encodeBase64(serverSv)}
        });
        return;
    }

    if (type == "DOC_UPDATE") {
        const std::string docId = payload.value("docId", std::string{});
        const std::string updateB64 = payload.value("updateBase64", std::string{});
        const auto updateBytes = decodeBase64(updateB64);
        std::string err;
        if (!sessionManager_.applyDocumentUpdate(conn.workspaceId, conn.userId, docId,
                                                 updateBytes, err)) {
            sendError(socket, "PERMISSION_DENIED", err);
            return;
        }
        broadcastToWorkspace(conn.workspaceId, {
            {"type", "DOC_UPDATE"},
            {"docId", docId},
            {"updateBase64", updateB64},
            {"authorUserId", conn.userId}
        }, socket);
        return;
    }

    if (type == "PRESENCE_UPDATE") {
        std::string err;
        if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId,
                                             CollabAction::ReadWorkspace, err)) {
            sendError(socket, "PERMISSION_DENIED", err);
            return;
        }
        CursorPresence pres;
        pres.userId = conn.userId;
        pres.displayName = conn.displayName;
        pres.colorHex = conn.colorHex;
        pres.docId = payload.value("docId", std::string{});
        pres.line = payload.value("line", 1);
        pres.column = payload.value("column", 1);
        pres.selStartLine = payload.value("selStartLine", pres.line);
        pres.selStartColumn = payload.value("selStartColumn", pres.column);
        pres.selEndLine = payload.value("selEndLine", pres.line);
        pres.selEndColumn = payload.value("selEndColumn", pres.column);

        presences_[conn.workspaceId + ":" + conn.userId] = pres;

        broadcastToWorkspace(conn.workspaceId, {
            {"type", "PRESENCE_UPDATE"},
            {"userId", pres.userId},
            {"displayName", pres.displayName},
            {"colorHex", pres.colorHex},
            {"docId", pres.docId},
            {"line", pres.line},
            {"column", pres.column},
            {"selStartLine", pres.selStartLine},
            {"selStartColumn", pres.selStartColumn},
            {"selEndLine", pres.selEndLine},
            {"selEndColumn", pres.selEndColumn}
        }, socket);
        return;
    }

    if (type == "FILE_OP_REQUEST") {
        const std::string kindStr = payload.value("kind", std::string{});
        const auto kindOpt = parseFileOpKind(kindStr);
        if (!kindOpt.has_value()) {
            sendError(socket, "INVALID_FILE_OP", "Unknown file operation kind: " + kindStr);
            return;
        }
        const std::string path = payload.value("path", std::string{});
        const std::string newPath = payload.value("newPath", std::string{});
        std::optional<std::uint64_t> expectedVersion;
        if (payload.contains("expectedVersion") && payload["expectedVersion"].is_number_unsigned()) {
            expectedVersion = payload["expectedVersion"].get<std::uint64_t>();
        }

        CollabFileOp op;
        std::string errCode;
        std::string errMsg;
        if (!sessionManager_.applyFileOp(conn.workspaceId, conn.userId, *kindOpt,
                                         path, newPath, expectedVersion,
                                         op, errCode, errMsg)) {
            sendError(socket, errCode, errMsg);
            return;
        }

        broadcastToWorkspace(conn.workspaceId, {
            {"type", "FILE_OP_COMMITTED"},
            {"seq", op.seq},
            {"kind", toString(op.kind)},
            {"docId", op.docId},
            {"path", op.path},
            {"newPath", op.newPath},
            {"version", op.version},
            {"authorUserId", op.authorUserId}
        });
        return;
    }

    if (type == "ACTIVE_FILE_UPDATE") {
        const std::string docId = payload.value("docId", std::string{});
        std::string err;
        if (!sessionManager_.setActiveDocument(conn.workspaceId, conn.userId, docId, err)) {
            sendError(socket, "PERMISSION_DENIED", err);
            return;
        }
        broadcastToWorkspace(conn.workspaceId, {
            {"type", "ACTIVE_FILE_CHANGED"},
            {"userId", conn.userId},
            {"displayName", conn.displayName},
            {"colorHex", conn.colorHex},
            {"docId", docId}
        }, socket);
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
            presences_.erase(conn.workspaceId + ":" + conn.userId);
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
