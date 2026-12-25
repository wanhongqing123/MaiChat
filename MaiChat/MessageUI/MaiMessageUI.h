// 文件作用：IM、创作中心本地/远端 session 共用的只读消息行数据模型。
// 这里只描述“要画什么”，不读写会话数据库，也不依赖 Swift/Java/Skia 类型；
// 各协议适配器把自家消息映射为 Row，由同一渲染器排版和绘制。
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace maichat::messageui {

enum class Side { incoming, outgoing };

enum class RowKind {
    text,
    tool,
    toolGroup,
    activity,
    permission,
    media,
    custom,
};

// 工具卡片的展示字段与状态。文本只保存最终展示内容，不在此判断来源协议。
struct ToolCard {
    std::string title;
    std::string status;
    std::string input;
    std::string workingDirectory;
    std::string output;
    std::string error;
    std::string metadata;
    bool running = false;
    bool failed = false;
    bool pending = false;
    bool completed = false;
    bool incomplete = false;
    bool truncated = false;
    bool expanded = false;
};

// 一条逻辑消息行。一行可能包含多个展示片段，但分隔线与时间只在行边界出现。
struct Row {
    std::string id;
    RowKind kind = RowKind::text;
    Side side = Side::incoming;
    // 正文按 Markdown 原文保存；排版器负责换行、样式和行内时间。
    std::string text;
    // 行内时间文本（如“1月1日 08:00”）。空串不显示。
    std::string timestamp;
    // 该行之前是否画消息分隔线与 14pt 上间距（首行通常为 false）。
    bool showDivider = true;
    bool deliveryFailed = false;
    // 发出的图片/视频贴合气泡；普通发出的文字用气泡底色。
    bool outgoingBubble = true;
    ToolCard tool;
    // kind == activity 时的执行中/中断等提示。
    std::string activityText;
    bool activityFailed = false;
    bool activityBusy = false;
    // 自定义占位（如远端图片占位、审批卡），首期不绘制。
    std::string placeholder;
};

// 与平台无关的排版/配色。默认值来自 MaiChat/Presentation 的经典白主题。
struct ListStyle {
    float width = 390;
    float horizontalInset = 12;
    float textHorizontalInset = 13;
    float messageSpacing = 14;
    float topPadding = 18;
    float bottomPadding = 18;
    float bodyFontSize = 16;
    float textScale = 1;
    float metadataFontSize = 12;
    float detailFontSize = 14;
    float bubbleRadius = 10;
    float dividerWidth = 0.5f;
    float bubblePaddingVertical = 11;
    float toolRowHeight = 44;
    uint32_t textColor = 0xFF171717;
    uint32_t secondaryColor = 0xFF737373;
    uint32_t dividerColor = 0xFFDEDEDE;
    uint32_t outgoingBubbleColor = 0xFFF0F0F0;
    uint32_t canvasColor = 0xFFFFFFFF;
    uint32_t linkColor = 0xFF0066CC;
    uint32_t dangerColor = 0xFFC62828;
    uint32_t successColor = 0xFF525252;
    uint32_t codeBackgroundColor = 0xFFF5F5F5;
    const char* codeFontFamily = "Menlo";
};

}  // namespace maichat::messageui
