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
    connect(sci_, &QsciScintilla::marginClicked, this,
            [this](int margin, int line, Qt::KeyboardModifiers) {
                if (margin == 1) {
                    emit breakpointToggleRequested(line + 1);
                }
            });
    connect(sci_, &QsciScintilla::textChanged, this, &IEditorView::textEdited);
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

    // Breakpoint & execution marker margin (Margin 1).
    sci_->setMarginType(1, QsciScintilla::SymbolMargin);
    sci_->setMarginWidth(1, 18);
    sci_->setMarginSensitivity(1, true);

    bpVerifiedMarker_ = sci_->markerDefine(QsciScintilla::Circle);
    sci_->setMarkerForegroundColor(QColor(0xe0, 0x6c, 0x75), bpVerifiedMarker_);
    sci_->setMarkerBackgroundColor(QColor(0xe0, 0x6c, 0x75), bpVerifiedMarker_);

    bpPendingMarker_ = sci_->markerDefine(QsciScintilla::Circle);
    sci_->setMarkerForegroundColor(QColor(0xe5, 0xc0, 0x7b), bpPendingMarker_);
    sci_->setMarkerBackgroundColor(QColor(0x5a, 0x4a, 0x2a), bpPendingMarker_);

    bpUnresolvedMarker_ = sci_->markerDefine(QsciScintilla::Circle);
    sci_->setMarkerForegroundColor(QColor(0x7f, 0x84, 0x8e), bpUnresolvedMarker_);
    sci_->setMarkerBackgroundColor(QColor(0x3a, 0x3f, 0x4b), bpUnresolvedMarker_);

    bpInvalidMarker_ = sci_->markerDefine(QsciScintilla::Minus);
    sci_->setMarkerForegroundColor(QColor(0xbe, 0x50, 0x46), bpInvalidMarker_);
    sci_->setMarkerBackgroundColor(QColor(0x4a, 0x23, 0x26), bpInvalidMarker_);

    execArrowMarker_ = sci_->markerDefine(QsciScintilla::RightArrow);
    sci_->setMarkerForegroundColor(QColor(0x98, 0xc3, 0x79), execArrowMarker_);
    sci_->setMarkerBackgroundColor(QColor(0x2c, 0x4f, 0x3a), execArrowMarker_);

    execLineBgMarker_ = sci_->markerDefine(QsciScintilla::Background);
    sci_->setMarkerBackgroundColor(QColor(0x27, 0x3b, 0x30), execLineBgMarker_);

    remoteCursorMarker_ = sci_->markerDefine(QsciScintilla::VerticalLine);
    sci_->setMarkerForegroundColor(QColor(0x61, 0xaf, 0xef), remoteCursorMarker_);
    sci_->setMarkerBackgroundColor(QColor(0x61, 0xaf, 0xef), remoteCursorMarker_);

    static constexpr const char* kPalette[] = {
        "#e06c75", "#61afef", "#98c379", "#e5c07b", "#c678dd", "#56b6c2"
    };
    int marginMask = (1 << bpVerifiedMarker_) | (1 << bpPendingMarker_) |
                     (1 << bpUnresolvedMarker_) | (1 << bpInvalidMarker_) |
                     (1 << execArrowMarker_) | (1 << remoteCursorMarker_);
    for (const char* hex : kPalette) {
        const int id = sci_->markerDefine(QsciScintilla::VerticalLine);
        if (id >= 0) {
            const QColor c(QString::fromLatin1(hex));
            sci_->setMarkerForegroundColor(c, id);
            sci_->setMarkerBackgroundColor(c, id);
            remoteColorMarkers_.push_back(id);
            marginMask |= (1 << id);
        }
    }

    remoteSelectionIndicator_ = sci_->indicatorDefine(QsciScintilla::StraightBoxIndicator);
    if (remoteSelectionIndicator_ >= 0) {
        sci_->setIndicatorForegroundColor(QColor(0x61, 0xaf, 0xef, 70), remoteSelectionIndicator_);
    }

    sci_->setMarginMarkerMask(1, marginMask);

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

void QScintillaEditor::getSelectionRange(int& lineFrom, int& colFrom,
                                         int& lineTo, int& colTo) const {
    if (sci_->hasSelectedText()) {
        int lf = 0, cf = 0, lt = 0, ct = 0;
        sci_->getSelection(&lf, &cf, &lt, &ct);
        lineFrom = lf + 1;
        colFrom = cf + 1;
        lineTo = lt + 1;
        colTo = ct + 1;
    } else {
        lineFrom = cursorLine();
        colFrom = cursorColumn();
        lineTo = lineFrom;
        colTo = colFrom;
    }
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

void QScintillaEditor::setBreakpointMarker(int line, BreakpointMarkerState state) {
    if (line <= 0) {
        return;
    }
    clearBreakpointMarker(line);
    const int zeroLine = line - 1;
    int markerId = bpPendingMarker_;
    switch (state) {
    case BreakpointMarkerState::Pending:
        markerId = bpPendingMarker_;
        break;
    case BreakpointMarkerState::Verified:
        markerId = bpVerifiedMarker_;
        break;
    case BreakpointMarkerState::Unresolved:
        markerId = bpUnresolvedMarker_;
        break;
    case BreakpointMarkerState::Invalid:
        markerId = bpInvalidMarker_;
        break;
    }
    if (markerId >= 0) {
        sci_->markerAdd(zeroLine, markerId);
    }
}

void QScintillaEditor::clearBreakpointMarker(int line) {
    if (line <= 0) {
        return;
    }
    const int zeroLine = line - 1;
    sci_->markerDelete(zeroLine, bpPendingMarker_);
    sci_->markerDelete(zeroLine, bpVerifiedMarker_);
    sci_->markerDelete(zeroLine, bpUnresolvedMarker_);
    sci_->markerDelete(zeroLine, bpInvalidMarker_);
}

void QScintillaEditor::clearAllBreakpointMarkers() {
    sci_->markerDeleteAll(bpPendingMarker_);
    sci_->markerDeleteAll(bpVerifiedMarker_);
    sci_->markerDeleteAll(bpUnresolvedMarker_);
    sci_->markerDeleteAll(bpInvalidMarker_);
}

void QScintillaEditor::setExecutionLine(int line) {
    if (currentExecLine_ > 0) {
        sci_->markerDelete(currentExecLine_ - 1, execArrowMarker_);
        sci_->markerDelete(currentExecLine_ - 1, execLineBgMarker_);
        currentExecLine_ = -1;
    }
    if (line > 0) {
        const int zeroLine = line - 1;
        sci_->markerAdd(zeroLine, execArrowMarker_);
        sci_->markerAdd(zeroLine, execLineBgMarker_);
        sci_->setCursorPosition(zeroLine, 0);
        sci_->ensureLineVisible(zeroLine);
        currentExecLine_ = line;
    }
}

void QScintillaEditor::navigateToLine(int line) {
    if (line <= 0) {
        return;
    }
    const int zeroLine = line - 1;
    sci_->setCursorPosition(zeroLine, 0);
    sci_->ensureLineVisible(zeroLine);
    sci_->setFocus();
}

void QScintillaEditor::setReadOnly(bool readOnly) {
    sci_->setReadOnly(readOnly);
}

void QScintillaEditor::setRemoteCursorIndicator(const QString& peerId,
                                                int line,
                                                const QString& colorHex,
                                                int selStartLine,
                                                int selStartCol,
                                                int selEndLine,
                                                int selEndCol) {
    if (remoteCursorEntries_.contains(peerId)) {
        const auto old = remoteCursorEntries_.take(peerId);
        if (old.line > 0 && old.markerId >= 0) {
            sci_->markerDelete(old.line - 1, old.markerId);
        }
    }
    if (remoteSelectionIndicator_ >= 0) {
        const int lastLine = std::max(0, sci_->lines() - 1);
        sci_->clearIndicatorRange(0, 0, lastLine, sci_->lineLength(lastLine),
                                  remoteSelectionIndicator_);
    }

    int chosenMarker = remoteCursorMarker_;
    if (!colorHex.isEmpty() && !remoteColorMarkers_.empty()) {
        static const QStringList kPaletteHex{
            QStringLiteral("#e06c75"), QStringLiteral("#61afef"), QStringLiteral("#98c379"),
            QStringLiteral("#e5c07b"), QStringLiteral("#c678dd"), QStringLiteral("#56b6c2")
        };
        const qsizetype idx = kPaletteHex.indexOf(colorHex.toLower());
        if (idx >= 0 && static_cast<std::size_t>(idx) < remoteColorMarkers_.size()) {
            chosenMarker = remoteColorMarkers_[static_cast<std::size_t>(idx)];
        }
    }

    if (line > 0 && chosenMarker >= 0) {
        sci_->markerAdd(line - 1, chosenMarker);
        remoteCursorEntries_.insert(peerId, RemotePresenceEntry{line, chosenMarker});
    }

    if (remoteSelectionIndicator_ >= 0 && selStartLine > 0 && selEndLine > 0 &&
        (selStartLine != selEndLine || selStartCol != selEndCol)) {
        if (!colorHex.isEmpty()) {
            QColor c(colorHex);
            c.setAlpha(75);
            sci_->setIndicatorForegroundColor(c, remoteSelectionIndicator_);
        }
        sci_->fillIndicatorRange(selStartLine - 1, std::max(0, selStartCol - 1),
                                 selEndLine - 1, std::max(0, selEndCol - 1),
                                 remoteSelectionIndicator_);
    }
}

void QScintillaEditor::clearRemoteCursorIndicators() {
    if (remoteCursorMarker_ >= 0) {
        sci_->markerDeleteAll(remoteCursorMarker_);
    }
    for (const int id : remoteColorMarkers_) {
        sci_->markerDeleteAll(id);
    }
    if (remoteSelectionIndicator_ >= 0) {
        const int lastLine = std::max(0, sci_->lines() - 1);
        sci_->clearIndicatorRange(0, 0, lastLine, sci_->lineLength(lastLine),
                                  remoteSelectionIndicator_);
    }
    remoteCursorEntries_.clear();
}

QsciScintilla* QScintillaEditor::rawScintilla() const noexcept {
    return sci_;
}

} // namespace forge::app::editor
