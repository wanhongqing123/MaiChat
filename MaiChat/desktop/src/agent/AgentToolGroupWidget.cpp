// Shared tool metadata presentation; arguments, output and permission handling
// remain owned by each panel's detail widgets.
#include "agent/AgentToolGroupWidget.h"

#include <QPushButton>
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QVBoxLayout>

#include "ui/UiPalette.h"
#include "ui/UiZoom.h"

namespace {
bool isShellProcessTool(const QString& tool) {
    // Active exec_command/write_stdin share Core command sessions. Retired
    // shell/shell_input and desktop_process_* names remain display-only so
    // stored history keeps its classification; they are not active aliases.
    // ssh_exec is explicitly built-in by product decision: libssh2 creates no
    // local process. curl/openssl use in-process mai_*_execute entry points;
    // other host tools, including computer, also stay built-in.
    static const QSet<QString> tools{QStringLiteral("commandExecution"), QStringLiteral("exec_command"), QStringLiteral("write_stdin"),
                                    QStringLiteral("shell"), QStringLiteral("shell_input"),
                                    QStringLiteral("desktop_process_start"),
                                    QStringLiteral("desktop_process_read"), QStringLiteral("desktop_process_write"),
                                    QStringLiteral("desktop_process_stop")};
    return tools.contains(tool);
}
}  // namespace

// Both orientations use the same geometric center. Text glyphs have different
// baselines and leave the expanded mark below the original disclosure target.
class AgentToolGroupChevron final : public QWidget {
public:
    explicit AgentToolGroupChevron(QWidget* parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFixedWidth(UiZoom::s(28));
    }

    void setExpanded(bool expanded) {
        expanded_ = expanded;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const qreal scale = width() / 28.0;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(QRectF(rect()).center());
        painter.setPen(QPen(UiPalette::resolveColor(QColor(QStringLiteral("#737373"))), 2 * scale, Qt::SolidLine,
                            Qt::RoundCap, Qt::RoundJoin));
        QPainterPath chevron;
        if (expanded_) {
            chevron.moveTo(-5 * scale, -2.5 * scale);
            chevron.lineTo(0, 2.5 * scale);
            chevron.lineTo(5 * scale, -2.5 * scale);
        } else {
            chevron.moveTo(-2.5 * scale, -5 * scale);
            chevron.lineTo(2.5 * scale, 0);
            chevron.lineTo(-2.5 * scale, 5 * scale);
        }
        painter.drawPath(chevron);
    }

private:
    bool expanded_ = false;
};

QString agentToolDisplayName(const QString& tool) {
    return isShellProcessTool(tool) ? QStringLiteral("Shell") : tool;
}

QString agentToolStateText(const QString& state) {
    const QString value = state.trimmed().toLower();
    if (value == QStringLiteral("pending")) return QStringLiteral("等待授权");
    if (value == QStringLiteral("running")) return QStringLiteral("运行中");
    if (value == QStringLiteral("completed")) return QStringLiteral("已完成");
    if (value == QStringLiteral("error") || value == QStringLiteral("failed")) return QStringLiteral("失败");
    if (value == QStringLiteral("declined")) return QStringLiteral("已拒绝");
    if (value == "canceled" || value == "cancelled" || value == "interrupted") return QStringLiteral("已取消");
    return QStringLiteral("状态未知");
}

QString agentToolGroupTitle(const QStringList& states, const QStringList& tools, AgentToolOrigin origin) {
    bool running = false;
    bool pending = false;
    bool failed = false;
    int declined = 0;
    int canceled = 0;
    bool unknown = false;
    for (const QString& state : states) {
        const QString value = state.trimmed().toLower();
        running |= value == QStringLiteral("running");
        pending |= value == QStringLiteral("pending");
        failed |= value == QStringLiteral("error") || value == QStringLiteral("failed");
        declined += value == QStringLiteral("declined");
        canceled += value == QStringLiteral("canceled") || value == QStringLiteral("cancelled") ||
                    value == QStringLiteral("interrupted");
        unknown |= value != QStringLiteral("running") && value != QStringLiteral("pending") &&
                   value != QStringLiteral("error") && value != QStringLiteral("canceled") &&
                   value != QStringLiteral("completed") && value != QStringLiteral("declined");
    }
    // Keep an incomplete or unrecognized remote state from reporting success.
    // Running/approval take precedence while any member still needs attention.
    const QString state = running    ? QStringLiteral("运行中")
                          : pending  ? QStringLiteral("等待授权")
                          : failed   ? QStringLiteral("有失败")
                          : declined ? (declined == states.size() ? QStringLiteral("已拒绝") : QStringLiteral("有拒绝"))
                          : canceled ? (canceled == states.size() ? QStringLiteral("已取消") : QStringLiteral("部分取消"))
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
    // An external Codex or IM peer can report many non-shell operations.
    // The name alone cannot establish that a tool belongs to MaiChat.
    const int other = tools.size() - shell;
    if (origin == AgentToolOrigin::External) {
        if (!shell) return title;
        if (!other) return QStringLiteral("Shell 执行 %1 次 · %2").arg(shell).arg(state);
        return QStringLiteral("工具调用 %1 次 · Shell 执行 %2 次 · %3").arg(other).arg(shell).arg(state);
    }
    const int builtin = other;
    if (!shell) return QStringLiteral("内置工具调用 %1 次 · %2").arg(builtin).arg(state);
    if (!builtin) return QStringLiteral("Shell 执行 %1 次 · %2").arg(shell).arg(state);
    return QStringLiteral("内置工具调用 %1 次 · Shell 执行 %2 次 · %3").arg(builtin).arg(shell).arg(state);
}

AgentToolDisclosure::AgentToolDisclosure(QWidget* parent) : QPushButton(parent) {
    setCursor(Qt::PointingHandCursor);
    // This style belongs to the button itself. Remote panels may give it a
    // different object name without losing the shared metadata typography.
    // QPushButton's own text size hint excludes its child chevron. Reserve
    // 28px + 2px layout margin + 4px gap so the two cannot cover each other.
    UiZoom::setStyle(this, QStringLiteral("QPushButton{background:transparent;border:none;"
                                              "color:#737373;font-size: @metadata;text-align:left;"
                                              "min-height:26px;padding:3px 34px 3px 0;}"
                                              "QPushButton:hover{color:#171717;}"));
    // 箭头只绘制，不截获原按钮的点击；两态共用同一个几何中心。
    auto* summaryRow = new QHBoxLayout(this);
    summaryRow->setContentsMargins(0, 0, UiZoom::s(2), 0);
    summaryRow->addStretch(1);
    arrow_ = new AgentToolGroupChevron(this);
    arrow_->setObjectName(QStringLiteral("agentToolGroupChevron"));
    summaryRow->addWidget(arrow_);
}

void AgentToolDisclosure::present(const QString& title, bool expanded) {
    setText(property("publishedFile").toBool() ? QString() : QStringLiteral("⌘  %1").arg(title));
    arrow_->setExpanded(expanded);
}

AgentToolGroupWidget::AgentToolGroupWidget(const QString& id, QWidget* parent) : QFrame(parent), id_(id) {
    setObjectName(QStringLiteral("agentToolGroup"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(UiZoom::s(4));
    // Give the details the remaining measured height. AlignTop on the
    // entire layout caps wrapped fields at their unwrapped size hint.
    summary_ = new AgentToolDisclosure(this);
    summary_->setObjectName(QStringLiteral("agentToolGroupDisclosure"));
    // 详情可能很宽；摘要按钮按自身内容布局，避免把箭头推到整张卡片的右边。
    column->addWidget(summary_, 0, Qt::AlignLeft);
    details_ = new QWidget(this);
    detailsLayout_ = new QVBoxLayout(details_);
    detailsLayout_->setContentsMargins(UiZoom::s(12), 0, 0, 0);
    detailsLayout_->setSpacing(UiZoom::s(2));
    details_->hide();
    column->addWidget(details_, 1);
    // While details are hidden, absorb spare height below the disclosure.
    // When visible, their positive stretch takes priority over this spacer.
    column->addStretch(0);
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
    summary_->present(title_, expanded_);
}
