// 同一张卡片在原位置更新；折叠状态、已展开的输出页和所属消息行都不随增量重建。
#include "agent/RemoteIMToolCardWidget.h"
#include "agent/EditedFilesView.h"
#include "agent/AgentToolDetailRow.h"

#include <QJsonArray>
#include <QPushButton>
#include <QResizeEvent>
#include <QHash>
#include <QLabel>
#include <QBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include "ui/UiZoom.h"
#include <algorithm>

RemoteIMToolCardWidget::RemoteIMToolCardWidget(const QString& id, QWidget* parent)
    : AgentToolGroupWidget(id, parent) {
    setObjectName(QStringLiteral("remoteIMToolCard"));
    // Follow the height measured at the actual message width, including
    // additional wrapping after a resize or a late tool output page.
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    detail_ = new AgentToolDetailRow(this);
    detail_->setDisclosureVisible(false);
    detail_->setMetadataShowsIdentity(false);
    addDetail(detail_);
    for (const QString& field : AgentToolDetailRow::displayFields()) fieldLimits_.insert(field, 8192);
    configureDetail(detail_);
    setExpanded(false);
}

void RemoteIMToolCardWidget::configureDetail(AgentToolDetailRow* detail) {
    detail->setDisclosureVisible(false);
    detail->setInteractionGuard(isCurrent_);
    detail->setMessageActions(messageActions_);
    detail->activated = [this](const QJsonObject& tool, const QString& field) {
        if (isCurrent_ && !isCurrent_()) return;
        if (captured_) {
            if (!fieldLimits_.contains(field)) return;
            fieldLimits_[field] += 8192;
            refreshDetails();
            return;
        }
        if (!isCurrent_) return;
        const QString partId = tool.value(QStringLiteral("id")).toString();
        const ConversationToolPresentation* source = nullptr;
        if (run_.isEmpty()) {
            if (presentation_.partId == partId) source = &presentation_;
        } else {
            for (const auto& member : run_)
                if (member.partId == partId) { source = &member; break; }
        }
        if (!source || source->messageId.isEmpty() || source->partId.isEmpty()) return;
        if (field.isEmpty() && !run_.isEmpty()) {
            // The callback can replace this run synchronously. Never lend it
            // a QString object stored in the vector that it is about to free.
            const QString part = source->partId;
            const bool expanded = !source->expanded;
            if (memberExpansionChanged) memberExpansionChanged(part, expanded);
            return;
        }
        const auto kind = conversationToolField(field);
        // The captured IM path pages its own fields above. Native sources
        // can also offer a separately paged working directory. A derived
        // directory has no canLoad flag and therefore never issues a read.
        if (!kind) return;
        const auto value = source->fields.value(*kind);
        if (value.canLoad && value.enabled && fieldRequested)
            fieldRequested({source->messageId, source->partId, *kind});
    };
}

void RemoteIMToolCardWidget::applyDetail(AgentToolDetailRow* detail,
                                        const ConversationToolPresentation& value) {
    // IM and standalone native tools already have a header. Only a run
    // needs another disclosure for the individual original invocation.
    detail->setMetadataShowsIdentity(!run_.isEmpty());
    detail->setDisclosureVisible(!run_.isEmpty());
    detail->setProperty("sourceToolPartId", value.partId);
    detail->setTool({{QStringLiteral("messageId"), value.messageId},
                     {QStringLiteral("id"), value.partId},
                     {QStringLiteral("tool"), value.toolName},
                     {QStringLiteral("state"), value.state},
                     {QStringLiteral("detailSummary"), value.detailSummary}});
    detail->refresh(value, isExpanded() && (run_.isEmpty() || value.expanded), captured_);
}

bool RemoteIMToolCardWidget::setPresentations(const QVector<ConversationToolPresentation>& values) {
    if (values.isEmpty() || values.first().messageId.isEmpty()) return false;
    QHash<QString, QString> parts;
    for (const auto& value : values) {
        // Atomic remote tools carry a distinct message per invocation. The
        // part must still identify exactly one member within the disclosure.
        if (value.messageId.isEmpty() || value.partId.isEmpty() || parts.contains(value.partId))
            return false;
        parts.insert(value.partId, value.messageId);
    }
    // Each retained detail widget is keyed by part. A new page may add
    // messages, but it cannot transfer a mounted detail to a different one.
    for (const auto& previous : run_) {
        const auto owner = parts.constFind(previous.partId);
        if (owner != parts.cend() && *owner != previous.messageId) return false;
    }
    captured_ = false;
    prepared_.reset();
    card_ = {};
    run_ = values;
    presentation_ = values.first();
    QStringList names, states;
    for (const auto& value : values) { names.append(value.toolName); states.append(value.state); }
    const auto origin = values.first().externalConnector ? AgentToolOrigin::External : AgentToolOrigin::NativeAgent;
    fullTitle_ = agentToolGroupTitle(states, names, origin);
    refreshSummary();
    for (auto it = runDetails_.begin(); it != runDetails_.end();) {
        if (!parts.contains(it.key())) {
            if (it.value() != detail_) removeDetail(it.value());
            it = runDetails_.erase(it);
        } else ++it;
    }
    // Keep the first existing detail alive. Remaining members are allocated
    // only when the user opens this group, and retain identity on later fields.
    runDetails_.insert(values.first().partId, detail_);
    populateRunDetails();
    updateGeometry();
    return true;
}

void RemoteIMToolCardWidget::populateRunDetails(bool materialize) {
    for (const auto& value : run_) {
        auto* detail = runDetails_.value(value.partId);
        if (!detail && (isExpanded() || materialize)) {
            detail = new AgentToolDetailRow(this);
            configureDetail(detail);
            addDetail(detail);
            runDetails_.insert(value.partId, detail);
        }
        if (detail) applyDetail(detail, value);
    }
}

void RemoteIMToolCardWidget::setExpanded(bool expanded) {
    AgentToolGroupWidget::setExpanded(expanded);
    if (studioFileCard(card_)) {
        setSizePolicy(QSizePolicy::Expanding, expanded ? QSizePolicy::Maximum : QSizePolicy::Fixed);
        if (expanded && !fileBody_) refreshFile();
        return;
    }
    // Disclosure intent, not ancestor visibility, controls field allocation.
    // Preserve accurate geometry for an expanded retained page before showing it.
    if (!run_.isEmpty()) populateRunDetails(expanded);
    else applyDetail(detail_, presentation_);
}

void RemoteIMToolCardWidget::setPreparedCard(std::shared_ptr<const RemoteIMToolCardPresentation> prepared) {
    if (captured_ && (prepared_ == prepared || (prepared && prepared_ && studioFileCard(card_)
        && prepared->card == card_ && prepared->note == prepared_->note))) return;
    captured_ = true;
    for (auto* detail : runDetails_) if (detail != detail_) removeDetail(detail);
    runDetails_.clear();
    run_.clear();
    prepared_ = std::move(prepared);
    card_ = prepared_ ? prepared_->card : QJsonObject{};
    if (studioFileCard(card_)) return refreshFile();
    refreshDetails();
}

namespace {
// Paint the four action shapes rather than depending on a platform emoji font.
// The button still exposes the original localized action to assistive technology.
class StudioFileIcon final : public QWidget {
public:
    StudioFileIcon(QWidget* parent, QString action) : QWidget(parent), action_(action) {
        const auto side = UiZoom::s(action.isEmpty() ? 19 : 22);
        setFixedSize(side,side);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
private:
    QString action_;
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(width()/22.,height()/22.);
        const bool dark = palette().color(QPalette::Base).lightness() < 128;
        const bool add = action_=="add", del = action_=="delete", rename = action_=="rename";
        QColor ink = action_.isEmpty() ? (dark ? "#c0cade" : "#53627a") :
            add ? (dark ? "#73de9c" : "#12803e") : del ? (dark ? "#ff9397" : "#bd252c") :
            rename ? (dark ? "#c3a5ff" : "#7846c7") : (dark ? "#84bcff" : "#106dcc");
        if (!action_.isEmpty()) {
            auto tint = ink;
            tint.setAlpha(dark ? 45 : 26);
            p.setPen(Qt::NoPen);
            p.setBrush(tint);
            p.drawRoundedRect(QRectF(0,0,22,22),5,5);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(ink,action_.isEmpty() ? 1.5 : 1.9,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        QPainterPath g;
        if (action_.isEmpty()) {
            g.moveTo(4,2); g.lineTo(13,2); g.lineTo(18,7); g.lineTo(18,20); g.lineTo(4,20); g.closeSubpath();
            g.moveTo(13,2); g.lineTo(13,7); g.lineTo(18,7);
            g.moveTo(9,11); g.lineTo(7,13); g.lineTo(9,15);
            g.moveTo(13,11); g.lineTo(15,13); g.lineTo(13,15);
        } else if (action_=="update") {
            g.moveTo(5,17); g.lineTo(6,13); g.lineTo(14,5); g.quadTo(15,4,16,5);
            g.lineTo(17,6); g.quadTo(18,7,17,8); g.lineTo(9,16); g.closeSubpath();
            g.moveTo(12,7); g.lineTo(15,10);
        } else {
            g.moveTo(5.5,11); g.lineTo(16.5,11);
            if (add) { g.moveTo(11,5.5); g.lineTo(11,16.5); }
            if (rename) { g.moveTo(12,6.5); g.lineTo(16.5,11); g.lineTo(12,15.5); }
        }
        p.drawPath(g);
    }
};

// A long name gives up space to the action and counts without moving the
// arrow outside the row. The complete path remains in the tooltip and body.
class StudioFileName final : public QLabel {
public:
    StudioFileName(const QString& name, QWidget* p) : QLabel(name,p) {}
    QSize minimumSizeHint() const override { return {0,sizeHint().height()}; }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setPen(palette().color(QPalette::WindowText));
        p.drawText(rect(),Qt::AlignVCenter|Qt::AlignLeft,
                   fontMetrics().elidedText(text(),Qt::ElideMiddle,width()));
    }
};
}

// Reuse the disclosure button as one full-width hit target. Child labels
// are plain text and transparent to the mouse, including the count badges.
void RemoteIMToolCardWidget::refreshFile() {
    detail_->hide();
    const auto item=card_.value("item").toObject();
    const auto file=item.value("file").toObject();
    const auto path=file.value("path").toString(), action=file.value("action").toString();
    const bool ok=studioFileCompleted(card_);
    auto* button=disclosureButton();
    if (!button->property("publishedFile").toBool()) {
        button->setProperty("publishedFile",true);
        if (!isExpanded()) setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        layout()->setAlignment(button,Qt::Alignment{});
        button->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        const bool dark = palette().color(QPalette::Base).lightness() < 128;
        const QString ink = dark ? "#e1e6f0" : "#233047";
        const QString muted = dark ? "#b8c4da" : "#526179";
        // One outside frame encloses both the disclosure and its snapshot.
        layout()->setSpacing(0);
        detail_->parentWidget()->layout()->setContentsMargins(0,0,0,0);
        UiZoom::setStyle(this,QStringLiteral(
            "QFrame#remoteIMToolCard{border:1px solid %1;border-radius:10px;background:%2;}")
            .arg(dark?"#414b5f":"#d2dcea",dark?"#232a38":"#f3f7fc"));
        UiZoom::setStyle(button,QStringLiteral(
            "QPushButton{background:transparent;border:1px solid transparent;border-radius:9px;padding:0;min-height:40px;}"
            "QPushButton:hover{background:%1;} QPushButton:focus{border-color:#b3c9e7;}")
            .arg(dark?"#303a4e":"#e9f1fb"));
        button->setFixedHeight(qMax(UiZoom::s(42),UiZoom::textPixels(UiZoom::TextRole::Detail)+16));
        auto* row=static_cast<QHBoxLayout*>(button->layout());
        row->setContentsMargins(UiZoom::s(12),0,UiZoom::s(4),0);
        row->setSpacing(UiZoom::s(8));
        row->insertWidget(0,new StudioFileIcon(button,{}));
        int index=1;
        const auto label=[&](QString value,const QString& color=QString(),bool flexible=false) {
            QLabel* part=flexible ? new StudioFileName(value,button) : new QLabel(button);
            part->setTextFormat(Qt::PlainText);
            part->setAttribute(Qt::WA_TransparentForMouseEvents);
            part->setText(value);
            UiZoom::setStyle(part, QStringLiteral("color:%1;background:transparent;border:0;font-size:%2;")
                .arg(color.isEmpty() ? (flexible ? ink : muted) : color, flexible ? "@detail" : "@metadata"));
            if (flexible) {
                auto font = part->font();
                font.setWeight(QFont::DemiBold);
                part->setFont(font);
                part->setObjectName("studioFileName");
                part->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Preferred);
            }
            row->insertWidget(index++,part);
        };
        const auto name=path.section('/',-1);
        label(name,{},true);

        const auto type=!ok ? agentToolStateText(prepared_->state) :
            action=="add" ? tr("新增") : action=="delete" ? tr("已删除") :
            action=="rename" ? tr("重命名") : tr("修改");
        if (ok) {
            auto* badge = new StudioFileIcon(button,action);
            badge->setObjectName("studioFileAction");
            badge->setAccessibleName(type);
            row->insertWidget(index++,badge);
        } else label(type);
        QString description = name+" "+type;
        if (ok && action=="update") {
            label("+"+QString::number(file["additions"].toInteger()),dark?"#60d88a":"#147437");
            label("−"+QString::number(file["deletions"].toInteger()),dark?"#ff8d91":"#bd252c");
            description += QString(" +%1 −%2").arg(file["additions"].toInteger()).arg(file["deletions"].toInteger());
        }
        button->setAccessibleName(description);
        setTitle({});
        refreshSummary();
    }
    if (fileBody_) { removeDetail(fileBody_); fileBody_=nullptr; }
    if (!isExpanded()) return;
    fileBody_=new QWidget(this);
    auto* column=new QVBoxLayout(fileBody_);
    const bool dark = palette().color(QPalette::Base).lightness() < 128;
    column->setContentsMargins(0,0,0,UiZoom::s(5));
    column->setSpacing(0);
    column->setAlignment(Qt::AlignTop);
    fileBody_->setObjectName("studioFileBody");
    fileBody_->setAttribute(Qt::WA_StyledBackground);
    UiZoom::setStyle(fileBody_, QStringLiteral(
        "#studioFileBody{background:%1;border-bottom-left-radius:9px;border-bottom-right-radius:9px;}")
        .arg(dark?"#191e29":"#ffffff"));
    const auto note=[&](const QString& text) {
        auto* line=new QLabel(fileBody_);
        line->setTextFormat(Qt::PlainText);
        line->setWordWrap(true);
        line->setText(text);
        line->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Maximum);
        line->setMinimumWidth(0);
        UiZoom::setStyle(line,QStringLiteral("color:%1;font-size:@metadata;padding:7px 12px;"
            "border:0;border-top:1px solid %2;background:transparent;")
            .arg(dark?"#bbc6dc":"#5b6980",dark?"#414b5f":"#dce3ee"));
        column->addWidget(line);
    };
    const auto old=file.value("oldPath").toString();
    note(old.isEmpty() ? path : old+" → "+path);
    if (ok && item.value("content").isString()) {
        const auto content=item.value("content").toString();
        if (!content.isEmpty()) column->addWidget(EditedFilesView::published(action,content,fileBody_));
        else note(action=="add" || action=="delete" ? tr("空文件") : tr("无正文变更"));
        if (item.value("truncated").toBool()) note(tr("内容已截断"));
    } else if (ok) note(prepared_->note.isEmpty()?tr("详情暂不可用，重新展开可重试"):prepared_->note);
    addDetail(fileBody_);
    updateGeometry();
}

void RemoteIMToolCardWidget::refreshDetails() {
    const RemoteIMToolCardPresentation unavailable;
    const auto& prepared = prepared_ ? *prepared_ : unavailable;
    const QJsonObject identity{{QStringLiteral("id"), id()},
        {QStringLiteral("tool"), prepared.toolName}, {QStringLiteral("state"), prepared.state},
        {QStringLiteral("detailSummary"), prepared.detailSummary}};
    QJsonObject presentation{{QStringLiteral("expanded"), true}, {QStringLiteral("state"), prepared.state},
        {QStringLiteral("note"), prepared.note}};
    for (const QString& field : AgentToolDetailRow::displayFields()) {
        const QString text = prepared.fields.value(field);
        int limit = qMin(fieldLimits_.value(field), static_cast<int>(text.size()));
        // QString counts UTF-16 units; do not split an emoji between two pages.
        if (limit > 0 && limit < text.size() && text.at(limit - 1).isHighSurrogate() && text.at(limit).isLowSurrogate()) --limit;
        presentation.insert(field, QJsonObject{{QStringLiteral("text"), text.left(limit)},
            {QStringLiteral("visible"), field != QStringLiteral("error") || !text.isEmpty()},
            {QStringLiteral("canLoad"), limit < text.size()}, {QStringLiteral("enabled"), true},
            {QStringLiteral("button"), QStringLiteral("显示更多")}});
    }
    auto value = AgentToolDetailRow::project(identity, presentation);
    if (card_["toolType"] == "commandExecution") {
        value.toolName = "commandExecution";
        value.displayName = prepared.fields.value("input").left(180).simplified();
        // Optional presentation flags must not insert nulls in the original card.
        if (card_.value("truncated").toBool() || card_.value("incomplete").toBool()) value.shellCommandLength = 0;
    }
    applyPresentation(value);
    updateGeometry();
}

void RemoteIMToolCardWidget::refreshSummary() {
    if (studioFileCard(card_)) {
        const auto path = card_.value("item").toObject().value("file").toObject().value("path").toString();
        disclosureButton()->setToolTip("<qt>" + disclosureButton()->accessibleName().toHtmlEscaped() + "<br>" + path.toHtmlEscaped() + "</qt>");
        return;
    }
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
    for (auto* detail : runDetails_) if (detail != detail_) removeDetail(detail);
    runDetails_.clear();
    run_.clear();
    prepared_.reset();
    card_ = {};
    applyPresentation(presentation);
}
void RemoteIMToolCardWidget::applyPresentation(const ConversationToolPresentation& value) {
    presentation_ = value;
    const QString name = value.displayName.isEmpty() ? agentToolDisplayName(value.toolName) : value.displayName;
    fullTitle_ =
        (name.isEmpty() ? QStringLiteral("工具调用") : name) + QStringLiteral(" · ") + agentToolStateText(value.state);
    if (EditedFilesView::supports(value.toolName)) fullTitle_ = tr("已编辑的文件");
    if (AgentToolDetailRow::commandTool(value.toolName))
        fullTitle_ = AgentToolDetailRow::commandTitle(value);
    refreshSummary();
    applyDetail(detail_, value);
    updateGeometry();
}
bool RemoteIMToolCardWidget::containsTool(const QString& name) const {
    if (run_.isEmpty()) return presentation_.toolName == name;
    return std::any_of(run_.cbegin(), run_.cend(), [&](const auto& item) { return item.toolName == name; });
}
void RemoteIMToolCardWidget::setInteractionGuard(std::function<bool()> current) {
    isCurrent_ = std::move(current);
    detail_->setInteractionGuard(isCurrent_);
    for (auto* detail : runDetails_) if (detail != detail_) detail->setInteractionGuard(isCurrent_);
}
void RemoteIMToolCardWidget::setMessageActions(const ConversationMessageActions::Callbacks& actions) {
    messageActions_ = actions;
    detail_->setMessageActions(actions);
    for (auto* detail : runDetails_) if (detail != detail_) detail->setMessageActions(actions);
}
