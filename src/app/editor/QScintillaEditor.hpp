#pragma once

#include "IEditorView.hpp"

#include <QHash>
#include <vector>

class QsciScintilla;

namespace forge::app::editor {

/// QScintilla2-backed implementation of IEditorView with C++ highlighting, line numbers,
/// current-line highlight, indentation, bracket matching, and find/replace.
class QScintillaEditor final : public IEditorView {
    Q_OBJECT

public:
    explicit QScintillaEditor(QWidget* parent = nullptr);
    ~QScintillaEditor() override = default;

    [[nodiscard]] QString text() const override;
    void setText(const QString& text) override;

    [[nodiscard]] bool isModified() const override;
    void setModified(bool modified) override;

    [[nodiscard]] int cursorLine() const override;
    [[nodiscard]] int cursorColumn() const override;
    void getSelectionRange(int& lineFrom, int& colFrom,
                           int& lineTo, int& colTo) const override;

    void configureForFile(const QString& filePath) override;

    bool findText(const QString& query, bool caseSensitive, bool forward) override;
    bool replaceCurrent(const QString& query, const QString& replacement,
                        bool caseSensitive) override;
    int replaceAll(const QString& query, const QString& replacement,
                   bool caseSensitive) override;

    void focusEditor() override;

    void setBreakpointMarker(int line, BreakpointMarkerState state) override;
    void clearBreakpointMarker(int line) override;
    void clearAllBreakpointMarkers() override;
    void setExecutionLine(int line) override;
    void navigateToLine(int line) override;
    void setReadOnly(bool readOnly) override;
    void setRemoteCursorIndicator(const QString& peerId,
                                  int line,
                                  const QString& colorHex = {},
                                  int selStartLine = 0,
                                  int selStartCol = 0,
                                  int selEndLine = 0,
                                  int selEndCol = 0) override;
    void clearRemoteCursorIndicators() override;

    /// Exposed for unit tests inspecting QScintilla configuration.
    [[nodiscard]] QsciScintilla* rawScintilla() const noexcept;

private:
    void applyBaseAppearance();
    void updateLineNumberMarginWidth();

    QsciScintilla* sci_{nullptr};
    int bpPendingMarker_{-1};
    int bpVerifiedMarker_{-1};
    int bpUnresolvedMarker_{-1};
    int bpInvalidMarker_{-1};
    int execArrowMarker_{-1};
    int execLineBgMarker_{-1};
    int remoteCursorMarker_{-1};
    int remoteSelectionIndicator_{-1};
    int currentExecLine_{-1};
    struct RemotePresenceEntry {
        int line{-1};
        int markerId{-1};
    };
    QHash<QString, RemotePresenceEntry> remoteCursorEntries_;
    std::vector<int> remoteColorMarkers_;
    QString lastSearchQuery_;
    bool lastSearchCaseSensitive_{false};
};

} // namespace forge::app::editor
