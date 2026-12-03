// Shared tool metadata presentation; arguments, output and permission handling
// remain owned by each panel's detail widgets.
#include "agent/AgentToolGroupWidget.h"

#include <QPushButton>
#include <QLabel>
#include <QHBoxLayout>
#include <QSet>
#include <QVBoxLayout>

#include "ui/UiZoom.h"

namespace {
bool isShellProcessTool(const QString& tool) {
    // Active exec_command/write_stdin share Core command sessions. Retired
    // shell/shell_input and desktop_process_* names remain display-only so
    // stored history keeps its classification; they are not active aliases.
    // ssh_exec is explicitly built-in by product decision: libssh2 creates no
    // local process. curl/openssl use in-process mai_*_execute entry points;
    // other host tools, including computer, also stay built-in.
    static const QSet<QString> tools{QStringLiteral("exec_command"), QStringLiteral("write_stdin"),
                                    QStringLiteral("shell"), QStringLiteral("shell_input"),
                                    QStringLiteral("desktop_process_start"),
                                    QStringLiteral("desktop_process_read"), QStringLiteral("desktop_process_write"),
                                    QStringLiteral("desktop_process_stop")};
    return tools.contains(tool);
}
}  // namespace

QString agentToolStateText(const QString& state) {
    const QString value = state.trimmed().toLower();
    if (value == QStringLiteral("pending")) return QStringLiteral("等待授权");
    if (value == QStringLiteral("running")) return QStringLiteral("运行中");
    if (value == QStringLiteral("completed")) return QStringLiteral("已完成");
    if (value == QStringLiteral("error")) return QStringLiteral("失败");
    if (value == QStringLiteral("canceled")) return QStringLiteral("已取消");
    return QStringLiteral("状态未知");
}

QString agentToolGroupTitle(const QStringList& states, const QStringList& tools) {
    bool running = false;
    bool pending = false;
    bool failed = false;
    bool canceled = false;
    bool unknown = false;
    for (const QString& state : states) {
        const QString value = state.trimmed().toLower();
        running |= value == QStringLiteral("running");
        pending |= value == QStringLiteral("pending");
        failed |= value == QStringLiteral("error");
        canceled |= value == QStringLiteral("canceled");
        unknown |= value != QStringLiteral("running") && value != QStringLiteral("pending") &&
                   value != QStringLiteral("error") && value != QStringLiteral("canceled") &&
                   value != QStringLiteral("completed");
    }
    // Keep an incomplete or unrecognized remote state from reporting success.
    // Running/approval take precedence while any member still needs attention.
    const QString state = running    ? QStringLiteral("运行中")
                          : pending  ? QStringLiteral("等待授权")
                          : failed   ? QStringLiteral("有失败")
                          : canceled ? QStringLiteral("部分取消")
                          : unknown  ? QStringLiteral("状态未知")
                                     : QStringLiteral("已完成");
    const QString title = QStringLiteral("工具调用 %1 次 · %2").arg(states.size()).arg(state);
    // A partial or older snapshot must not turn unknown names into built-ins.
    if (tools.isEmpty() || tools.size() != states.size()) return title;
    int shell = 0;
    for (const QString& tool : tools) {
        if (tool.trimmed().isEmpty()) return title;
        shell += isShellProcessTool(tool) ? 1 : 0;
    }
    const int builtin = tools.size() - shell;
    if (!shell) return QStringLiteral("内置工具调用 %1 次 · %2").arg(builtin).arg(state);
    if (!builtin) return QStringLiteral("shell 调用 %1 次 · %2").arg(shell).arg(state);
    return QStringLiteral("内置工具调用 %1 次 · shell 调用 %2 次 · %3").arg(builtin).arg(shell).arg(state);
}

AgentToolGroupWidget::AgentToolGroupWidget(const QString& id, QWidget* parent) : QFrame(parent), id_(id) {
    setObjectName(QStringLiteral("agentToolGroup"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(UiZoom::s(4));
    summary_ = new QPushButton(this);
    summary_->setObjectName(QStringLiteral("agentToolGroupDisclosure"));
    summary_->setCursor(Qt::PointingHandCursor);
    // This style belongs to the button itself. Remote panels may give it a
    // different object name without losing the shared metadata typography.
    // QPushButton's own text size hint excludes its child chevron. Reserve
    // 28px + 2px layout margin + 4px gap so the two cannot cover each other.
    UiZoom::setStyle(summary_, QStringLiteral("QPushButton{background:transparent;border:none;"
                                              "color:#737373;font-size: @metadata;text-align:left;"
                                              "min-height:26px;padding:3px 34px 3px 0;}"
                                              "QPushButton:hover{color:#171717;}"));
    // 独立字号放大箭头，保留摘要文字的密度；指示器不截获原按钮的点击。
    auto* summaryRow = new QHBoxLayout(summary_);
    summaryRow->setContentsMargins(0, 0, UiZoom::s(2), 0);
    summaryRow->addStretch(1);
    arrow_ = new QLabel(summary_);
    arrow_->setObjectName(QStringLiteral("agentToolGroupChevron"));
    arrow_->setAttribute(Qt::WA_TransparentForMouseEvents);
    arrow_->setAlignment(Qt::AlignCenter);
    arrow_->setFixedWidth(UiZoom::s(28));
    UiZoom::setStyle(arrow_, QStringLiteral("QLabel{color:#737373;font-size:22px;font-weight:600;}"));
    summaryRow->addWidget(arrow_);
    // 详情可能很宽；摘要按钮按自身内容布局，避免把箭头推到整张卡片的右边。
    column->addWidget(summary_, 0, Qt::AlignLeft);
    details_ = new QWidget(this);
    detailsLayout_ = new QVBoxLayout(details_);
    detailsLayout_->setContentsMargins(UiZoom::s(12), 0, 0, 0);
    detailsLayout_->setSpacing(UiZoom::s(2));
    details_->hide();
    column->addWidget(details_);
    QObject::connect(summary_, &QPushButton::clicked, this, [this] {
        disclosureClicked();
        setExpanded(!isExpanded());
    });
}

const QString& AgentToolGroupWidget::id() const {
    return id_;
}

void AgentToolGroupWidget::addDetail(QWidget* detail) {
    detailsLayout_->addWidget(detail);
}

void AgentToolGroupWidget::removeDetail(QWidget* detail) {
    detailsLayout_->removeWidget(detail);
    detail->hide();
    detail->deleteLater();
}

int AgentToolGroupWidget::detailCount() const {
    return detailsLayout_->count();
}

void AgentToolGroupWidget::setExpanded(bool expanded) {
    // Store the user's disclosure state independently of ancestor visibility;
    // retained conversation pages can be hidden without collapsing their rows.
    expanded_ = expanded;
    details_->setVisible(expanded_);
    refreshTitle();
}

bool AgentToolGroupWidget::isExpanded() const {
    return expanded_;
}

void AgentToolGroupWidget::setTitle(const QString& title) {
    title_ = title;
    refreshTitle();
}

QPushButton* AgentToolGroupWidget::disclosureButton() const {
    return summary_;
}

void AgentToolGroupWidget::disclosureClicked() {}

void AgentToolGroupWidget::refreshTitle() {
    summary_->setText(QStringLiteral("⌘  %1").arg(title_));
    arrow_->setText(expanded_ ? QStringLiteral("⌄") : QStringLiteral("›"));
}
