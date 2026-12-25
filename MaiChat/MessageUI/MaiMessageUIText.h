// 文件作用：把 Markdown 原文转成 SkParagraph 段落，供消息正文共用。
// 事件语义来自 MaiChat/Presentation/Markdown 的 md4c 适配层，不自行解析语法。
#pragma once

#include "MaiMessageUI.h"

#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/Paragraph.h"
#include "modules/skunicode/include/SkUnicode.h"

#include <memory>
#include <string>

namespace maichat::messageui {

// 排入一行正文：Markdown 块/行内样式 + 行尾时间（trailing 为空表示不显示）。
std::unique_ptr<skia::textlayout::Paragraph> BuildMessageParagraph(
    const std::string& markdown,
    const std::string& trailingTimestamp,
    float width,
    const ListStyle& style,
    sk_sp<skia::textlayout::FontCollection> fonts,
    sk_sp<SkUnicode> unicode);

// 纯文本段落（工具、活动、状态等）。
std::unique_ptr<skia::textlayout::Paragraph> BuildPlainParagraph(
    const std::string& text,
    float width,
    float fontSize,
    uint32_t color,
    sk_sp<skia::textlayout::FontCollection> fonts,
    sk_sp<SkUnicode> unicode);

}  // namespace maichat::messageui
