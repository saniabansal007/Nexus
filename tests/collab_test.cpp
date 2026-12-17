#include "collab/CollabServer.hpp"
#include "collab/CollabSessionManager.hpp"

#include <QWebSocket>
#include <QtTest/QtTest>
#include <nlohmann/json.hpp>

using namespace forge::collab;

namespace {

bool waitForMessages(const QStringList& messages, int minCount, int timeoutMs = 5000) {
    return QTest::qWaitFor([&]() { return messages.size() >= minCount; }, timeoutMs);
}

} // namespace

class ForgeCollabTest final : public QObject {
    Q_OBJECT

private slots:
    void createsWorkspaceIssuesExpiringTokensAndRejoinsWithStableIds();
    void rejectsExpiredRevokedAndInvalidInvitations();
    void enforcesServerSideRolePermissionsOverWebSocket();
    void handlesInvalidMalformedAndUnauthenticatedMessages();
    void handlesDisconnectsAndBroadcastsPeerLeftWithLogs();
};

void ForgeCollabTest::createsWorkspaceIssuesExpiringTokensAndRejoinsWithStableIds() {
    CollabSessionManager mgr;
    const auto ws = mgr.createWorkspace("FORGE Demo", "Alice");
    QVERIFY(ws.ok);
    QVERIFY(!ws.workspaceId.empty());
    QVERIFY(!ws.ownerUserId.empty());

    const auto baseTime = std::chrono::system_clock::now();
    const auto inv = mgr.createInvitation(ws.workspaceId, ws.ownerUserId,
                                          ParticipantRole::Editor,
                                          std::chrono::seconds(60), false, baseTime);
    QVERIFY(inv.ok);
    QVERIFY(!inv.invitation.token.empty());

    const auto join1 = mgr.authenticateJoin(ws.workspaceId, inv.invitation.token, "Bob",
                                              "", baseTime + std::chrono::seconds(5));
    QVERIFY(join1.ok);
    QCOMPARE(join1.role, ParticipantRole::Editor);
    QVERIFY(!join1.userId.empty());

    mgr.markDisconnected(ws.workspaceId, join1.userId);
    const auto* wsPtr = mgr.findWorkspace(ws.workspaceId);
    QVERIFY(wsPtr != nullptr);
    QVERIFY(!wsPtr->members.at(join1.userId).connected);

    // Rejoin with existingUserIdHint preserves the stable userId.
    const auto join2 = mgr.authenticateJoin(ws.workspaceId, inv.invitation.token, "Bob",
                                              join1.userId, baseTime + std::chrono::seconds(10));
    QVERIFY(join2.ok);
    QCOMPARE(join2.userId, join1.userId);
    QVERIFY(wsPtr->members.at(join1.userId).connected);
}

void ForgeCollabTest::rejectsExpiredRevokedAndInvalidInvitations() {
    CollabSessionManager mgr;
    const auto ws = mgr.createWorkspace("Private WS", "Owner");
    QVERIFY(ws.ok);

    const auto t0 = std::chrono::system_clock::now();
    const auto expInv = mgr.createInvitation(ws.workspaceId, ws.ownerUserId,
                                             ParticipantRole::Viewer,
                                             std::chrono::seconds(10), false, t0);
    QVERIFY(expInv.ok);

    // Expired token
    const auto expJoin = mgr.authenticateJoin(ws.workspaceId, expInv.invitation.token, "Eve",
                                                "", t0 + std::chrono::seconds(15));
    QVERIFY(!expJoin.ok);
    QCOMPARE(expJoin.errorCode, std::string("INVITATION_EXPIRED"));

    // Revoked token
    const auto revInv = mgr.createInvitation(ws.workspaceId, ws.ownerUserId,
                                             ParticipantRole::Editor,
                                             std::chrono::seconds(300), false, t0);
    QVERIFY(revInv.ok);
    std::string err;
    QVERIFY(mgr.revokeInvitation(ws.workspaceId, ws.ownerUserId, revInv.invitation.token, err));
    const auto revJoin = mgr.authenticateJoin(ws.workspaceId, revInv.invitation.token, "Eve",
                                                "", t0 + std::chrono::seconds(1));
    QVERIFY(!revJoin.ok);
    QCOMPARE(revJoin.errorCode, std::string("INVITATION_REVOKED"));

    // Single-use token cannot be redeemed twice by a new user
    const auto oneInv = mgr.createInvitation(ws.workspaceId, ws.ownerUserId,
                                             ParticipantRole::Viewer,
                                             std::chrono::seconds(300), true, t0);
    QVERIFY(oneInv.ok);
    QVERIFY(mgr.authenticateJoin(ws.workspaceId, oneInv.invitation.token, "User1", "", t0).ok);
    const auto secondUse =
        mgr.authenticateJoin(ws.workspaceId, oneInv.invitation.token, "User2", "", t0);
    QVERIFY(!secondUse.ok);
    QCOMPARE(secondUse.errorCode, std::string("INVITATION_USED"));

    // Invalid workspace & invalid token
    QVERIFY(!mgr.authenticateJoin("bad-ws", oneInv.invitation.token, "User", "", t0).ok);
    QVERIFY(!mgr.authenticateJoin(ws.workspaceId, "bogus-token", "User", "", t0).ok);
}

void ForgeCollabTest::enforcesServerSideRolePermissionsOverWebSocket() {
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));

    const auto ws = server.sessionManager().createWorkspace("Collab Repo", "HostUser");
    QVERIFY(ws.ok);
    const auto hostInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Host, std::chrono::seconds(300));
    const auto viewerInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Viewer, std::chrono::seconds(300));
    const auto editorInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Editor, std::chrono::seconds(300));
    QVERIFY(hostInv.ok && viewerInv.ok && editorInv.ok);

    QWebSocket viewerSock;
    QStringList viewerMsgs;
    connect(&viewerSock, &QWebSocket::textMessageReceived, &viewerSock,
            [&](const QString& m) { viewerMsgs.push_back(m); });
    viewerSock.open(server.url());
    QVERIFY(QTest::qWaitFor([&]() { return viewerSock.state() == QAbstractSocket::ConnectedState; }, 5000));

    // Authenticate as Viewer
    viewerSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "AUTH_JOIN"},
        {"workspaceId", ws.workspaceId},
        {"inviteToken", viewerInv.invitation.token},
        {"displayName", "ViewerOne"}
    }.dump()));
    QVERIFY(waitForMessages(viewerMsgs, 1));
    const auto viewerAuth = nlohmann::json::parse(viewerMsgs[0].toStdString());
    QCOMPARE(viewerAuth["type"].get<std::string>(), std::string("AUTH_OK"));
    QCOMPARE(viewerAuth["role"].get<std::string>(), std::string("viewer"));
    const std::string viewerId = viewerAuth["userId"].get<std::string>();

    // Viewer attempts edit_document directly over WebSocket -> MUST be denied by server
    viewerSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "ACTION_REQUEST"},
        {"action", "edit_document"}
    }.dump()));
    QVERIFY(waitForMessages(viewerMsgs, 2));
    const auto deniedJson = nlohmann::json::parse(viewerMsgs[1].toStdString());
    QCOMPARE(deniedJson["type"].get<std::string>(), std::string("ERROR"));
    QCOMPARE(deniedJson["code"].get<std::string>(), std::string("PERMISSION_DENIED"));

    // Connect as Editor and verify edit_document succeeds while create_invite is denied
    QWebSocket editorSock;
    QStringList editorMsgs;
    connect(&editorSock, &QWebSocket::textMessageReceived, &editorSock,
            [&](const QString& m) { editorMsgs.push_back(m); });
    editorSock.open(server.url());
    QVERIFY(QTest::qWaitFor([&]() { return editorSock.state() == QAbstractSocket::ConnectedState; }, 5000));

    editorSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "AUTH_JOIN"},
        {"workspaceId", ws.workspaceId},
        {"inviteToken", editorInv.invitation.token},
        {"displayName", "EditorOne"}
    }.dump()));
    QVERIFY(waitForMessages(editorMsgs, 1));
    QCOMPARE(nlohmann::json::parse(editorMsgs[0].toStdString())["role"].get<std::string>(),
             std::string("editor"));

    editorSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "ACTION_REQUEST"},
        {"action", "edit_document"}
    }.dump()));
    QVERIFY(waitForMessages(editorMsgs, 2));
    QCOMPARE(nlohmann::json::parse(editorMsgs[1].toStdString())["type"].get<std::string>(),
             std::string("ACTION_ACK"));

    editorSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "CREATE_INVITE"},
        {"role", "editor"},
        {"ttlSeconds", 60}
    }.dump()));
    QVERIFY(waitForMessages(editorMsgs, 3));
    QCOMPARE(nlohmann::json::parse(editorMsgs[2].toStdString())["code"].get<std::string>(),
             std::string("PERMISSION_DENIED"));

    // Owner promotes Viewer to Editor over WebSocket, and Viewer can then edit
    QWebSocket hostSock;
    QStringList hostMsgs;
    connect(&hostSock, &QWebSocket::textMessageReceived, &hostSock,
            [&](const QString& m) { hostMsgs.push_back(m); });
    hostSock.open(server.url());
    QVERIFY(QTest::qWaitFor([&]() { return hostSock.state() == QAbstractSocket::ConnectedState; }, 5000));
    hostSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "AUTH_JOIN"},
        {"workspaceId", ws.workspaceId},
        {"inviteToken", hostInv.invitation.token},
        {"displayName", "HostUser"},
        {"userIdHint", ws.ownerUserId}
    }.dump()));
    QVERIFY(waitForMessages(hostMsgs, 1));

    hostSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "CHANGE_ROLE"},
        {"targetUserId", viewerId},
        {"role", "editor"}
    }.dump()));
    QVERIFY(QTest::qWaitFor([&]() {
        for (const auto& m : viewerMsgs) {
            const auto j = nlohmann::json::parse(m.toStdString(), nullptr, false);
            if (!j.is_discarded() && j.value("type", "") == "ROLE_CHANGED") {
                return true;
            }
        }
        return false;
    }, 5000));
    // After ROLE_CHANGED arrives, viewer can edit:
    viewerSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "ACTION_REQUEST"},
        {"action", "edit_document"}
    }.dump()));
    QVERIFY(QTest::qWaitFor([&]() {
        for (const auto& m : viewerMsgs) {
            const auto j = nlohmann::json::parse(m.toStdString(), nullptr, false);
            if (!j.is_discarded() && j.value("type", "") == "ACTION_ACK") {
                return true;
            }
        }
        return false;
    }, 5000));
}

void ForgeCollabTest::handlesInvalidMalformedAndUnauthenticatedMessages() {
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));

    QWebSocket sock;
    QStringList msgs;
    connect(&sock, &QWebSocket::textMessageReceived, &sock,
            [&](const QString& m) { msgs.push_back(m); });
    sock.open(server.url());
    QVERIFY(QTest::qWaitFor([&]() { return sock.state() == QAbstractSocket::ConnectedState; }, 5000));

    // Malformed JSON
    sock.sendTextMessage(QStringLiteral("{not json"));
    QVERIFY(waitForMessages(msgs, 1));
    QCOMPARE(nlohmann::json::parse(msgs[0].toStdString())["code"].get<std::string>(),
             std::string("INVALID_MESSAGE"));

    // Unauthenticated action
    sock.sendTextMessage(QStringLiteral("{\"type\":\"ACTION_REQUEST\",\"action\":\"edit_document\"}"));
    QVERIFY(waitForMessages(msgs, 2));
    QCOMPARE(nlohmann::json::parse(msgs[1].toStdString())["code"].get<std::string>(),
             std::string("UNAUTHENTICATED"));

    // Bad invite closes socket with AUTH_ERROR
    sock.sendTextMessage(QStringLiteral(
        "{\"type\":\"AUTH_JOIN\",\"workspaceId\":\"missing\",\"inviteToken\":\"bad\",\"displayName\":\"X\"}"));
    QVERIFY(waitForMessages(msgs, 3));
    QCOMPARE(nlohmann::json::parse(msgs[2].toStdString())["type"].get<std::string>(),
             std::string("AUTH_ERROR"));
    QVERIFY(QTest::qWaitFor([&]() { return sock.state() == QAbstractSocket::UnconnectedState; }, 5000));
}

void ForgeCollabTest::handlesDisconnectsAndBroadcastsPeerLeftWithLogs() {
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));

    std::vector<CollabLogEntry> observedLogs;
    connect(&server, &CollabServer::logRecorded, &server,
            [&](const CollabLogEntry& e) { observedLogs.push_back(e); });

    const auto ws = server.sessionManager().createWorkspace("Disconnect Test", "Owner");
    const auto inv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Editor, std::chrono::seconds(300));
    QVERIFY(inv.ok);

    QWebSocket sockA;
    QStringList msgsA;
    connect(&sockA, &QWebSocket::textMessageReceived, &sockA,
            [&](const QString& m) { msgsA.push_back(m); });
    sockA.open(server.url());
    QVERIFY(QTest::qWaitFor([&]() { return sockA.state() == QAbstractSocket::ConnectedState; }, 5000));
    sockA.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "AUTH_JOIN"},
        {"workspaceId", ws.workspaceId},
        {"inviteToken", inv.invitation.token},
        {"displayName", "Alice"}
    }.dump()));
    QVERIFY(waitForMessages(msgsA, 1));

    QWebSocket sockB;
    QStringList msgsB;
    connect(&sockB, &QWebSocket::textMessageReceived, &sockB,
            [&](const QString& m) { msgsB.push_back(m); });
    sockB.open(server.url());
    QVERIFY(QTest::qWaitFor([&]() { return sockB.state() == QAbstractSocket::ConnectedState; }, 5000));
    sockB.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "AUTH_JOIN"},
        {"workspaceId", ws.workspaceId},
        {"inviteToken", inv.invitation.token},
        {"displayName", "Bob"}
    }.dump()));
    QVERIFY(waitForMessages(msgsB, 1));
    QVERIFY(waitForMessages(msgsA, 2)); // AUTH_OK + PEER_JOINED (Bob)

    // Disconnect Bob and verify Alice receives PEER_LEFT and server logs peer_disconnected.
    sockB.close();
    QVERIFY(waitForMessages(msgsA, 3));
    const auto leftJson = nlohmann::json::parse(msgsA[2].toStdString());
    QCOMPARE(leftJson["type"].get<std::string>(), std::string("PEER_LEFT"));
    QCOMPARE(leftJson["displayName"].get<std::string>(), std::string("Bob"));

    const bool hasDisconnectLog = std::any_of(
        observedLogs.begin(), observedLogs.end(),
        [](const CollabLogEntry& e) { return e.event == "peer_disconnected"; });
    QVERIFY(hasDisconnectLog);
}

QTEST_MAIN(ForgeCollabTest)
#include "collab_test.moc"
