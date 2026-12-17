#include "collab/CollabClient.hpp"
#include "collab/CollabServer.hpp"
#include "collab/CollabSessionManager.hpp"
#include "collab/CrdtDocument.hpp"
#include "execution/GccClangBuildService.hpp"

#include <QTemporaryDir>
#include <QWebSocket>
#include <QtTest/QtTest>
#include <fstream>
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
    void crdtConvergenceAcrossOutOfOrderConcurrentEdits();
    void viewerCannotPushCrdtDocUpdateOverWebSocket();
    void reconnectRecoveryMergesOfflineEditsWithoutDataLoss();
    void twoSeparateCollabClientsEditSameFileAndSharePresence();
    void simultaneousConflictingFileOpsResolveDeterministicallyWithoutOverwrite();
    void fileCreateRenameDeleteAndActiveFileSyncOverWebSocket();
    void reconnectSyncsMissedFileOpsAndCollaboratorStatus();
    void sharedExecutionEnforcesPermissionsOnServer();
    void sharedExecutionStreamsOutputAndReportsExitStatus();
    void sharedExecutionTimeoutAndInitiatorDisconnect();
    void sharedDebugEnforcesPermissionsAndFailClosedSandbox();
    void sharedDebugRunsSandboxedTransfersControlAndHandlesDisconnect();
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

void ForgeCollabTest::crdtConvergenceAcrossOutOfOrderConcurrentEdits() {
    CrdtDocument seed("int main() {\n    return 0;\n}\n");
    const auto snapshot = seed.encodeSnapshot();

    CrdtDocument r1;
    CrdtDocument r2;
    CrdtDocument r3;
    std::string err;
    QVERIFY(r1.applyRemoteUpdate(snapshot, err));
    QVERIFY(r2.applyRemoteUpdate(snapshot, err));
    QVERIFY(r3.applyRemoteUpdate(snapshot, err));

    // Concurrent edits from 3 users at overlapping/nearby positions:
    const auto u1 = r1.insert(13, "    int x = 1;\n");
    const auto u2 = r2.insert(0, "// FORGE CRDT\n");
    const auto u3 = r3.remove(24, 1); // remove '0'
    const auto u3b = r3.insert(24, "42");

    // Replicas applying all updates in different permutations must converge identically:
    CrdtDocument p1;
    CrdtDocument p2;
    CrdtDocument p3;
    QVERIFY(p1.applyRemoteUpdate(snapshot, err));
    QVERIFY(p2.applyRemoteUpdate(snapshot, err));
    QVERIFY(p3.applyRemoteUpdate(snapshot, err));

    // Order 1: u1 -> u2 -> u3 -> u3b
    QVERIFY(p1.applyRemoteUpdate(u1, err));
    QVERIFY(p1.applyRemoteUpdate(u2, err));
    QVERIFY(p1.applyRemoteUpdate(u3, err));
    QVERIFY(p1.applyRemoteUpdate(u3b, err));

    // Order 2: u3 -> u3b -> u1 -> u2
    QVERIFY(p2.applyRemoteUpdate(u3, err));
    QVERIFY(p2.applyRemoteUpdate(u3b, err));
    QVERIFY(p2.applyRemoteUpdate(u1, err));
    QVERIFY(p2.applyRemoteUpdate(u2, err));

    // Order 3: u2 -> u3 -> u1 -> u3b
    QVERIFY(p3.applyRemoteUpdate(u2, err));
    QVERIFY(p3.applyRemoteUpdate(u3, err));
    QVERIFY(p3.applyRemoteUpdate(u1, err));
    QVERIFY(p3.applyRemoteUpdate(u3b, err));

    const std::string expected = p1.text();
    QCOMPARE(p2.text(), expected);
    QCOMPARE(p3.text(), expected);
    QVERIFY(expected.find("// FORGE CRDT\n") != std::string::npos);
    QVERIFY(expected.find("int x = 1;") != std::string::npos);
    QVERIFY(expected.find("return 42;") != std::string::npos);
}

void ForgeCollabTest::viewerCannotPushCrdtDocUpdateOverWebSocket() {
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));

    const auto ws = server.sessionManager().createWorkspace("Doc RBAC", "Host");
    const auto ownerInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Host, std::chrono::seconds(300));
    const auto viewerInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Viewer, std::chrono::seconds(300));

    CollabClient ownerClient;
    ownerClient.setAutoReconnect(false);
    ownerClient.connectAndJoin(server.url(), ws.workspaceId, ownerInv.invitation.token, "Host");
    QVERIFY(QTest::qWaitFor([&]() { return ownerClient.isAuthenticated(); }, 5000));
    ownerClient.openDocument("main.cpp", "const int k = 1;\n");
    QVERIFY(QTest::qWaitFor([&]() {
        return ownerClient.documentText("main.cpp") == "const int k = 1;\n";
    }, 5000));

    QWebSocket viewerSock;
    QStringList viewerMsgs;
    connect(&viewerSock, &QWebSocket::textMessageReceived, &viewerSock,
            [&](const QString& m) { viewerMsgs.push_back(m); });
    viewerSock.open(server.url());
    QVERIFY(QTest::qWaitFor([&]() { return viewerSock.state() == QAbstractSocket::ConnectedState; }, 5000));
    viewerSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "AUTH_JOIN"},
        {"workspaceId", ws.workspaceId},
        {"inviteToken", viewerInv.invitation.token},
        {"displayName", "Viewer"}
    }.dump()));
    QVERIFY(waitForMessages(viewerMsgs, 1));

    CrdtDocument rogueDoc("const int k = 1;\n");
    const auto rogueDelta = rogueDoc.insert(0, "// hacked\n");
    const QByteArray raw(reinterpret_cast<const char*>(rogueDelta.data()),
                         static_cast<qsizetype>(rogueDelta.size()));
    viewerSock.sendTextMessage(QString::fromStdString(nlohmann::json{
        {"type", "DOC_UPDATE"},
        {"docId", "main.cpp"},
        {"updateBase64", raw.toBase64().toStdString()}
    }.dump()));
    QVERIFY(waitForMessages(viewerMsgs, 2));
    const auto errJson = nlohmann::json::parse(viewerMsgs[1].toStdString());
    QCOMPARE(errJson["code"].get<std::string>(), std::string("PERMISSION_DENIED"));

    const auto serverDoc = server.sessionManager().findDocument(ws.workspaceId, "main.cpp");
    QVERIFY(serverDoc != nullptr);
    QCOMPARE(serverDoc->text(), std::string("const int k = 1;\n"));
}

void ForgeCollabTest::reconnectRecoveryMergesOfflineEditsWithoutDataLoss() {
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));

    const auto ws = server.sessionManager().createWorkspace("Reconnect WS", "Alice");
    const auto inv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Editor, std::chrono::seconds(300));

    CollabClient clientA;
    CollabClient clientB;
    clientA.setAutoReconnect(false);
    clientB.setAutoReconnect(false);

    clientA.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Alice");
    clientB.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Bob");
    QVERIFY(QTest::qWaitFor([&]() {
        return clientA.isAuthenticated() && clientB.isAuthenticated();
    }, 5000));

    clientA.openDocument("app.cpp", "line1\nline2\n");
    QVERIFY(QTest::qWaitFor([&]() {
        return clientA.documentText("app.cpp") == "line1\nline2\n";
    }, 5000));
    clientB.openDocument("app.cpp");
    QVERIFY(QTest::qWaitFor([&]() {
        return clientB.documentText("app.cpp") == "line1\nline2\n";
    }, 5000));

    // Disconnect Bob, make concurrent offline edit on Bob and online edit on Alice.
    clientB.disconnectFromSession();
    QVERIFY(QTest::qWaitFor([&]() { return !clientB.isAuthenticated(); }, 5000));

    clientA.submitLocalTextChange("app.cpp", "// Alice online\nline1\nline2\n");
    clientB.submitLocalTextChange("app.cpp", "line1\nline2\n// Bob offline\n");

    // Reconnect Bob -> state-vector sync merges both edits without data loss!
    clientB.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Bob");
    QVERIFY(QTest::qWaitFor([&]() {
        const std::string a = clientA.documentText("app.cpp");
        const std::string b = clientB.documentText("app.cpp");
        return a == b &&
               a.find("// Alice online") != std::string::npos &&
               a.find("// Bob offline") != std::string::npos;
    }, 5000));
}

void ForgeCollabTest::twoSeparateCollabClientsEditSameFileAndSharePresence() {
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));

    const auto ws = server.sessionManager().createWorkspace("Pair Prog", "Alice");
    const auto inv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Editor, std::chrono::seconds(300));

    CollabClient clientA;
    CollabClient clientB;
    clientA.setAutoReconnect(false);
    clientB.setAutoReconnect(false);

    std::vector<CursorPresence> presencesSeenByB;
    connect(&clientB, &CollabClient::presenceUpdated, &clientB,
            [&](const CursorPresence& p) { presencesSeenByB.push_back(p); });

    clientA.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Alice");
    clientB.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Bob");
    QVERIFY(QTest::qWaitFor([&]() {
        return clientA.isAuthenticated() && clientB.isAuthenticated();
    }, 5000));

    clientA.openDocument("main.cpp", "int main() {\n    return 0;\n}\n");
    QVERIFY(QTest::qWaitFor([&]() {
        return clientA.documentText("main.cpp") == "int main() {\n    return 0;\n}\n";
    }, 5000));
    clientB.openDocument("main.cpp");
    QVERIFY(QTest::qWaitFor([&]() {
        return clientB.documentText("main.cpp") == "int main() {\n    return 0;\n}\n";
    }, 5000));

    // Alice sends cursor & selection presence
    CursorPresence p;
    p.docId = "main.cpp";
    p.line = 2;
    p.column = 5;
    p.selStartLine = 2;
    p.selStartColumn = 5;
    p.selEndLine = 2;
    p.selEndColumn = 14;
    clientA.sendPresence(p);
    QVERIFY(QTest::qWaitFor([&]() { return !presencesSeenByB.empty(); }, 5000));
    QCOMPARE(presencesSeenByB.back().displayName, std::string("Alice"));
    QCOMPARE(presencesSeenByB.back().line, 2);

    // Simultaneous edits from Alice and Bob
    clientA.submitLocalTextChange("main.cpp", "// Alice\nint main() {\n    return 0;\n}\n");
    clientB.submitLocalTextChange("main.cpp", "int main() {\n    return 0;\n}\n// Bob\n");

    QVERIFY(QTest::qWaitFor([&]() {
        const std::string a = clientA.documentText("main.cpp");
        const std::string b = clientB.documentText("main.cpp");
        return a == b &&
               a.find("// Alice") != std::string::npos &&
               a.find("// Bob") != std::string::npos;
    }, 5000));
}

void ForgeCollabTest::simultaneousConflictingFileOpsResolveDeterministicallyWithoutOverwrite() {
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));

    const auto ws = server.sessionManager().createWorkspace("File Conflict WS", "Alice");
    const auto inv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Editor, std::chrono::seconds(300));

    CollabClient clientA;
    CollabClient clientB;
    clientA.setAutoReconnect(false);
    clientB.setAutoReconnect(false);

    std::vector<CollabFileOp> opsA;
    std::vector<std::pair<QString, QString>> errorsB;
    connect(&clientA, &CollabClient::fileOpCommitted, &clientA,
            [&](const CollabFileOp& op) { opsA.push_back(op); });
    connect(&clientB, &CollabClient::errorReceived, &clientB,
            [&](const QString& code, const QString& msg) { errorsB.emplace_back(code, msg); });

    clientA.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Alice");
    clientB.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Bob");
    QVERIFY(QTest::qWaitFor([&]() {
        return clientA.isAuthenticated() && clientB.isAuthenticated();
    }, 5000));

    // Simultaneous create at the same path: first succeeds, second gets FILE_CONFLICT.
    clientA.sendFileOp(FileOpKind::CreateFile, "race.cpp");
    clientB.sendFileOp(FileOpKind::CreateFile, "race.cpp");
    QVERIFY(QTest::qWaitFor([&]() {
        return opsA.size() >= 1 && !errorsB.empty();
    }, 5000));
    QCOMPARE(errorsB.back().first, QStringLiteral("FILE_CONFLICT"));

    // Simultaneous rename of same source to two different names: first wins, second gets FILE_CONFLICT.
    errorsB.clear();
    clientA.sendFileOp(FileOpKind::Rename, "race.cpp", "alice_name.cpp");
    clientB.sendFileOp(FileOpKind::Rename, "race.cpp", "bob_name.cpp");
    QVERIFY(QTest::qWaitFor([&]() {
        return opsA.size() >= 2 && !errorsB.empty();
    }, 5000));
    QCOMPARE(errorsB.back().first, QStringLiteral("FILE_CONFLICT"));
    QCOMPARE(opsA.back().newPath, std::string("alice_name.cpp"));

    // Concurrent delete of already deleted file gets FILE_CONFLICT.
    errorsB.clear();
    clientA.sendFileOp(FileOpKind::Delete, "alice_name.cpp");
    clientB.sendFileOp(FileOpKind::Delete, "alice_name.cpp");
    QVERIFY(QTest::qWaitFor([&]() {
        return opsA.size() >= 3 && !errorsB.empty();
    }, 5000));
    QCOMPARE(errorsB.back().first, QStringLiteral("FILE_CONFLICT"));
}

void ForgeCollabTest::fileCreateRenameDeleteAndActiveFileSyncOverWebSocket() {
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));

    const auto ws = server.sessionManager().createWorkspace("File Sync WS", "Alice");
    const auto inv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Editor, std::chrono::seconds(300));

    CollabClient clientA;
    CollabClient clientB;
    clientA.setAutoReconnect(false);
    clientB.setAutoReconnect(false);

    std::vector<CollabFileOp> opsB;
    QString lastActiveByA;
    connect(&clientB, &CollabClient::fileOpCommitted, &clientB,
            [&](const CollabFileOp& op) { opsB.push_back(op); });
    connect(&clientB, &CollabClient::activeFileChanged, &clientB,
            [&](const QString&, const QString&, const QString&, const QString& docId) {
                lastActiveByA = docId;
            });

    clientA.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Alice");
    clientB.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Bob");
    QVERIFY(QTest::qWaitFor([&]() {
        return clientA.isAuthenticated() && clientB.isAuthenticated();
    }, 5000));

    clientA.sendFileOp(FileOpKind::CreateFile, "notes.txt");
    QVERIFY(QTest::qWaitFor([&]() { return opsB.size() >= 1; }, 5000));
    QCOMPARE(opsB[0].kind, FileOpKind::CreateFile);
    QCOMPARE(opsB[0].path, std::string("notes.txt"));

    clientA.sendActiveFile("notes.txt");
    QVERIFY(QTest::qWaitFor([&]() { return lastActiveByA == QStringLiteral("notes.txt"); }, 5000));

    clientA.sendFileOp(FileOpKind::Rename, "notes.txt", "docs.txt");
    QVERIFY(QTest::qWaitFor([&]() { return opsB.size() >= 2; }, 5000));
    QCOMPARE(opsB[1].kind, FileOpKind::Rename);
    QCOMPARE(opsB[1].newPath, std::string("docs.txt"));

    clientA.sendFileOp(FileOpKind::Delete, "docs.txt");
    QVERIFY(QTest::qWaitFor([&]() { return opsB.size() >= 3; }, 5000));
    QCOMPARE(opsB[2].kind, FileOpKind::Delete);
    QVERIFY(clientB.manifest().empty());
}

void ForgeCollabTest::reconnectSyncsMissedFileOpsAndCollaboratorStatus() {
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));

    const auto ws = server.sessionManager().createWorkspace("Reconnect Manifest WS", "Alice");
    const auto inv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Editor, std::chrono::seconds(300));

    CollabClient clientA;
    CollabClient clientB;
    clientA.setAutoReconnect(false);
    clientB.setAutoReconnect(false);

    clientA.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Alice");
    clientB.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Bob");
    QVERIFY(QTest::qWaitFor([&]() {
        return clientA.isAuthenticated() && clientB.isAuthenticated();
    }, 5000));

    // Bob goes offline -> Alice sees Bob Offline.
    clientB.disconnectFromSession();
    QVERIFY(QTest::qWaitFor([&]() {
        for (const auto& m : clientA.members()) {
            if (m.displayName == "Bob" && !m.connected) {
                return true;
            }
        }
        return false;
    }, 5000));

    // Alice creates and renames files while Bob is offline.
    clientA.sendFileOp(FileOpKind::CreateFile, "offline_created.cpp");
    clientA.sendFileOp(FileOpKind::CreateFile, "old.cpp");
    clientA.sendFileOp(FileOpKind::Rename, "old.cpp", "renamed.cpp");
    QVERIFY(QTest::qWaitFor([&]() { return clientA.manifest().size() == 2; }, 5000));

    // Bob reconnects -> receives full updated manifest and sees Alice Online.
    clientB.connectAndJoin(server.url(), ws.workspaceId, inv.invitation.token, "Bob");
    QVERIFY(QTest::qWaitFor([&]() {
        if (!clientB.isAuthenticated()) {
            return false;
        }
        const auto m = clientB.manifest();
        bool hasCreated = false;
        bool hasRenamed = false;
        for (const auto& e : m) {
            if (e.path == "offline_created.cpp") hasCreated = true;
            if (e.path == "renamed.cpp") hasRenamed = true;
        }
        return hasCreated && hasRenamed;
    }, 5000));
}

void ForgeCollabTest::sharedExecutionEnforcesPermissionsOnServer() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto srcFile = std::filesystem::path(tmp.path().toStdString()) / "prog.cpp";
    {
        std::ofstream out(srcFile);
        out << "int main() { return 0; }\n";
    }

    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));
    const auto ws = server.sessionManager().createWorkspace("Exec RBAC", "Host");
    server.sessionManager().setWorkspaceRoot(ws.workspaceId, tmp.path().toStdString());

    const auto viewerInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Viewer, std::chrono::seconds(300));
    const auto editorInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Editor, std::chrono::seconds(300));
    const auto execInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Executor, std::chrono::seconds(300));

    CollabClient viewer;
    CollabClient editor;
    CollabClient executor;
    viewer.setAutoReconnect(false);
    editor.setAutoReconnect(false);
    executor.setAutoReconnect(false);

    QString viewerErr;
    QString editorErr;
    QString execErr;
    connect(&viewer, &CollabClient::errorReceived, &viewer,
            [&](const QString& code, const QString&) { viewerErr = code; });
    connect(&editor, &CollabClient::errorReceived, &editor,
            [&](const QString& code, const QString&) { editorErr = code; });
    connect(&executor, &CollabClient::errorReceived, &executor,
            [&](const QString& code, const QString&) { execErr = code; });

    viewer.connectAndJoin(server.url(), ws.workspaceId, viewerInv.invitation.token, "Viewer");
    editor.connectAndJoin(server.url(), ws.workspaceId, editorInv.invitation.token, "Editor");
    executor.connectAndJoin(server.url(), ws.workspaceId, execInv.invitation.token, "Executor");
    QVERIFY(QTest::qWaitFor([&]() {
        return viewer.isAuthenticated() && editor.isAuthenticated() &&
               executor.isAuthenticated();
    }, 5000));

    // Viewer and Editor cannot execute commands (server-side check).
    viewer.startSharedExecution("prog.cpp");
    editor.startSharedExecution("prog.cpp");
    QVERIFY(QTest::qWaitFor([&]() {
        return viewerErr == QStringLiteral("PERMISSION_DENIED") &&
               editorErr == QStringLiteral("PERMISSION_DENIED");
    }, 5000));

    // Executor cannot traverse outside workspace.
    executor.startSharedExecution("../outside.cpp");
    QVERIFY(QTest::qWaitFor([&]() { return execErr == QStringLiteral("INVALID_PATH"); }, 5000));
}

void ForgeCollabTest::sharedExecutionStreamsOutputAndReportsExitStatus() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto srcFile = std::filesystem::path(tmp.path().toStdString()) / "shared_prog.cpp";
    {
        std::ofstream out(srcFile);
        out << "#include <iostream>\n"
               "int main() {\n"
               "    std::cout << \"SHARED_OUT_OK\\n\";\n"
               "    return 7;\n"
               "}\n";
    }

    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));
    const auto ws = server.sessionManager().createWorkspace("Shared Exec", "Host");
    server.sessionManager().setWorkspaceRoot(ws.workspaceId, tmp.path().toStdString());

    const auto execInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Executor, std::chrono::seconds(300));
    const auto viewerInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Viewer, std::chrono::seconds(300));

    CollabClient executor;
    CollabClient viewer;
    executor.setAutoReconnect(false);
    viewer.setAutoReconnect(false);

    QString viewerOut;
    std::vector<SharedExecutionStatus> viewerStates;
    std::optional<SharedExecutionStatus> viewerFinished;
    connect(&viewer, &CollabClient::sharedExecutionOutput, &viewer,
            [&](quint64, const QString&, const QString& chunk) { viewerOut += chunk; });
    connect(&viewer, &CollabClient::sharedExecutionStateChanged, &viewer,
            [&](const SharedExecutionStatus& st) { viewerStates.push_back(st); });
    connect(&viewer, &CollabClient::sharedExecutionFinished, &viewer,
            [&](const SharedExecutionStatus& st) { viewerFinished = st; });

    executor.connectAndJoin(server.url(), ws.workspaceId, execInv.invitation.token, "AliceExec");
    viewer.connectAndJoin(server.url(), ws.workspaceId, viewerInv.invitation.token, "BobView");
    QVERIFY(QTest::qWaitFor([&]() {
        return executor.isAuthenticated() && viewer.isAuthenticated();
    }, 5000));

    executor.startSharedExecution("shared_prog.cpp", 5000);
    QVERIFY(QTest::qWaitFor([&]() { return viewerFinished.has_value(); }, 15000));

    QVERIFY(!viewerStates.empty());
    QCOMPARE(viewerStates.front().initiatorName, std::string("AliceExec"));
    QVERIFY(viewerOut.contains(QStringLiteral("SHARED_OUT_OK")));
    QCOMPARE(viewerFinished->state, std::string("FAILED"));
    QCOMPARE(viewerFinished->exitCode, 7);
}

void ForgeCollabTest::sharedExecutionTimeoutAndInitiatorDisconnect() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto srcFile = std::filesystem::path(tmp.path().toStdString()) / "loop.cpp";
    {
        std::ofstream out(srcFile);
        out << "#include <chrono>\n"
               "#include <thread>\n"
               "int main() {\n"
               "    while (true) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); }\n"
               "    return 0;\n"
               "}\n";
    }

    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));
    const auto ws = server.sessionManager().createWorkspace("Timeout & Disconnect", "Host");
    server.sessionManager().setWorkspaceRoot(ws.workspaceId, tmp.path().toStdString());

    const auto execInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Executor, std::chrono::seconds(300));
    const auto viewerInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Viewer, std::chrono::seconds(300));

    CollabClient executor;
    CollabClient viewer;
    executor.setAutoReconnect(false);
    viewer.setAutoReconnect(false);

    QString execErr;
    std::optional<SharedExecutionStatus> viewerFinished;
    bool isRunning = false;
    connect(&executor, &CollabClient::errorReceived, &executor,
            [&](const QString& code, const QString&) { execErr = code; });
    connect(&viewer, &CollabClient::sharedExecutionStateChanged, &viewer,
            [&](const SharedExecutionStatus& st) {
                if (st.state == "RUNNING") {
                    isRunning = true;
                }
            });
    connect(&viewer, &CollabClient::sharedExecutionFinished, &viewer,
            [&](const SharedExecutionStatus& st) { viewerFinished = st; });

    executor.connectAndJoin(server.url(), ws.workspaceId, execInv.invitation.token, "ExecUser");
    viewer.connectAndJoin(server.url(), ws.workspaceId, viewerInv.invitation.token, "ViewUser");
    QVERIFY(QTest::qWaitFor([&]() {
        return executor.isAuthenticated() && viewer.isAuthenticated();
    }, 5000));

    // 1. Timeout + single-active-job enforcement
    executor.startSharedExecution("loop.cpp", 1000);
    QVERIFY(QTest::qWaitFor([&]() { return isRunning; }, 10000));
    executor.startSharedExecution("loop.cpp", 1000); // Second concurrent run must fail with EXECUTION_BUSY
    QVERIFY(QTest::qWaitFor([&]() { return execErr == QStringLiteral("EXECUTION_BUSY"); }, 5000));

    QVERIFY(QTest::qWaitFor([&]() { return viewerFinished.has_value(); }, 10000));
    QCOMPARE(viewerFinished->state, std::string("TIMED_OUT"));
    QVERIFY(viewerFinished->timedOut);

    // 2. Initiator disconnect cancels active shared execution
    viewerFinished.reset();
    isRunning = false;
    executor.startSharedExecution("loop.cpp", 10000);
    QVERIFY(QTest::qWaitFor([&]() { return isRunning; }, 10000));

    executor.disconnectFromSession();
    QVERIFY(QTest::qWaitFor([&]() { return viewerFinished.has_value(); }, 10000));
    QCOMPARE(viewerFinished->state, std::string("CANCELLED"));
    QVERIFY(viewerFinished->cancelled);
}

void ForgeCollabTest::sharedDebugEnforcesPermissionsAndFailClosedSandbox() {
    // 1. Server-side CollabAction::DebugCode RBAC
    QVERIFY(isAllowed(ParticipantRole::Host, CollabAction::DebugCode));
    QVERIFY(isAllowed(ParticipantRole::Executor, CollabAction::DebugCode));
    QVERIFY(!isAllowed(ParticipantRole::Editor, CollabAction::DebugCode));
    QVERIFY(!isAllowed(ParticipantRole::Viewer, CollabAction::DebugCode));

    // 2. Validate incoming message allowlist rejects raw GDB commands
    nlohmann::json parsed;
    std::string valErr;
    QVERIFY(!CollabSessionManager::validateIncomingMessage(
        R"({"type":"DEBUG_RAW_COMMAND","cmd":"shell id"})", parsed, valErr));

    // 3. Fail-closed sandbox: missing worker must never fall back to host GDB
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto srcFile = std::filesystem::path(tmp.path().toStdString()) / "dbg_perm.cpp";
    {
        std::ofstream out(srcFile);
        out << "int main() { return 0; }\n";
    }

    forge::debugger::GdbMiAdapter failAdapter;
    forge::debugger::DebugSessionConfig failCfg;
    failCfg.useSandbox = true;
    failCfg.workerExecutable = "/nonexistent/forge-debugd";
    failCfg.workspaceRoot = tmp.path().toStdString();
    failCfg.executablePath = srcFile.string();
    std::string failErr;
    QVERIFY(!failAdapter.startSession(failCfg, {}, failErr));
    QVERIFY(!failErr.empty());

    // 4. WebSocket permission enforcement: Viewer, Editor, and Executor cannot start debug;
    //    only Host can start.
    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));
    const auto ws = server.sessionManager().createWorkspace("Debug RBAC", "Host");
    server.sessionManager().setWorkspaceRoot(ws.workspaceId, tmp.path().toStdString());

    const auto viewerInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Viewer, std::chrono::seconds(300));
    const auto execInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Executor, std::chrono::seconds(300));

    CollabClient viewer;
    CollabClient executor;
    viewer.setAutoReconnect(false);
    executor.setAutoReconnect(false);

    QString viewerErr;
    QString execErr;
    connect(&viewer, &CollabClient::errorReceived, &viewer,
            [&](const QString& code, const QString&) { viewerErr = code; });
    connect(&executor, &CollabClient::errorReceived, &executor,
            [&](const QString& code, const QString&) { execErr = code; });

    viewer.connectAndJoin(server.url(), ws.workspaceId, viewerInv.invitation.token, "ViewUser");
    executor.connectAndJoin(server.url(), ws.workspaceId, execInv.invitation.token, "ExecUser");
    QVERIFY(QTest::qWaitFor([&]() {
        return viewer.isAuthenticated() && executor.isAuthenticated();
    }, 5000));

    viewer.startSharedDebug("dbg_perm.cpp");
    QVERIFY(QTest::qWaitFor([&]() { return viewerErr == QStringLiteral("PERMISSION_DENIED"); }, 3000));

    executor.startSharedDebug("dbg_perm.cpp");
    QVERIFY(QTest::qWaitFor([&]() { return execErr == QStringLiteral("PERMISSION_DENIED"); }, 3000));

    // 5. Sandboxed forge-debugd scrubs host environment and blocks host files outside /workspace
    qputenv("FORGE_DEBUG_SECRET", "top_secret_host_env");
    const auto secSrc = std::filesystem::path(tmp.path().toStdString()) / "sec_probe.cpp";
    const auto secBin = std::filesystem::path(tmp.path().toStdString()) / "sec_probe";
    {
        std::ofstream out(secSrc);
        out << "#include <cstdlib>\n"
               "#include <fstream>\n"
               "int main() {\n"
               "    const bool secretEnvNull = (std::getenv(\"FORGE_DEBUG_SECRET\") == nullptr);\n"
               "    std::ifstream f(\"/etc/shadow\");\n"
               "    const bool hostFileBlocked = !f.is_open();\n"
               "    return (secretEnvNull && hostFileBlocked) ? 0 : 1;\n"
               "}\n";
    }
    forge::execution::GccClangBuildService builder;
    forge::execution::BuildRequest breq;
    breq.jobId = 1;
    breq.workspaceRoot = tmp.path().toStdString();
    breq.sourceFiles = {secSrc};
    breq.outputBinary = "sec_probe";
    breq.cppStandard = "c++20";
    breq.debugSymbols = true;
    breq.enableSandbox = true;
    std::optional<forge::execution::BuildResult> bres;
    std::string berr;
    forge::execution::BuildCallbacks bcb;
    bcb.onCompleted = [&](const forge::execution::BuildResult& r) { bres = r; };
    QVERIFY(builder.startBuild(breq, bcb, berr));
    QVERIFY(QTest::qWaitFor([&]() { return bres.has_value(); }, 10000));
    QVERIFY(bres->metadata.finalState == forge::execution::JobState::Completed);

    forge::debugger::GdbMiAdapter secAdapter;
    forge::debugger::DebugSessionConfig secCfg;
    secCfg.useSandbox = true;
    secCfg.workerExecutable = FORGE_DEBUGD_PATH;
    secCfg.workspaceRoot = tmp.path().toStdString();
    secCfg.executablePath = secBin.string();
    secCfg.workingDirectory = tmp.path().toStdString();
    secCfg.initialBreakpoints = {forge::debugger::BreakpointSpec{"/workspace/sec_probe.cpp", 7, true}};

    std::atomic<bool> reachedLine7{false};
    std::atomic<bool> secretEnvNull{false};
    std::atomic<bool> hostFileBlocked{false};
    forge::debugger::DebuggerCallbacks secCbs;
    secCbs.onStateChanged = [&](forge::debugger::DebuggerState st,
                                forge::debugger::DebuggerState) {
        if (st == forge::debugger::DebuggerState::Ready) {
            std::string rerr;
            (void)secAdapter.runTarget(rerr);
        } else if (st == forge::debugger::DebuggerState::Paused) {
            reachedLine7.store(true);
            std::string lerr;
            (void)secAdapter.requestLocals(0, lerr);
        }
    };
    secCbs.onLocalsUpdated = [&](const std::vector<forge::debugger::VariableEntry>& vars) {
        for (const auto& v : vars) {
            if (v.name == "secretEnvNull" && v.value.find("true") != std::string::npos) {
                secretEnvNull.store(true);
            }
            if (v.name == "hostFileBlocked" && v.value.find("true") != std::string::npos) {
                hostFileBlocked.store(true);
            }
        }
    };
    std::string serr;
    QVERIFY(secAdapter.startSession(secCfg, std::move(secCbs), serr));
    QVERIFY(QTest::qWaitFor([&]() {
        return reachedLine7.load() && secretEnvNull.load() && hostFileBlocked.load();
    }, 10000));
    secAdapter.stopSession();
    qunsetenv("FORGE_DEBUG_SECRET");
}

void ForgeCollabTest::sharedDebugRunsSandboxedTransfersControlAndHandlesDisconnect() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto srcFile = std::filesystem::path(tmp.path().toStdString()) / "shared_dbg.cpp";
    {
        std::ofstream out(srcFile);
        out << "int main() {\n"
               "    int x = 10;\n"
               "    int y = x + 5;\n"
               "    int z = y * 2;\n"
               "    return z - 30;\n"
               "}\n";
    }

    CollabServer server;
    QVERIFY(server.start(QHostAddress::LocalHost, 0));
    const auto ws = server.sessionManager().createWorkspace("Shared Debug", "Host");
    server.sessionManager().setWorkspaceRoot(ws.workspaceId, tmp.path().toStdString());

    const auto hostInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Host, std::chrono::seconds(300));
    const auto execInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Executor, std::chrono::seconds(300));
    const auto viewerInv = server.sessionManager().createInvitation(
        ws.workspaceId, ws.ownerUserId, ParticipantRole::Viewer, std::chrono::seconds(300));

    CollabClient host;
    CollabClient executor;
    CollabClient viewer;
    host.setAutoReconnect(false);
    executor.setAutoReconnect(false);
    viewer.setAutoReconnect(false);

    std::optional<SharedDebugStatus> viewerDebug;
    std::optional<SharedDebugStatus> hostDebug;
    QString hostErr;
    QString execErr;
    QString viewerErr;

    connect(&host, &CollabClient::sharedDebugStateChanged, &host,
            [&](const SharedDebugStatus& st) { hostDebug = st; });
    connect(&viewer, &CollabClient::sharedDebugStateChanged, &viewer,
            [&](const SharedDebugStatus& st) { viewerDebug = st; });
    connect(&host, &CollabClient::errorReceived, &host,
            [&](const QString& code, const QString&) { hostErr = code; });
    connect(&executor, &CollabClient::errorReceived, &executor,
            [&](const QString& code, const QString&) { execErr = code; });
    connect(&viewer, &CollabClient::errorReceived, &viewer,
            [&](const QString& code, const QString&) { viewerErr = code; });

    host.connectAndJoin(server.url(), ws.workspaceId, hostInv.invitation.token,
                        "HostUser", ws.ownerUserId);
    executor.connectAndJoin(server.url(), ws.workspaceId, execInv.invitation.token, "ExecUser");
    viewer.connectAndJoin(server.url(), ws.workspaceId, viewerInv.invitation.token, "ViewUser");
    QVERIFY(QTest::qWaitFor([&]() {
        return host.isAuthenticated() && executor.isAuthenticated() && viewer.isAuthenticated();
    }, 5000));

    // Host starts shared debug session with breakpoint on line 3
    host.startSharedDebug("shared_dbg.cpp", {{"shared_dbg.cpp", 3}});
    QVERIFY(QTest::qWaitFor([&]() {
        return viewerDebug.has_value() && viewerDebug->state == "Paused" &&
               viewerDebug->currentLine == 3 && !viewerDebug->stack.empty();
    }, 15000));

    QCOMPARE(viewerDebug->currentFile, std::string("shared_dbg.cpp"));
    QCOMPARE(viewerDebug->controllerUserId, host.userId());

    // Executor cannot step while Host holds control
    executor.sendSharedDebugAction("step_over");
    QVERIFY(QTest::qWaitFor([&]() { return execErr == QStringLiteral("PERMISSION_DENIED"); }, 3000));

    // Disallowed debug action is rejected even for controller
    host.sendSharedDebugAction("eval_arbitrary");
    QVERIFY(QTest::qWaitFor([&]() {
        return hostErr == QStringLiteral("INVALID_DEBUG_ACTION");
    }, 3000));

    // Transfer control to Viewer must be rejected
    viewerErr.clear();
    hostErr.clear();
    host.transferSharedDebugControl(viewer.userId());
    QVERIFY(QTest::qWaitFor([&]() { return hostErr == QStringLiteral("PERMISSION_DENIED"); }, 3000));

    // Transfer control to Executor succeeds
    host.transferSharedDebugControl(executor.userId());
    QVERIFY(QTest::qWaitFor([&]() {
        return viewerDebug.has_value() && viewerDebug->controllerUserId == executor.userId();
    }, 5000));

    // Host cannot step while Executor holds control
    hostErr.clear();
    host.sendSharedDebugAction("step_over");
    QVERIFY(QTest::qWaitFor([&]() { return hostErr == QStringLiteral("PERMISSION_DENIED"); }, 3000));

    // Executor steps over to line 4; Viewer observes updated line
    executor.sendSharedDebugAction("step_over");
    QVERIFY(QTest::qWaitFor([&]() {
        return viewerDebug.has_value() && viewerDebug->state == "Paused" &&
               viewerDebug->currentLine == 4;
    }, 10000));

    // Executor disconnects -> control is automatically revoked and returned to Host
    executor.disconnectFromSession();
    QVERIFY(QTest::qWaitFor([&]() {
        return viewerDebug.has_value() && viewerDebug->controllerUserId == host.userId();
    }, 5000));

    // Host disconnects -> debug session stops cleanly without leaving unmanaged process
    host.disconnectFromSession();
    QVERIFY(QTest::qWaitFor([&]() {
        return viewerDebug.has_value() && viewerDebug->state == "Stopped";
    }, 5000));
}

QTEST_MAIN(ForgeCollabTest)
#include "collab_test.moc"
