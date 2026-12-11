#pragma once

#include <QString>
#include <QWidget>

class QCheckBox;
class QLineEdit;

namespace forge::app::editor {

/// Compact find-and-replace toolbar widget for the central editor area.
class FindReplaceBar final : public QWidget {
    Q_OBJECT

public:
    explicit FindReplaceBar(QWidget* parent = nullptr);
    ~FindReplaceBar() override = default;

    void openFind();
    void openReplace();

    [[nodiscard]] QString query() const;
    [[nodiscard]] bool isCaseSensitive() const;

signals:
    void findRequested(const QString& query, bool caseSensitive, bool forward);
    void replaceRequested(const QString& query, const QString& replacement, bool caseSensitive);
    void replaceAllRequested(const QString& query, const QString& replacement, bool caseSensitive);
    void closed();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    QLineEdit* findInput_{nullptr};
    QLineEdit* replaceInput_{nullptr};
    QCheckBox* caseCheck_{nullptr};
};

} // namespace forge::app::editor
