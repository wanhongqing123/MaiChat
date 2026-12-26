// 同一份工具详情行供远端Session与普通IM卡片复用；仅呈现owned字段，不执行工具。
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <functional>
#include "ui/ConversationToolPresentation.h"
#include "ui/ConversationMessageActions.h"

class QLabel;
class AgentToolDisclosure;
class QPushButton;

class AgentToolDetailRow final : public QWidget {
public:
    explicit AgentToolDetailRow(QWidget* parent = nullptr);
    std::function<void(const QJsonObject&, const QString&)> activated;

    // 保留既有远端分页详情的字段顺序和message/item复合身份，不另建第二套协议。
    static const QStringList& fields();
    // Display order includes the derived cwd section; backend requests remain
    // the existing input/output/error set returned by fields().
    static const QStringList& displayFields();
    static ConversationToolPresentation project(const QJsonObject& tool, const QJsonObject& presentation);
    static QString detailKey(const QJsonObject& tool);
    static bool commandTool(const QString& tool);
    static QString commandArgument(const QString& tool, const QJsonObject& arguments);
    static QString commandTitle(const ConversationToolPresentation& value);
    // 完整参数/回执才拆字段；未知工具与损坏/分页 JSON 保留原文，不访问其中的目录。
    static QString parametersText(const QString& tool, const QString& input,
                                  std::optional<qsizetype>* commandLength = nullptr);
    static QString workingDirectoryText(const QString& tool, const QString& input, const QString& output);
    // 普通IM的外层工具卡片一次展开即可查看详情；远端Session保留默认的独立详情入口。
    void setDisclosureVisible(bool visible);
    // 外层卡片已显示工具名/状态时，详情头仅保留耗时、退出码，避免重复状态行。
    void setMetadataShowsIdentity(bool showsIdentity);
    void setTool(const QJsonObject& tool);
    const QJsonObject& tool() const { return tool_; }
    // presentation仍由所属面板负责加载/分页；optional detailSummary只补充耗时/退出码等元数据。
    void refresh(const QJsonObject& presentation);
    void refresh(const ConversationToolPresentation& presentation, bool expanded = true, bool captured = false);
    void setInteractionGuard(std::function<bool()> current);
    void setMessageActions(const ConversationMessageActions::Callbacks& actions);

private:
    // Collapsed runs retain metadata, not an unused tree of field widgets.
    // Materialize once when its host explicitly opens this member. Expanded
    // retained pages still need full geometry even while their window is hidden.
    void ensureFields(bool shell);
    void resizeEvent(QResizeEvent* event) override;
    void refreshDisclosure();
    QString disclosureTitle_;
    QString copyCommand_;
    bool shellLayout_ = false;
    void refreshMetadata(const QJsonObject& tool);
    std::function<bool()> current_;
    ConversationMessageActions::Callbacks messageActions_;
    QJsonObject tool_;
    QLabel* metadata_ = nullptr;
    bool metadataShowsIdentity_ = true;
    AgentToolDisclosure* disclosure_ = nullptr;
    bool expanded_ = false;
    QWidget* body_ = nullptr;
    QLabel* note_ = nullptr;
    QHash<QString, QLabel*> texts_;
    QHash<QString, QPushButton*> more_;
};
