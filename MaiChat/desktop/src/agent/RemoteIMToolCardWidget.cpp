// 同一张卡片在原位置更新；折叠状态、已展开的输出页和所属消息行都不随增量重建。
#include "agent/RemoteIMToolCardWidget.h"
#include "agent/AgentToolDetailRow.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPushButton>
#include <QResizeEvent>

namespace {
QString displayJson(const QJsonValue& value) {
    if (value.isNull() || value.isUndefined()) return {};
    if (value.isString()) return value.toString();
    if (value.isObject()) return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Indented));
    if (value.isArray()) return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Indented));
    return QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);
}

QString toolName(const QJsonObject& card) {
    const QString type = card.value(QStringLiteral("toolType")).toString();
    const QJsonObject item = card.value(QStringLiteral("item")).toObject();
    if (type == QStringLiteral("commandExecution")) return QStringLiteral("Shell");
    if (type == QStringLiteral("fileChange")) return QStringLiteral("文件修改");
    if (type == QStringLiteral("webSearch")) return QStringLiteral("网页搜索");
    if (type == QStringLiteral("imageGeneration")) return QStringLiteral("图片生成");
    if (type == QStringLiteral("collabAgentToolCall")) return QStringLiteral("协作任务");
    if (type == QStringLiteral("imageView")) return QStringLiteral("查看图片");
    if (type == QStringLiteral("sleep")) return QStringLiteral("等待");
    const QString name = item.value(QStringLiteral("tool")).toString();
    return name.isEmpty() ? QStringLiteral("工具调用") : name;
}

QString inputText(const QJsonObject& item) {
    if (item.value(QStringLiteral("command")).isString()) {
        QString text = item.value(QStringLiteral("command")).toString();
        return text;
    }
    if (item.contains(QStringLiteral("arguments"))) return displayJson(item.value(QStringLiteral("arguments")));
    if (item.contains(QStringLiteral("changes"))) return displayJson(item.value(QStringLiteral("changes")));
    if (item.contains(QStringLiteral("query"))) return item.value(QStringLiteral("query")).toString();
    if (item.contains(QStringLiteral("prompt"))) return item.value(QStringLiteral("prompt")).toString();
    if (item.contains(QStringLiteral("revisedPrompt"))) return item.value(QStringLiteral("revisedPrompt")).toString();
    if (item.contains(QStringLiteral("path"))) return item.value(QStringLiteral("path")).toString();
    if (item.contains(QStringLiteral("durationMs"))) return QStringLiteral("%1 毫秒").arg(item.value(QStringLiteral("durationMs")).toDouble());
    return {};
}
}  // namespace

RemoteIMToolCardWidget::RemoteIMToolCardWidget(const QString& id, QWidget* parent)
    : AgentToolGroupWidget(id, parent) {
    setObjectName(QStringLiteral("remoteIMToolCard"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    detail_ = new AgentToolDetailRow(this);
    detail_->setDisclosureVisible(false);
    detail_->setMetadataShowsIdentity(false);
    addDetail(detail_);
    for (const QString& field : AgentToolDetailRow::displayFields()) fieldLimits_.insert(field, 8192);
    detail_->activated = [this](const QJsonObject&, const QString& field) {
        if (isCurrent_ && !isCurrent_()) return;
        if (captured_) {
            if (!fieldLimits_.contains(field)) return;
            fieldLimits_[field] += 8192;
            refreshDetails();
        } else {
            const auto kind = conversationToolField(field);
            if (!kind || !AgentToolDetailRow::fields().contains(field) || !isCurrent_ ||
                presentation_.messageId.isEmpty() || presentation_.partId.isEmpty())
                return;
            const auto value = presentation_.fields.value(*kind);
            if (value.canLoad && value.enabled && fieldRequested)
                fieldRequested({presentation_.messageId, presentation_.partId, *kind});
        }
    };
    setExpanded(false);
}

void RemoteIMToolCardWidget::setCard(const QJsonObject& card) {
    if (captured_ && card_ == card) return;
    captured_ = true;
    card_ = card;
    refreshDetails();
}

void RemoteIMToolCardWidget::refreshDetails() {
    const QJsonObject item = card_.value(QStringLiteral("item")).toObject();
    const QString phase = card_.value(QStringLiteral("phase")).toString();
    const QString state = phase == QStringLiteral("failed") ? QStringLiteral("error") : phase;
    QStringList metadata;
    if (item.value(QStringLiteral("durationMs")).isDouble())
        metadata << QStringLiteral("%1 秒").arg(item.value(QStringLiteral("durationMs")).toDouble() / 1000.0, 0, 'f', 2);
    if (item.value(QStringLiteral("exitCode")).isDouble())
        metadata << QStringLiteral("退出码 %1").arg(item.value(QStringLiteral("exitCode")).toInt());
    const QJsonObject identity{{QStringLiteral("id"), id()},
                               {QStringLiteral("tool"), toolName(card_)},
                               {QStringLiteral("state"), state},
                               {QStringLiteral("detailSummary"), metadata.join(QStringLiteral(" · "))}};
    QString output = card_.value(QStringLiteral("output")).toString();
    if (output.isEmpty()) {
        for (const QString& key : {QStringLiteral("aggregatedOutput"), QStringLiteral("result"),
                                   QStringLiteral("contentItems"), QStringLiteral("results")}) {
            if (!item.value(key).isNull() && !item.value(key).isUndefined()) { output = displayJson(item.value(key)); break; }
        }
    }
    const QHash<QString, QString> values{{QStringLiteral("input"), inputText(item)},
        {QStringLiteral("cwd"), item.value(QStringLiteral("cwd")).toString().isEmpty() ? QStringLiteral("未提供") : item.value(QStringLiteral("cwd")).toString()},
        {QStringLiteral("output"), output}, {QStringLiteral("error"), displayJson(item.value(QStringLiteral("error")))}};
    const bool incomplete = card_.value(QStringLiteral("incomplete")).toBool() ||
        card_.value(QStringLiteral("truncated")).toBool() || card_.value(QStringLiteral("outputTruncated")).toBool();
    QJsonObject presentation{{QStringLiteral("expanded"), true}, {QStringLiteral("state"), state},
        {QStringLiteral("note"), incomplete ? QStringLiteral("部分详情不可用或输出已截断。") : QString()}};
    for (const QString& field : AgentToolDetailRow::displayFields()) {
        const QString text = values.value(field);
        int limit = qMin(fieldLimits_.value(field), static_cast<int>(text.size()));
        // QString counts UTF-16 units; do not split an emoji between two pages.
        if (limit > 0 && limit < text.size() && text.at(limit - 1).isHighSurrogate() && text.at(limit).isLowSurrogate()) --limit;
        presentation.insert(field, QJsonObject{{QStringLiteral("text"), text.left(limit)},
            {QStringLiteral("visible"), field != QStringLiteral("error") || !text.isEmpty()},
            {QStringLiteral("canLoad"), limit < text.size()}, {QStringLiteral("enabled"), true},
            {QStringLiteral("button"), QStringLiteral("显示更多")}});
    }
    applyPresentation(AgentToolDetailRow::project(identity, presentation));
    updateGeometry();
}

void RemoteIMToolCardWidget::refreshSummary() {
    QString title = disclosureButton()->fontMetrics().elidedText(fullTitle_, Qt::ElideRight, qMax(120, width() - 64));
    // 远端命令是数据：保留Shell的&字符，不建立按钮助记键，也不让tooltip解释任意HTML。
    title.replace(QLatin1Char('&'), QStringLiteral("&&"));
    setTitle(title);
    disclosureButton()->setToolTip(QStringLiteral("<qt>%1</qt>").arg(fullTitle_.toHtmlEscaped()));
}

void RemoteIMToolCardWidget::disclosureClicked() {
    if (expansionChanged) expansionChanged(!isExpanded());
}

void RemoteIMToolCardWidget::resizeEvent(QResizeEvent* event) {
    AgentToolGroupWidget::resizeEvent(event);
    refreshSummary();
}

void RemoteIMToolCardWidget::setPresentation(const ConversationToolPresentation& presentation) {
    captured_ = false;
    card_ = {};
    applyPresentation(presentation);
}
void RemoteIMToolCardWidget::applyPresentation(const ConversationToolPresentation& value) {
    presentation_ = value;
    const QString name = value.displayName.isEmpty() ? value.toolName : value.displayName;
    fullTitle_ =
        (name.isEmpty() ? QStringLiteral("工具调用") : name) + QStringLiteral(" · ") + agentToolStateText(value.state);
    refreshSummary();
    detail_->setTool({{QStringLiteral("messageId"), value.messageId},
                      {QStringLiteral("id"), value.partId},
                      {QStringLiteral("tool"), value.toolName},
                      {QStringLiteral("state"), value.state},
                      {QStringLiteral("detailSummary"), value.detailSummary}});
    detail_->refresh(value, true);
    updateGeometry();
}
void RemoteIMToolCardWidget::setInteractionGuard(std::function<bool()> current) {
    isCurrent_ = std::move(current);
    detail_->setInteractionGuard(isCurrent_);
}
void RemoteIMToolCardWidget::setMessageActions(const ConversationMessageActions::Callbacks& actions) {
    detail_->setMessageActions(actions);
}
