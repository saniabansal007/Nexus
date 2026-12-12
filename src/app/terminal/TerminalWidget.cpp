#include "TerminalWidget.hpp"

#include <QComboBox>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <vterm.h>

#include <algorithm>
#include <string>

namespace forge::app::terminal {

namespace {

constexpr std::size_t kMaxScrollbackLines = 2000;

int onVTermDamage(VTermRect /*rect*/, void* /*user*/) {
    return 1;
}

int onVTermMoveCursorCallback(VTermPos pos, VTermPos /*oldpos*/, int visible, void* user) {
    return TerminalWidget::onVTermMoveCursor(pos.row, pos.col, visible, user);
}

int onVTermPushLineCallback(int cols, const VTermScreenCell* cells, void* user) {
    return TerminalWidget::onVTermPushLine(cols, cells, user);
}

} // namespace

class TerminalWidget::Canvas final : public QWidget {
public:
    explicit Canvas(TerminalWidget* owner) : QWidget(owner), owner_(owner) {
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        font_ = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        if (font_.pointSize() <= 0) {
            font_.setPointSize(10);
        }
        updateCellMetrics();
    }

    [[nodiscard]] int cellWidth() const noexcept { return cellWidth_; }
    [[nodiscard]] int cellHeight() const noexcept { return cellHeight_; }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.setFont(font_);
        const QColor defaultBg(0x16, 0x18, 0x1c);
        painter.fillRect(rect(), defaultBg);

        if (owner_->screen_ == nullptr) {
            return;
        }

        const QFontMetrics fm(font_);
        const int sbSize = static_cast<int>(owner_->scrollback_.size());
        const int clampedOffset = std::clamp(owner_->scrollOffset_, 0, sbSize);

        for (int visualRow = 0; visualRow < owner_->rows_; ++visualRow) {
            const int virtualIndex = visualRow - clampedOffset;
            if (virtualIndex < 0) {
                const int sbIdx = sbSize + virtualIndex;
                if (sbIdx >= 0 && sbIdx < sbSize) {
                    const auto& line = owner_->scrollback_[static_cast<std::size_t>(sbIdx)];
                    const int maxCol = std::min(owner_->cols_, static_cast<int>(line.size()));
                    for (int col = 0; col < maxCol; ++col) {
                        const auto& sc = line[static_cast<std::size_t>(col)];
                        if (sc.width == 0) {
                            continue;
                        }
                        drawCell(painter, fm, visualRow, col, sc.width, sc.ch, sc.fg, sc.bg,
                                 sc.bold, sc.italic, sc.underline, defaultBg);
                    }
                }
                continue;
            }

            for (int col = 0; col < owner_->cols_; ++col) {
                VTermScreenCell cell{};
                VTermPos pos{.row = virtualIndex, .col = col};
                if (vterm_screen_get_cell(owner_->screen_, pos, &cell) == 0 || cell.width == 0) {
                    continue;
                }

                vterm_screen_convert_color_to_rgb(owner_->screen_, &cell.fg);
                vterm_screen_convert_color_to_rgb(owner_->screen_, &cell.bg);

                QColor fg(cell.fg.rgb.red, cell.fg.rgb.green, cell.fg.rgb.blue);
                QColor bg(cell.bg.rgb.red, cell.bg.rgb.green, cell.bg.rgb.blue);
                if (cell.attrs.reverse != 0U) {
                    std::swap(fg, bg);
                }

                const char32_t ch =
                    cell.chars[0] != 0U ? static_cast<char32_t>(cell.chars[0]) : U' ';
                drawCell(painter, fm, visualRow, col, static_cast<int>(cell.width), ch, fg, bg,
                         cell.attrs.bold != 0U, cell.attrs.italic != 0U,
                         cell.attrs.underline != 0U, defaultBg);
            }
        }

        if (clampedOffset == 0 && owner_->cursorVisible_ && owner_->cursorRow_ >= 0 &&
            owner_->cursorRow_ < owner_->rows_ && owner_->cursorCol_ >= 0 &&
            owner_->cursorCol_ < owner_->cols_) {
            const int cx = owner_->cursorCol_ * cellWidth_;
            const int cy = owner_->cursorRow_ * cellHeight_;
            if (hasFocus()) {
                painter.fillRect(cx, cy, cellWidth_, cellHeight_, QColor(0x61, 0xaf, 0xef, 140));
            } else {
                painter.setPen(QColor(0x61, 0xaf, 0xef));
                painter.drawRect(cx, cy, cellWidth_ - 1, cellHeight_ - 1);
            }
        }
    }

    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        const int cols = std::max(20, width() / std::max(1, cellWidth_));
        const int rows = std::max(4, height() / std::max(1, cellHeight_));
        owner_->handleResizeGrid(cols, rows);
    }

    void mousePressEvent(QMouseEvent* event) override {
        setFocus();
        QWidget::mousePressEvent(event);
    }

    void wheelEvent(QWheelEvent* event) override {
        const int delta = event->angleDelta().y();
        if (delta == 0) {
            QWidget::wheelEvent(event);
            return;
        }
        const int step = delta > 0 ? 3 : -3;
        const int maxOffset = static_cast<int>(owner_->scrollback_.size());
        owner_->scrollOffset_ = std::clamp(owner_->scrollOffset_ + step, 0, maxOffset);
        update();
        event->accept();
    }

    void keyPressEvent(QKeyEvent* event) override {
        owner_->scrollOffset_ = 0;

        const Qt::KeyboardModifiers mods = event->modifiers();
        const int key = event->key();

        // Forward Ctrl+A .. Ctrl+Z directly as ASCII control codes (e.g. Ctrl+C -> 0x03).
        if ((mods & Qt::ControlModifier) != 0 && key >= Qt::Key_A && key <= Qt::Key_Z) {
            const char ctrlByte = static_cast<char>(key - Qt::Key_A + 1);
            owner_->sendRawInput(&ctrlByte, 1);
            event->accept();
            return;
        }

        int vtermMod = VTERM_MOD_NONE;
        if ((mods & Qt::ShiftModifier) != 0) {
            vtermMod |= VTERM_MOD_SHIFT;
        }
        if ((mods & Qt::AltModifier) != 0) {
            vtermMod |= VTERM_MOD_ALT;
        }
        if ((mods & Qt::ControlModifier) != 0) {
            vtermMod |= VTERM_MOD_CTRL;
        }

        switch (key) {
        case Qt::Key_Return:
        case Qt::Key_Enter:
            owner_->sendVTermKey(VTERM_KEY_ENTER, vtermMod);
            event->accept();
            return;
        case Qt::Key_Backspace:
            owner_->sendVTermKey(VTERM_KEY_BACKSPACE, vtermMod);
            event->accept();
            return;
        case Qt::Key_Tab:
            owner_->sendVTermKey(VTERM_KEY_TAB, vtermMod);
            event->accept();
            return;
        case Qt::Key_Escape:
            owner_->sendVTermKey(VTERM_KEY_ESCAPE, vtermMod);
            event->accept();
            return;
        case Qt::Key_Up:
            owner_->sendVTermKey(VTERM_KEY_UP, vtermMod);
            event->accept();
            return;
        case Qt::Key_Down:
            owner_->sendVTermKey(VTERM_KEY_DOWN, vtermMod);
            event->accept();
            return;
        case Qt::Key_Left:
            owner_->sendVTermKey(VTERM_KEY_LEFT, vtermMod);
            event->accept();
            return;
        case Qt::Key_Right:
            owner_->sendVTermKey(VTERM_KEY_RIGHT, vtermMod);
            event->accept();
            return;
        case Qt::Key_Home:
            owner_->sendVTermKey(VTERM_KEY_HOME, vtermMod);
            event->accept();
            return;
        case Qt::Key_End:
            owner_->sendVTermKey(VTERM_KEY_END, vtermMod);
            event->accept();
            return;
        case Qt::Key_PageUp:
            owner_->sendVTermKey(VTERM_KEY_PAGEUP, vtermMod);
            event->accept();
            return;
        case Qt::Key_PageDown:
            owner_->sendVTermKey(VTERM_KEY_PAGEDOWN, vtermMod);
            event->accept();
            return;
        case Qt::Key_Delete:
            owner_->sendVTermKey(VTERM_KEY_DEL, vtermMod);
            event->accept();
            return;
        case Qt::Key_Insert:
            owner_->sendVTermKey(VTERM_KEY_INS, vtermMod);
            event->accept();
            return;
        default:
            break;
        }

        const QString text = event->text();
        if (!text.isEmpty()) {
            const QByteArray utf8 = text.toUtf8();
            owner_->sendRawInput(utf8.constData(), static_cast<std::size_t>(utf8.size()));
            event->accept();
            return;
        }

        QWidget::keyPressEvent(event);
    }

private:
    void drawCell(QPainter& painter, const QFontMetrics& fm, int row, int col, int widthCells,
                  char32_t ch, const QColor& fg, const QColor& bg, bool bold, bool italic,
                  bool underline, const QColor& defaultBg) {
        const int x = col * cellWidth_;
        const int y = row * cellHeight_;
        const int w = cellWidth_ * std::max(1, widthCells);
        if (bg != defaultBg) {
            painter.fillRect(x, y, w, cellHeight_, bg);
        }

        if (ch != U' ' && ch != 0) {
            QFont cellFont = font_;
            if (bold) {
                cellFont.setBold(true);
            }
            if (italic) {
                cellFont.setItalic(true);
            }
            if (underline) {
                cellFont.setUnderline(true);
            }
            painter.setFont(cellFont);
            painter.setPen(fg);
            painter.drawText(x, y + fm.ascent(), QString::fromUcs4(&ch, 1));
        }
    }

    void updateCellMetrics() {
        const QFontMetrics fm(font_);
        cellWidth_ = std::max(6, fm.horizontalAdvance(QLatin1Char('M')));
        cellHeight_ = std::max(12, fm.height());
    }

    TerminalWidget* owner_{nullptr};
    QFont font_;
    int cellWidth_{8};
    int cellHeight_{16};
};

TerminalWidget::TerminalWidget(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QWidget(this);
    header->setStyleSheet(
        QStringLiteral("background-color: #1b1d21; border-bottom: 1px solid #2c313a;"));
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(8, 4, 8, 4);
    headerLayout->setSpacing(6);

    statusLabel_ = new QLabel(QStringLiteral("Terminal: Idle"), header);
    statusLabel_->setStyleSheet(QStringLiteral("color: #9da5b4; border: none;"));

    shellSelector_ = new QComboBox(header);
    shellSelector_->setToolTip(QStringLiteral("Select shell for this terminal"));
    for (const auto& shell : forge::terminal::TerminalConfig::availableShells()) {
        shellSelector_->addItem(QString::fromStdString(shell));
    }
    const auto defaultShell =
        QString::fromStdString(forge::terminal::TerminalConfig::withDefaultShell().shellPath);
    const int defaultIdx = shellSelector_->findText(defaultShell);
    if (defaultIdx >= 0) {
        shellSelector_->setCurrentIndex(defaultIdx);
    }

    timeoutSelector_ = new QComboBox(header);
    timeoutSelector_->setToolTip(QStringLiteral("Wall-clock timeout for supervised runs"));
    timeoutSelector_->addItem(QStringLiteral("No Timeout"), 0);
    timeoutSelector_->addItem(QStringLiteral("2s"), 2000);
    timeoutSelector_->addItem(QStringLiteral("5s"), 5000);
    timeoutSelector_->addItem(QStringLiteral("15s"), 15000);
    timeoutSelector_->addItem(QStringLiteral("30s"), 30000);
    timeoutSelector_->addItem(QStringLiteral("60s"), 60000);
    timeoutSelector_->setCurrentIndex(4); // Default 30s for supervised runs

    stopButton_ = new QPushButton(QStringLiteral("Stop"), header);
    stopButton_->setFlat(true);
    stopButton_->setStyleSheet(QStringLiteral("padding: 2px 8px; color: #e06c75;"));

    restartButton_ = new QPushButton(QStringLiteral("Restart"), header);
    restartButton_->setFlat(true);
    restartButton_->setStyleSheet(QStringLiteral("padding: 2px 8px; color: #dce0e8;"));

    headerLayout->addWidget(statusLabel_, 1);
    headerLayout->addWidget(shellSelector_);
    headerLayout->addWidget(timeoutSelector_);
    headerLayout->addWidget(stopButton_);
    headerLayout->addWidget(restartButton_);

    vterm_ = vterm_new(rows_, cols_);
    vterm_set_utf8(vterm_, 1);
    vterm_output_set_callback(vterm_, &TerminalWidget::onVTermOutput, this);

    screen_ = vterm_obtain_screen(vterm_);
    vterm_screen_enable_altscreen(screen_, 1);

    static const VTermScreenCallbacks kCallbacks = {
        .damage = &onVTermDamage,
        .moverect = nullptr,
        .movecursor = &onVTermMoveCursorCallback,
        .settermprop = nullptr,
        .bell = nullptr,
        .resize = nullptr,
        .sb_pushline = &onVTermPushLineCallback,
        .sb_popline = nullptr,
        .sb_clear = nullptr,
    };
    vterm_screen_set_callbacks(screen_, &kCallbacks, this);
    vterm_screen_reset(screen_, 1);

    canvas_ = new Canvas(this);
    layout->addWidget(header);
    layout->addWidget(canvas_, 1);

    connect(stopButton_, &QPushButton::clicked, this, [this]() {
        if (pty_.hasActiveForegroundJob()) {
            pty_.cancelForegroundCommand();
        } else {
            stopShell();
        }
    });
    connect(restartButton_, &QPushButton::clicked, this,
            [this]() { startShell(workingDir_, selectedShell()); });
}

TerminalWidget::~TerminalWidget() {
    pty_.stop();
    if (vterm_ != nullptr) {
        vterm_free(vterm_);
        vterm_ = nullptr;
        screen_ = nullptr;
    }
}

void TerminalWidget::startShell(const std::filesystem::path& workingDirectory,
                                const std::string& shellPath) {
    workingDir_ = workingDirectory;

    auto cfg = forge::terminal::TerminalConfig::withDefaultShell();
    if (!shellPath.empty()) {
        cfg.shellPath = shellPath;
    } else if (shellSelector_->count() > 0) {
        cfg.shellPath = shellSelector_->currentText().toStdString();
    }
    cfg.workingDirectory = workingDir_;
    cfg.columns = static_cast<std::uint16_t>(cols_);
    cfg.rows = static_cast<std::uint16_t>(rows_);
    cfg.timeout = std::chrono::milliseconds(0);

    startSession(cfg, QStringLiteral("Running (%1)").arg(QString::fromStdString(cfg.shellPath)));
}

void TerminalWidget::runSupervisedProgram(const std::filesystem::path& executable,
                                          const std::vector<std::string>& args,
                                          const std::filesystem::path& workingDirectory) {
    if (!workingDirectory.empty()) {
        workingDir_ = workingDirectory;
    }
    if (!pty_.isRunning()) {
        startShell(workingDir_, selectedShell());
    }
    if (!pty_.isRunning()) {
        return;
    }

    auto quoteShellArg = [](const std::string& arg) {
        std::string out = "'";
        for (char c : arg) {
            if (c == '\'') {
                out += "'\\''";
            } else {
                out += c;
            }
        }
        out += "'";
        return out;
    };

    std::string cmd = quoteShellArg(executable.string());
    for (const auto& arg : args) {
        cmd += ' ';
        cmd += quoteShellArg(arg);
    }

    const auto timeout = selectedTimeout();
    statusLabel_->setText(
        QStringLiteral("Running command (%1)")
            .arg(QString::fromStdString(executable.filename().string())));

    pty_.runForegroundCommand(
        cmd, timeout, [this](const forge::terminal::ForegroundJobResult& res) {
            QMetaObject::invokeMethod(
                this, [this, res]() { handleForegroundFinished(res); }, Qt::QueuedConnection);
        });
    focusTerminal();
}

void TerminalWidget::startSession(const forge::terminal::TerminalConfig& cfg,
                                  const QString& runningLabel) {
    pty_.stop();

    scrollback_.clear();
    scrollOffset_ = 0;
    vterm_screen_reset(screen_, 1);
    cursorRow_ = 0;
    cursorCol_ = 0;
    canvas_->update();
    sessionStartedAt_ = std::chrono::steady_clock::now();

    std::string error;
    const bool ok = pty_.start(
        cfg,
        [this](std::string_view bytes) {
            QByteArray copy(bytes.data(), static_cast<qsizetype>(bytes.size()));
            QMetaObject::invokeMethod(
                this, [this, copy]() { handlePtyOutput(copy); }, Qt::QueuedConnection);
        },
        [this](const forge::terminal::PtyExitInfo& info) {
            QMetaObject::invokeMethod(
                this, [this, info]() { handlePtyExit(info); }, Qt::QueuedConnection);
        },
        error);

    if (ok) {
        statusLabel_->setText(runningLabel);
        stopButton_->setEnabled(true);
        canvas_->setFocus();
    } else {
        statusLabel_->setText(
            QStringLiteral("Failed: %1").arg(QString::fromStdString(error)));
        stopButton_->setEnabled(false);
    }
}

void TerminalWidget::stopShell() {
    pty_.stop();
    stopButton_->setEnabled(false);
    statusLabel_->setText(QStringLiteral("Stopped / Cancelled"));
}

void TerminalWidget::runCommand(const std::string& commandLine) {
    if (!pty_.isRunning()) {
        startShell(workingDir_, selectedShell());
    }
    if (pty_.isRunning() && !commandLine.empty()) {
        std::string payload = commandLine;
        if (payload.back() != '\n') {
            payload.push_back('\n');
        }
        pty_.writeInput(payload);
    }
    focusTerminal();
}

void TerminalWidget::focusTerminal() {
    if (canvas_ != nullptr) {
        canvas_->setFocus();
    }
}

bool TerminalWidget::isShellRunning() const noexcept {
    return pty_.isRunning();
}

std::string TerminalWidget::selectedShell() const {
    return shellSelector_ != nullptr ? shellSelector_->currentText().toStdString() : std::string{};
}

std::chrono::milliseconds TerminalWidget::selectedTimeout() const {
    if (timeoutSelector_ == nullptr) {
        return std::chrono::milliseconds(0);
    }
    return std::chrono::milliseconds(timeoutSelector_->currentData().toInt());
}

void TerminalWidget::handlePtyOutput(const QByteArray& bytes) {
    if (vterm_ == nullptr || bytes.isEmpty()) {
        return;
    }
    vterm_input_write(vterm_, bytes.constData(), static_cast<std::size_t>(bytes.size()));
    vterm_screen_flush_damage(screen_);
    canvas_->update();
}

void TerminalWidget::handlePtyExit(const forge::terminal::PtyExitInfo& info) {
    stopButton_->setEnabled(false);
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - sessionStartedAt_)
                               .count();
    if (info.timedOut) {
        statusLabel_->setText(QStringLiteral("Timed out (%1 ms)").arg(elapsedMs));
    } else if (info.cancelled) {
        statusLabel_->setText(QStringLiteral("Cancelled (%1 ms)").arg(elapsedMs));
    } else if (info.termSignal != 0) {
        statusLabel_->setText(
            QStringLiteral("Terminated by signal %1 (%2 ms)").arg(info.termSignal).arg(elapsedMs));
    } else {
        statusLabel_->setText(
            QStringLiteral("Exited (code %1, %2 ms)").arg(info.exitCode).arg(elapsedMs));
    }
    canvas_->update();
    emit shellExited(info);
}

void TerminalWidget::handleForegroundFinished(const forge::terminal::ForegroundJobResult& res) {
    const QString shellName = QString::fromStdString(selectedShell());
    if (res.timedOut) {
        statusLabel_->setText(QStringLiteral("Command timed out — Shell ready (%1)").arg(shellName));
    } else if (res.cancelled) {
        statusLabel_->setText(QStringLiteral("Command cancelled — Shell ready (%1)").arg(shellName));
    } else {
        statusLabel_->setText(QStringLiteral("Running (%1)").arg(shellName));
    }
}

void TerminalWidget::handleResizeGrid(int cols, int rows) {
    if (cols == cols_ && rows == rows_) {
        return;
    }
    cols_ = cols;
    rows_ = rows;
    if (vterm_ != nullptr) {
        vterm_set_size(vterm_, rows_, cols_);
        vterm_screen_flush_damage(screen_);
    }
    pty_.resize(static_cast<std::uint16_t>(cols_), static_cast<std::uint16_t>(rows_));
    canvas_->update();
}

void TerminalWidget::sendRawInput(const char* bytes, std::size_t len) {
    if (bytes != nullptr && len > 0) {
        pty_.writeInput(std::string_view(bytes, len));
    }
}

void TerminalWidget::sendVTermKey(int vtermKey, int vtermMod) {
    if (vterm_ != nullptr) {
        vterm_keyboard_key(vterm_, static_cast<VTermKey>(vtermKey),
                           static_cast<VTermModifier>(vtermMod));
    }
}

void TerminalWidget::onVTermOutput(const char* s, std::size_t len, void* user) {
    auto* self = static_cast<TerminalWidget*>(user);
    if (self != nullptr) {
        self->sendRawInput(s, len);
    }
}

int TerminalWidget::onVTermMoveCursor(int row, int col, int visible, void* user) {
    auto* self = static_cast<TerminalWidget*>(user);
    if (self != nullptr) {
        self->cursorRow_ = row;
        self->cursorCol_ = col;
        self->cursorVisible_ = (visible != 0);
    }
    return 1;
}

int TerminalWidget::onVTermPushLine(int cols, const void* cellsPtr, void* user) {
    auto* self = static_cast<TerminalWidget*>(user);
    const auto* cells = static_cast<const VTermScreenCell*>(cellsPtr);
    if (self == nullptr || cells == nullptr || self->screen_ == nullptr || cols <= 0) {
        return 0;
    }

    std::vector<ScrollbackCell> line;
    line.reserve(static_cast<std::size_t>(cols));
    for (int i = 0; i < cols; ++i) {
        VTermScreenCell c = cells[i];
        vterm_screen_convert_color_to_rgb(self->screen_, &c.fg);
        vterm_screen_convert_color_to_rgb(self->screen_, &c.bg);
        QColor fg(c.fg.rgb.red, c.fg.rgb.green, c.fg.rgb.blue);
        QColor bg(c.bg.rgb.red, c.bg.rgb.green, c.bg.rgb.blue);
        if (c.attrs.reverse != 0U) {
            std::swap(fg, bg);
        }
        line.push_back(ScrollbackCell{
            .ch = c.chars[0] != 0U ? static_cast<char32_t>(c.chars[0]) : U' ',
            .fg = fg,
            .bg = bg,
            .width = static_cast<std::uint8_t>(c.width),
            .bold = c.attrs.bold != 0U,
            .italic = c.attrs.italic != 0U,
            .underline = c.attrs.underline != 0U,
        });
    }

    self->scrollback_.push_back(std::move(line));
    if (self->scrollback_.size() > kMaxScrollbackLines) {
        self->scrollback_.pop_front();
    }
    return 1;
}

} // namespace forge::app::terminal
