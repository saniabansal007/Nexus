#include "TerminalWidget.hpp"

#include <QApplication>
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

#include <vterm.h>

#include <algorithm>
#include <array>
#include <string>

namespace forge::app::terminal {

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
        const QColor defaultFg(0xdc, 0xe0, 0xe8);
        painter.fillRect(rect(), defaultBg);

        if (owner_->screen_ == nullptr) {
            return;
        }

        const QFontMetrics fm(font_);
        for (int row = 0; row < owner_->rows_; ++row) {
            for (int col = 0; col < owner_->cols_; ++col) {
                VTermScreenCell cell{};
                VTermPos pos{.row = row, .col = col};
                if (vterm_screen_get_cell(owner_->screen_, pos, &cell) == 0) {
                    continue;
                }
                if (cell.width == 0) {
                    continue;
                }

                vterm_screen_convert_color_to_rgb(owner_->screen_, &cell.fg);
                vterm_screen_convert_color_to_rgb(owner_->screen_, &cell.bg);

                QColor fg(cell.fg.rgb.red, cell.fg.rgb.green, cell.fg.rgb.blue);
                QColor bg(cell.bg.rgb.red, cell.bg.rgb.green, cell.bg.rgb.blue);
                if (cell.attrs.reverse != 0U) {
                    std::swap(fg, bg);
                }

                const int x = col * cellWidth_;
                const int y = row * cellHeight_;
                const int w = cellWidth_ * std::max(1, static_cast<int>(cell.width));
                if (bg != defaultBg) {
                    painter.fillRect(x, y, w, cellHeight_, bg);
                }

                if (cell.chars[0] != 0U) {
                    QString text;
                    for (std::size_t i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i] != 0U;
                         ++i) {
                        text.append(QChar::fromUcs4(cell.chars[i]));
                    }
                    QFont cellFont = font_;
                    if (cell.attrs.bold != 0U) {
                        cellFont.setBold(true);
                    }
                    painter.setFont(cellFont);
                    painter.setPen(fg);
                    painter.drawText(x, y + fm.ascent(), text);
                }
            }
        }

        if (owner_->cursorVisible_ && owner_->cursorRow_ >= 0 &&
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

    void keyPressEvent(QKeyEvent* event) override {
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

namespace {

int onVTermDamage(VTermRect /*rect*/, void* /*user*/) {
    return 1;
}

int onVTermMoveCursorCallback(VTermPos pos, VTermPos /*oldpos*/, int visible, void* user) {
    return TerminalWidget::onVTermMoveCursor(pos.row, pos.col, visible, user);
}

} // namespace

TerminalWidget::TerminalWidget(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QWidget(this);
    header->setStyleSheet(
        QStringLiteral("background-color: #1b1d21; border-bottom: 1px solid #2c313a;"));
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(8, 4, 8, 4);

    statusLabel_ = new QLabel(QStringLiteral("Terminal: Idle"), header);
    statusLabel_->setStyleSheet(QStringLiteral("color: #9da5b4; border: none;"));

    restartButton_ = new QPushButton(QStringLiteral("Restart Shell"), header);
    restartButton_->setFlat(true);
    restartButton_->setStyleSheet(QStringLiteral("padding: 2px 8px; color: #dce0e8;"));

    headerLayout->addWidget(statusLabel_, 1);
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
        .sb_pushline = nullptr,
        .sb_popline = nullptr,
        .sb_clear = nullptr,
    };
    vterm_screen_set_callbacks(screen_, &kCallbacks, this);
    vterm_screen_reset(screen_, 1);

    canvas_ = new Canvas(this);
    layout->addWidget(header);
    layout->addWidget(canvas_, 1);

    connect(restartButton_, &QPushButton::clicked, this, [this]() { startShell(workingDir_); });
}

TerminalWidget::~TerminalWidget() {
    pty_.stop();
    if (vterm_ != nullptr) {
        vterm_free(vterm_);
        vterm_ = nullptr;
        screen_ = nullptr;
    }
}

void TerminalWidget::startShell(const std::filesystem::path& workingDirectory) {
    workingDir_ = workingDirectory;
    pty_.stop();

    vterm_screen_reset(screen_, 1);
    cursorRow_ = 0;
    cursorCol_ = 0;
    canvas_->update();

    auto cfg = forge::terminal::TerminalConfig::withDefaultShell();
    cfg.workingDirectory = workingDir_;
    cfg.columns = static_cast<std::uint16_t>(cols_);
    cfg.rows = static_cast<std::uint16_t>(rows_);

    std::string error;
    const bool ok = pty_.start(
        cfg,
        [this](std::string_view bytes) {
            QByteArray copy(bytes.data(), static_cast<qsizetype>(bytes.size()));
            QMetaObject::invokeMethod(
                this, [this, copy]() { handlePtyOutput(copy); }, Qt::QueuedConnection);
        },
        [this](int exitCode, int termSignal) {
            QMetaObject::invokeMethod(
                this, [this, exitCode, termSignal]() { handlePtyExit(exitCode, termSignal); },
                Qt::QueuedConnection);
        },
        error);

    if (ok) {
        statusLabel_->setText(
            QStringLiteral("Shell running (%1)").arg(QString::fromStdString(cfg.shellPath)));
        canvas_->setFocus();
    } else {
        statusLabel_->setText(
            QStringLiteral("Failed to start shell: %1").arg(QString::fromStdString(error)));
    }
}

void TerminalWidget::stopShell() {
    pty_.stop();
}

bool TerminalWidget::isShellRunning() const noexcept {
    return pty_.isRunning();
}

void TerminalWidget::handlePtyOutput(const QByteArray& bytes) {
    if (vterm_ == nullptr || bytes.isEmpty()) {
        return;
    }
    vterm_input_write(vterm_, bytes.constData(), static_cast<std::size_t>(bytes.size()));
    vterm_screen_flush_damage(screen_);
    canvas_->update();
}

void TerminalWidget::handlePtyExit(int exitCode, int termSignal) {
    if (termSignal != 0) {
        statusLabel_->setText(
            QStringLiteral("Shell terminated by signal %1").arg(termSignal));
    } else {
        statusLabel_->setText(QStringLiteral("Shell exited (code %1)").arg(exitCode));
    }
    canvas_->update();
    emit shellExited(exitCode, termSignal);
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

void TerminalWidget::sendVTermChar(uint32_t codepoint, int vtermMod) {
    if (vterm_ != nullptr) {
        vterm_keyboard_unichar(vterm_, codepoint, static_cast<VTermModifier>(vtermMod));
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

} // namespace forge::app::terminal
