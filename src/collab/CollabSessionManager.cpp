#include "collab/CollabSessionManager.hpp"

#include <array>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <random>

namespace forge::collab {
namespace {

std::array<unsigned char, 16> randomBytes16() {
    std::array<unsigned char, 16> bytes{};
    std::ifstream urandom("/dev/urandom", std::ios::binary);
    if (urandom.is_open()) {
        urandom.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (urandom.gcount() == static_cast<std::streamsize>(bytes.size())) {
            return bytes;
        }
    }
    std::random_device rd;
    for (auto& b : bytes) {
        b = static_cast<unsigned char>(rd() & 0xFFu);
    }
    return bytes;
}

std::string toHex(const unsigned char* data, std::size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0x0Fu]);
        out.push_back(kHex[data[i] & 0x0Fu]);
    }
    return out;
}

std::string paletteColorForMember(std::size_t index) {
    static constexpr const char* kPalette[] = {
        "#e06c75", "#61afef", "#98c379", "#e5c07b", "#c678dd", "#56b6c2"
    };
    return kPalette[index % (sizeof(kPalette) / sizeof(kPalette[0]))];
}

bool isSafeRelativeWorkspacePath(std::string_view p) {
    if (p.empty() || p.front() == '/' || p.find('\\') != std::string_view::npos) {
        return false;
    }
    std::size_t pos = 0;
    while (pos < p.size()) {
        std::size_t slash = p.find('/', pos);
        if (slash == std::string_view::npos) {
            slash = p.size();
        }
        const std::string_view seg = p.substr(pos, slash - pos);
        if (seg.empty() || seg == "." || seg == "..") {
            return false;
        }
        pos = slash + 1;
    }
    return true;
}

} // namespace

void CollabSessionManager::setLogCallback(LogCallback callback) {
    logCallback_ = std::move(callback);
}

std::string CollabSessionManager::generateUuid() {
    auto b = randomBytes16();
    b[6] = static_cast<unsigned char>((b[6] & 0x0Fu) | 0x40u); // UUIDv4
    b[8] = static_cast<unsigned char>((b[8] & 0x3Fu) | 0x80u); // variant
    const std::string hex = toHex(b.data(), b.size());
    return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" +
           hex.substr(16, 4) + "-" + hex.substr(20, 12);
}

std::string CollabSessionManager::generateToken() {
    const auto b1 = randomBytes16();
    const auto b2 = randomBytes16();
    return toHex(b1.data(), b1.size()) + toHex(b2.data(), b2.size());
}

std::string CollabSessionManager::currentTimestampIso() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    ::gmtime_r(&tt, &tm);
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return std::string(buf);
}

void CollabSessionManager::recordLog(const std::string& level,
                                     const std::string& event,
                                     const std::string& workspaceId,
                                     const std::string& userId,
                                     const std::string& detail) {
    CollabLogEntry entry{
        currentTimestampIso(),
        level,
        event,
        workspaceId,
        userId,
        detail
    };
    logs_.push_back(entry);
    if (logCallback_) {
        logCallback_(entry);
    }
}

WorkspaceCreateResult CollabSessionManager::createWorkspace(const std::string& name,
                                                            const std::string& ownerDisplayName) {
    WorkspaceCreateResult res;
    if (name.empty() || ownerDisplayName.empty()) {
        res.error = "Workspace name and owner display name are required.";
        return res;
    }

    CollabWorkspace ws;
    ws.workspaceId = generateUuid();
    ws.name = name;
    ws.ownerUserId = generateUuid();
    ws.members[ws.ownerUserId] = CollabUser{
        ws.ownerUserId, ownerDisplayName, ParticipantRole::Host, true, paletteColorForMember(0), ""};

    res.ok = true;
    res.workspaceId = ws.workspaceId;
    res.ownerUserId = ws.ownerUserId;

    workspaces_.emplace(ws.workspaceId, std::move(ws));
    recordLog("INFO", "workspace_created", res.workspaceId, res.ownerUserId,
              "Created workspace '" + name + "'");
    return res;
}

InviteCreateResult CollabSessionManager::createInvitation(
    const std::string& workspaceId,
    const std::string& actorUserId,
    ParticipantRole role,
    std::chrono::seconds ttl,
    bool singleUse,
    std::chrono::system_clock::time_point now) {
    InviteCreateResult res;
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        res.error = "Workspace not found.";
        return res;
    }

    std::string authErr;
    if (!authorizeAction(workspaceId, actorUserId, CollabAction::InviteUser, authErr)) {
        res.error = authErr;
        return res;
    }

    if (ttl.count() <= 0) {
        res.error = "Invitation TTL must be positive.";
        return res;
    }

    InvitationToken tok;
    tok.token = generateToken();
    tok.workspaceId = workspaceId;
    tok.role = role;
    tok.expiresAt = now + ttl;
    tok.singleUse = singleUse;

    wsIt->second.invitations.emplace(tok.token, tok);
    res.ok = true;
    res.invitation = tok;
    recordLog("INFO", "invitation_created", workspaceId, actorUserId,
              std::string("Issued ") + toString(role) + " invitation");
    return res;
}

bool CollabSessionManager::revokeInvitation(const std::string& workspaceId,
                                            const std::string& actorUserId,
                                            const std::string& token,
                                            std::string& errorOut) {
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        errorOut = "Workspace not found.";
        return false;
    }
    if (!authorizeAction(workspaceId, actorUserId, CollabAction::InviteUser, errorOut)) {
        return false;
    }
    auto invIt = wsIt->second.invitations.find(token);
    if (invIt == wsIt->second.invitations.end()) {
        errorOut = "Invitation token not found.";
        return false;
    }
    invIt->second.revoked = true;
    recordLog("INFO", "invitation_revoked", workspaceId, actorUserId, "Revoked invitation token");
    return true;
}

AuthJoinResult CollabSessionManager::authenticateJoin(
    const std::string& workspaceId,
    const std::string& inviteToken,
    const std::string& displayName,
    const std::string& existingUserIdHint,
    std::chrono::system_clock::time_point now) {
    AuthJoinResult res;
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        res.errorCode = "WORKSPACE_NOT_FOUND";
        res.error = "Workspace does not exist.";
        recordLog("WARN", "auth_failed", workspaceId, existingUserIdHint, res.error);
        return res;
    }
    if (displayName.empty()) {
        res.errorCode = "INVALID_DISPLAY_NAME";
        res.error = "Display name cannot be empty.";
        recordLog("WARN", "auth_failed", workspaceId, existingUserIdHint, res.error);
        return res;
    }

    auto& ws = wsIt->second;

    // Allow owner or existing member to reconnect with their existingUserIdHint if no invite token,
    // or require valid invite token for joining.
    auto invIt = ws.invitations.find(inviteToken);
    if (invIt == ws.invitations.end()) {
        res.errorCode = "INVALID_INVITATION";
        res.error = "Invitation token is invalid.";
        recordLog("WARN", "auth_failed", workspaceId, existingUserIdHint, res.error);
        return res;
    }

    auto& inv = invIt->second;
    if (inv.revoked) {
        res.errorCode = "INVITATION_REVOKED";
        res.error = "Invitation token has been revoked.";
        recordLog("WARN", "auth_failed", workspaceId, existingUserIdHint, res.error);
        return res;
    }
    if (now >= inv.expiresAt) {
        res.errorCode = "INVITATION_EXPIRED";
        res.error = "Invitation token has expired.";
        recordLog("WARN", "auth_failed", workspaceId, existingUserIdHint, res.error);
        return res;
    }
    if (inv.singleUse && inv.used) {
        res.errorCode = "INVITATION_USED";
        res.error = "Single-use invitation token has already been redeemed.";
        recordLog("WARN", "auth_failed", workspaceId, existingUserIdHint, res.error);
        return res;
    }

    std::string assignedUserId;
    if (!existingUserIdHint.empty() && ws.members.contains(existingUserIdHint)) {
        assignedUserId = existingUserIdHint;
        ws.members[assignedUserId].displayName = displayName;
        ws.members[assignedUserId].connected = true;
    } else {
        assignedUserId = generateUuid();
        ws.members[assignedUserId] = CollabUser{
            assignedUserId, displayName, inv.role, true, paletteColorForMember(ws.members.size()), ""};
    }
    inv.used = true;

    res.ok = true;
    res.workspaceId = workspaceId;
    res.userId = assignedUserId;
    res.displayName = displayName;
    res.colorHex = ws.members[assignedUserId].colorHex;
    res.role = ws.members[assignedUserId].role;

    recordLog("INFO", "auth_succeeded", workspaceId, assignedUserId,
              "Joined as " + std::string(toString(res.role)) + " (" + displayName + ")");
    return res;
}

bool CollabSessionManager::authorizeAction(const std::string& workspaceId,
                                           const std::string& userId,
                                           CollabAction action,
                                           std::string& errorOut) {
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        errorOut = "Workspace not found.";
        return false;
    }
    auto memberIt = wsIt->second.members.find(userId);
    if (memberIt == wsIt->second.members.end()) {
        errorOut = "User is not a member of this workspace.";
        recordLog("WARN", "permission_denied", workspaceId, userId,
                  std::string("Non-member attempted ") + toString(action));
        return false;
    }
    if (!isAllowed(memberIt->second.role, action)) {
        errorOut = std::string("Permission denied: role '") + toString(memberIt->second.role) +
                   "' cannot perform '" + toString(action) + "'.";
        recordLog("WARN", "permission_denied", workspaceId, userId, errorOut);
        return false;
    }
    return true;
}

bool CollabSessionManager::changeRole(const std::string& workspaceId,
                                      const std::string& actorUserId,
                                      const std::string& targetUserId,
                                      ParticipantRole newRole,
                                      std::string& errorOut) {
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        errorOut = "Workspace not found.";
        return false;
    }
    if (!authorizeAction(workspaceId, actorUserId, CollabAction::ManageRoles, errorOut)) {
        return false;
    }
    if (targetUserId == wsIt->second.ownerUserId && newRole != ParticipantRole::Host) {
        errorOut = "Cannot downgrade workspace owner role.";
        return false;
    }
    auto targetIt = wsIt->second.members.find(targetUserId);
    if (targetIt == wsIt->second.members.end()) {
        errorOut = "Target user not found.";
        return false;
    }
    targetIt->second.role = newRole;
    recordLog("INFO", "role_changed", workspaceId, targetUserId,
              std::string("Changed role to ") + toString(newRole));
    return true;
}

void CollabSessionManager::markDisconnected(const std::string& workspaceId,
                                            const std::string& userId) {
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        return;
    }
    auto memberIt = wsIt->second.members.find(userId);
    if (memberIt != wsIt->second.members.end()) {
        memberIt->second.connected = false;
        recordLog("INFO", "peer_disconnected", workspaceId, userId,
                  "Disconnected user '" + memberIt->second.displayName + "'");
    }
}

bool CollabSessionManager::validateIncomingMessage(std::string_view rawText,
                                                   nlohmann::json& parsedOut,
                                                   std::string& errorOut) {
    if (rawText.empty()) {
        errorOut = "Empty message payload.";
        return false;
    }
    if (rawText.size() > kMaxMessageBytes) {
        errorOut = "Message exceeds maximum allowed size.";
        return false;
    }

    parsedOut = nlohmann::json::parse(rawText.begin(), rawText.end(), nullptr, false);
    if (parsedOut.is_discarded() || !parsedOut.is_object()) {
        errorOut = "Message must be a valid JSON object.";
        return false;
    }
    if (!parsedOut.contains("type") || !parsedOut["type"].is_string()) {
        errorOut = "Message missing string 'type' field.";
        return false;
    }
    const std::string type = parsedOut["type"].get<std::string>();
    if (type != "AUTH_JOIN" && type != "ACTION_REQUEST" && type != "CREATE_INVITE" &&
        type != "CHANGE_ROLE" && type != "PING" && type != "DOC_OPEN" &&
        type != "DOC_SYNC_SV" && type != "DOC_UPDATE" && type != "PRESENCE_UPDATE" &&
        type != "FILE_OP_REQUEST" && type != "ACTIVE_FILE_UPDATE" &&
        type != "EXEC_START_REQUEST" && type != "EXEC_CANCEL_REQUEST" &&
        type != "DEBUG_START_REQUEST" && type != "DEBUG_STOP_REQUEST" &&
        type != "DEBUG_TRANSFER_CONTROL" && type != "DEBUG_CONTROL_ACTION" &&
        type != "DEBUG_BREAKPOINT_OP") {
        errorOut = "Unknown message type: " + type;
        return false;
    }
    return true;
}

std::shared_ptr<CrdtDocument> CollabSessionManager::getOrCreateDocument(
    const std::string& workspaceId,
    const std::string& userId,
    const std::string& docId,
    const std::string& initialContent,
    std::string& errorOut) {
    if (docId.empty() || docId.size() > 512) {
        errorOut = "Invalid document identifier.";
        return nullptr;
    }
    if (!authorizeAction(workspaceId, userId, CollabAction::ReadWorkspace, errorOut)) {
        return nullptr;
    }
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        errorOut = "Workspace not found.";
        return nullptr;
    }
    auto& docs = wsIt->second.documents;
    if (auto docIt = docs.find(docId); docIt != docs.end()) {
        return docIt->second;
    }

    std::string seedText;
    if (!initialContent.empty()) {
        std::string editErr;
        if (authorizeAction(workspaceId, userId, CollabAction::EditDocument, editErr)) {
            seedText = initialContent;
        }
    }
    auto doc = std::make_shared<CrdtDocument>(std::move(seedText));
    docs.emplace(docId, doc);
    recordLog("INFO", "doc_opened", workspaceId, userId, "Opened shared document '" + docId + "'");
    return doc;
}

bool CollabSessionManager::applyDocumentUpdate(const std::string& workspaceId,
                                               const std::string& userId,
                                               const std::string& docId,
                                               const std::vector<std::uint8_t>& updateBytes,
                                               std::string& errorOut) {
    if (docId.empty()) {
        errorOut = "Missing document identifier.";
        return false;
    }
    if (!authorizeAction(workspaceId, userId, CollabAction::EditDocument, errorOut)) {
        return false;
    }
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        errorOut = "Workspace not found.";
        return false;
    }
    auto& docs = wsIt->second.documents;
    auto docIt = docs.find(docId);
    if (docIt == docs.end()) {
        docIt = docs.emplace(docId, std::make_shared<CrdtDocument>()).first;
    }
    if (!docIt->second->applyRemoteUpdate(updateBytes, errorOut)) {
        recordLog("WARN", "doc_update_invalid", workspaceId, userId, errorOut);
        return false;
    }
    return true;
}

std::shared_ptr<CrdtDocument> CollabSessionManager::findDocument(
    const std::string& workspaceId,
    const std::string& docId) const {
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        return nullptr;
    }
    auto docIt = wsIt->second.documents.find(docId);
    return docIt == wsIt->second.documents.end() ? nullptr : docIt->second;
}

bool CollabSessionManager::applyFileOp(const std::string& workspaceId,
                                       const std::string& userId,
                                       FileOpKind kind,
                                       const std::string& path,
                                       const std::string& newPath,
                                       std::optional<std::uint64_t> expectedVersion,
                                       CollabFileOp& opOut,
                                       std::string& errorCodeOut,
                                       std::string& errorOut) {
    errorCodeOut.clear();
    errorOut.clear();

    if (!authorizeAction(workspaceId, userId, CollabAction::ManageFiles, errorOut)) {
        errorCodeOut = "PERMISSION_DENIED";
        return false;
    }
    if (!isSafeRelativeWorkspacePath(path)) {
        errorCodeOut = "INVALID_PATH";
        errorOut = "Invalid workspace-relative path: " + path;
        return false;
    }
    if (kind == FileOpKind::Rename && !isSafeRelativeWorkspacePath(newPath)) {
        errorCodeOut = "INVALID_PATH";
        errorOut = "Invalid target path for rename: " + newPath;
        return false;
    }

    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        errorCodeOut = "WORKSPACE_NOT_FOUND";
        errorOut = "Workspace not found.";
        return false;
    }
    auto& ws = wsIt->second;

    opOut = CollabFileOp{};
    opOut.kind = kind;
    opOut.path = path;
    opOut.newPath = newPath;
    opOut.authorUserId = userId;

    if (kind == FileOpKind::CreateFile || kind == FileOpKind::CreateDir) {
        if (ws.manifestByPath.contains(path)) {
            errorCodeOut = "FILE_CONFLICT";
            errorOut = "Path already exists in workspace: " + path;
            recordLog("WARN", "file_op_conflict", workspaceId, userId, errorOut);
            return false;
        }
        FileManifestEntry entry;
        entry.docId = (kind == FileOpKind::CreateFile) ? path : generateUuid();
        entry.path = path;
        entry.isDirectory = (kind == FileOpKind::CreateDir);
        entry.version = 1;
        ws.manifestByPath.emplace(path, entry);
        if (!entry.isDirectory && !ws.documents.contains(entry.docId)) {
            ws.documents.emplace(entry.docId, std::make_shared<CrdtDocument>());
        }
        opOut.docId = entry.docId;
        opOut.version = entry.version;
    } else if (kind == FileOpKind::Rename) {
        if (path == newPath) {
            errorCodeOut = "INVALID_PATH";
            errorOut = "Source and target paths are identical.";
            return false;
        }
        auto srcIt = ws.manifestByPath.find(path);
        if (srcIt == ws.manifestByPath.end()) {
            errorCodeOut = "FILE_CONFLICT";
            errorOut = "Source path no longer exists (concurrent rename or delete): " + path;
            recordLog("WARN", "file_op_conflict", workspaceId, userId, errorOut);
            return false;
        }
        if (expectedVersion.has_value() && srcIt->second.version != *expectedVersion) {
            errorCodeOut = "FILE_CONFLICT";
            errorOut = "Concurrent modification detected on path: " + path;
            recordLog("WARN", "file_op_conflict", workspaceId, userId, errorOut);
            return false;
        }
        if (ws.manifestByPath.contains(newPath)) {
            errorCodeOut = "FILE_CONFLICT";
            errorOut = "Destination path already exists: " + newPath;
            recordLog("WARN", "file_op_conflict", workspaceId, userId, errorOut);
            return false;
        }
        FileManifestEntry moved = std::move(srcIt->second);
        ws.manifestByPath.erase(srcIt);
        moved.path = newPath;
        moved.version += 1;
        opOut.docId = moved.docId;
        opOut.version = moved.version;
        ws.manifestByPath.emplace(newPath, std::move(moved));
    } else if (kind == FileOpKind::Delete) {
        auto srcIt = ws.manifestByPath.find(path);
        if (srcIt == ws.manifestByPath.end()) {
            errorCodeOut = "FILE_CONFLICT";
            errorOut = "Path already deleted or missing: " + path;
            recordLog("WARN", "file_op_conflict", workspaceId, userId, errorOut);
            return false;
        }
        if (expectedVersion.has_value() && srcIt->second.version != *expectedVersion) {
            errorCodeOut = "FILE_CONFLICT";
            errorOut = "Concurrent modification detected before delete: " + path;
            recordLog("WARN", "file_op_conflict", workspaceId, userId, errorOut);
            return false;
        }
        opOut.docId = srcIt->second.docId;
        opOut.version = srcIt->second.version + 1;
        ws.manifestByPath.erase(srcIt);
    }

    opOut.seq = ws.nextFileOpSeq++;
    ws.fileOpLog.push_back(opOut);
    recordLog("INFO", "file_op_committed", workspaceId, userId,
              std::string(toString(kind)) + " " + path +
                  (newPath.empty() ? "" : " -> " + newPath));
    return true;
}

bool CollabSessionManager::setActiveDocument(const std::string& workspaceId,
                                             const std::string& userId,
                                             const std::string& docId,
                                             std::string& errorOut) {
    if (!authorizeAction(workspaceId, userId, CollabAction::ReadWorkspace, errorOut)) {
        return false;
    }
    auto wsIt = workspaces_.find(workspaceId);
    if (wsIt == workspaces_.end()) {
        errorOut = "Workspace not found.";
        return false;
    }
    auto memberIt = wsIt->second.members.find(userId);
    if (memberIt == wsIt->second.members.end()) {
        errorOut = "Member not found.";
        return false;
    }
    memberIt->second.activeDocId = docId;
    return true;
}

void CollabSessionManager::setWorkspaceRoot(const std::string& workspaceId,
                                            const std::filesystem::path& rootPath) {
    if (auto it = workspaces_.find(workspaceId); it != workspaces_.end()) {
        it->second.hostWorkspaceRoot = rootPath;
    }
}

bool CollabSessionManager::isSafeRelativePath(std::string_view path) {
    return isSafeRelativeWorkspacePath(path);
}

const CollabWorkspace* CollabSessionManager::findWorkspace(
    const std::string& workspaceId) const noexcept {
    auto it = workspaces_.find(workspaceId);
    return it == workspaces_.end() ? nullptr : &it->second;
}

std::vector<CollabLogEntry> CollabSessionManager::logs() const {
    return logs_;
}

} // namespace forge::collab
