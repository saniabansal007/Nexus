#include "DebuggerWidget.hpp"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

namespace forge::app::debugger {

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
    statusLabel_->setStyleSheet(QStringLiteral("color: #9da5b4; font-weight: 600; padding-left: 8px;"));
    controls->addWidget(statusLabel_);

    locationLabel_ = new QLabel(QString(), this);
    locationLabel_->setStyleSheet(QStringLiteral("color: #98c379; padding-left: 8px;"));
    controls->addWidget(locationLabel_, 1);

    root->addLayout(controls);

    auto* splitter = new QSplitter(Qt::Horizontal, this);

    breakpointsTable_ = new QTableWidget(0, 4, splitter);
    breakpointsTable_->setHorizontalHeaderLabels(
        {QStringLiteral("Location"), QStringLiteral("Status"), QStringLiteral("Detail"),
         QStringLiteral("Action")});
    breakpointsTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    breakpointsTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    breakpointsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    breakpointsTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    breakpointsTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    breakpointsTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    breakpointsTable_->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; border: 1px solid #2c313a;"));
    splitter->addWidget(breakpointsTable_);

    logView_ = new QPlainTextEdit(splitter);
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(2000);
    logView_->setStyleSheet(
        QStringLiteral("background-color: #16181c; color: #dce0e8; font-family: monospace; "
                       "border: 1px solid #2c313a;"));
    splitter->addWidget(logView_);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);

    root->addWidget(splitter, 1);

    connect(startBtn_, &QPushButton::clicked, this, &DebuggerWidget::startDebugRequested);
    connect(continueBtn_, &QPushButton::clicked, this, &DebuggerWidget::continueRequested);
    connect(pauseBtn_, &QPushButton::clicked, this, &DebuggerWidget::pauseRequested);
    connect(stepOverBtn_, &QPushButton::clicked, this, &DebuggerWidget::stepOverRequested);
    connect(stepIntoBtn_, &QPushButton::clicked, this, &DebuggerWidget::stepIntoRequested);
    connect(stepOutBtn_, &QPushButton::clicked, this, &DebuggerWidget::stepOutRequested);
    connect(stopBtn_, &QPushButton::clicked, this, &DebuggerWidget::stopRequested);
    connect(toggleBpBtn_, &QPushButton::clicked, this, &DebuggerWidget::toggleBreakpointRequested);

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
}

void DebuggerWidget::setLocation(const forge::debugger::DebugFrameLocation& location) {
    if (location.line == 0 || location.file.empty()) {
        locationLabel_->clear();
        return;
    }
    const QFileInfo fi(QString::fromStdString(location.file));
    QString text = QStringLiteral("%1:%2").arg(fi.fileName()).arg(location.line);
    if (!location.function.empty()) {
        text += QStringLiteral(" (%1)").arg(QString::fromStdString(location.function));
    }
    locationLabel_->setText(text);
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

QString DebuggerWidget::logText() const {
    return logView_->toPlainText();
}

int DebuggerWidget::breakpointCount() const {
    return breakpointsTable_->rowCount();
}

} // namespace forge::app::debugger
