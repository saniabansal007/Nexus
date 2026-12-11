#pragma once

#include <QString>
#include <QWidget>

namespace forge::app::editor {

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

    virtual void configureForFile(const QString& filePath) = 0;

    virtual bool findText(const QString& query, bool caseSensitive, bool forward) = 0;
    virtual bool replaceCurrent(const QString& query, const QString& replacement,
                                bool caseSensitive) = 0;
    virtual int replaceAll(const QString& query, const QString& replacement,
                           bool caseSensitive) = 0;

    virtual void focusEditor() = 0;

signals:
    void modificationChanged(bool modified);
    void cursorPositionChanged(int line, int column);
};

} // namespace forge::app::editor
