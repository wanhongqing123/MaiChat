// 共用工具详情的选择、折叠、字段分页行为；元数据与工具输出始终按PlainText显示。
#include "agent/AgentToolDetailRow.h"
#include "agent/EditedFilesView.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QAbstractTextDocumentLayout>
#include <QMouseEvent>
#include <QTextDocument>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QPushButton>
#include <QVBoxLayout>
#include <QClipboard>
#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QFontDatabase>
#include "widgets/ActionPopup.h"

#include "agent/AgentToolGroupWidget.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"

namespace {
class SourceToolLabel final : public QLabel {
public:
    explicit SourceToolLabel(QWidget* parent) : QLabel(parent) { setMouseTracking(true); }
    std::function<bool()> current;
    ConversationMessageActions::Callbacks messageActions;

    QSize minimumSizeHint() const override {
        // The longest unbroken token must not become the layout's minimum
        // width; QBoxLayout otherwise measures against an invisible width.
        return {0, QLabel::minimumSizeHint().height()};
    }

    int heightForWidth(int width) const override {
        // The selectable QLabel rebuilds its document with WordWrap on
        // text/width changes. Prefer word boundaries, but let long tokens
        // wrap without inserting extra characters into selections or copies.
        const int height = QLabel::heightForWidth(width);
        auto* document = findChild<QTextDocument*>();
        if (!document || !wordWrap()) return height;
        auto option = document->defaultTextOption();
        if (option.wrapMode() == QTextOption::WrapAtWordBoundaryOrAnywhere) return height;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        document->setDefaultTextOption(option);
        return QLabel::heightForWidth(width);
    }

protected:
    void mouseMoveEvent(QMouseEvent* event) override {
        QLabel::mouseMoveEvent(event);
        if (event->buttons() != Qt::NoButton) return;
        // Reuse the same wrapped document as selection. A field spans the
        // whole card, even if its last line contains just a few characters.
        auto* document = findChild<QTextDocument*>();
        auto point = event->position() - contentsRect().topLeft();
        if (document && alignment().testFlag(Qt::AlignVCenter))
            point.ry() -= (contentsRect().height() - document->size().height()) / 2;
        const bool onText = document && (!current || current()) &&
            document->documentLayout()->hitTest(point, Qt::ExactHit) >= 0;
        const auto shape = onText ? Qt::IBeamCursor : Qt::ArrowCursor;
        if (cursor().shape() != shape) setCursor(shape);
    }

    void leaveEvent(QEvent* event) override {
        unsetCursor();
        QLabel::leaveEvent(event);
    }

    void resizeEvent(QResizeEvent* event) override {
        QLabel::resizeEvent(event);
        // Resize invalidates QLabel's wrap mode after the parent measured it.
        heightForWidth(width());
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (current && !current()) {
            event->ignore();
            return;
        }
        QLabel::keyPressEvent(event);
    }
    void contextMenuEvent(QContextMenuEvent* event) override {
        const auto valid = current ? current : std::function<bool()>([] { return true; });
        if (!valid()) {
            event->ignore();
            return;
        }
        ActionPopup popup(this);
        auto callbacks = messageActions;
        callbacks.isCurrent = valid;
        callbacks.copy = [this] { QApplication::clipboard()->setText(hasSelectedText() ? selectedText() : text()); };
        // This is a prepared field slice, potentially normalized or decoded
        // from invalid UTF-8. Do not mislabel it as original backend bytes.
        callbacks.copySource = {};
        callbacks.selectAll = [this] { setSelection(0, text().size()); };
        ConversationMessageActions::populate(popup, this, callbacks);
        popup.exec(event->globalPos());
    }
};
}  // namespace

const QStringList& AgentToolDetailRow::fields() {
    static const QStringList fields{QStringLiteral("input"), QStringLiteral("output"), QStringLiteral("error")};
    return fields;
}

const QStringList& AgentToolDetailRow::displayFields() {
    static const QStringList fields{QStringLiteral("input"), QStringLiteral("cwd"),
        QStringLiteral("output"), QStringLiteral("error")};
    return fields;
}
bool AgentToolDetailRow::commandTool(const QString& tool) {
    return tool == QStringLiteral("shell") || tool == QStringLiteral("exec_command") || tool == "commandExecution";
}
QString AgentToolDetailRow::commandArgument(const QString& tool, const QJsonObject& arguments) {
    const auto cmd = arguments.value(QStringLiteral("cmd"));
    return tool == "shell" && !cmd.isString() ? arguments.value("command").toString() : cmd.toString();
}
namespace {
// A partial page or loading/error placeholder is never a copyable command.
QString loadedCommand(const ConversationToolPresentation& value) {
    const auto input = value.fields.value(ConversationToolField::Input);
    if (!input.visible || !input.enabled || input.canLoad || input.invalidUtf8 || input.text.isEmpty()) return {};
    return input.text.left(value.shellCommandLength.value_or(input.text.size()));
}

QJsonObject completeObject(const QString& text) {
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(text.toUtf8(), &error);
    return error.error == QJsonParseError::NoError && document.isObject() ? document.object() : QJsonObject{};
}
}  // namespace

QString AgentToolDetailRow::commandTitle(const ConversationToolPresentation& value) {
    // Use the connector's bounded preview when present. Creator keeps fields
    // lazy, so a disclosure without a preview uses its state until first read.
    auto preview = value.displayName;
    if (preview.isEmpty() || preview == "Shell" || preview == value.toolName)
        preview = loadedCommand(value);
    preview = preview.left(180).simplified();
    const auto status = agentToolStateText(value.state);
    if (preview.isEmpty()) return tr("Shell · %1").arg(status);
    if (value.state == "running") return tr("正在运行 %1").arg(preview);
    if (value.state == "completed") return tr("已运行 %1").arg(preview);
    return status + " · " + preview;
}

QString AgentToolDetailRow::parametersText(const QString& tool, const QString& input,
                                           std::optional<qsizetype>* commandLength) {
    if (!commandTool(tool)) return input;
    auto object = completeObject(input);
    if (object.isEmpty()) return input;
    const QString command = commandArgument(tool, object);
    if (commandLength) *commandLength = command.size();
    if (command.isNull()) return input;
    object.remove(object.value("cmd").isString() ? "cmd" : "command");
    object.remove(QStringLiteral("workdir"));
    return command + (object.isEmpty() ? QString{} : QStringLiteral("\n\n") +
        QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Indented)).trimmed());
}

QString AgentToolDetailRow::workingDirectoryText(const QString& tool, const QString& input, const QString& output) {
    if (!commandTool(tool)) return QStringLiteral("未提供");
    // The connector supplies the command's actual cwd; the command's stdout
    // is arbitrary text and cannot override it with a JSON-looking line.
    if (tool == "commandExecution") return completeObject(input)["workdir"].toString();
    const QString observed = completeObject(output).value(QStringLiteral("initial_working_directory")).toString();
    if (!observed.isEmpty()) return observed;
    const QString requested = completeObject(input).value(QStringLiteral("workdir")).toString();
    return requested.isEmpty() ? QStringLiteral("未提供")
        : requested + QStringLiteral("\n（参数指定的目录，实际执行目录未回传）");
}

QString AgentToolDetailRow::detailKey(const QJsonObject& tool) {
    return tool.value(QStringLiteral("messageId")).toString() + QChar(0x1f) +
           tool.value(QStringLiteral("id")).toString();
}

AgentToolDetailRow::AgentToolDetailRow(QWidget* parent) : QWidget(parent) {
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, UiZoom::s(2), 0, UiZoom::s(2));
    column->setSpacing(UiZoom::s(5));
    disclosure_ = new AgentToolDisclosure(this);
    disclosure_->setObjectName(QStringLiteral("remoteAgentToolDisclosure"));
    column->addWidget(disclosure_, 0, Qt::AlignLeft);
    metadata_ = new SourceToolLabel(this);
    metadata_->setObjectName(QStringLiteral("remoteAgentToolDetail"));
    metadata_->setTextFormat(Qt::PlainText);
    metadata_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    metadata_->setWordWrap(true);
    UiZoom::setFont(metadata_, UiZoom::TextRole::Detail, metadata_->font());
    UiZoom::setStyle(metadata_, QStringLiteral("QLabel{background:transparent;color:#737373;font-size:@detail;}"));
    // Duration/exit code remains selectable below the title, as in IM.
    column->addWidget(metadata_);
    QObject::connect(disclosure_, &QPushButton::clicked, this, [this] {
        if (activated) activated(tool_, {});
    });
}

void AgentToolDetailRow::ensureFields(bool shell) {
    if (body_) return;
    shellLayout_ = shell;
    body_ = new QWidget(this);
    auto* fieldsLayout = new QVBoxLayout(body_);
    fieldsLayout->setContentsMargins(UiZoom::s(9), UiZoom::s(7), UiZoom::s(9), UiZoom::s(7));
    fieldsLayout->setSpacing(UiZoom::s(5));
    body_->setObjectName(QStringLiteral("remoteAgentToolFields"));
    UiPalette::setStyleSheet(body_, QStringLiteral("QWidget#remoteAgentToolFields{background:#f5f5f5;border:1px solid #d4d4d4;border-radius:7px;}"));
    note_ = new QLabel(body_);
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    UiZoom::setFont(note_, UiZoom::TextRole::Detail, note_->font());
    if (shell) {
        auto* header = new QHBoxLayout;
        auto* name = new QLabel(QStringLiteral("Shell"),body_);
        UiZoom::setStyle(name,QStringLiteral("color:#606368;font-size:@detail;"));
        header->addWidget(name);
        header->addStretch();
        auto* copy = new QPushButton(tr("复制命令"),body_);
        copy->setObjectName("hostShellCopy");
        copy->setCursor(Qt::PointingHandCursor);
        UiZoom::setStyle(copy,QStringLiteral("QPushButton{border:none;background:transparent;color:#666;font-size:@metadata;} QPushButton:hover{color:#1677df;}"));
        connect(copy,&QPushButton::clicked,this,[this] {
            if (current_ && !current_()) return;
            if (!copyCommand_.isEmpty()) QApplication::clipboard()->setText(copyCommand_);
        });
        header->addWidget(copy);
        fieldsLayout->addLayout(header);
    }
    fieldsLayout->addWidget(note_);
    for (const QString& field : displayFields()) {
        auto* section = new QWidget(body_);
        auto* layout = new QVBoxLayout(section);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(UiZoom::s(3));
        const QString title = field == QStringLiteral("input") ? QStringLiteral("参数")
                              : field == QStringLiteral("cwd") ? QStringLiteral("工作目录")
                              : field == QStringLiteral("output") ? QStringLiteral("输出") : QStringLiteral("错误");
        auto* label = new QLabel(title, section);
        UiZoom::setFont(label, UiZoom::TextRole::Detail, label->font());
        UiPalette::setStyleSheet(label, QStringLiteral("color:#737373;background:transparent;"));
        layout->addWidget(label);
        if (shell) label->hide();
        auto* text = new SourceToolLabel(section);
        // A source may have been rebound while collapsed. New fields use the
        // current owner guard/actions, just like already-materialized fields.
        text->current = current_;
        text->messageActions = messageActions_;
        text->setObjectName(QStringLiteral("remoteAgentToolFieldText"));
        text->setProperty("detailField", field);
        text->setTextFormat(Qt::PlainText);
        text->setWordWrap(true);
        text->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        UiZoom::setFont(text, UiZoom::TextRole::Detail, text->font());
        if (shell) {
            auto fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            fixed.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Detail));
            text->setFont(fixed);
        }
        UiPalette::setStyleSheet(text, QStringLiteral("color:#525252;background:transparent;"));
        layout->addWidget(text);
        auto* more = new QPushButton(section);
        more->setObjectName(QStringLiteral("remoteAgentToolFieldMore"));
        more->setProperty("detailField", field);
        more->setCursor(Qt::PointingHandCursor);
        UiPalette::setStyleSheet(more, QStringLiteral("QPushButton{background:transparent;border:none;color:#171717;text-align:left;padding:2px 0;}"));
        layout->addWidget(more, 0, Qt::AlignLeft);
        texts_.insert(field, text);
        more_.insert(field, more);
        fieldsLayout->addWidget(section);
        QObject::connect(more, &QPushButton::clicked, this, [this, field] {
            if (activated) activated(tool_, field);
        });
    }
    if (shell) {
        auto* footer = new QLabel(body_);
        footer->setObjectName("hostShellStatus");
        footer->setAlignment(Qt::AlignRight);
        footer->setTextFormat(Qt::PlainText);
        UiZoom::setStyle(footer,QStringLiteral("color:#72767c;font-size:@metadata;"));
        fieldsLayout->addWidget(footer);
    }
    body_->hide();
    static_cast<QVBoxLayout*>(layout())->addWidget(body_);
}

void AgentToolDetailRow::setDisclosureVisible(bool visible) {
    disclosure_->setVisible(visible);
}

void AgentToolDetailRow::setMetadataShowsIdentity(bool showsIdentity) {
    metadataShowsIdentity_ = showsIdentity;
    refreshMetadata(tool_);
}

void AgentToolDetailRow::setTool(const QJsonObject& tool) {
    tool_ = tool;
    refreshMetadata(tool);
    setProperty("detailKey", detailKey(tool));
}

ConversationToolPresentation AgentToolDetailRow::project(const QJsonObject& tool, const QJsonObject& presentation) {
    ConversationToolPresentation result;
    result.messageId = tool.value(QStringLiteral("messageId")).toString();
    result.partId = tool.value(QStringLiteral("id")).toString();
    result.toolName = tool.value(QStringLiteral("tool")).toString();
    result.displayName = agentToolDisplayName(result.toolName);
    if (result.toolName == "commandExecution" && !tool["commandPreview"].toString().isEmpty())
        result.displayName = tool["commandPreview"].toString();
    result.state = presentation.contains(QStringLiteral("state"))
                       ? presentation.value(QStringLiteral("state")).toString()
                       : tool.value(QStringLiteral("state")).toString();
    result.detailSummary = presentation.contains(QStringLiteral("detailSummary"))
                               ? presentation.value(QStringLiteral("detailSummary")).toString()
                               : tool.value(QStringLiteral("detailSummary")).toString();
    result.note = presentation.value(QStringLiteral("note")).toString();
    QJsonObject projected = presentation;
    if (!projected.contains(QStringLiteral("cwd"))) {
        auto input = projected.value(QStringLiteral("input")).toObject();
        const auto output = projected.value(QStringLiteral("output")).toObject();
        const bool completeInput = !input.value(QStringLiteral("canLoad")).toBool() &&
                                   !input.value(QStringLiteral("invalidUtf8")).toBool();
        QString cwd = QStringLiteral("尚未读取完整参数");
        if (completeInput) {
            const QString original = input.value(QStringLiteral("text")).toString();
            cwd = workingDirectoryText(tool.value(QStringLiteral("tool")).toString(), original,
                                       output.value(QStringLiteral("canLoad")).toBool()
                                           ? QString{}
                                           : output.value(QStringLiteral("text")).toString());
            input.insert(QStringLiteral("text"),
                         parametersText(tool.value(QStringLiteral("tool")).toString(), original));
            projected.insert(QStringLiteral("input"), input);
        }
        projected.insert(QStringLiteral("cwd"), QJsonObject{{QStringLiteral("text"), cwd}, {QStringLiteral("visible"), true}});
    }
    for (const QString& name : displayFields()) {
        const auto value = projected.value(name).toObject();
        ConversationToolFieldPresentation field;
        field.text = value.value(QStringLiteral("text")).toString();
        field.button = value.value(QStringLiteral("button")).toString();
        field.visible = value.value(QStringLiteral("visible")).toBool(true);
        field.canLoad = value.value(QStringLiteral("canLoad")).toBool();
        field.enabled = value.value(QStringLiteral("enabled")).toBool();
        field.invalidUtf8 = value.value(QStringLiteral("invalidUtf8")).toBool();
        result.fields.insert(*conversationToolField(name), field);
    }
    return result;
}

void AgentToolDetailRow::refresh(const QJsonObject& presentation) {
    refresh(project(tool_, presentation), presentation.value(QStringLiteral("expanded")).toBool());
}

void AgentToolDetailRow::refresh(const ConversationToolPresentation& presentation, bool expanded, bool /*captured*/) {
    // Keep tool_ intact for legacy source callbacks. Only its display metadata is
    // projected here; backend revision/availability identities are not discarded.
    auto metadata = tool_;
    metadata.insert(QStringLiteral("tool"), presentation.toolName);
    metadata.insert(QStringLiteral("state"), presentation.state);
    metadata.insert(QStringLiteral("detailSummary"), presentation.detailSummary);
    const bool shell = commandTool(presentation.toolName);
    const bool files = EditedFilesView::supports(presentation.toolName);
    if (files) metadata.insert("commandTitle",tr("已编辑的文件"));
    if (shell) metadata.insert("commandTitle", commandTitle(presentation));
    // A retained row can be rebound to a different tool. Do not carry over
    // the previous layout, command or copy action into the new invocation.
    if (body_ && shellLayout_ != shell) {
        delete body_;
        body_ = nullptr;
        texts_.clear();
        more_.clear();
    }
    copyCommand_ = shell && expanded ? loadedCommand(presentation) : QString{};
    expanded_ = expanded;
    refreshMetadata(metadata);
    if (expanded) ensureFields(shell);
    if (!body_) {
        updateGeometry();
        return;
    }
    body_->setVisible(expanded);
    // Preserve disclosure and scroll position when unrelated output updates.
    auto* edits = body_->findChild<QWidget*>("editedFiles",Qt::FindDirectChildrenOnly);
    const auto source = presentation.fields.value(ConversationToolField::Input);
    const auto patch = files && !source.canLoad && !source.invalidUtf8 ? source.text : QString{};
    if (edits && edits->property("source").toString() != patch) {
        delete edits;
        edits = nullptr;
    }
    if (!edits && expanded && !patch.isEmpty()) {
        edits = EditedFilesView::create(patch,body_);
        if (edits) {
            edits->setProperty("source",patch);
            static_cast<QVBoxLayout*>(body_->layout())->insertWidget(0,edits);
        }
    }
    if (auto* footer = body_->findChild<QLabel*>("hostShellStatus")) {
        metadata_->hide();
        body_->setToolTip(presentation.fields.value(ConversationToolField::WorkingDirectory).text.toHtmlEscaped());
        auto* copy = body_->findChild<QPushButton*>("hostShellCopy");
        copy->setEnabled(!copyCommand_.isEmpty());
        const auto status = presentation.state == "completed" ? tr("✓ 成功") : agentToolStateText(presentation.state);
        footer->setText(presentation.detailSummary.isEmpty() ? status : presentation.detailSummary + "    " + status);
    }
    note_->setText(presentation.note);
    note_->setVisible(!presentation.note.isEmpty());
    for (const QString& field : displayFields()) {
        const auto kind = conversationToolField(field);
        const auto value = presentation.fields.value(*kind);
        QLabel* text = texts_.value(field);
        // 普通IM可以省略没有内容的区段；远端Session未指定时保留既有分页占位。
        text->parentWidget()->setVisible(value.visible && (!shell || (presentation.fields.contains(*kind) &&
            (!value.text.isEmpty() || value.canLoad))));
        if (edits && (*kind == ConversationToolField::Input || *kind == ConversationToolField::WorkingDirectory ||
                      (value.text.isEmpty() && !value.canLoad))) text->parentWidget()->hide();
        if (shell && *kind == ConversationToolField::WorkingDirectory)
            text->parentWidget()->setVisible(false);
        // Keep command and output adjacent. Extra execution options are still
        // inspectable on hover, never appended to clipboard text.
        const bool commandInput = shell && *kind == ConversationToolField::Input && !copyCommand_.isEmpty();
        const QString content = commandInput ? copyCommand_ : value.text;
        if (text->text() != content) {
            // 增量追加不应打断用户正在复制的既有片段；终态真正改写该片段时才清除选择。
            const int selection = text->selectionStart();
            const QString selected = text->selectedText();
            text->setText(content);
            if (selection >= 0 && !selected.isEmpty() && content.mid(selection, selected.size()) == selected)
                text->setSelection(selection, selected.size());
        }
        if (value.invalidUtf8)
            text->setToolTip(QStringLiteral("原文包含无效 UTF-8；显示替换字符，源字节按原样分页保留"));
        else if (commandInput && value.text.size() > content.size())
            text->setToolTip(value.text.mid(content.size()).trimmed().toHtmlEscaped());
        else
            text->setToolTip({});
        QPushButton* more = more_.value(field);
        more->setText(value.button);
        more->setVisible(value.canLoad);
        more->setEnabled(value.enabled);
    }
    updateGeometry();
}

void AgentToolDetailRow::refreshMetadata(const QJsonObject& tool) {
    QString name = agentToolDisplayName(tool.value(QStringLiteral("tool")).toString().trimmed());
    if (name.isEmpty()) name = QStringLiteral("工具");
    if (metadataShowsIdentity_) {
        disclosureTitle_ = tool.value("commandTitle").toString();
        if (disclosureTitle_.isEmpty()) {
            const auto title = name + QStringLiteral(" · ") + agentToolStateText(tool.value("state").toString());
            disclosure_->present(QString(title).replace('&', "&&"), expanded_);
            disclosure_->setAccessibleName(title);
            disclosure_->setToolTip({});
        } else {
            refreshDisclosure();
        }
    }
    QString detail;
    const QString detailSummary = tool.value(QStringLiteral("detailSummary")).toString().trimmed();
    if (!detailSummary.isEmpty()) detail += (detail.isEmpty() ? QString{} : QStringLiteral(" · ")) + detailSummary;
    if (name == QStringLiteral("curl") && tool.value(QStringLiteral("state")) == QStringLiteral("error")) {
        const QString summary = tool.value(QStringLiteral("error")).toString();
        if (!summary.isEmpty()) detail += QLatin1Char('\n') + summary;
    }
    if (metadata_->text() != detail) metadata_->setText(detail);
    metadata_->setVisible(!detail.isEmpty() && (!metadataShowsIdentity_ || expanded_));
}

void AgentToolDetailRow::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (metadataShowsIdentity_ && !disclosureTitle_.isEmpty()) refreshDisclosure();
}

void AgentToolDetailRow::refreshDisclosure() {
    auto title = disclosure_->fontMetrics().elidedText(disclosureTitle_, Qt::ElideRight, qMax(120, width() - UiZoom::s(64)));
    disclosure_->present(title.replace('&', "&&"), expanded_);
    disclosure_->setAccessibleName(disclosureTitle_);
    disclosure_->setToolTip(QStringLiteral("<qt>%1</qt>").arg(disclosureTitle_.toHtmlEscaped()));
}

void AgentToolDetailRow::setInteractionGuard(std::function<bool()> current) {
    current_ = std::move(current);
    static_cast<SourceToolLabel*>(metadata_)->current = current_;
    for (auto* label : texts_) static_cast<SourceToolLabel*>(label)->current = current_;
}
void AgentToolDetailRow::setMessageActions(const ConversationMessageActions::Callbacks& actions) {
    messageActions_ = actions;
    static_cast<SourceToolLabel*>(metadata_)->messageActions = messageActions_;
    for (auto* label : texts_) static_cast<SourceToolLabel*>(label)->messageActions = messageActions_;
}
