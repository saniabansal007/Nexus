#include "QScintillaEditor.hpp"

#include <QColor>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QVBoxLayout>

#include <Qsci/qscilexercmake.h>
#include <Qsci/qscilexercpp.h>
#include <Qsci/qsciscintilla.h>

#include <algorithm>

namespace forge::app::editor {

namespace {

bool isCppExtension(const QString& ext) {
    static const QStringList kCppExts{
        QStringLiteral("c"),   QStringLiteral("cc"),  QStringLiteral("cpp"),
        QStringLiteral("cxx"), QStringLiteral("h"),   QStringLiteral("hh"),
        QStringLiteral("hpp"), QStringLiteral("hxx"), QStringLiteral("inl"),
    };
    return kCppExts.contains(ext);
}

void styleCppLexer(QsciLexerCPP* lexer, const QFont& font) {
    lexer->setFont(font);
    lexer->setDefaultPaper(QColor(0x16, 0x18, 0x1c));
    lexer->setDefaultColor(QColor(0xdc, 0xe0, 0xe8));
    lexer->setPaper(QColor(0x16, 0x18, 0x1c));

    lexer->setColor(QColor(0x7f, 0x84, 0x8e), QsciLexerCPP::Comment);
    lexer->setColor(QColor(0x7f, 0x84, 0x8e), QsciLexerCPP::CommentLine);
    lexer->setColor(QColor(0x7f, 0x84, 0x8e), QsciLexerCPP::CommentDoc);
    lexer->setColor(QColor(0xc6, 0x78, 0xdd), QsciLexerCPP::Keyword);
    lexer->setColor(QColor(0xe5, 0xc0, 0x7b), QsciLexerCPP::KeywordSet2);
    lexer->setColor(QColor(0x98, 0xc3, 0x79), QsciLexerCPP::DoubleQuotedString);
    lexer->setColor(QColor(0x98, 0xc3, 0x79), QsciLexerCPP::SingleQuotedString);
    lexer->setColor(QColor(0x98, 0xc3, 0x79), QsciLexerCPP::RawString);
    lexer->setColor(QColor(0xd1, 0x9a, 0x66), QsciLexerCPP::Number);
    lexer->setColor(QColor(0xe0, 0x6c, 0x75), QsciLexerCPP::PreProcessor);
    lexer->setColor(QColor(0x56, 0xb6, 0xc2), QsciLexerCPP::Operator);
}

void styleCMakeLexer(QsciLexerCMake* lexer, const QFont& font) {
    lexer->setFont(font);
    lexer->setDefaultPaper(QColor(0x16, 0x18, 0x1c));
    lexer->setDefaultColor(QColor(0xdc, 0xe0, 0xe8));
    lexer->setPaper(QColor(0x16, 0x18, 0x1c));

    lexer->setColor(QColor(0x7f, 0x84, 0x8e), QsciLexerCMake::Comment);
    lexer->setColor(QColor(0x98, 0xc3, 0x79), QsciLexerCMake::String);
    lexer->setColor(QColor(0x61, 0xaf, 0xef), QsciLexerCMake::Function);
    lexer->setColor(QColor(0xe5, 0xc0, 0x7b), QsciLexerCMake::Variable);
}

} // namespace

QScintillaEditor::QScintillaEditor(QWidget* parent) : IEditorView(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    sci_ = new QsciScintilla(this);
    layout->addWidget(sci_);

    applyBaseAppearance();

    connect(sci_, &QsciScintilla::modificationChanged, this, &IEditorView::modificationChanged);
    connect(sci_, &QsciScintilla::cursorPositionChanged, this, [this](int line, int index) {
        emit cursorPositionChanged(line + 1, index + 1);
    });
    connect(sci_, &QsciScintilla::linesChanged, this,
            &QScintillaEditor::updateLineNumberMarginWidth);
}

void QScintillaEditor::applyBaseAppearance() {
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (font.pointSize() <= 0) {
        font.setPointSize(10);
    }
    sci_->setFont(font);
    sci_->setUtf8(true);

    // Base dark colors.
    sci_->setPaper(QColor(0x16, 0x18, 0x1c));
    sci_->setColor(QColor(0xdc, 0xe0, 0xe8));
    sci_->setCaretForegroundColor(QColor(0x61, 0xaf, 0xef));
    sci_->setCaretWidth(2);
    sci_->setSelectionBackgroundColor(QColor(0x2f, 0x5d, 0x8a));
    sci_->setSelectionForegroundColor(QColor(0xff, 0xff, 0xff));

    // Current-line highlighting.
    sci_->setCaretLineVisible(true);
    sci_->setCaretLineBackgroundColor(QColor(0x21, 0x25, 0x2b));

    // Line numbers margin.
    sci_->setMarginType(0, QsciScintilla::NumberMargin);
    sci_->setMarginsBackgroundColor(QColor(0x1b, 0x1d, 0x21));
    sci_->setMarginsForegroundColor(QColor(0x6c, 0x73, 0x80));
    sci_->setMarginsFont(font);
    updateLineNumberMarginWidth();

    // Indentation support.
    sci_->setIndentationsUseTabs(false);
    sci_->setTabWidth(4);
    sci_->setAutoIndent(true);
    sci_->setTabIndents(true);
    sci_->setBackspaceUnindents(true);
    sci_->setIndentationGuides(true);
    sci_->setIndentationGuidesBackgroundColor(QColor(0x16, 0x18, 0x1c));
    sci_->setIndentationGuidesForegroundColor(QColor(0x2c, 0x31, 0x3a));

    // Basic bracket matching.
    sci_->setBraceMatching(QsciScintilla::SloppyBraceMatch);
    sci_->setMatchedBraceBackgroundColor(QColor(0x3a, 0x44, 0x54));
    sci_->setMatchedBraceForegroundColor(QColor(0xe5, 0xc0, 0x7b));
    sci_->setUnmatchedBraceBackgroundColor(QColor(0x5a, 0x26, 0x2a));
    sci_->setUnmatchedBraceForegroundColor(QColor(0xe0, 0x6c, 0x75));
}

void QScintillaEditor::updateLineNumberMarginWidth() {
    const int lines = std::max(1, sci_->lines());
    const int digits = static_cast<int>(std::to_string(lines).size());
    sci_->setMarginWidth(0, QString(digits + 2, QLatin1Char('0')));
}

QString QScintillaEditor::text() const {
    return sci_->text();
}

void QScintillaEditor::setText(const QString& text) {
    sci_->setText(text);
    updateLineNumberMarginWidth();
}

bool QScintillaEditor::isModified() const {
    return sci_->isModified();
}

void QScintillaEditor::setModified(bool modified) {
    sci_->setModified(modified);
}

int QScintillaEditor::cursorLine() const {
    int line = 0;
    int col = 0;
    sci_->getCursorPosition(&line, &col);
    return line + 1;
}

int QScintillaEditor::cursorColumn() const {
    int line = 0;
    int col = 0;
    sci_->getCursorPosition(&line, &col);
    return col + 1;
}

void QScintillaEditor::configureForFile(const QString& filePath) {
    const QFileInfo info(filePath);
    const QString ext = info.suffix().toLower();
    const QString fileName = info.fileName();
    const QFont font = sci_->font();

    if (isCppExtension(ext)) {
        auto* lexer = new QsciLexerCPP(sci_);
        styleCppLexer(lexer, font);
        sci_->setLexer(lexer);
    } else if (fileName == QStringLiteral("CMakeLists.txt") || ext == QStringLiteral("cmake")) {
        auto* lexer = new QsciLexerCMake(sci_);
        styleCMakeLexer(lexer, font);
        sci_->setLexer(lexer);
    } else {
        sci_->setLexer(nullptr);
    }
    sci_->setMarginsFont(font);
    updateLineNumberMarginWidth();
}

bool QScintillaEditor::findText(const QString& query, bool caseSensitive, bool forward) {
    if (query.isEmpty()) {
        return false;
    }

    int line = 0;
    int col = 0;
    sci_->getCursorPosition(&line, &col);
    if (!forward && sci_->hasSelectedText()) {
        int lineFrom = 0;
        int indexFrom = 0;
        int lineTo = 0;
        int indexTo = 0;
        sci_->getSelection(&lineFrom, &indexFrom, &lineTo, &indexTo);
        line = lineFrom;
        col = indexFrom;
    }

    lastSearchQuery_ = query;
    lastSearchCaseSensitive_ = caseSensitive;

    return sci_->findFirst(query, false, caseSensitive, false, true, forward, line, col);
}

bool QScintillaEditor::replaceCurrent(const QString& query, const QString& replacement,
                                      bool caseSensitive) {
    if (query.isEmpty()) {
        return false;
    }

    const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    if (sci_->hasSelectedText() && QString::compare(sci_->selectedText(), query, cs) == 0) {
        sci_->replaceSelectedText(replacement);
        return findText(query, caseSensitive, true);
    }
    return findText(query, caseSensitive, true);
}

int QScintillaEditor::replaceAll(const QString& query, const QString& replacement,
                                 bool caseSensitive) {
    if (query.isEmpty()) {
        return 0;
    }

    int count = 0;
    sci_->beginUndoAction();
    bool found = sci_->findFirst(query, false, caseSensitive, false, false, true, 0, 0);
    while (found) {
        sci_->replace(replacement);
        ++count;
        found = sci_->findNext();
    }
    sci_->endUndoAction();
    return count;
}

void QScintillaEditor::focusEditor() {
    sci_->setFocus();
}

QsciScintilla* QScintillaEditor::rawScintilla() const noexcept {
    return sci_;
}

} // namespace forge::app::editor
