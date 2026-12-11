#include "TerminalPanel.hpp"
#include "TerminalWidget.hpp"

#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

namespace forge::app::terminal {

TerminalPanel::TerminalPanel(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    tabs_ = new QTabWidget(this);
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    tabs_->setDocumentMode(true);

    auto* newTabBtn = new QPushButton(QStringLiteral("+ New Terminal"), tabs_);
    newTabBtn->setFlat(true);
    newTabBtn->setStyleSheet(QStringLiteral("padding: 4px 10px; color: #61afef;"));
    tabs_->setCornerWidget(newTabBtn, Qt::TopRightCorner);

    connect(newTabBtn, &QPushButton::clicked, this, &TerminalPanel::addTerminalTab);
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &TerminalPanel::onTabCloseRequested);

    layout->addWidget(tabs_);
    addTerminalTab();
}

void TerminalPanel::setWorkingDirectory(const std::filesystem::path& workingDirectory) {
    workingDir_ = workingDirectory;
    if (tabs_->count() == 1) {
        if (auto* term = qobject_cast<TerminalWidget*>(tabs_->widget(0))) {
            term->startShell(workingDir_, term->selectedShell());
        }
    }
}

TerminalWidget* TerminalPanel::addTerminalTab() {
    auto* term = new TerminalWidget(tabs_);
    const QString title = QStringLiteral("Terminal %1").arg(nextTabNumber_++);
    const int idx = tabs_->addTab(term, title);
    tabs_->setCurrentIndex(idx);
    term->startShell(workingDir_, term->selectedShell());
    return term;
}

TerminalWidget* TerminalPanel::currentOrNewTerminal() {
    if (auto* current = qobject_cast<TerminalWidget*>(tabs_->currentWidget())) {
        return current;
    }
    return addTerminalTab();
}

void TerminalPanel::closeAllTerminals() {
    for (int i = tabs_->count() - 1; i >= 0; --i) {
        onTabCloseRequested(i);
    }
}

int TerminalPanel::tabCount() const {
    return tabs_->count();
}

void TerminalPanel::onTabCloseRequested(int index) {
    if (auto* term = qobject_cast<TerminalWidget*>(tabs_->widget(index))) {
        term->stopShell();
    }
    if (QWidget* w = tabs_->widget(index)) {
        tabs_->removeTab(index);
        w->deleteLater();
    }
}

} // namespace forge::app::terminal
