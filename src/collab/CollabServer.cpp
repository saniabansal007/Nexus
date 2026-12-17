#include "collab/CollabServer.hpp"
#include "execution/GccClangBuildService.hpp"
#include "execution/WorkerExecutionService.hpp"

#include <QByteArray>
#include <QMetaObject>
#include <QWebSocket>
#include <QWebSocketProtocol>
#include <QWebSocketServer>
#include <algorithm>
#include <fstream>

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

std::string sanitizeDebugFilePath(const std::filesystem::path& wsRoot, std::string_view rawPath) {
    if (rawPath.empty()) {
        return {};
    }
    constexpr std::string_view kSandboxPrefix = "/workspace/";
    if (rawPath.rfind(kSandboxPrefix, 0) == 0) {
        return std::string(rawPath.substr(kSandboxPrefix.size()));
    }
    if (rawPath == "/workspace") {
        return ".";
    }
    if (!wsRoot.empty()) {
        std::error_code ec;
        const auto rel = std::filesystem::relative(std::filesystem::path(rawPath), wsRoot, ec);
        if (!ec && !rel.empty() && rel.string().rfind("..", 0) != 0) {
            return rel.generic_string();
        }
    }
    if (rawPath.front() == '/') {
        return "<external>";
    }
    return std::string(rawPath);
}

} // namespace

CollabServer::CollabServer(QObject* parent)
    : QObject(parent),
      wsServer_(std::make_unique<QWebSocketServer>(QStringLiteral("FORGE Collab Server"),
                                                   QWebSocketServer::NonSecureMode, this)),
      buildService_(std::make_unique<forge::execution::GccClangBuildService>()),
      executionService_(std::make_unique<forge::execution::WorkerExecutionService>(
          FORGE_EXECD_PATH)) {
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
    for (auto& [wsId, dbg] : activeDebugSessions_) {
        if (dbg.adapter) {
            dbg.adapter->stopSession();
        }
        if (!dbg.tempExePath.empty()) {
            std::error_code ec;
            std::filesystem::remove(dbg.tempExePath, ec);
        }
    }
    activeDebugSessions_.clear();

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

        if (auto dbgIt = activeDebugSessions_.find(auth.workspaceId);
            dbgIt != activeDebugSessions_.end()) {
            sendJson(socket, serializeDebugState(dbgIt->second));
        }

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

    if (type == "EXEC_START_REQUEST") {
        handleExecStartRequest(conn, socket, payload);
        return;
    }

    if (type == "EXEC_CANCEL_REQUEST") {
        handleExecCancelRequest(conn, socket);
        return;
    }

    if (type == "DEBUG_START_REQUEST") {
        handleDebugStartRequest(conn, socket, payload);
        return;
    }

    if (type == "DEBUG_STOP_REQUEST") {
        handleDebugStopRequest(conn, socket);
        return;
    }

    if (type == "DEBUG_TRANSFER_CONTROL") {
        handleDebugTransferControl(conn, socket, payload);
        return;
    }

    if (type == "DEBUG_CONTROL_ACTION") {
        handleDebugControlAction(conn, socket, payload);
        return;
    }

    if (type == "DEBUG_BREAKPOINT_OP") {
        handleDebugBreakpointOp(conn, socket, payload);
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
            if (auto jobIt = activeSharedJobs_.find(conn.workspaceId);
                jobIt != activeSharedJobs_.end() &&
                jobIt->second.initiatorUserId == conn.userId) {
                cancelActiveJobForWorkspace(conn.workspaceId,
                                            "Cancelled because initiator disconnected.");
            }
            if (auto dbgIt = activeDebugSessions_.find(conn.workspaceId);
                dbgIt != activeDebugSessions_.end()) {
                auto& dbg = dbgIt->second;
                if (conn.userId == dbg.hostUserId) {
                    stopDebugSessionForWorkspace(
                        conn.workspaceId,
                        "Debug session stopped because workspace host disconnected.");
                } else if (conn.userId == dbg.controllerUserId) {
                    // Revoke control from disconnected controller and return to connected host,
                    // or stop the debugged process if host is not connected.
                    bool hostConnected = false;
                    std::string hostName;
                    for (const auto& [sock, peer] : clients_) {
                        if (peer.authenticated && peer.workspaceId == conn.workspaceId &&
                            peer.userId == dbg.hostUserId && sock && sock->isValid()) {
                            hostConnected = true;
                            hostName = peer.displayName;
                            break;
                        }
                    }
                    if (hostConnected) {
                        dbg.controllerUserId = dbg.hostUserId;
                        dbg.controllerName = hostName;
                        dbg.summary = "Control automatically returned to host after " +
                                      conn.displayName + " disconnected.";
                        sessionManager_.recordLog("WARN", "debug_control_revoked",
                                                  conn.workspaceId, conn.userId, dbg.summary);
                        broadcastSharedDebugState(dbg);
                    } else {
                        stopDebugSessionForWorkspace(
                            conn.workspaceId,
                            "Debug session stopped because controller disconnected and host is offline.");
                    }
                }
            }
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

void CollabServer::handleExecStartRequest(const ClientConnection& conn,
                                          QWebSocket* socket,
                                          const nlohmann::json& payload) {
    std::string authErr;
    if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId,
                                         CollabAction::ExecuteCode, authErr)) {
        sendError(socket, "PERMISSION_DENIED", authErr);
        return;
    }

    if (activeSharedJobs_.contains(conn.workspaceId)) {
        const auto& existing = activeSharedJobs_.at(conn.workspaceId);
        sendError(socket, "EXECUTION_BUSY",
                  "Workspace permits only one active shared run at a time (job #" +
                      std::to_string(existing.jobId) + " is active).");
        return;
    }

    const std::string sourcePath = payload.value("sourcePath", std::string{});
    if (!CollabSessionManager::isSafeRelativePath(sourcePath)) {
        sendError(socket, "INVALID_PATH", "Invalid workspace-relative source path: " + sourcePath);
        return;
    }

    const auto* wsPtr = sessionManager_.findWorkspace(conn.workspaceId);
    if (!wsPtr || wsPtr->hostWorkspaceRoot.empty()) {
        sendError(socket, "EXECUTION_UNAVAILABLE",
                  "Workspace root directory is not configured on the collaboration host.");
        return;
    }

    const std::filesystem::path wsRoot = wsPtr->hostWorkspaceRoot;
    const std::filesystem::path absSource = wsRoot / std::filesystem::path(sourcePath);

    // Materialize latest shared CRDT document content if open in the session.
    if (const auto crdtDoc = sessionManager_.findDocument(conn.workspaceId, sourcePath)) {
        std::error_code ec;
        std::filesystem::create_directories(absSource.parent_path(), ec);
        std::ofstream out(absSource, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            out << crdtDoc->text();
        }
    }

    std::error_code ec;
    if (!std::filesystem::is_regular_file(absSource, ec)) {
        sendError(socket, "INVALID_PATH", "Source file does not exist in workspace: " + sourcePath);
        return;
    }

    const int rawTimeout = payload.value("timeoutMs", 5000);
    const int clampedTimeout = std::clamp(rawTimeout, 1000, 15000);

    ActiveSharedJob job;
    job.jobId = nextExecJobId_++;
    job.workspaceId = conn.workspaceId;
    job.initiatorUserId = conn.userId;
    job.initiatorName = conn.displayName;
    job.sourcePath = sourcePath;
    job.building = true;
    activeSharedJobs_[conn.workspaceId] = job;

    sessionManager_.recordLog("INFO", "shared_exec_started", conn.workspaceId, conn.userId,
                              "Started shared execution #" + std::to_string(job.jobId) +
                                  " for " + sourcePath);
    broadcastSharedExecState(job, "BUILDING");

    forge::execution::BuildRequest buildReq;
    buildReq.jobId = job.jobId;
    buildReq.workspaceRoot = wsRoot;
    buildReq.sourceFiles = {absSource};
    buildReq.outputBinary =
        std::filesystem::path("build") / ("collab_job_" + std::to_string(job.jobId));
    buildReq.cppStandard = "c++20";
    buildReq.debugSymbols = false;
    buildReq.enableSandbox = true;

    forge::execution::BuildCallbacks buildCb;
    buildCb.onCompilerOutput = [this, wsId = conn.workspaceId, jid = job.jobId](
                                   forge::execution::JobId, std::string_view chunk) {
        const std::string text(chunk);
        QMetaObject::invokeMethod(
            this,
            [this, wsId, jid, text]() {
                if (!activeSharedJobs_.contains(wsId)) {
                    return;
                }
                broadcastToWorkspace(wsId, {
                    {"type", "SHARED_EXEC_OUTPUT"},
                    {"jobId", jid},
                    {"stream", "build"},
                    {"chunk", text}
                });
            },
            Qt::QueuedConnection);
    };
    buildCb.onCompleted = [this, wsId = conn.workspaceId, wsRoot, clampedTimeout](
                              const forge::execution::BuildResult& result) {
        QMetaObject::invokeMethod(
            this,
            [this, wsId, wsRoot, clampedTimeout, result]() {
                auto jobIt = activeSharedJobs_.find(wsId);
                if (jobIt == activeSharedJobs_.end()) {
                    return;
                }
                auto& activeJob = jobIt->second;
                activeJob.building = false;

                if (activeJob.cancelRequested ||
                    result.metadata.finalState != forge::execution::JobState::Completed) {
                    const bool wasCancelled =
                        activeJob.cancelRequested ||
                        result.metadata.finalState == forge::execution::JobState::Cancelled;
                    const std::string finalState = wasCancelled ? "CANCELLED" : "FAILED";
                    const std::string summary =
                        wasCancelled
                            ? (activeJob.cancelReason.empty() ? "Build cancelled" : activeJob.cancelReason)
                            : ("Build failed (exit " +
                               std::to_string(result.metadata.exitStatus.exitCode) + ")");
                    ActiveSharedJob finishedCopy = activeJob;
                    activeSharedJobs_.erase(jobIt);
                    broadcastSharedExecFinished(finishedCopy, finalState,
                                                result.metadata.exitStatus.exitCode,
                                                result.metadata.exitStatus.termSignal,
                                                false, wasCancelled, summary);
                    return;
                }

                activeJob.running = true;
                broadcastSharedExecState(activeJob, "RUNNING");

                forge::execution::ExecutionRequest execReq;
                execReq.jobId = activeJob.jobId;
                execReq.workspaceRoot = wsRoot;
                execReq.executablePath = result.outputBinary;
                execReq.workingDirectory = wsRoot;
                execReq.limits.timeout = std::chrono::milliseconds(clampedTimeout);
                execReq.limits.maxTotalOutputBytes = 256 * 1024;
                execReq.limits.maxMemoryBytes = 256ULL * 1024ULL * 1024ULL;
                execReq.limits.maxCpuSeconds = 10;

                forge::execution::ExecutionCallbacks execCb;
                execCb.onStdout = [this, wsId, jid = activeJob.jobId](
                                      forge::execution::JobId, std::string_view chunk) {
                    const std::string text(chunk);
                    QMetaObject::invokeMethod(
                        this,
                        [this, wsId, jid, text]() {
                            broadcastToWorkspace(wsId, {
                                {"type", "SHARED_EXEC_OUTPUT"},
                                {"jobId", jid},
                                {"stream", "stdout"},
                                {"chunk", text}
                            });
                        },
                        Qt::QueuedConnection);
                };
                execCb.onStderr = [this, wsId, jid = activeJob.jobId](
                                      forge::execution::JobId, std::string_view chunk) {
                    const std::string text(chunk);
                    QMetaObject::invokeMethod(
                        this,
                        [this, wsId, jid, text]() {
                            broadcastToWorkspace(wsId, {
                                {"type", "SHARED_EXEC_OUTPUT"},
                                {"jobId", jid},
                                {"stream", "stderr"},
                                {"chunk", text}
                            });
                        },
                        Qt::QueuedConnection);
                };
                execCb.onCompleted = [this, wsId](const forge::execution::ExecutionResult& execRes) {
                    QMetaObject::invokeMethod(
                        this,
                        [this, wsId, execRes]() {
                            auto it = activeSharedJobs_.find(wsId);
                            if (it == activeSharedJobs_.end()) {
                                return;
                            }
                            ActiveSharedJob finished = it->second;
                            activeSharedJobs_.erase(it);

                            const bool cancelled =
                                finished.cancelRequested ||
                                execRes.metadata.finalState == forge::execution::JobState::Cancelled;
                            const bool timedOut =
                                execRes.metadata.finalState == forge::execution::JobState::TimedOut ||
                                execRes.metadata.exitStatus.timedOut;
                            std::string stateStr = "COMPLETED";
                            if (cancelled) {
                                stateStr = "CANCELLED";
                            } else if (timedOut) {
                                stateStr = "TIMED_OUT";
                            } else if (execRes.metadata.finalState == forge::execution::JobState::Failed ||
                                       execRes.metadata.exitStatus.exitCode != 0 ||
                                       execRes.metadata.exitStatus.termSignal != 0) {
                                stateStr = "FAILED";
                            }
                            std::string summary;
                            if (cancelled) {
                                summary = finished.cancelReason.empty() ? "Execution cancelled"
                                                                        : finished.cancelReason;
                            } else if (timedOut) {
                                summary = "Execution timed out";
                            } else {
                                summary = "Exited with code " +
                                          std::to_string(execRes.metadata.exitStatus.exitCode);
                            }
                            broadcastSharedExecFinished(
                                finished, stateStr,
                                execRes.metadata.exitStatus.exitCode,
                                execRes.metadata.exitStatus.termSignal,
                                timedOut, cancelled, summary);
                        },
                        Qt::QueuedConnection);
                };

                std::string execErr;
                if (!executionService_->startExecution(execReq, std::move(execCb), execErr)) {
                    ActiveSharedJob failedCopy = activeJob;
                    activeSharedJobs_.erase(jobIt);
                    broadcastSharedExecFinished(failedCopy, "FAILED", -1, 0, false, false,
                                                execErr);
                }
            },
            Qt::QueuedConnection);
    };

    std::string buildErr;
    if (!buildService_->startBuild(buildReq, std::move(buildCb), buildErr)) {
        ActiveSharedJob failedCopy = activeSharedJobs_[conn.workspaceId];
        activeSharedJobs_.erase(conn.workspaceId);
        broadcastSharedExecFinished(failedCopy, "FAILED", -1, 0, false, false, buildErr);
    }
}

void CollabServer::handleExecCancelRequest(const ClientConnection& conn, QWebSocket* socket) {
    std::string authErr;
    if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId,
                                         CollabAction::ExecuteCode, authErr)) {
        sendError(socket, "PERMISSION_DENIED", authErr);
        return;
    }
    if (!activeSharedJobs_.contains(conn.workspaceId)) {
        sendError(socket, "NO_ACTIVE_EXECUTION", "No active shared execution in this workspace.");
        return;
    }
    cancelActiveJobForWorkspace(conn.workspaceId,
                                "Cancelled by " + conn.displayName);
}

void CollabServer::cancelActiveJobForWorkspace(const std::string& workspaceId,
                                               const std::string& reason) {
    auto it = activeSharedJobs_.find(workspaceId);
    if (it == activeSharedJobs_.end()) {
        return;
    }
    it->second.cancelRequested = true;
    it->second.cancelReason = reason;
    if (it->second.building) {
        buildService_->cancelBuild(it->second.jobId);
    }
    if (it->second.running) {
        executionService_->cancelExecution(it->second.jobId);
    }
    sessionManager_.recordLog("INFO", "shared_exec_cancelled", workspaceId,
                              it->second.initiatorUserId, reason);
}

void CollabServer::broadcastSharedExecState(const ActiveSharedJob& job,
                                            const std::string& state) {
    broadcastToWorkspace(job.workspaceId, {
        {"type", "SHARED_EXEC_STATE"},
        {"jobId", job.jobId},
        {"workspaceId", job.workspaceId},
        {"initiatorUserId", job.initiatorUserId},
        {"initiatorName", job.initiatorName},
        {"sourcePath", job.sourcePath},
        {"state", state},
        {"policy", "single_active_job"}
    });
}

void CollabServer::broadcastSharedExecFinished(const ActiveSharedJob& job,
                                               const std::string& state,
                                               int exitCode,
                                               int termSignal,
                                               bool timedOut,
                                               bool cancelled,
                                               const std::string& summary) {
    sessionManager_.recordLog("INFO", "shared_exec_finished", job.workspaceId,
                              job.initiatorUserId, state + ": " + summary);
    broadcastToWorkspace(job.workspaceId, {
        {"type", "SHARED_EXEC_FINISHED"},
        {"jobId", job.jobId},
        {"workspaceId", job.workspaceId},
        {"initiatorUserId", job.initiatorUserId},
        {"initiatorName", job.initiatorName},
        {"sourcePath", job.sourcePath},
        {"state", state},
        {"exitCode", exitCode},
        {"termSignal", termSignal},
        {"timedOut", timedOut},
        {"cancelled", cancelled},
        {"summary", summary}
    });
}

void CollabServer::handleDebugStartRequest(const ClientConnection& conn,
                                           QWebSocket* socket,
                                           const nlohmann::json& payload) {
    std::string authErr;
    if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId,
                                         CollabAction::DebugCode, authErr)) {
        sendError(socket, "PERMISSION_DENIED", authErr);
        return;
    }
    if (conn.role != ParticipantRole::Host) {
        sessionManager_.recordLog("WARN", "debug_start_denied", conn.workspaceId, conn.userId,
                                  "Only workspace Host may start a shared debug session.");
        sendError(socket, "PERMISSION_DENIED",
                  "Only the workspace Host may start a shared debug session.");
        return;
    }

    if (activeDebugSessions_.contains(conn.workspaceId)) {
        sendError(socket, "DEBUG_BUSY",
                  "A shared debug session is already active in this workspace.");
        return;
    }

    const std::string sourcePath = payload.value("sourcePath", std::string{});
    if (!CollabSessionManager::isSafeRelativePath(sourcePath)) {
        sendError(socket, "INVALID_PATH", "Invalid workspace-relative source path: " + sourcePath);
        return;
    }

    const auto* wsPtr = sessionManager_.findWorkspace(conn.workspaceId);
    if (!wsPtr || wsPtr->hostWorkspaceRoot.empty()) {
        sendError(socket, "DEBUG_UNAVAILABLE",
                  "Workspace root directory is not configured on the collaboration host.");
        return;
    }

    const std::filesystem::path wsRoot = wsPtr->hostWorkspaceRoot;
    const std::filesystem::path absSource = wsRoot / std::filesystem::path(sourcePath);

    if (const auto crdtDoc = sessionManager_.findDocument(conn.workspaceId, sourcePath)) {
        std::error_code ec;
        std::filesystem::create_directories(absSource.parent_path(), ec);
        std::ofstream out(absSource, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            const std::string text = crdtDoc->text();
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
        }
    }

    std::error_code fsEc;
    if (!std::filesystem::exists(absSource, fsEc)) {
        sendError(socket, "INVALID_PATH", "Source file not found in workspace: " + sourcePath);
        return;
    }

    const std::uint64_t sessionId = nextDebugSessionId_++;
    const std::filesystem::path relOutputBinary =
        std::filesystem::path("build") / ("collab_debug_" + std::to_string(sessionId));
    const std::filesystem::path exePath = wsRoot / relOutputBinary;

    std::vector<forge::debugger::BreakpointSpec> initialBps;
    if (payload.contains("breakpoints") && payload["breakpoints"].is_array()) {
        for (const auto& bpJson : payload["breakpoints"]) {
            if (!bpJson.is_object()) {
                continue;
            }
            const std::string bpFile = bpJson.value("file", std::string{});
            const std::uint32_t bpLine = bpJson.value("line", std::uint32_t{0});
            if (CollabSessionManager::isSafeRelativePath(bpFile) && bpLine >= 1) {
                initialBps.push_back(forge::debugger::BreakpointSpec{
                    "/workspace/" + bpFile, bpLine, true});
            }
        }
    }

    ActiveSharedDebugSession session;
    session.sessionId = sessionId;
    session.workspaceId = conn.workspaceId;
    session.hostUserId = conn.userId;
    session.controllerUserId = conn.userId;
    session.controllerName = conn.displayName;
    session.sourcePath = sourcePath;
    session.wsRoot = wsRoot;
    session.tempExePath = exePath;
    session.state = "Building";
    session.summary = "Building with debug symbols (-g) for shared debug session...";
    activeDebugSessions_.emplace(conn.workspaceId, std::move(session));

    const auto& active = activeDebugSessions_.at(conn.workspaceId);
    sessionManager_.recordLog("INFO", "shared_debug_started", conn.workspaceId, conn.userId,
                              "Session #" + std::to_string(sessionId) + " on " + sourcePath);
    broadcastSharedDebugState(active);

    forge::execution::BuildRequest buildReq;
    buildReq.jobId = nextExecJobId_++;
    buildReq.workspaceRoot = wsRoot;
    buildReq.sourceFiles = {absSource};
    buildReq.outputBinary = relOutputBinary;
    buildReq.cppStandard = "c++20";
    buildReq.debugSymbols = true;
    buildReq.enableSandbox = true;

    const std::string wsId = conn.workspaceId;
    std::string buildStartErr;
    forge::execution::BuildCallbacks buildCb;
    buildCb.onCompleted =
        [this, wsId, sessionId, initialBps](const forge::execution::BuildResult& buildRes) {
            QMetaObject::invokeMethod(
                this,
                [this, wsId, sessionId, initialBps, buildRes]() {
                    auto dbgIt = activeDebugSessions_.find(wsId);
                    if (dbgIt == activeDebugSessions_.end() ||
                        dbgIt->second.sessionId != sessionId) {
                        return;
                    }
                    auto& dbg = dbgIt->second;
                    if (buildRes.metadata.finalState != forge::execution::JobState::Completed) {
                        dbg.state = "Failed";
                        dbg.summary = "Debug build failed (exit " +
                                      std::to_string(buildRes.metadata.exitStatus.exitCode) + ").";
                        broadcastSharedDebugState(dbg);
                        activeDebugSessions_.erase(dbgIt);
                        return;
                    }

                    dbg.adapter = std::make_unique<forge::debugger::GdbMiAdapter>();
                    forge::debugger::DebugSessionConfig cfg;
                    cfg.gdbPath = "gdb";
                    cfg.executablePath = dbg.tempExePath.string();
                    cfg.workingDirectory = dbg.wsRoot.string();
                    cfg.initialBreakpoints = initialBps;
                    cfg.useSandbox = true;
                    cfg.workerExecutable = FORGE_DEBUGD_PATH;
                    cfg.workspaceRoot = dbg.wsRoot.string();

                    forge::debugger::DebuggerCallbacks cbs;
                    cbs.onStateChanged = [this, wsId, sessionId](
                                             forge::debugger::DebuggerState st,
                                             forge::debugger::DebuggerState) {
                        QMetaObject::invokeMethod(
                            this,
                            [this, wsId, sessionId, st]() {
                                auto it = activeDebugSessions_.find(wsId);
                                if (it == activeDebugSessions_.end() ||
                                    it->second.sessionId != sessionId) {
                                    return;
                                }
                                auto& d = it->second;
                                d.state = forge::debugger::toString(st);
                                if (st == forge::debugger::DebuggerState::Ready &&
                                    !d.initialRunIssued && d.adapter) {
                                    d.initialRunIssued = true;
                                    std::string runErr;
                                    (void)d.adapter->runTarget(runErr);
                                } else if (st == forge::debugger::DebuggerState::Paused &&
                                           d.adapter) {
                                    std::string qErr;
                                    (void)d.adapter->requestCallStack(qErr);
                                    (void)d.adapter->requestLocals(0, qErr);
                                }
                                broadcastSharedDebugState(d);
                            },
                            Qt::QueuedConnection);
                    };

                    cbs.onLocationChanged =
                        [this, wsId, sessionId](const forge::debugger::DebugFrameLocation& loc) {
                            QMetaObject::invokeMethod(
                                this,
                                [this, wsId, sessionId, loc]() {
                                    auto it = activeDebugSessions_.find(wsId);
                                    if (it == activeDebugSessions_.end() ||
                                        it->second.sessionId != sessionId) {
                                        return;
                                    }
                                    auto& d = it->second;
                                    d.currentFile = sanitizeDebugFilePath(d.wsRoot, loc.file);
                                    d.currentLine = loc.line;
                                    d.currentFunction = loc.function;
                                    broadcastSharedDebugState(d);
                                },
                                Qt::QueuedConnection);
                        };

                    cbs.onCallStackUpdated =
                        [this, wsId, sessionId](const std::vector<forge::debugger::StackFrame>& frames) {
                            QMetaObject::invokeMethod(
                                this,
                                [this, wsId, sessionId, frames]() {
                                    auto it = activeDebugSessions_.find(wsId);
                                    if (it == activeDebugSessions_.end() ||
                                        it->second.sessionId != sessionId) {
                                        return;
                                    }
                                    auto& d = it->second;
                                    d.stack.clear();
                                    for (const auto& f : frames) {
                                        d.stack.push_back(SharedDebugFrame{
                                            f.level, f.function,
                                            sanitizeDebugFilePath(d.wsRoot, f.file), f.line});
                                    }
                                    broadcastSharedDebugState(d);
                                },
                                Qt::QueuedConnection);
                        };

                    cbs.onLocalsUpdated =
                        [this, wsId, sessionId](const std::vector<forge::debugger::VariableEntry>& vars) {
                            QMetaObject::invokeMethod(
                                this,
                                [this, wsId, sessionId, vars]() {
                                    auto it = activeDebugSessions_.find(wsId);
                                    if (it == activeDebugSessions_.end() ||
                                        it->second.sessionId != sessionId) {
                                        return;
                                    }
                                    auto& d = it->second;
                                    d.locals.clear();
                                    for (const auto& v : vars) {
                                        d.locals.push_back(SharedDebugVar{
                                            v.name, v.type, v.value, v.unavailable, v.truncated});
                                    }
                                    broadcastSharedDebugState(d);
                                },
                                Qt::QueuedConnection);
                        };

                    cbs.onError = [this, wsId, sessionId](const forge::debugger::DebuggerError& err) {
                        QMetaObject::invokeMethod(
                            this,
                            [this, wsId, sessionId, err]() {
                                auto it = activeDebugSessions_.find(wsId);
                                if (it == activeDebugSessions_.end() ||
                                    it->second.sessionId != sessionId) {
                                    return;
                                }
                                it->second.summary = err.message;
                                broadcastSharedDebugState(it->second);
                            },
                            Qt::QueuedConnection);
                    };

                    cbs.onSessionEnded =
                        [this, wsId, sessionId](int exitCode, int termSignal) {
                            QMetaObject::invokeMethod(
                                this,
                                [this, wsId, sessionId, exitCode, termSignal]() {
                                    auto it = activeDebugSessions_.find(wsId);
                                    if (it == activeDebugSessions_.end() ||
                                        it->second.sessionId != sessionId) {
                                        return;
                                    }
                                    auto& d = it->second;
                                    d.state = "Stopped";
                                    d.summary = "Debug session ended (exit=" +
                                                std::to_string(exitCode) +
                                                ", sig=" + std::to_string(termSignal) + ")";
                                    broadcastSharedDebugState(d);
                                    std::error_code rmEc;
                                    std::filesystem::remove(d.tempExePath, rmEc);
                                    activeDebugSessions_.erase(it);
                                },
                                Qt::QueuedConnection);
                        };

                    std::string startErr;
                    if (!dbg.adapter->startSession(cfg, std::move(cbs), startErr)) {
                        dbg.state = "Failed";
                        dbg.summary = "Sandboxed debugger failed to start: " + startErr;
                        broadcastSharedDebugState(dbg);
                        std::error_code rmEc;
                        std::filesystem::remove(dbg.tempExePath, rmEc);
                        activeDebugSessions_.erase(dbgIt);
                    } else {
                        dbg.state = "Starting";
                        dbg.summary = "Sandboxed GDB/MI session starting (forge-debugd).";
                        broadcastSharedDebugState(dbg);
                    }
                },
                Qt::QueuedConnection);
        };

    const bool buildStarted = buildService_->startBuild(buildReq, buildCb, buildStartErr);

    if (!buildStarted) {
        activeDebugSessions_.erase(conn.workspaceId);
        sendError(socket, "DEBUG_START_FAILED", buildStartErr);
    }
}

void CollabServer::handleDebugStopRequest(const ClientConnection& conn, QWebSocket* socket) {
    std::string authErr;
    if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId,
                                         CollabAction::DebugCode, authErr)) {
        sendError(socket, "PERMISSION_DENIED", authErr);
        return;
    }
    auto it = activeDebugSessions_.find(conn.workspaceId);
    if (it == activeDebugSessions_.end()) {
        sendError(socket, "NO_ACTIVE_DEBUG", "No active shared debug session.");
        return;
    }
    if (conn.role != ParticipantRole::Host && conn.userId != it->second.controllerUserId) {
        sendError(socket, "PERMISSION_DENIED",
                  "Only the active debug controller or Host may stop the debug session.");
        return;
    }
    stopDebugSessionForWorkspace(conn.workspaceId,
                                 "Debug session stopped by " + conn.displayName + ".");
}

void CollabServer::handleDebugTransferControl(const ClientConnection& conn,
                                              QWebSocket* socket,
                                              const nlohmann::json& payload) {
    std::string authErr;
    if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId,
                                         CollabAction::DebugCode, authErr)) {
        sendError(socket, "PERMISSION_DENIED", authErr);
        return;
    }
    auto it = activeDebugSessions_.find(conn.workspaceId);
    if (it == activeDebugSessions_.end()) {
        sendError(socket, "NO_ACTIVE_DEBUG", "No active shared debug session.");
        return;
    }
    auto& dbg = it->second;
    if (conn.role != ParticipantRole::Host && conn.userId != dbg.controllerUserId) {
        sendError(socket, "PERMISSION_DENIED",
                  "Only the Host or current debug controller may transfer debug control.");
        return;
    }

    const std::string targetUserId = payload.value("targetUserId", std::string{});
    if (targetUserId.empty()) {
        sendError(socket, "INVALID_MESSAGE", "Missing targetUserId for debug control transfer.");
        return;
    }

    const auto* wsPtr = sessionManager_.findWorkspace(conn.workspaceId);
    if (!wsPtr) {
        sendError(socket, "WORKSPACE_NOT_FOUND", "Workspace not found.");
        return;
    }
    const auto memberIt = wsPtr->members.find(targetUserId);
    if (memberIt == wsPtr->members.end() || !memberIt->second.connected) {
        sendError(socket, "USER_NOT_CONNECTED",
                  "Target user must be connected to receive debug control.");
        return;
    }
    if (!isAllowed(memberIt->second.role, CollabAction::DebugCode)) {
        sessionManager_.recordLog("WARN", "debug_transfer_denied", conn.workspaceId, conn.userId,
                                  "Denied debug transfer to unprivileged role for " + targetUserId);
        sendError(socket, "PERMISSION_DENIED",
                  "Target user's role does not permit debugging.");
        return;
    }

    dbg.controllerUserId = memberIt->second.userId;
    dbg.controllerName = memberIt->second.displayName;
    dbg.summary = "Debug control transferred to " + dbg.controllerName + ".";
    sessionManager_.recordLog("INFO", "debug_control_transferred", conn.workspaceId, conn.userId,
                              "Transferred control to " + dbg.controllerUserId);
    broadcastSharedDebugState(dbg);
}

void CollabServer::handleDebugControlAction(const ClientConnection& conn,
                                            QWebSocket* socket,
                                            const nlohmann::json& payload) {
    std::string authErr;
    if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId,
                                         CollabAction::DebugCode, authErr)) {
        sendError(socket, "PERMISSION_DENIED", authErr);
        return;
    }
    auto it = activeDebugSessions_.find(conn.workspaceId);
    if (it == activeDebugSessions_.end()) {
        sendError(socket, "NO_ACTIVE_DEBUG", "No active shared debug session.");
        return;
    }
    auto& dbg = it->second;
    if (conn.userId != dbg.controllerUserId) {
        sessionManager_.recordLog("WARN", "debug_action_not_controller", conn.workspaceId,
                                  conn.userId, "Rejected debug action from non-controller");
        sendError(socket, "PERMISSION_DENIED",
                  "You do not currently hold debug control.");
        return;
    }
    if (!dbg.adapter || !dbg.adapter->isActive()) {
        sendError(socket, "DEBUG_UNAVAILABLE", "Debugger adapter is not active.");
        return;
    }

    const std::string action = payload.value("action", std::string{});
    std::string dbgErr;
    bool ok = false;
    if (action == "continue") {
        ok = dbg.adapter->continueExecution(dbgErr);
    } else if (action == "pause") {
        ok = dbg.adapter->pauseExecution(dbgErr);
    } else if (action == "step_over") {
        ok = dbg.adapter->stepOver(dbgErr);
    } else if (action == "step_into") {
        ok = dbg.adapter->stepInto(dbgErr);
    } else if (action == "step_out") {
        ok = dbg.adapter->stepOut(dbgErr);
    } else if (action == "request_stack") {
        ok = dbg.adapter->requestCallStack(dbgErr);
    } else if (action == "request_locals") {
        const int frame = payload.value("frameLevel", 0);
        ok = dbg.adapter->requestLocals(frame, dbgErr);
    } else {
        sessionManager_.recordLog("WARN", "debug_disallowed_action", conn.workspaceId, conn.userId,
                                  "Rejected disallowed debug action: " + action);
        sendError(socket, "INVALID_DEBUG_ACTION",
                  "Disallowed or unsupported debug action: " + action);
        return;
    }

    if (!ok) {
        sendError(socket, "DEBUG_ACTION_FAILED", dbgErr);
    }
}

void CollabServer::handleDebugBreakpointOp(const ClientConnection& conn,
                                           QWebSocket* socket,
                                           const nlohmann::json& payload) {
    std::string authErr;
    if (!sessionManager_.authorizeAction(conn.workspaceId, conn.userId,
                                         CollabAction::DebugCode, authErr)) {
        sendError(socket, "PERMISSION_DENIED", authErr);
        return;
    }
    auto it = activeDebugSessions_.find(conn.workspaceId);
    if (it == activeDebugSessions_.end()) {
        sendError(socket, "NO_ACTIVE_DEBUG", "No active shared debug session.");
        return;
    }
    auto& dbg = it->second;
    if (conn.userId != dbg.controllerUserId) {
        sendError(socket, "PERMISSION_DENIED",
                  "You do not currently hold debug control.");
        return;
    }
    if (!dbg.adapter || !dbg.adapter->isActive()) {
        sendError(socket, "DEBUG_UNAVAILABLE", "Debugger adapter is not active.");
        return;
    }

    const std::string op = payload.value("op", std::string{});
    const std::string file = payload.value("file", std::string{});
    const std::uint32_t line = payload.value("line", std::uint32_t{0});
    if (!CollabSessionManager::isSafeRelativePath(file) || line < 1) {
        sendError(socket, "INVALID_BREAKPOINT", "Invalid breakpoint file or line.");
        return;
    }

    const std::string sandboxFile = "/workspace/" + file;
    std::string dbgErr;
    bool ok = false;
    if (op == "add") {
        ok = dbg.adapter->addBreakpoint(
            forge::debugger::BreakpointSpec{sandboxFile, line, true}, dbgErr);
    } else if (op == "remove") {
        ok = dbg.adapter->removeBreakpoint(sandboxFile, line, dbgErr);
    } else {
        sendError(socket, "INVALID_BREAKPOINT", "Unsupported breakpoint op: " + op);
        return;
    }

    if (!ok) {
        sendError(socket, "DEBUG_ACTION_FAILED", dbgErr);
    }
}

void CollabServer::stopDebugSessionForWorkspace(const std::string& workspaceId,
                                                const std::string& reason) {
    auto it = activeDebugSessions_.find(workspaceId);
    if (it == activeDebugSessions_.end()) {
        return;
    }
    auto dbg = std::move(it->second);
    activeDebugSessions_.erase(it);

    if (dbg.adapter) {
        dbg.adapter->stopSession();
    }
    if (!dbg.tempExePath.empty()) {
        std::error_code ec;
        std::filesystem::remove(dbg.tempExePath, ec);
    }
    dbg.state = "Stopped";
    dbg.summary = reason;
    sessionManager_.recordLog("INFO", "shared_debug_stopped", workspaceId,
                              dbg.controllerUserId, reason);
    broadcastSharedDebugState(dbg);
}

nlohmann::json CollabServer::serializeDebugState(const ActiveSharedDebugSession& session) const {
    nlohmann::json stackJson = nlohmann::json::array();
    for (const auto& f : session.stack) {
        stackJson.push_back({
            {"level", f.level},
            {"function", f.function},
            {"file", f.file},
            {"line", f.line}
        });
    }
    nlohmann::json localsJson = nlohmann::json::array();
    for (const auto& v : session.locals) {
        localsJson.push_back({
            {"name", v.name},
            {"type", v.type},
            {"value", v.value},
            {"unavailable", v.unavailable},
            {"truncated", v.truncated}
        });
    }
    return {
        {"type", "SHARED_DEBUG_STATE"},
        {"sessionId", session.sessionId},
        {"workspaceId", session.workspaceId},
        {"controllerUserId", session.controllerUserId},
        {"controllerName", session.controllerName},
        {"sourcePath", session.sourcePath},
        {"state", session.state},
        {"currentFile", session.currentFile},
        {"currentLine", session.currentLine},
        {"currentFunction", session.currentFunction},
        {"summary", session.summary},
        {"stack", stackJson},
        {"locals", localsJson}
    };
}

void CollabServer::broadcastSharedDebugState(const ActiveSharedDebugSession& session) {
    broadcastToWorkspace(session.workspaceId, serializeDebugState(session));
}

} // namespace forge::collab
