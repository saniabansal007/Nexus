#include "app/editor/IEditorView.hpp"
#include "app/editor/QScintillaEditor.hpp"
#include "workspace/WorkspaceManager.hpp"

#include <QSignalSpy>
#include <Qsci/qscilexercmake.h>
#include <Qsci/qscilexercpp.h>
#include <Qsci/qsciscintilla.h>
#include <QtTest/QtTest>
#include <memory>

class ForgeEditorTest final : public QObject {
    Q_OBJECT

private slots:
    void loadsSampleSourceFilesAndConfiguresLexers() {
        forge::workspace::WorkspaceManager workspace;
        QVERIFY(workspace.open(forge::workspace::WorkspaceInfo::fromPath(FORGE_SOURCE_DIR)).ok);

        const QStringList sampleFiles{
            QStringLiteral("examples/hello_forge/main.cpp"),
            QStringLiteral("labs/01_fork_wait.cpp"),
            QStringLiteral("labs/02_pipe_redirect.cpp"),
            QStringLiteral("CMakeLists.txt"),
        };

        for (const QString& relPath : sampleFiles) {
            const auto readRes = workspace.readTextFile(relPath.toStdString());
            QVERIFY2(readRes.ok, readRes.error.c_str());

            auto qsciEditor = std::make_unique<forge::app::editor::QScintillaEditor>();
            forge::app::editor::IEditorView* view = qsciEditor.get();

            view->configureForFile(relPath);
            view->setText(QString::fromStdString(readRes.content));
            view->setModified(false);

            QVERIFY(!view->isModified());
            QVERIFY(!view->text().isEmpty());

            auto* raw = qsciEditor->rawScintilla();
            if (relPath.endsWith(QStringLiteral(".cpp"))) {
                QVERIFY(qobject_cast<QsciLexerCPP*>(raw->lexer()) != nullptr);
            } else if (relPath.endsWith(QStringLiteral("CMakeLists.txt"))) {
                QVERIFY(qobject_cast<QsciLexerCMake*>(raw->lexer()) != nullptr);
            }

            // Verify editor features: line numbers, current-line highlight, indentation, braces.
            QCOMPARE(raw->marginType(0), QsciScintilla::NumberMargin);
            QVERIFY(raw->marginWidth(0) > 0);
            QVERIFY(raw->autoIndent());
            QCOMPARE(raw->tabWidth(), 4);
            QVERIFY(!raw->indentationsUseTabs());
            QCOMPARE(raw->braceMatching(), QsciScintilla::SloppyBraceMatch);
        }
    }

    void supportsFindAndReplaceAndTracksModifications() {
        auto qsciEditor = std::make_unique<forge::app::editor::QScintillaEditor>();
        forge::app::editor::IEditorView* view = qsciEditor.get();

        view->configureForFile(QStringLiteral("sample.cpp"));
        view->setText(QStringLiteral("int foo = 1;\nint bar = foo + foo;\n"));
        view->setModified(false);

        QSignalSpy modSpy(view, &forge::app::editor::IEditorView::modificationChanged);

        QVERIFY(view->findText(QStringLiteral("foo"), true, true));
        QVERIFY(view->replaceCurrent(QStringLiteral("foo"), QStringLiteral("baz"), true));
        QVERIFY(view->isModified());
        QVERIFY(modSpy.count() >= 1);

        const int replaced = view->replaceAll(QStringLiteral("foo"), QStringLiteral("qux"), true);
        QCOMPARE(replaced, 2);
        QVERIFY(view->text().contains(QStringLiteral("int baz = 1;")));
        QVERIFY(view->text().contains(QStringLiteral("int qux = qux") ) == false);
        QVERIFY(view->text().contains(QStringLiteral("int bar = qux + qux;")));
    }
};

QTEST_MAIN(ForgeEditorTest)
#include "editor_test.moc"
