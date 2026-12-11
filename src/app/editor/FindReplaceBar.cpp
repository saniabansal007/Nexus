#include "FindReplaceBar.hpp"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

namespace forge::app::editor {

FindReplaceBar::FindReplaceBar(QWidget* parent) : QWidget(parent) {
    setStyleSheet(
        QStringLiteral("background-color: #1b1d21; border-bottom: 1px solid #2c313a;"));

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(6);

    auto* findLabel = new QLabel(QStringLiteral("Find:"), this);
    findInput_ = new QLineEdit(this);
    findInput_->setPlaceholderText(QStringLiteral("Search text..."));
    findInput_->setMinimumWidth(180);

    auto* replaceLabel = new QLabel(QStringLiteral("Replace:"), this);
    replaceInput_ = new QLineEdit(this);
    replaceInput_->setPlaceholderText(QStringLiteral("Replacement..."));
    replaceInput_->setMinimumWidth(160);

    caseCheck_ = new QCheckBox(QStringLiteral("Match Case"), this);

    auto* prevBtn = new QPushButton(QStringLiteral("Prev"), this);
    auto* nextBtn = new QPushButton(QStringLiteral("Next"), this);
    auto* replaceBtn = new QPushButton(QStringLiteral("Replace"), this);
    auto* replaceAllBtn = new QPushButton(QStringLiteral("Replace All"), this);
    auto* closeBtn = new QPushButton(QStringLiteral("Close"), this);

    layout->addWidget(findLabel);
    layout->addWidget(findInput_);
    layout->addWidget(replaceLabel);
    layout->addWidget(replaceInput_);
    layout->addWidget(caseCheck_);
    layout->addWidget(prevBtn);
    layout->addWidget(nextBtn);
    layout->addWidget(replaceBtn);
    layout->addWidget(replaceAllBtn);
    layout->addStretch(1);
    layout->addWidget(closeBtn);

    connect(findInput_, &QLineEdit::returnPressed, this, [this]() {
        emit findRequested(findInput_->text(), caseCheck_->isChecked(), true);
    });
    connect(nextBtn, &QPushButton::clicked, this, [this]() {
        emit findRequested(findInput_->text(), caseCheck_->isChecked(), true);
    });
    connect(prevBtn, &QPushButton::clicked, this, [this]() {
        emit findRequested(findInput_->text(), caseCheck_->isChecked(), false);
    });
    connect(replaceBtn, &QPushButton::clicked, this, [this]() {
        emit replaceRequested(findInput_->text(), replaceInput_->text(), caseCheck_->isChecked());
    });
    connect(replaceAllBtn, &QPushButton::clicked, this, [this]() {
        emit replaceAllRequested(findInput_->text(), replaceInput_->text(), caseCheck_->isChecked());
    });
    connect(closeBtn, &QPushButton::clicked, this, [this]() {
        hide();
        emit closed();
    });
}

void FindReplaceBar::openFind() {
    show();
    findInput_->setFocus();
    findInput_->selectAll();
}

void FindReplaceBar::openReplace() {
    show();
    if (findInput_->text().isEmpty()) {
        findInput_->setFocus();
    } else {
        replaceInput_->setFocus();
        replaceInput_->selectAll();
    }
}

QString FindReplaceBar::query() const {
    return findInput_->text();
}

bool FindReplaceBar::isCaseSensitive() const {
    return caseCheck_->isChecked();
}

void FindReplaceBar::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        hide();
        emit closed();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace forge::app::editor
