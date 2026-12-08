#pragma once

#include <QApplication>
#include <QClipboard>
#include <QPointer>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <functional>

#include "markdown/MarkdownLayout.h"
#include "ui/CopyIcon.h"

struct MarkdownCodeCopyTarget {
    QRect bounds;
    QString code;
    qreal zoom = 1;
};

class MarkdownCodeCopyButton final : public QToolButton {
public:
    explicit MarkdownCodeCopyButton(QWidget* parent) : QToolButton(parent), feedback_(this) {
        setObjectName(QStringLiteral("markdownCodeCopyButton"));
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        feedback_.setSingleShot(true);
        feedback_.setInterval(1500);
        connect(&feedback_, &QTimer::timeout, this, [this] { restoreAction(); });
        connect(this, &QToolButton::clicked, this, [this] {
            if (isCurrent_ && !isCurrent_()) return;
            auto* clipboard = QApplication::clipboard();
            clipboard->setText(code_);
            const bool copied = clipboard->text() == code_;
            setIcon(style()->standardIcon(copied ? QStyle::SP_DialogApplyButton : QStyle::SP_MessageBoxWarning));
            setToolTip(copied ? QStringLiteral("已复制") : QStringLiteral("复制失败，请重试"));
            setAccessibleName(copied ? QStringLiteral("代码已复制") : QStringLiteral("复制代码失败"));
            feedback_.start();
        });
        restoreAction();
    }

    void configure(const QString& code, const MarkdownTheme& theme, qreal zoom,
                   const std::function<bool()>& isCurrent = {}) {
        isCurrent_ = isCurrent;
        if (code_ != code) {
            code_ = code;
            feedback_.stop();
            restoreAction();
        }
        const QString style = QStringLiteral(
            "QToolButton#markdownCodeCopyButton{border:0;border-radius:4px;padding:0;background:transparent;}"
            "QToolButton#markdownCodeCopyButton:hover,QToolButton#markdownCodeCopyButton:focus{background:%1;}")
            .arg(theme.codeBorder.name());
        if (styleSheet() != style) setStyleSheet(style);
        if (ink_ != theme.codeText || paper_ != theme.codeBackground || copyIcon_.isNull()) {
            ink_ = theme.codeText;
            paper_ = theme.codeBackground;
            copyIcon_ = makeCopyIcon(ink_, paper_);
            if (!feedback_.isActive()) setIcon(copyIcon_);
        }
        setIconSize(QSize(qMax(1, qRound(14 * zoom)), qMax(1, qRound(14 * zoom))));
    }

    void clear() {
        hide();
        code_.clear();
        feedback_.stop();
        restoreAction();
    }

private:
    void restoreAction() {
        setIcon(copyIcon_);
        setToolTip(QStringLiteral("复制代码"));
        setAccessibleName(QStringLiteral("复制代码"));
    }

    QString code_;
    std::function<bool()> isCurrent_;
    QColor ink_;
    QColor paper_;
    QIcon copyIcon_;
    QTimer feedback_;
};

// Each host keeps a bounded pool for visible blocks. The source text is copied
// from the parsed block, independently of text selection and horizontal scroll.
class MarkdownCodeCopyButtons {
public:
    MarkdownCodeCopyButtons() = default;
    MarkdownCodeCopyButtons(const MarkdownCodeCopyButtons&) = delete;
    MarkdownCodeCopyButtons& operator=(const MarkdownCodeCopyButtons&) = delete;
    ~MarkdownCodeCopyButtons() {
        // A retained page can outlive its view. QPointer also handles buttons
        // already deleted by their QWidget parent in that case.
        for (const auto& button : buttons_) delete button.data();
    }
    static void appendTargets(const MarkdownLayout& layout, const QPointF& origin, const QRectF& clip,
                              QVector<MarkdownCodeCopyTarget>& targets) {
        for (const auto& block : layout.codeBlocks()) {
            const QRectF bounds = block.copyButton.translated(origin);
            if (bounds.isEmpty() || !clip.intersects(bounds)) continue;
            targets.append({bounds.toAlignedRect(), block.copyText, block.zoom});
        }
    }

    void update(QWidget* parent, const QVector<MarkdownCodeCopyTarget>& targets, const MarkdownTheme& theme,
                const std::function<bool()>& isCurrent = {}) {
        for (int index = 0; index < targets.size(); ++index) {
            if (index == buttons_.size()) buttons_.append(new MarkdownCodeCopyButton(parent));
            auto* button = buttons_[index].data();
            const auto& target = targets[index];
            button->configure(target.code, theme, target.zoom, isCurrent);
            if (button->geometry() != target.bounds) button->setGeometry(target.bounds);
            button->show();
        }
        for (int index = targets.size(); index < buttons_.size(); ++index) buttons_[index]->clear();
    }

    void clear() {
        for (const auto& button : buttons_) if (button) button->clear();
    }

private:
    QVector<QPointer<MarkdownCodeCopyButton>> buttons_;
};
