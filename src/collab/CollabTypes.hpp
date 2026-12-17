#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace forge::collab {

class CrdtDocument;

/// Role-based access levels for collaborative workspace sessions.
enum class ParticipantRole {
    Viewer,
    Editor,
    Executor,
    Host
};

[[nodiscard]] const char* toString(ParticipantRole role) noexcept;
[[nodiscard]] std::optional<ParticipantRole> parseRole(std::string_view text) noexcept;

/// Server-enforced workspace actions.
enum class CollabAction {
    ReadWorkspace,
    EditDocument,
    ManageFiles,
    InviteUser,
    ManageRoles,
    ExecuteCode,
    DebugCode
};

[[nodiscard]] const char* toString(CollabAction action) noexcept;
[[nodiscard]] std::optional<CollabAction> parseAction(std::string_view text) noexcept;
[[nodiscard]] bool isAllowed(ParticipantRole role, CollabAction action) noexcept;

struct InvitationToken {
    std::string token;
    std::string workspaceId;
    ParticipantRole role{ParticipantRole::Viewer};
    std::chrono::system_clock::time_point expiresAt{};
    bool revoked{false};
    bool singleUse{false};
    bool used{false};
};

enum class FileOpKind {
    CreateFile,
    CreateDir,
    Rename,
    Delete
};

[[nodiscard]] const char* toString(FileOpKind kind) noexcept;
[[nodiscard]] std::optional<FileOpKind> parseFileOpKind(std::string_view text) noexcept;

struct FileManifestEntry {
    std::string docId;
    std::string path;
    bool isDirectory{false};
    std::uint64_t version{1};
};

struct CollabFileOp {
    std::uint64_t seq{0};
    FileOpKind kind{FileOpKind::CreateFile};
    std::string docId;
    std::string path;
    std::string newPath;
    std::uint64_t version{1};
    std::string authorUserId;
};

struct CollabUser {
    std::string userId;
    std::string displayName;
    ParticipantRole role{ParticipantRole::Viewer};
    bool connected{true};
    std::string colorHex;
    std::string activeDocId;
};

struct CursorPresence {
    std::string userId;
    std::string displayName;
    std::string colorHex;
    std::string docId;
    int line{1};
    int column{1};
    int selStartLine{1};
    int selStartColumn{1};
    int selEndLine{1};
    int selEndColumn{1};
};

struct SharedExecutionStatus {
    std::uint64_t jobId{0};
    std::string workspaceId;
    std::string initiatorUserId;
    std::string initiatorName;
    std::string sourcePath;
    std::string state;
    int exitCode{0};
    int termSignal{0};
    bool timedOut{false};
    bool cancelled{false};
    std::string summary;
};

struct SharedDebugFrame {
    int level{0};
    std::string function;
    std::string file;
    std::uint32_t line{0};
};

struct SharedDebugVar {
    std::string name;
    std::string type;
    std::string value;
    bool unavailable{false};
    bool truncated{false};
};

struct SharedDebugStatus {
    std::uint64_t sessionId{0};
    std::string workspaceId;
    std::string controllerUserId;
    std::string controllerName;
    std::string sourcePath;
    std::string state;
    std::string currentFile;
    std::uint32_t currentLine{0};
    std::string currentFunction;
    std::string summary;
    std::vector<SharedDebugFrame> stack;
    std::vector<SharedDebugVar> locals;
};

struct CollabWorkspace {
    std::string workspaceId;
    std::string name;
    std::string ownerUserId;
    std::filesystem::path hostWorkspaceRoot;
    std::unordered_map<std::string, CollabUser> members;
    std::unordered_map<std::string, InvitationToken> invitations;
    std::unordered_map<std::string, std::shared_ptr<CrdtDocument>> documents;
    std::unordered_map<std::string, FileManifestEntry> manifestByPath;
    std::vector<CollabFileOp> fileOpLog;
    std::uint64_t nextFileOpSeq{1};
};

struct CollabLogEntry {
    std::string timestampIso;
    std::string level;
    std::string event;
    std::string workspaceId;
    std::string userId;
    std::string detail;
};

[[nodiscard]] std::string moduleVersion() noexcept;

} // namespace forge::collab
