// 文件作用：Skia 消息列表渲染器对外接口。仅依赖 Skia 公共头，
// iOS/Android 宿主负责提供字体管理器、Unicode 实现和最终画布（Metal/GL surface）。
#pragma once

#include "MaiMessageUI.h"

#include "include/core/SkCanvas.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkRefCnt.h"
#include "modules/skunicode/include/SkUnicode.h"

#include <cstddef>
#include <memory>
#include <vector>

namespace maichat::messageui {

class SkiaMessageRenderer {
public:
    SkiaMessageRenderer(ListStyle style, sk_sp<SkFontMgr> fontManager, sk_sp<SkUnicode> unicode);
    ~SkiaMessageRenderer();

    SkiaMessageRenderer(const SkiaMessageRenderer&) = delete;
    SkiaMessageRenderer& operator=(const SkiaMessageRenderer&) = delete;

    // 按当前宽度排版所有行，返回含上下留白的总高度。
    float layout(std::vector<Row> rows);

    // 在 (0, 0) 处绘制最近一次 layout 的结果；多次 layout 之间 draw 可重复调用。
    void draw(SkCanvas* canvas) const;

    const ListStyle& style() const;
    // 共享渲染器在不同列表宽度下复用，避免为每次宽度变化重建字体集合。
    void setWidth(float width);
    void setTextScale(float scale);
    std::size_t rowCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace maichat::messageui
