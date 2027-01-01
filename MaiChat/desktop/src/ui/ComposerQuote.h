#pragma once

#include "ui/UiZoom.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <functional>
#include <utility>

// Keep the selected excerpt outside the editable document. IM owns its SDK
// snapshot, while text-only assistants receive a bounded Markdown block.
namespace ComposerQuote {
inline QString excerpt(QString text) {
  text.replace("\r\n", "\n").replace('\r', '\n');
  text = text.trimmed();
  // Leave room for the user's own text in the Studio 8000-byte envelope.
  if (text.size() <= 600) return text;
  text.truncate(text.at(599).isHighSurrogate() ? 599 : 600);
  return text + QStringLiteral("…");
}

inline QString compose(const QString& text, QString quote) {
  if (quote.isEmpty()) return text;
  return QStringLiteral("> ") + quote.replace('\n', QStringLiteral("\n> ")) +
         QStringLiteral("\n\n") + text;
}

inline QString labelText(const QString& excerpt) {
  auto preview = excerpt.simplified();
  if (preview.size() > 120) {
    preview.truncate(preview.at(119).isHighSurrogate() ? 119 : 120);
    preview += QStringLiteral("…");
  }
  return QStringLiteral("引用：") + preview;
}

struct Strip {
  QWidget* bar;
  QLabel* label;
};

inline Strip create(QWidget* composer, std::function<void()> cancel, bool source = false) {
  auto *bar = new QWidget(composer);
  bar->setObjectName(source ? QStringLiteral("sourcePendingReplyBar") : QStringLiteral("pendingReplyBar"));
  bar->setProperty("quotePart", "bar");
  auto *replyBarLayout = new QHBoxLayout(bar);
  replyBarLayout->setContentsMargins(UiZoom::s(10), UiZoom::s(6), UiZoom::s(6),
                                     UiZoom::s(6));
  replyBarLayout->setSpacing(UiZoom::s(8));
  auto *label = new QLabel(bar);
  label->setObjectName(source ? QStringLiteral("sourcePendingReplyLabel") : QStringLiteral("pendingReplyLabel"));
  label->setProperty("quotePart", "label");
  label->setTextFormat(Qt::PlainText);
  label->setWordWrap(false);
  label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  auto *cancelReplyButton =
      new QPushButton(QStringLiteral("×"), bar);
  cancelReplyButton->setObjectName(source ? QStringLiteral("sourceCancelReplyButton") : QStringLiteral("cancelReplyButton"));
  cancelReplyButton->setProperty("quotePart", "cancelReplyButton");
  cancelReplyButton->setCursor(Qt::PointingHandCursor);
  cancelReplyButton->setFixedSize(UiZoom::s(22), UiZoom::s(22));
  cancelReplyButton->setToolTip(QStringLiteral("取消引用"));
  cancelReplyButton->setAccessibleName(QStringLiteral("取消引用"));
  QObject::connect(cancelReplyButton, &QPushButton::clicked, bar, std::move(cancel));
  replyBarLayout->addWidget(label, 1);
  replyBarLayout->addWidget(cancelReplyButton);
  UiZoom::setStyle(bar, QStringLiteral(R"(
        [quotePart="bar"] {
            background: #f0f0f0;
            border: 1px solid #dedede;
            border-radius: 10px;
        }
        [quotePart="label"] {
            color: #525252;
            font-size: @metadata;
            background: transparent;
        }
        QPushButton[quotePart="cancelReplyButton"] {
            background: transparent;
            border: none;
            color: #737373;
            font-size: @body;
        }
        QPushButton[quotePart="cancelReplyButton"]:hover {
            background: #dedede;
            border-radius: 11px;
        }
    )"));
  bar->hide();
  return {bar, label};
}
}  // namespace ComposerQuote
