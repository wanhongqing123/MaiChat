// 同一份工具详情行供远端Session与普通IM卡片复用；仅呈现owned字段，不执行工具。
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <functional>

class QLabel;
class QPushButton;

class AgentToolDetailRow final : public QWidget {
public:
    explicit AgentToolDetailRow(QWidget* parent = nullptr);
    std::function<void(const QJsonObject&, const QString&)> activated;

    // 保留既有远端分页详情的字段顺序和message/item复合身份，不另建第二套协议。
    static const QStringList& fields();
    static QString detailKey(const QJsonObject& tool);
    // 普通IM的外层工具卡片一次展开即可查看详情；远端Session保留默认的独立详情入口。
    void setDisclosureVisible(bool visible);
    void setTool(const QJsonObject& tool);
    const QJsonObject& tool() const { return tool_; }
    // presentation仍由所属面板负责加载/分页；optional detailSummary只补充耗时/退出码等元数据。
    void refresh(const QJsonObject& presentation);

private:
    void refreshMetadata(const QJsonObject& tool);
    QJsonObject tool_;
    QLabel* metadata_ = nullptr;
    QPushButton* disclosure_ = nullptr;
    QWidget* body_ = nullptr;
    QLabel* note_ = nullptr;
    QHash<QString, QLabel*> texts_;
    QHash<QString, QPushButton*> more_;
};
