#pragma once

#include "collab/CollabTypes.hpp"
#include "collab/CrdtDocument.hpp"

#include <chrono>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace forge::collab {

struct WorkspaceCreateResult {
    bool ok{false};
    std::string workspaceId;
    std::string ownerUserId;
    std::string error;
};

struct InviteCreateResult {
    bool ok{false};
    InvitationToken invitation;
    std::string error;
};

struct AuthJoinResult {
    bool ok{false};
    std::string workspaceId;
    std::string userId;
    std::string displayName;
    std::string colorHex;
    ParticipantRole role{ParticipantRole::Viewer};
    std::string errorCode;
    std::string error;
};

/// Server-side session, identity, invitation, RBAC, message validation, and structured log manager.
class CollabSessionManager final {
public:
    static constexpr std::size_t kMaxMessageBytes = 256 * 1024;

    using LogCallback = std::function<void(const CollabLogEntry&)>;

    void setLogCallback(LogCallback callback);

    [[nodiscard]] WorkspaceCreateResult createWorkspace(const std::string& name,
                                                        const std::string& ownerDisplayName);

    [[nodiscard]] InviteCreateResult createInvitation(
        const std::string& workspaceId,
        const std::string& actorUserId,
        ParticipantRole role,
        std::chrono::seconds ttl,
        bool singleUse = false,
        std::chrono::system_clock::time_point now = std::chrono::system_clock::now());

    [[nodiscard]] bool revokeInvitation(const std::string& workspaceId,
                                        const std::string& actorUserId,
                                        const std::string& token,
                                        std::string& errorOut);

    [[nodiscard]] AuthJoinResult authenticateJoin(
        const std::string& workspaceId,
        const std::string& inviteToken,
        const std::string& displayName,
        const std::string& existingUserIdHint = {},
        std::chrono::system_clock::time_point now = std::chrono::system_clock::now());

    [[nodiscard]] bool authorizeAction(const std::string& workspaceId,
                                       const std::string& userId,
                                       CollabAction action,
                                       std::string& errorOut);

    [[nodiscard]] bool changeRole(const std::string& workspaceId,
                                  const std::string& actorUserId,
                                  const std::string& targetUserId,
                                  ParticipantRole newRole,
                                  std::string& errorOut);

    [[nodiscard]] std::shared_ptr<CrdtDocument> getOrCreateDocument(
        const std::string& workspaceId,
        const std::string& userId,
        const std::string& docId,
        const std::string& initialContent,
        std::string& errorOut);

    [[nodiscard]] bool applyDocumentUpdate(const std::string& workspaceId,
                                           const std::string& userId,
                                           const std::string& docId,
                                           const std::vector<std::uint8_t>& updateBytes,
                                           std::string& errorOut);

    [[nodiscard]] std::shared_ptr<CrdtDocument> findDocument(
        const std::string& workspaceId,
        const std::string& docId) const;

    [[nodiscard]] bool applyFileOp(const std::string& workspaceId,
                                   const std::string& userId,
                                   FileOpKind kind,
                                   const std::string& path,
                                   const std::string& newPath,
                                   std::optional<std::uint64_t> expectedVersion,
                                   CollabFileOp& opOut,
                                   std::string& errorCodeOut,
                                   std::string& errorOut);

    [[nodiscard]] bool setActiveDocument(const std::string& workspaceId,
                                         const std::string& userId,
                                         const std::string& docId,
                                         std::string& errorOut);

    void setWorkspaceRoot(const std::string& workspaceId,
                          const std::filesystem::path& rootPath);

    [[nodiscard]] static bool isSafeRelativePath(std::string_view path);

    void markDisconnected(const std::string& workspaceId, const std::string& userId);

    [[nodiscard]] static bool validateIncomingMessage(std::string_view rawText,
                                                      nlohmann::json& parsedOut,
                                                      std::string& errorOut);

    [[nodiscard]] const CollabWorkspace* findWorkspace(
        const std::string& workspaceId) const noexcept;
    [[nodiscard]] std::vector<CollabLogEntry> logs() const;

    void recordLog(const std::string& level,
                   const std::string& event,
                   const std::string& workspaceId,
                   const std::string& userId,
                   const std::string& detail);

private:
    [[nodiscard]] static std::string generateUuid();
    [[nodiscard]] static std::string generateToken();
    [[nodiscard]] static std::string currentTimestampIso();

    std::unordered_map<std::string, CollabWorkspace> workspaces_;
    std::vector<CollabLogEntry> logs_;
    LogCallback logCallback_;
};

} // namespace forge::collab
