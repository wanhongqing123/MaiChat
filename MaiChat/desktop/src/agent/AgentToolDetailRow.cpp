// 共用工具详情的选择、折叠、字段分页行为；元数据与工具输出始终按PlainText显示。
#include "agent/AgentToolDetailRow.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QPushButton>
#include <QVBoxLayout>

#include "agent/AgentToolGroupWidget.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"

const QStringList& AgentToolDetailRow::fields() {
    static const QStringList fields{QStringLiteral("input"), QStringLiteral("output"), QStringLiteral("error")};
    return fields;
}

namespace {
const QStringList& displayFields() {
    static const QStringList fields{QStringLiteral("input"), QStringLiteral("cwd"),
        QStringLiteral("output"), QStringLiteral("error")};
    return fields;
}
bool commandTool(const QString& tool) {
    return tool == QStringLiteral("shell") || tool == QStringLiteral("exec_command");
}
QJsonObject completeObject(const QString& text) {
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(text.toUtf8(), &error);
    return error.error == QJsonParseError::NoError && document.isObject() ? document.object() : QJsonObject{};
}
}  // namespace

QString AgentToolDetailRow::parametersText(const QString& tool, const QString& input) {
    auto object = completeObject(input);
    if (!commandTool(tool) || !object.value(QStringLiteral("cmd")).isString()) return input;
    const QString command = object.take(QStringLiteral("cmd")).toString();
    object.remove(QStringLiteral("workdir"));
    return command + (object.isEmpty() ? QString{} : QStringLiteral("\n\n") +
        QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Indented)).trimmed());
}

QString AgentToolDetailRow::workingDirectoryText(const QString& tool, const QString& input, const QString& output) {
    if (!commandTool(tool)) return QStringLiteral("未提供");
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
    auto* head = new QHBoxLayout;
    metadata_ = new QLabel(this);
    metadata_->setObjectName(QStringLiteral("remoteAgentToolDetail"));
    metadata_->setTextFormat(Qt::PlainText);
    metadata_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    metadata_->setWordWrap(true);
    UiZoom::setFont(metadata_, UiZoom::TextRole::Detail, metadata_->font());
    UiZoom::setStyle(metadata_, QStringLiteral("QLabel{background:transparent;color:#737373;font-size:@detail;}"));
    head->addWidget(metadata_, 1);
    disclosure_ = new QPushButton(QStringLiteral("›"), this);
    disclosure_->setObjectName(QStringLiteral("remoteAgentToolDisclosure"));
    disclosure_->setAccessibleName(QStringLiteral("展开工具参数、输出与错误"));
    disclosure_->setCursor(Qt::PointingHandCursor);
    disclosure_->setFixedSize(UiZoom::s(22), UiZoom::s(22));
    UiPalette::setStyleSheet(disclosure_, QStringLiteral("QPushButton{background:transparent;border:none;color:#a3a3a3;padding:0;}"));
    head->addWidget(disclosure_);
    column->addLayout(head);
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
        auto* text = new QLabel(section);
        text->setObjectName(QStringLiteral("remoteAgentToolFieldText"));
        text->setProperty("detailField", field);
        text->setTextFormat(Qt::PlainText);
        text->setWordWrap(true);
        text->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        UiZoom::setFont(text, UiZoom::TextRole::Detail, text->font());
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
    body_->hide();
    column->addWidget(body_);
    QObject::connect(disclosure_, &QPushButton::clicked, this, [this] {
        if (activated) activated(tool_, {});
    });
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

void AgentToolDetailRow::refresh(const QJsonObject& presentation) {
    auto metadata = tool_;
    if (presentation.contains(QStringLiteral("state")))
        metadata.insert(QStringLiteral("state"), presentation.value(QStringLiteral("state")));
    if (presentation.contains(QStringLiteral("detailSummary")))
        metadata.insert(QStringLiteral("detailSummary"), presentation.value(QStringLiteral("detailSummary")));
    refreshMetadata(metadata);
    const bool expanded = presentation.value(QStringLiteral("expanded")).toBool();
    body_->setVisible(expanded);
    disclosure_->setText(expanded ? QStringLiteral("⌄") : QStringLiteral("›"));
    const QString note = presentation.value(QStringLiteral("note")).toString();
    note_->setText(note);
    note_->setVisible(!note.isEmpty());
    QJsonObject projected = presentation;
    if (!projected.contains(QStringLiteral("cwd"))) {
        auto input = projected.value(QStringLiteral("input")).toObject();
        const auto output = projected.value(QStringLiteral("output")).toObject();
        const bool completeInput = !input.value(QStringLiteral("canLoad")).toBool() &&
                                   !input.value(QStringLiteral("invalidUtf8")).toBool();
        QString cwd = QStringLiteral("尚未读取完整参数");
        if (completeInput) {
            const QString original = input.value(QStringLiteral("text")).toString();
            cwd = workingDirectoryText(tool_.value(QStringLiteral("tool")).toString(), original,
                output.value(QStringLiteral("canLoad")).toBool() ? QString{} : output.value(QStringLiteral("text")).toString());
            input.insert(QStringLiteral("text"), parametersText(tool_.value(QStringLiteral("tool")).toString(), original));
            projected.insert(QStringLiteral("input"), input);
        }
        projected.insert(QStringLiteral("cwd"), QJsonObject{{QStringLiteral("text"), cwd}, {QStringLiteral("visible"), true}});
    }
    for (const QString& field : displayFields()) {
        const auto value = projected.value(field).toObject();
        QLabel* text = texts_.value(field);
        // 普通IM可以省略没有内容的区段；远端Session未指定时保留既有分页占位。
        text->parentWidget()->setVisible(value.value(QStringLiteral("visible")).toBool(true));
        const QString content = value.value(QStringLiteral("text")).toString();
        if (text->text() != content) {
            // 增量追加不应打断用户正在复制的既有片段；终态真正改写该片段时才清除选择。
            const int selection = text->selectionStart();
            const QString selected = text->selectedText();
            text->setText(content);
            if (selection >= 0 && !selected.isEmpty() && content.mid(selection, selected.size()) == selected)
                text->setSelection(selection, selected.size());
        }
        text->setToolTip(value.value(QStringLiteral("invalidUtf8")).toBool()
                             ? QStringLiteral("原文包含无效 UTF-8；显示替换字符，源字节按原样分页保留") : QString());
        QPushButton* more = more_.value(field);
        more->setText(value.value(QStringLiteral("button")).toString());
        more->setVisible(value.value(QStringLiteral("canLoad")).toBool());
        more->setEnabled(value.value(QStringLiteral("enabled")).toBool());
    }
    updateGeometry();
}

void AgentToolDetailRow::refreshMetadata(const QJsonObject& tool) {
    QString name = tool.value(QStringLiteral("tool")).toString().trimmed();
    if (name.isEmpty()) name = QStringLiteral("工具");
    QString detail = metadataShowsIdentity_ ? name + QStringLiteral(" · ") +
        agentToolStateText(tool.value(QStringLiteral("state")).toString()) : QString{};
    const QString detailSummary = tool.value(QStringLiteral("detailSummary")).toString().trimmed();
    if (!detailSummary.isEmpty()) detail += (detail.isEmpty() ? QString{} : QStringLiteral(" · ")) + detailSummary;
    if (name == QStringLiteral("curl") && tool.value(QStringLiteral("state")) == QStringLiteral("error")) {
        const QString summary = tool.value(QStringLiteral("error")).toString();
        if (!summary.isEmpty()) detail += QLatin1Char('\n') + summary;
    }
    if (metadata_->text() != detail) metadata_->setText(detail);
    metadata_->setVisible(!detail.isEmpty());
}
