#pragma once

#include "execution/ExecutionTypes.hpp"

#include <QWidget>
#include <string>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace forge::app::execution {

/// Bottom-panel Build Output view showing compiler options, live output, and structured diagnostics.
class BuildOutputWidget final : public QWidget {
    Q_OBJECT

public:
    explicit BuildOutputWidget(QWidget* parent = nullptr);
    ~BuildOutputWidget() override = default;

    [[nodiscard]] forge::execution::CompilerToolchain selectedToolchain() const;
    [[nodiscard]] std::string selectedCppStandard() const;
    [[nodiscard]] bool debugSymbolsEnabled() const;

    void setBuildActive(bool active);
    void clearOutput();
    void appendOutput(const QString& text);
    void showBuildResult(const forge::execution::BuildResult& result);

    [[nodiscard]] int diagnosticCount() const;
    [[nodiscard]] QString outputText() const;
    [[nodiscard]] QString statusText() const;

signals:
    void buildRequested();
    void cancelRequested();
    void diagnosticActivated(const QString& filePath, int line, int column);

private:
    void populateDiagnostics(const std::vector<forge::execution::CompilerDiagnostic>& diagnostics);

    QComboBox* toolchainCombo_{nullptr};
    QComboBox* stdCombo_{nullptr};
    QCheckBox* debugCheck_{nullptr};
    QPushButton* buildButton_{nullptr};
    QPushButton* cancelButton_{nullptr};
    QLabel* statusLabel_{nullptr};
    QPlainTextEdit* outputView_{nullptr};
    QTreeWidget* diagnosticsTree_{nullptr};
};

} // namespace forge::app::execution
