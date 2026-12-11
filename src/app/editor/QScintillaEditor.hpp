#pragma once

#include "IEditorView.hpp"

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

    void configureForFile(const QString& filePath) override;

    bool findText(const QString& query, bool caseSensitive, bool forward) override;
    bool replaceCurrent(const QString& query, const QString& replacement,
                        bool caseSensitive) override;
    int replaceAll(const QString& query, const QString& replacement,
                   bool caseSensitive) override;

    void focusEditor() override;

    /// Exposed for unit tests inspecting QScintilla configuration.
    [[nodiscard]] QsciScintilla* rawScintilla() const noexcept;

private:
    void applyBaseAppearance();
    void updateLineNumberMarginWidth();

    QsciScintilla* sci_{nullptr};
    QString lastSearchQuery_;
    bool lastSearchCaseSensitive_{false};
};

} // namespace forge::app::editor
