#pragma once

#include "collab/CollabSessionManager.hpp"
#include "debugger/GdbMiAdapter.hpp"
#include "execution/IBuildService.hpp"
#include "execution/IExecutionService.hpp"

#include <QHostAddress>
#include <QObject>
#include <QUrl>
#include <memory>
#include <unordered_map>

class QWebSocket;
class QWebSocketServer;

namespace forge::collab {

/// WebSocket-based collaboration server enforcing authentication, invitation validation,
/// server-side role permissions, message validation, disconnect handling, and structured logging.
class CollabServer final : public QObject {
    Q_OBJECT

public:
    explicit CollabServer(QObject* parent = nullptr);
    ~CollabServer() override;

    [[nodiscard]] bool start(const QHostAddress& address = QHostAddress::LocalHost,
                             quint16 port = 0);
    void stop();

    [[nodiscard]] bool isListening() const noexcept;
    [[nodiscard]] quint16 port() const noexcept;
    [[nodiscard]] QUrl url() const;
    [[nodiscard]] std::size_t connectedClientCount() const noexcept;

    [[nodiscard]] CollabSessionManager& sessionManager() noexcept;
    [[nodiscard]] const CollabSessionManager& sessionManager() const noexcept;

signals:
    void logRecorded(const forge::collab::CollabLogEntry& entry);

private slots:
    void onNewConnection();
    void onTextMessageReceived(const QString& message);
    void onBinaryMessageReceived(const QByteArray& data);
    void onClientDisconnected();

private:
    struct ClientConnection {
        QWebSocket* socket{nullptr};
        bool authenticated{false};
        std::string workspaceId;
        std::string userId;
        std::string displayName;
        std::string colorHex;
        ParticipantRole role{ParticipantRole::Viewer};
    };

    struct ActiveSharedJob {
        forge::execution::JobId jobId{0};
        std::string workspaceId;
        std::string initiatorUserId;
        std::string initiatorName;
        std::string sourcePath;
        bool building{false};
        bool running{false};
        bool cancelRequested{false};
        std::string cancelReason;
    };

    struct ActiveSharedDebugSession {
        std::uint64_t sessionId{0};
        std::string workspaceId;
        std::string hostUserId;
        std::string controllerUserId;
        std::string controllerName;
        std::string sourcePath;
        std::filesystem::path wsRoot;
        std::filesystem::path tempExePath;
        std::unique_ptr<forge::debugger::GdbMiAdapter> adapter;
        std::string state{"Building"};
        std::string currentFile;
        std::uint32_t currentLine{0};
        std::string currentFunction;
        std::string summary;
        std::vector<SharedDebugFrame> stack;
        std::vector<SharedDebugVar> locals;
        bool initialRunIssued{false};
    };

    void handleExecStartRequest(const ClientConnection& conn, QWebSocket* socket,
                                const nlohmann::json& payload);
    void handleExecCancelRequest(const ClientConnection& conn, QWebSocket* socket);
    void cancelActiveJobForWorkspace(const std::string& workspaceId, const std::string& reason);
    void broadcastSharedExecState(const ActiveSharedJob& job, const std::string& state);
    void broadcastSharedExecFinished(const ActiveSharedJob& job,
                                     const std::string& state,
                                     int exitCode,
                                     int termSignal,
                                     bool timedOut,
                                     bool cancelled,
                                     const std::string& summary);

    void handleDebugStartRequest(const ClientConnection& conn, QWebSocket* socket,
                                 const nlohmann::json& payload);
    void handleDebugStopRequest(const ClientConnection& conn, QWebSocket* socket);
    void handleDebugTransferControl(const ClientConnection& conn, QWebSocket* socket,
                                    const nlohmann::json& payload);
    void handleDebugControlAction(const ClientConnection& conn, QWebSocket* socket,
                                  const nlohmann::json& payload);
    void handleDebugBreakpointOp(const ClientConnection& conn, QWebSocket* socket,
                                 const nlohmann::json& payload);
    void stopDebugSessionForWorkspace(const std::string& workspaceId, const std::string& reason);
    void broadcastSharedDebugState(const ActiveSharedDebugSession& session);
    [[nodiscard]] nlohmann::json serializeDebugState(const ActiveSharedDebugSession& session) const;

    void sendJson(QWebSocket* socket, const nlohmann::json& payload);
    void sendError(QWebSocket* socket, const std::string& code, const std::string& message);
    void broadcastToWorkspace(const std::string& workspaceId,
                              const nlohmann::json& payload,
                              QWebSocket* exclude = nullptr);

    std::unique_ptr<QWebSocketServer> wsServer_;
    CollabSessionManager sessionManager_;
    std::unique_ptr<forge::execution::IBuildService> buildService_;
    std::unique_ptr<forge::execution::IExecutionService> executionService_;
    forge::execution::JobId nextExecJobId_{1};
    std::uint64_t nextDebugSessionId_{1};
    std::unordered_map<std::string, ActiveSharedJob> activeSharedJobs_;
    std::unordered_map<std::string, ActiveSharedDebugSession> activeDebugSessions_;
    std::unordered_map<QWebSocket*, ClientConnection> clients_;
    std::unordered_map<std::string, CursorPresence> presences_;
};

} // namespace forge::collab
