#include "workspace/WorkspaceManager.hpp"

#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <filesystem>
#include <fstream>
#include <unistd.h>

class ForgeWorkspaceTest final : public QObject {
    Q_OBJECT

private slots:
    void rejectsInvalidWorkspacePaths() {
        forge::workspace::WorkspaceManager manager;

        const auto emptyRes = manager.open(forge::workspace::WorkspaceInfo{});
        QVERIFY(!emptyRes.ok);

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const auto missingPath = std::filesystem::path(tempDir.path().toStdString()) / "missing";
        const auto missingRes =
            manager.open(forge::workspace::WorkspaceInfo::fromPath(missingPath));
        QVERIFY(!missingRes.ok);

        const auto filePath = std::filesystem::path(tempDir.path().toStdString()) / "file.txt";
        {
            std::ofstream out(filePath);
            out << "not a directory";
        }
        const auto fileRes = manager.open(forge::workspace::WorkspaceInfo::fromPath(filePath));
        QVERIFY(!fileRes.ok);
    }

    void preventsPathTraversalAndInvalidNames() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        forge::workspace::WorkspaceManager manager;
        QVERIFY(manager.open(forge::workspace::WorkspaceInfo::fromPath(tempDir.path().toStdString()))
                    .ok);

        QVERIFY(!manager.resolveInsideWorkspace("../outside.txt").ok);
        QVERIFY(!manager.resolveInsideWorkspace("/etc/passwd").ok);
        QVERIFY(!manager.readTextFile("../outside.txt").ok);
        QVERIFY(!manager.writeTextFile("/tmp/escape.txt", "bad").ok);

        QVERIFY(!forge::workspace::WorkspaceManager::isValidEntryName(""));
        QVERIFY(!forge::workspace::WorkspaceManager::isValidEntryName("."));
        QVERIFY(!forge::workspace::WorkspaceManager::isValidEntryName(".."));
        QVERIFY(!forge::workspace::WorkspaceManager::isValidEntryName("a/b"));
        QVERIFY(!forge::workspace::WorkspaceManager::isValidEntryName("a\\b"));
    }

    void handlesMissingFilesAndPermissionErrors() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        forge::workspace::WorkspaceManager manager;
        QVERIFY(manager.open(forge::workspace::WorkspaceInfo::fromPath(root)).ok);

        const auto missingRead = manager.readTextFile("does_not_exist.cpp");
        QVERIFY(!missingRead.ok);

        const auto created = manager.createFile(root, "readonly.txt");
        QVERIFY(created.ok);
        QVERIFY(manager.writeTextFile(created.path, "initial").ok);

        if (::geteuid() != 0) {
            std::error_code ec;
            std::filesystem::permissions(created.path,
                                         std::filesystem::perms::owner_read |
                                             std::filesystem::perms::group_read |
                                             std::filesystem::perms::others_read,
                                         std::filesystem::perm_options::replace, ec);
            QVERIFY(!ec);

            const auto writeDenied = manager.writeTextFile(created.path, "overwrite");
            QVERIFY(!writeDenied.ok);

            // Restore write permission so QTemporaryDir cleans up cleanly.
            std::filesystem::permissions(created.path, std::filesystem::perms::owner_all,
                                         std::filesystem::perm_options::add, ec);
        }
    }

    void crudAndPersistenceAcrossReopen() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const std::filesystem::path root(tempDir.path().toStdString());

        {
            forge::workspace::WorkspaceManager manager;
            QVERIFY(manager.open(forge::workspace::WorkspaceInfo::fromPath(root)).ok);

            const auto srcDir = manager.createDirectory(root, "src");
            QVERIFY(srcDir.ok);
            QVERIFY(!manager.createDirectory(root, "src").ok);

            const auto mainFile = manager.createFile(srcDir.path, "main.cpp");
            QVERIFY(mainFile.ok);

            const std::string v1 = "int main() { return 0; }\n";
            QVERIFY(manager.writeTextFile(mainFile.path, v1).ok);

            const std::string v2 = "int main() { return 42; }\n";
            QVERIFY(manager.writeTextFile(mainFile.path, v2).ok);

            const auto renamed = manager.renameEntry(mainFile.path, "app.cpp");
            QVERIFY(renamed.ok);
            QVERIFY(!manager.readTextFile(mainFile.path).ok);

            const auto tempFile = manager.createFile(root, "scratch.txt");
            QVERIFY(tempFile.ok);
            QVERIFY(manager.deleteEntry(tempFile.path).ok);
            QVERIFY(!std::filesystem::exists(tempFile.path));

            // Workspace root cannot be renamed or deleted.
            QVERIFY(!manager.renameEntry(root, "other").ok);
            QVERIFY(!manager.deleteEntry(root).ok);
        }

        // Reopen workspace with a fresh manager to verify persistence on disk.
        forge::workspace::WorkspaceManager reopened;
        QVERIFY(reopened.open(forge::workspace::WorkspaceInfo::fromPath(root)).ok);
        const auto readBack = reopened.readTextFile("src/app.cpp");
        QVERIFY(readBack.ok);
        QCOMPARE(readBack.content, std::string("int main() { return 42; }\n"));
    }
};

QTEST_MAIN(ForgeWorkspaceTest)
#include "workspace_test.moc"
