#pragma once
#include <QList>
#include <QString>

// Share labels only. IM sends literal text; the connector uses typed host requests.
struct SlashCommandDefinition {
  QString command;
  QString label;
  QString objectName;
};

inline QList<SlashCommandDefinition> slashCommandDefinitions() {
  return {
      {QStringLiteral("/status"), QStringLiteral("查看状态"),
       QStringLiteral("slashCommandButton_status")},
      {QStringLiteral("/plan"), QStringLiteral("切换 Plan"),
       QStringLiteral("slashCommandButton_plan")},
      {QStringLiteral("/build"), QStringLiteral("切换 Build"),
       QStringLiteral("slashCommandButton_build")},
      {QStringLiteral("/models"), QStringLiteral("模型列表"),
       QStringLiteral("slashCommandButton_models")},
      {QStringLiteral("/model "), QStringLiteral("模型/推理"),
       QStringLiteral("slashCommandButton_model")},
      {QStringLiteral("/goal "), QStringLiteral("管理 Goal"),
       QStringLiteral("slashCommandButton_goal")},
      {QStringLiteral("/btw "), QStringLiteral("子任务"),
       QStringLiteral("slashCommandButton_btw")},
      {QStringLiteral("/diff "), QStringLiteral("仓库 Diff"),
       QStringLiteral("slashCommandButton_diff")},
      {QStringLiteral("/interrupt"), QStringLiteral("中断任务"),
       QStringLiteral("slashCommandButton_interrupt")},
      {QStringLiteral("/compact"), QStringLiteral("压缩上下文"),
       QStringLiteral("slashCommandButton_compact")},
      {QStringLiteral("/clear"), QStringLiteral("清空上下文"),
       QStringLiteral("slashCommandButton_clear")},
      {QStringLiteral("/help"), QStringLiteral("命令帮助"),
       QStringLiteral("slashCommandButton_help")},
  };
}
