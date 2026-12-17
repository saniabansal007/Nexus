#include "DebuggerWidget.hpp"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace forge::app::debugger {

namespace {

void styleTable(QTableWidget* table) {
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->setVisible(false);
    table->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; border: 1px solid #2c313a;"));
}

} // namespace

DebuggerWidget::DebuggerWidget(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto* controls = new QHBoxLayout();
    controls->setSpacing(4);

    startBtn_ = new QPushButton(QStringLiteral("Start Debug"), this);
    continueBtn_ = new QPushButton(QStringLiteral("Continue"), this);
    pauseBtn_ = new QPushButton(QStringLiteral("Pause"), this);
    stepOverBtn_ = new QPushButton(QStringLiteral("Step Over"), this);
    stepIntoBtn_ = new QPushButton(QStringLiteral("Step Into"), this);
    stepOutBtn_ = new QPushButton(QStringLiteral("Step Out"), this);
    stopBtn_ = new QPushButton(QStringLiteral("Stop"), this);
    toggleBpBtn_ = new QPushButton(QStringLiteral("Toggle BP"), this);

    controls->addWidget(startBtn_);
    controls->addWidget(continueBtn_);
    controls->addWidget(pauseBtn_);
    controls->addWidget(stepOverBtn_);
    controls->addWidget(stepIntoBtn_);
    controls->addWidget(stepOutBtn_);
    controls->addWidget(stopBtn_);
    controls->addWidget(toggleBpBtn_);

    statusLabel_ = new QLabel(QStringLiteral("Status: Idle"), this);
    statusLabel_->setStyleSheet(
        QStringLiteral("color: #9da5b4; font-weight: 600; padding-left: 8px;"));
    controls->addWidget(statusLabel_);

    locationLabel_ = new QLabel(QString(), this);
    locationLabel_->setStyleSheet(QStringLiteral("color: #98c379; padding-left: 8px;"));
    controls->addWidget(locationLabel_, 1);

    root->addLayout(controls);

    errorLabel_ = new QLabel(this);
    errorLabel_->setVisible(false);
    errorLabel_->setWordWrap(true);
    errorLabel_->setStyleSheet(
        QStringLiteral("background-color: #3a1f24; color: #e06c75; border: 1px solid #be5046; "
                       "padding: 4px 8px; border-radius: 3px;"));
    root->addWidget(errorLabel_);

    auto* splitter = new QSplitter(Qt::Horizontal, this);

    // Left: Call Stack
    callStackTable_ = new QTableWidget(0, 3, splitter);
    callStackTable_->setHorizontalHeaderLabels(
        {QStringLiteral("#"), QStringLiteral("Function"), QStringLiteral("Location")});
    callStackTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    callStackTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    callStackTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    styleTable(callStackTable_);
    splitter->addWidget(callStackTable_);

    // Middle: Locals + Selected Variable / Expression Inspector
    auto* varsContainer = new QWidget(splitter);
    auto* varsLayout = new QVBoxLayout(varsContainer);
    varsLayout->setContentsMargins(0, 0, 0, 0);
    varsLayout->setSpacing(4);

    localsTable_ = new QTableWidget(0, 3, varsContainer);
    localsTable_->setHorizontalHeaderLabels(
        {QStringLiteral("Variable"), QStringLiteral("Value"), QStringLiteral("Status")});
    localsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    localsTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    localsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    styleTable(localsTable_);
    varsLayout->addWidget(localsTable_, 1);

    auto* evalBar = new QHBoxLayout();
    evalBar->setSpacing(4);
    exprInput_ = new QLineEdit(varsContainer);
    exprInput_->setPlaceholderText(QStringLiteral("Select a variable or type expression (e.g. arr[1])"));
    evalBtn_ = new QPushButton(QStringLiteral("Inspect"), varsContainer);
    evalBar->addWidget(exprInput_, 1);
    evalBar->addWidget(evalBtn_);
    varsLayout->addLayout(evalBar);

    selectedValueLabel_ = new QLabel(QStringLiteral("Selected: (none)"), varsContainer);
    selectedValueLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    selectedValueLabel_->setWordWrap(true);
    selectedValueLabel_->setStyleSheet(
        QStringLiteral("background-color: #1b1d21; color: #e5c07b; border: 1px solid #2c313a; "
                       "padding: 4px 6px; font-family: monospace;"));
    varsLayout->addWidget(selectedValueLabel_);

    splitter->addWidget(varsContainer);

    // Right: Breakpoints & GDB/MI Console Tabs
    auto* rightTabs = new QTabWidget(splitter);
    breakpointsTable_ = new QTableWidget(0, 4, rightTabs);
    breakpointsTable_->setHorizontalHeaderLabels(
        {QStringLiteral("Location"), QStringLiteral("Status"), QStringLiteral("Detail"),
         QStringLiteral("Action")});
    breakpointsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    breakpointsTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    breakpointsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    breakpointsTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    styleTable(breakpointsTable_);
    rightTabs->addTab(breakpointsTable_, QStringLiteral("Breakpoints"));

    logView_ = new QPlainTextEdit(rightTabs);
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(2000);
    logView_->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; font-family: monospace; "
                       "border: 1px solid #2c313a;"));
    rightTabs->addTab(logView_, QStringLiteral("GDB/MI Log"));

    splitter->addWidget(rightTabs);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setStretchFactor(2, 3);

    root->addWidget(splitter, 1);

    connect(startBtn_, &QPushButton::clicked, this, &DebuggerWidget::startDebugRequested);
    connect(continueBtn_, &QPushButton::clicked, this, &DebuggerWidget::continueRequested);
    connect(pauseBtn_, &QPushButton::clicked, this, &DebuggerWidget::pauseRequested);
    connect(stepOverBtn_, &QPushButton::clicked, this, &DebuggerWidget::stepOverRequested);
    connect(stepIntoBtn_, &QPushButton::clicked, this, &DebuggerWidget::stepIntoRequested);
    connect(stepOutBtn_, &QPushButton::clicked, this, &DebuggerWidget::stepOutRequested);
    connect(stopBtn_, &QPushButton::clicked, this, &DebuggerWidget::stopRequested);
    connect(toggleBpBtn_, &QPushButton::clicked, this, &DebuggerWidget::toggleBreakpointRequested);

    connect(callStackTable_, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (auto* lvlItem = callStackTable_->item(row, 0)) {
            selectedFrameLevel_ = lvlItem->data(Qt::UserRole).toInt();
            const QString file = lvlItem->data(Qt::UserRole + 1).toString();
            const quint32 line = lvlItem->data(Qt::UserRole + 2).toUInt();
            emit frameSelected(selectedFrameLevel_, file, line);
        }
    });

    connect(localsTable_, &QTableWidget::cellClicked, this, [this](int row, int) {
        auto* nameItem = localsTable_->item(row, 0);
        auto* valItem = localsTable_->item(row, 1);
        auto* statusItem = localsTable_->item(row, 2);
        if (nameItem && valItem) {
            const QString name = nameItem->text();
            exprInput_->setText(name);
            QString text = QStringLiteral("%1 = %2").arg(name, valItem->text());
            if (statusItem && statusItem->text() != QStringLiteral("OK")) {
                text += QStringLiteral(" [%1]").arg(statusItem->text());
            }
            selectedValueLabel_->setText(text);
        }
    });

    auto triggerEval = [this]() {
        const QString expr = exprInput_->text().trimmed();
        if (!expr.isEmpty()) {
            emit evaluateExpressionRequested(expr, selectedFrameLevel_);
        }
    };
    connect(evalBtn_, &QPushButton::clicked, this, triggerEval);
    connect(exprInput_, &QLineEdit::returnPressed, this, triggerEval);

    connect(breakpointsTable_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (auto* item = breakpointsTable_->item(row, 0)) {
            const QString file = item->data(Qt::UserRole).toString();
            const quint32 line = item->data(Qt::UserRole + 1).toUInt();
            if (!file.isEmpty() && line > 0) {
                emit breakpointActivated(file, line);
            }
        }
    });

    setState(forge::debugger::DebuggerState::Idle);
}

void DebuggerWidget::setState(forge::debugger::DebuggerState state) {
    using State = forge::debugger::DebuggerState;
    statusLabel_->setText(
        QStringLiteral("Status: %1").arg(QString::fromUtf8(forge::debugger::toString(state))));

    const bool inactive = (state == State::Idle || state == State::Error);
    const bool running = (state == State::Running);
    const bool paused = (state == State::Paused);
    const bool active = !inactive && (state != State::Stopping);

    startBtn_->setEnabled(inactive);
    continueBtn_->setEnabled(paused);
    pauseBtn_->setEnabled(running);
    stepOverBtn_->setEnabled(paused);
    stepIntoBtn_->setEnabled(paused);
    stepOutBtn_->setEnabled(paused);
    stopBtn_->setEnabled(active);
    evalBtn_->setEnabled(paused);
}

void DebuggerWidget::setLocation(const forge::debugger::DebugFrameLocation& location) {
    if (location.line == 0 || location.file.empty()) {
        locationLabel_->clear();
        return;
    }
    const QFileInfo fi(QString::fromStdString(location.file));
    QString text = QStringLiteral("%1:%2").arg(fi.fileName()).arg(location.line);
    if (!location.function.empty()) {
        text += QStringLiteral(" in %1()").arg(QString::fromStdString(location.function));
    }
    locationLabel_->setText(text);
}

void DebuggerWidget::setCallStack(const std::vector<forge::debugger::StackFrame>& frames) {
    callStackTable_->setRowCount(0);
    selectedFrameLevel_ = 0;
    for (const auto& frame : frames) {
        const int row = callStackTable_->rowCount();
        callStackTable_->insertRow(row);

        const QString fullPath = QString::fromStdString(frame.file);
        const QFileInfo fi(fullPath);
        const QString loc = frame.file.empty()
                                ? QString::fromStdString(frame.address)
                                : QStringLiteral("%1:%2").arg(fi.fileName()).arg(frame.line);

        auto* lvlItem = new QTableWidgetItem(QString::number(frame.level));
        lvlItem->setData(Qt::UserRole, frame.level);
        lvlItem->setData(Qt::UserRole + 1, fullPath);
        lvlItem->setData(Qt::UserRole + 2, static_cast<quint32>(frame.line));

        auto* fnItem = new QTableWidgetItem(QString::fromStdString(frame.function));
        auto* locItem = new QTableWidgetItem(loc);
        locItem->setToolTip(fullPath);

        callStackTable_->setItem(row, 0, lvlItem);
        callStackTable_->setItem(row, 1, fnItem);
        callStackTable_->setItem(row, 2, locItem);
    }
    if (callStackTable_->rowCount() > 0) {
        callStackTable_->selectRow(0);
    }
}

void DebuggerWidget::setLocals(const std::vector<forge::debugger::VariableEntry>& locals) {
    localsTable_->setRowCount(0);
    for (const auto& var : locals) {
        const int row = localsTable_->rowCount();
        localsTable_->insertRow(row);

        auto* nameItem = new QTableWidgetItem(QString::fromStdString(var.name));
        const QString valStr = var.value.empty() && var.unavailable
                                   ? QStringLiteral("<unavailable>")
                                   : QString::fromStdString(var.value);
        auto* valItem = new QTableWidgetItem(valStr);

        QString status = QStringLiteral("OK");
        if (var.unavailable) {
            status = QStringLiteral("Unavailable");
        } else if (var.truncated) {
            status = QStringLiteral("Truncated");
        }
        auto* statusItem = new QTableWidgetItem(status);

        localsTable_->setItem(row, 0, nameItem);
        localsTable_->setItem(row, 1, valItem);
        localsTable_->setItem(row, 2, statusItem);
    }
}

void DebuggerWidget::setExpressionResult(const QString& expression,
                                         const forge::debugger::VariableEntry& result) {
    QString statusTag;
    if (result.unavailable) {
        statusTag = QStringLiteral(" [Unavailable]");
    } else if (result.truncated) {
        statusTag = QStringLiteral(" [Truncated]");
    }
    selectedValueLabel_->setText(
        QStringLiteral("%1 = %2%3")
            .arg(expression, QString::fromStdString(result.value), statusTag));
}

void DebuggerWidget::setBreakpoints(const std::vector<forge::debugger::BreakpointInfo>& breakpoints) {
    breakpointsTable_->setRowCount(0);
    for (const auto& bp : breakpoints) {
        const int row = breakpointsTable_->rowCount();
        breakpointsTable_->insertRow(row);

        const QString fullPath = QString::fromStdString(bp.filePath);
        const QFileInfo fi(fullPath);
        auto* locItem =
            new QTableWidgetItem(QStringLiteral("%1:%2").arg(fi.fileName()).arg(bp.line));
        locItem->setData(Qt::UserRole, fullPath);
        locItem->setData(Qt::UserRole + 1, static_cast<quint32>(bp.line));
        locItem->setToolTip(fullPath);

        auto* statusItem =
            new QTableWidgetItem(QString::fromUtf8(forge::debugger::toString(bp.status)));
        auto* detailItem = new QTableWidgetItem(QString::fromStdString(bp.message));

        breakpointsTable_->setItem(row, 0, locItem);
        breakpointsTable_->setItem(row, 1, statusItem);
        breakpointsTable_->setItem(row, 2, detailItem);

        auto* removeBtn = new QPushButton(QStringLiteral("Remove"), breakpointsTable_);
        connect(removeBtn, &QPushButton::clicked, this, [this, fullPath, line = bp.line]() {
            emit removeBreakpointRequested(fullPath, static_cast<quint32>(line));
        });
        breakpointsTable_->setCellWidget(row, 3, removeBtn);
    }
}

void DebuggerWidget::setErrorBanner(const QString& errorText) {
    if (errorText.trimmed().isEmpty()) {
        clearErrorBanner();
        return;
    }
    errorLabel_->setText(QStringLiteral("Debugger Error: ") + errorText.trimmed());
    errorLabel_->setVisible(true);
}

void DebuggerWidget::clearErrorBanner() {
    errorLabel_->clear();
    errorLabel_->setVisible(false);
}

void DebuggerWidget::appendLog(const QString& text, bool isError) {
    if (text.isEmpty()) {
        return;
    }
    const QString line = isError ? QStringLiteral("[error] ") + text : text;
    logView_->appendPlainText(line.trimmed());
}

void DebuggerWidget::clearLog() {
    logView_->clear();
}

void DebuggerWidget::submitExpression(const QString& expression) {
    exprInput_->setText(expression);
    const QString trimmed = expression.trimmed();
    if (!trimmed.isEmpty()) {
        emit evaluateExpressionRequested(trimmed, selectedFrameLevel_);
    }
}

QString DebuggerWidget::logText() const {
    return logView_->toPlainText();
}

QString DebuggerWidget::stateText() const {
    return statusLabel_->text();
}

QString DebuggerWidget::locationText() const {
    return locationLabel_->text();
}

QString DebuggerWidget::errorText() const {
    return !errorLabel_->isHidden() ? errorLabel_->text() : QString();
}

QString DebuggerWidget::selectedValueText() const {
    return selectedValueLabel_->text();
}

int DebuggerWidget::breakpointCount() const {
    return breakpointsTable_->rowCount();
}

int DebuggerWidget::callStackCount() const {
    return callStackTable_->rowCount();
}

int DebuggerWidget::localsCount() const {
    return localsTable_->rowCount();
}

QString DebuggerWidget::frameFunctionAt(int row) const {
    if (row < 0 || row >= callStackTable_->rowCount()) {
        return {};
    }
    auto* item = callStackTable_->item(row, 1);
    return item ? item->text() : QString();
}

QString DebuggerWidget::localValueFor(const QString& name) const {
    for (int row = 0; row < localsTable_->rowCount(); ++row) {
        auto* nameItem = localsTable_->item(row, 0);
        if (nameItem && nameItem->text() == name) {
            auto* valItem = localsTable_->item(row, 1);
            return valItem ? valItem->text() : QString();
        }
    }
    return {};
}

int DebuggerWidget::selectedFrameLevel() const noexcept {
    return selectedFrameLevel_;
}

} // namespace forge::app::debugger
