// A widget-only action popup shared by IM and creation-center text menus.
// Qt-only: presentation belongs to the UI layer; this header is safe for the
// standalone Markdown renderer and never creates a QMenu/native menu.
#pragma once

#include <QAction>
#include <QApplication>
#include <QEventLoop>
#include <QFrame>
#include <QGuiApplication>
#include <QHideEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QStyleOption>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

class ActionPopup final : public QFrame {
public:
    explicit ActionPopup(QWidget* parent = nullptr)
        : QFrame(nullptr, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint), owner_(parent) {
        setObjectName(QStringLiteral("messageActionPopup"));
        setAutoFillBackground(false);
        setAttribute(Qt::WA_TranslucentBackground);
        setFocusPolicy(Qt::StrongFocus);
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(10, 8, 10, 16);
        surface_ = new QFrame(this);
        surface_->setObjectName(QStringLiteral("messageActionPopupSurface"));
        surface_->setAutoFillBackground(true);
        outer->addWidget(surface_);
        layout_ = new QVBoxLayout(surface_);
        layout_->setContentsMargins(6, 6, 6, 6);
        layout_->setSpacing(0);
        // This synchronous popup lives on the caller's stack. Borrow the owner
        // rather than parenting the popup, so deleting the view during exec
        // dismisses it instead of deleting a stack widget inside its event loop.
        if (parent != nullptr) {
            parent->installEventFilter(this);
            connect(parent, &QObject::destroyed, this, [this] { chosen_.clear(); close(); loop_.quit(); });
        }
    }

    // The carrier reserves room for decoration. Actions and their ownership
    // remain on this stack popup; the UI layer styles only the inner card.
    QFrame* surface() const { return surface_; }
    QVBoxLayout* contentLayout() const { return layout_; }

    QAction* addAction(const QString& text) { return addAction(QIcon(), text); }
    QAction* addAction(const QIcon& icon, const QString& text) {
        auto* action = new QAction(icon, text, this);
        addAction(action);
        return action;
    }
    void addAction(QAction* action) {
        auto* button = new QToolButton(this);
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        // Qt copies the action title into the tooltip on every action change.
        // Keep distinct help text and leave the shared action itself untouched.
        const auto clearDuplicateTip = [button] {
            if (button->toolTip() == button->text()) button->setToolTip({});
        };
        clearDuplicateTip();
        connect(action, &QAction::changed, button, clearDuplicateTip);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        button->setObjectName(QStringLiteral("messageActionPopupItem"));
        button->installEventFilter(this);
        layout_->addWidget(button);
        buttons_.append(button);
        // QToolButton triggers the borrowed QAction once. Only record the choice here.
        const QPointer<QAction> borrowed(action);
        connect(action, &QObject::destroyed, button, [button] { button->setEnabled(false); });
        connect(button, &QToolButton::clicked, this, [this, borrowed] {
            chosen_ = borrowed;
            close();
        });
    }
    void addSeparator() {
        auto* separator = new QFrame(this);
        separator->setObjectName(QStringLiteral("messageActionPopupSeparator"));
        separator->setFixedHeight(11);
        layout_->addWidget(separator);
    }

    // Match the old synchronous command dispatch, without a native menu. A
    // popup hide (Escape, outside click, owner dismissal) always ends the wait.
    // Actions are borrowed; callers retain their ownership and enabled state.
    QAction* exec(const QPoint& globalPosition) {
        chosen_.clear();
        if (owner_) {
            winId();
            owner_->window()->winId();
            windowHandle()->setTransientParent(owner_->window()->windowHandle());
        }
        adjustSize();
        QPoint position = globalPosition;
        if (auto* screen = QGuiApplication::screenAt(position)) {
            const QRect bounds = screen->availableGeometry();
            position.setX(qBound(bounds.left(), position.x(), qMax(bounds.left(), bounds.right() - width() + 1)));
            position.setY(qBound(bounds.top(), position.y(), qMax(bounds.top(), bounds.bottom() - height() + 1)));
        }
        move(position);
        show();
        setFocus(Qt::PopupFocusReason);
        if (isVisible()) loop_.exec();
        return chosen_;
    }

protected:
    void paintEvent(QPaintEvent*) override {
        // A custom translucent top-level widget must paint its styled card
        // explicitly; relying on QFrame's frame primitive leaves an alpha-only
        // background on Windows even though child rows are styled correctly.
        QStyleOption option;
        option.initFrom(this);
        QPainter painter(this);
        style()->drawPrimitive(QStyle::PE_Widget, &option, &painter, this);
    }
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == owner_ && (event->type() == QEvent::Hide || event->type() == QEvent::Close)) close();
        if (event->type() == QEvent::KeyPress && handleKey(static_cast<QKeyEvent*>(event))) return true;
        return QFrame::eventFilter(watched, event);
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (!handleKey(event)) QFrame::keyPressEvent(event);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (!surface_->geometry().contains(event->pos())) {
            close();
            event->accept();
            return;
        }
        QFrame::mousePressEvent(event);
    }
    void hideEvent(QHideEvent* event) override {
        loop_.quit();
        QFrame::hideEvent(event);
    }

private:
    bool handleKey(QKeyEvent* event) {
        if (event->key() == Qt::Key_Escape) {
            close();
            return true;
        }
        QList<QToolButton*> enabled;
        for (auto* button : buttons_) if (button->isEnabled() && !button->isHidden()) enabled.append(button);
        if (enabled.isEmpty()) return false;
        int index = enabled.indexOf(qobject_cast<QToolButton*>(QApplication::focusWidget()));
        switch (event->key()) {
        case Qt::Key_Down: index = (index + 1) % enabled.size(); break;
        case Qt::Key_Up: index = index <= 0 ? enabled.size() - 1 : index - 1; break;
        case Qt::Key_Home: index = 0; break;
        case Qt::Key_End: index = enabled.size() - 1; break;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (index >= 0) enabled[index]->click();
            return true;
        default: return false;
        }
        enabled[index]->setFocus(Qt::TabFocusReason);
        return true;
    }
    QVBoxLayout* layout_ = nullptr;
    QFrame* surface_ = nullptr;
    QPointer<QWidget> owner_;
    QList<QToolButton*> buttons_;
    QPointer<QAction> chosen_;
    QEventLoop loop_;
};
