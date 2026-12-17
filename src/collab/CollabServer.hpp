#pragma once

#include "collab/CollabSessionManager.hpp"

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

    void sendJson(QWebSocket* socket, const nlohmann::json& payload);
    void sendError(QWebSocket* socket, const std::string& code, const std::string& message);
    void broadcastToWorkspace(const std::string& workspaceId,
                              const nlohmann::json& payload,
                              QWebSocket* exclude = nullptr);

    std::unique_ptr<QWebSocketServer> wsServer_;
    CollabSessionManager sessionManager_;
    std::unordered_map<QWebSocket*, ClientConnection> clients_;
    std::unordered_map<std::string, CursorPresence> presences_;
};

} // namespace forge::collab
