#pragma once

#include <QString>
#include <QWidget>

namespace forge::app::editor {

enum class BreakpointMarkerState {
    Pending,
    Verified,
    Unresolved,
    Invalid
};

/// Abstract code editor widget interface so the underlying editor backend (e.g. QScintilla2)
/// can be swapped without modifying MainWindow or other IDE modules.
class IEditorView : public QWidget {
    Q_OBJECT

public:
    explicit IEditorView(QWidget* parent = nullptr) : QWidget(parent) {}
    ~IEditorView() override = default;

    [[nodiscard]] virtual QString text() const = 0;
    virtual void setText(const QString& text) = 0;

    [[nodiscard]] virtual bool isModified() const = 0;
    virtual void setModified(bool modified) = 0;

    [[nodiscard]] virtual int cursorLine() const = 0;
    [[nodiscard]] virtual int cursorColumn() const = 0;
    virtual void getSelectionRange(int& lineFrom, int& colFrom,
                                   int& lineTo, int& colTo) const = 0;

    virtual void configureForFile(const QString& filePath) = 0;

    virtual bool findText(const QString& query, bool caseSensitive, bool forward) = 0;
    virtual bool replaceCurrent(const QString& query, const QString& replacement,
                                bool caseSensitive) = 0;
    virtual int replaceAll(const QString& query, const QString& replacement,
                           bool caseSensitive) = 0;

    virtual void focusEditor() = 0;

    virtual void setBreakpointMarker(int line, BreakpointMarkerState state) = 0;
    virtual void clearBreakpointMarker(int line) = 0;
    virtual void clearAllBreakpointMarkers() = 0;
    virtual void setExecutionLine(int line) = 0;
    virtual void navigateToLine(int line) = 0;
    virtual void setReadOnly(bool readOnly) = 0;
    virtual void setRemoteCursorIndicator(const QString& peerId,
                                          int line,
                                          const QString& colorHex = {},
                                          int selStartLine = 0,
                                          int selStartCol = 0,
                                          int selEndLine = 0,
                                          int selEndCol = 0) = 0;
    virtual void clearRemoteCursorIndicators() = 0;

signals:
    void modificationChanged(bool modified);
    void cursorPositionChanged(int line, int column);
    void breakpointToggleRequested(int line);
    void textEdited();
};

} // namespace forge::app::editor
