#include "collab/CollabTypes.hpp"

namespace forge::collab {

const char* toString(ParticipantRole role) noexcept {
    switch (role) {
    case ParticipantRole::Viewer:
        return "viewer";
    case ParticipantRole::Editor:
        return "editor";
    case ParticipantRole::Executor:
        return "executor";
    case ParticipantRole::Host:
        return "owner";
    }
    return "unknown";
}

std::optional<ParticipantRole> parseRole(std::string_view text) noexcept {
    if (text == "viewer") {
        return ParticipantRole::Viewer;
    }
    if (text == "editor") {
        return ParticipantRole::Editor;
    }
    if (text == "executor") {
        return ParticipantRole::Executor;
    }
    if (text == "owner" || text == "host") {
        return ParticipantRole::Host;
    }
    return std::nullopt;
}

const char* toString(CollabAction action) noexcept {
    switch (action) {
    case CollabAction::ReadWorkspace:
        return "read_workspace";
    case CollabAction::EditDocument:
        return "edit_document";
    case CollabAction::ManageFiles:
        return "manage_files";
    case CollabAction::InviteUser:
        return "invite_user";
    case CollabAction::ManageRoles:
        return "manage_roles";
    case CollabAction::ExecuteCode:
        return "execute_code";
    case CollabAction::DebugCode:
        return "debug_code";
    }
    return "unknown";
}

std::optional<CollabAction> parseAction(std::string_view text) noexcept {
    if (text == "read_workspace") {
        return CollabAction::ReadWorkspace;
    }
    if (text == "edit_document") {
        return CollabAction::EditDocument;
    }
    if (text == "manage_files") {
        return CollabAction::ManageFiles;
    }
    if (text == "invite_user") {
        return CollabAction::InviteUser;
    }
    if (text == "manage_roles") {
        return CollabAction::ManageRoles;
    }
    if (text == "execute_code") {
        return CollabAction::ExecuteCode;
    }
    if (text == "debug_code") {
        return CollabAction::DebugCode;
    }
    return std::nullopt;
}

bool isAllowed(ParticipantRole role, CollabAction action) noexcept {
    switch (role) {
    case ParticipantRole::Viewer:
        return action == CollabAction::ReadWorkspace;
    case ParticipantRole::Editor:
        return action == CollabAction::ReadWorkspace ||
               action == CollabAction::EditDocument ||
               action == CollabAction::ManageFiles;
    case ParticipantRole::Executor:
        return action == CollabAction::ReadWorkspace ||
               action == CollabAction::EditDocument ||
               action == CollabAction::ManageFiles ||
               action == CollabAction::ExecuteCode ||
               action == CollabAction::DebugCode;
    case ParticipantRole::Host:
        return true;
    }
    return false;
}

const char* toString(FileOpKind kind) noexcept {
    switch (kind) {
    case FileOpKind::CreateFile:
        return "create_file";
    case FileOpKind::CreateDir:
        return "create_dir";
    case FileOpKind::Rename:
        return "rename";
    case FileOpKind::Delete:
        return "delete";
    }
    return "unknown";
}

std::optional<FileOpKind> parseFileOpKind(std::string_view text) noexcept {
    if (text == "create_file") {
        return FileOpKind::CreateFile;
    }
    if (text == "create_dir") {
        return FileOpKind::CreateDir;
    }
    if (text == "rename") {
        return FileOpKind::Rename;
    }
    if (text == "delete") {
        return FileOpKind::Delete;
    }
    return std::nullopt;
}

std::string moduleVersion() noexcept {
    return "0.1.0";
}

} // namespace forge::collab
