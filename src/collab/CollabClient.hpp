#pragma once

#include "collab/CollabTypes.hpp"
#include "collab/CrdtDocument.hpp"

#include <QObject>
#include <QTimer>
#include <QUrl>
#include <memory>
#include <string>
#include <unordered_map>

class QWebSocket;

namespace forge::collab {

/// WebSocket + CRDT collaboration client managing shared document sync, cursor presence,
/// and automatic reconnect/state recovery independently of editor UI widgets.
class CollabClient final : public QObject {
    Q_OBJECT

public:
    explicit CollabClient(QObject* parent = nullptr);
    ~CollabClient() override;

    void setAutoReconnect(bool enabled);

    void connectAndJoin(const QUrl& serverUrl,
                        const std::string& workspaceId,
                        const std::string& inviteToken,
                        const std::string& displayName,
                        const std::string& userIdHint = {});
    void disconnectFromSession();

    void openDocument(const std::string& docId, const std::string& initialContent = {});
    void submitLocalTextChange(const std::string& docId, const std::string& newText);
    void sendPresence(const CursorPresence& presence);
    void sendFileOp(FileOpKind kind,
                    const std::string& path,
                    const std::string& newPath = {},
                    std::optional<std::uint64_t> expectedVersion = std::nullopt);
    void sendActiveFile(const std::string& docId);
    void startSharedExecution(const std::string& sourcePath, std::uint32_t timeoutMs = 5000);
    void cancelSharedExecution();
    void startSharedDebug(const std::string& sourcePath,
                          const std::vector<std::pair<std::string, std::uint32_t>>& breakpoints = {});
    void stopSharedDebug();
    void transferSharedDebugControl(const std::string& targetUserId);
    void sendSharedDebugAction(const std::string& action, int frameLevel = 0);
    void sendSharedDebugBreakpoint(const std::string& op,
                                   const std::string& file,
                                   std::uint32_t line);

    [[nodiscard]] bool isAuthenticated() const noexcept;
    [[nodiscard]] std::string userId() const;
    [[nodiscard]] std::string colorHex() const;
    [[nodiscard]] ParticipantRole role() const noexcept;
    [[nodiscard]] std::string documentText(const std::string& docId) const;
    [[nodiscard]] std::shared_ptr<CrdtDocument> document(const std::string& docId) const;
    [[nodiscard]] std::vector<CollabUser> members() const;
    [[nodiscard]] std::vector<FileManifestEntry> manifest() const;

signals:
    void authenticated(const QString& userId, const QString& role);
    void documentTextUpdated(const QString& docId, const QString& fullText);
    void presenceUpdated(const forge::collab::CursorPresence& presence);
    void membersUpdated(const std::vector<forge::collab::CollabUser>& members);
    void manifestSynced(const std::vector<forge::collab::FileManifestEntry>& entries);
    void fileOpCommitted(const forge::collab::CollabFileOp& op);
    void activeFileChanged(const QString& userId, const QString& displayName,
                           const QString& colorHex, const QString& docId);
    void sharedExecutionStateChanged(const forge::collab::SharedExecutionStatus& status);
    void sharedExecutionOutput(quint64 jobId, const QString& stream, const QString& chunk);
    void sharedExecutionFinished(const forge::collab::SharedExecutionStatus& status);
    void sharedDebugStateChanged(const forge::collab::SharedDebugStatus& status);
    void peerJoined(const QString& userId, const QString& displayName, const QString& role);
    void peerLeft(const QString& userId, const QString& displayName);
    void reconnecting(int attempt);
    void disconnected();
    void errorReceived(const QString& code, const QString& message);

private slots:
    void onConnected();
    void onDisconnected();
    void onTextMessageReceived(const QString& message);
    void attemptReconnect();

private:
    void sendJson(const std::string& jsonText);

    std::unique_ptr<QWebSocket> socket_;
    QTimer reconnectTimer_;
    QUrl serverUrl_;
    std::string workspaceId_;
    std::string inviteToken_;
    std::string displayName_;
    std::string userId_;
    std::string colorHex_;
    ParticipantRole role_{ParticipantRole::Viewer};

    bool authenticated_{false};
    bool manualDisconnect_{false};
    bool autoReconnect_{true};
    int reconnectAttempt_{0};

    std::unordered_map<std::string, std::shared_ptr<CrdtDocument>> docs_;
    std::unordered_map<std::string, std::string> pendingInitialContent_;
    std::unordered_map<std::string, CollabUser> members_;
    std::unordered_map<std::string, FileManifestEntry> manifest_;
};

} // namespace forge::collab
