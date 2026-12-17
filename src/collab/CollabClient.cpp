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
                                  const std::string& displayName,
                                  const std::string& userIdHint) {
    manualDisconnect_ = false;
    reconnectTimer_.stop();
    reconnectAttempt_ = 0;

    serverUrl_ = serverUrl;
    workspaceId_ = workspaceId;
    inviteToken_ = inviteToken;
    displayName_ = displayName;
    if (!userIdHint.empty()) {
        userId_ = userIdHint;
    }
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

void CollabClient::sendFileOp(FileOpKind kind,
                              const std::string& path,
                              const std::string& newPath,
                              std::optional<std::uint64_t> expectedVersion) {
    if (!authenticated_) {
        return;
    }
    nlohmann::json j{
        {"type", "FILE_OP_REQUEST"},
        {"kind", toString(kind)},
        {"path", path},
        {"newPath", newPath}
    };
    if (expectedVersion.has_value()) {
        j["expectedVersion"] = *expectedVersion;
    }
    sendJson(j.dump());
}

void CollabClient::sendActiveFile(const std::string& docId) {
    if (!authenticated_) {
        return;
    }
    sendJson(nlohmann::json{
        {"type", "ACTIVE_FILE_UPDATE"},
        {"docId", docId}
    }.dump());
}

void CollabClient::startSharedExecution(const std::string& sourcePath, std::uint32_t timeoutMs) {
    if (!authenticated_) {
        return;
    }
    sendJson(nlohmann::json{
        {"type", "EXEC_START_REQUEST"},
        {"sourcePath", sourcePath},
        {"timeoutMs", timeoutMs}
    }.dump());
}

void CollabClient::cancelSharedExecution() {
    if (!authenticated_) {
        return;
    }
    sendJson(nlohmann::json{
        {"type", "EXEC_CANCEL_REQUEST"}
    }.dump());
}

void CollabClient::startSharedDebug(
    const std::string& sourcePath,
    const std::vector<std::pair<std::string, std::uint32_t>>& breakpoints) {
    if (!authenticated_) {
        return;
    }
    nlohmann::json bps = nlohmann::json::array();
    for (const auto& [file, line] : breakpoints) {
        bps.push_back({{"file", file}, {"line", line}});
    }
    sendJson(nlohmann::json{
        {"type", "DEBUG_START_REQUEST"},
        {"sourcePath", sourcePath},
        {"breakpoints", bps}
    }.dump());
}

void CollabClient::stopSharedDebug() {
    if (!authenticated_) {
        return;
    }
    sendJson(nlohmann::json{{"type", "DEBUG_STOP_REQUEST"}}.dump());
}

void CollabClient::transferSharedDebugControl(const std::string& targetUserId) {
    if (!authenticated_) {
        return;
    }
    sendJson(nlohmann::json{
        {"type", "DEBUG_TRANSFER_CONTROL"},
        {"targetUserId", targetUserId}
    }.dump());
}

void CollabClient::sendSharedDebugAction(const std::string& action, int frameLevel) {
    if (!authenticated_) {
        return;
    }
    sendJson(nlohmann::json{
        {"type", "DEBUG_CONTROL_ACTION"},
        {"action", action},
        {"frameLevel", frameLevel}
    }.dump());
}

void CollabClient::sendSharedDebugBreakpoint(const std::string& op,
                                             const std::string& file,
                                             std::uint32_t line) {
    if (!authenticated_) {
        return;
    }
    sendJson(nlohmann::json{
        {"type", "DEBUG_BREAKPOINT_OP"},
        {"op", op},
        {"file", file},
        {"line", line}
    }.dump());
}

bool CollabClient::isAuthenticated() const noexcept {
    return authenticated_;
}

std::string CollabClient::userId() const {
    return userId_;
}

std::string CollabClient::colorHex() const {
    return colorHex_;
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

std::vector<CollabUser> CollabClient::members() const {
    std::vector<CollabUser> out;
    out.reserve(members_.size());
    for (const auto& [_, u] : members_) {
        out.push_back(u);
    }
    return out;
}

std::vector<FileManifestEntry> CollabClient::manifest() const {
    std::vector<FileManifestEntry> out;
    out.reserve(manifest_.size());
    for (const auto& [_, e] : manifest_) {
        out.push_back(e);
    }
    return out;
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
        colorHex_ = j.value("colorHex", std::string{"#61afef"});
        const std::string roleStr = j.value("role", std::string{"viewer"});
        role_ = parseRole(roleStr).value_or(ParticipantRole::Viewer);

        members_.clear();
        if (j.contains("members") && j["members"].is_array()) {
            for (const auto& m : j["members"]) {
                CollabUser u;
                u.userId = m.value("userId", std::string{});
                u.displayName = m.value("displayName", std::string{});
                u.role = parseRole(m.value("role", std::string{"viewer"})).value_or(ParticipantRole::Viewer);
                u.connected = m.value("connected", true);
                u.colorHex = m.value("colorHex", std::string{"#61afef"});
                u.activeDocId = m.value("activeDocId", std::string{});
                if (!u.userId.empty()) {
                    members_[u.userId] = u;
                }
            }
        }

        manifest_.clear();
        if (j.contains("manifest") && j["manifest"].is_array()) {
            for (const auto& e : j["manifest"]) {
                FileManifestEntry entry;
                entry.docId = e.value("docId", std::string{});
                entry.path = e.value("path", std::string{});
                entry.isDirectory = e.value("isDirectory", false);
                entry.version = e.value("version", std::uint64_t{1});
                if (!entry.path.empty()) {
                    manifest_[entry.path] = entry;
                }
            }
        }

        emit authenticated(QString::fromStdString(userId_), QString::fromStdString(roleStr));
        emit membersUpdated(members());
        emit manifestSynced(manifest());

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
        pres.colorHex = j.value("colorHex", std::string{"#61afef"});
        pres.docId = j.value("docId", std::string{});
        pres.line = j.value("line", 1);
        pres.column = j.value("column", 1);
        pres.selStartLine = j.value("selStartLine", pres.line);
        pres.selStartColumn = j.value("selStartColumn", pres.column);
        pres.selEndLine = j.value("selEndLine", pres.line);
        pres.selEndColumn = j.value("selEndColumn", pres.column);
        if (auto mIt = members_.find(pres.userId); mIt != members_.end()) {
            mIt->second.activeDocId = pres.docId;
            emit membersUpdated(members());
        }
        emit presenceUpdated(pres);
        return;
    }

    if (type == "FILE_OP_COMMITTED") {
        CollabFileOp op;
        op.seq = j.value("seq", std::uint64_t{0});
        op.kind = parseFileOpKind(j.value("kind", std::string{"create_file"}))
                      .value_or(FileOpKind::CreateFile);
        op.docId = j.value("docId", std::string{});
        op.path = j.value("path", std::string{});
        op.newPath = j.value("newPath", std::string{});
        op.version = j.value("version", std::uint64_t{1});
        op.authorUserId = j.value("authorUserId", std::string{});

        if (op.kind == FileOpKind::CreateFile || op.kind == FileOpKind::CreateDir) {
            manifest_[op.path] =
                FileManifestEntry{op.docId, op.path, op.kind == FileOpKind::CreateDir, op.version};
        } else if (op.kind == FileOpKind::Rename) {
            manifest_.erase(op.path);
            manifest_[op.newPath] = FileManifestEntry{op.docId, op.newPath, false, op.version};
            if (auto docIt = docs_.find(op.path); docIt != docs_.end()) {
                auto doc = docIt->second;
                docs_.erase(docIt);
                docs_[op.newPath] = std::move(doc);
            }
        } else if (op.kind == FileOpKind::Delete) {
            manifest_.erase(op.path);
        }
        emit fileOpCommitted(op);
        return;
    }

    if (type == "ACTIVE_FILE_CHANGED") {
        const std::string uid = j.value("userId", std::string{});
        const std::string name = j.value("displayName", std::string{});
        const std::string color = j.value("colorHex", std::string{"#61afef"});
        const std::string docId = j.value("docId", std::string{});
        if (auto mIt = members_.find(uid); mIt != members_.end()) {
            mIt->second.activeDocId = docId;
            emit membersUpdated(members());
        }
        emit activeFileChanged(QString::fromStdString(uid), QString::fromStdString(name),
                               QString::fromStdString(color), QString::fromStdString(docId));
        return;
    }

    if (type == "SHARED_EXEC_STATE" || type == "SHARED_EXEC_FINISHED") {
        SharedExecutionStatus st;
        st.jobId = j.value("jobId", std::uint64_t{0});
        st.workspaceId = j.value("workspaceId", std::string{});
        st.initiatorUserId = j.value("initiatorUserId", std::string{});
        st.initiatorName = j.value("initiatorName", std::string{});
        st.sourcePath = j.value("sourcePath", std::string{});
        st.state = j.value("state", std::string{});
        st.exitCode = j.value("exitCode", 0);
        st.termSignal = j.value("termSignal", 0);
        st.timedOut = j.value("timedOut", false);
        st.cancelled = j.value("cancelled", false);
        st.summary = j.value("summary", std::string{});
        if (type == "SHARED_EXEC_STATE") {
            emit sharedExecutionStateChanged(st);
        } else {
            emit sharedExecutionFinished(st);
        }
        return;
    }

    if (type == "SHARED_EXEC_OUTPUT") {
        const quint64 jid = static_cast<quint64>(j.value("jobId", std::uint64_t{0}));
        const QString stream = QString::fromStdString(j.value("stream", std::string{"stdout"}));
        const QString chunk = QString::fromStdString(j.value("chunk", std::string{}));
        emit sharedExecutionOutput(jid, stream, chunk);
        return;
    }

    if (type == "SHARED_DEBUG_STATE") {
        SharedDebugStatus st;
        st.sessionId = j.value("sessionId", std::uint64_t{0});
        st.workspaceId = j.value("workspaceId", std::string{});
        st.controllerUserId = j.value("controllerUserId", std::string{});
        st.controllerName = j.value("controllerName", std::string{});
        st.sourcePath = j.value("sourcePath", std::string{});
        st.state = j.value("state", std::string{});
        st.currentFile = j.value("currentFile", std::string{});
        st.currentLine = j.value("currentLine", std::uint32_t{0});
        st.currentFunction = j.value("currentFunction", std::string{});
        st.summary = j.value("summary", std::string{});
        if (j.contains("stack") && j["stack"].is_array()) {
            for (const auto& f : j["stack"]) {
                st.stack.push_back(SharedDebugFrame{
                    f.value("level", 0),
                    f.value("function", std::string{}),
                    f.value("file", std::string{}),
                    f.value("line", std::uint32_t{0})
                });
            }
        }
        if (j.contains("locals") && j["locals"].is_array()) {
            for (const auto& v : j["locals"]) {
                st.locals.push_back(SharedDebugVar{
                    v.value("name", std::string{}),
                    v.value("type", std::string{}),
                    v.value("value", std::string{}),
                    v.value("unavailable", false),
                    v.value("truncated", false)
                });
            }
        }
        emit sharedDebugStateChanged(st);
        return;
    }

    if (type == "PEER_JOINED") {
        const std::string uid = j.value("userId", std::string{});
        const std::string name = j.value("displayName", std::string{});
        const std::string roleStr = j.value("role", std::string{"viewer"});
        const std::string color = j.value("colorHex", std::string{"#61afef"});
        CollabUser u;
        u.userId = uid;
        u.displayName = name;
        u.role = parseRole(roleStr).value_or(ParticipantRole::Viewer);
        u.connected = true;
        u.colorHex = color;
        if (!uid.empty()) {
            members_[uid] = u;
            emit membersUpdated(members());
        }
        emit peerJoined(QString::fromStdString(uid),
                        QString::fromStdString(name),
                        QString::fromStdString(roleStr));
        return;
    }

    if (type == "PEER_LEFT") {
        const std::string uid = j.value("userId", std::string{});
        const std::string name = j.value("displayName", std::string{});
        if (auto mIt = members_.find(uid); mIt != members_.end()) {
            mIt->second.connected = false;
            emit membersUpdated(members());
        }
        emit peerLeft(QString::fromStdString(uid), QString::fromStdString(name));
        return;
    }
}

void CollabClient::sendJson(const std::string& jsonText) {
    if (socket_ && socket_->isValid()) {
        socket_->sendTextMessage(QString::fromStdString(jsonText));
    }
}

} // namespace forge::collab
