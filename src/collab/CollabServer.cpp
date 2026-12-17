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

    if (type == "EXEC_START_REQUEST") {
        handleExecStartRequest(conn, socket, payload);
        return;
    }

    if (type == "EXEC_CANCEL_REQUEST") {
        handleExecCancelRequest(conn, socket);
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

} // namespace forge::collab
