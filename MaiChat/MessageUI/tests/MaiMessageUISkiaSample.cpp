// 文件作用：用一份合成消息列表验证共用 Skia 渲染器，输出 PPM 供人工核对。
// 仅测试进程使用，不读取用户会话、网络或模型。
#include "../MaiMessageUISkia.h"

#include "include/core/SkFontMgr.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkSurface.h"
#include "include/ports/SkFontMgr_mac_ct.h"
#include "modules/skunicode/include/SkUnicode_apple.h"

#include <cstdio>
#include <string>
#include <vector>

using maichat::messageui::Row;
using maichat::messageui::RowKind;
using maichat::messageui::Side;
using maichat::messageui::SkiaMessageRenderer;
using maichat::messageui::ListStyle;

namespace {

void WritePpm(SkSurface* surface, const char* path) {
    SkPixmap pixmap;
    if (!surface->peekPixels(&pixmap)) return;
    FILE* file = std::fopen(path, "wb");
    if (!file) return;
    std::fprintf(file, "P6\n%d %d\n255\n", pixmap.width(), pixmap.height());
    for (int y = 0; y < pixmap.height(); ++y) {
        for (int x = 0; x < pixmap.width(); ++x) {
            SkColor color = pixmap.getColor(x, y);
            unsigned char rgb[3] = {
                static_cast<unsigned char>(SkColorGetR(color)),
                static_cast<unsigned char>(SkColorGetG(color)),
                static_cast<unsigned char>(SkColorGetB(color)),
            };
            std::fwrite(rgb, 1, 3, file);
        }
    }
    std::fclose(file);
}

}  // namespace

int main(int argc, char** argv) {
    const char* output = argc > 1 ? argv[1] : "/tmp/maichat-messageui-sample.ppm";
    ListStyle style;
    style.width = 390;

    std::vector<Row> rows;
    {
        Row row;
        row.id = "in-1";
        row.kind = RowKind::text;
        row.side = Side::incoming;
        row.text = "## 发布检查\n\n- **先核对**下载版本，再执行 `sha256sum`\n- [构建清单](https://example.invalid/manifest)\n\n```sh\ngit log -1\n```";
        row.timestamp = "1月1日 08:00";
        row.showDivider = false;
        rows.push_back(row);
    }
    {
        Row row;
        row.id = "out-1";
        row.side = Side::outgoing;
        row.text = "帮我看下当前仓库的分支和最近的提交";
        row.timestamp = "1月1日 08:01";
        rows.push_back(row);
    }
    {
        Row row;
        row.id = "group-1";
        row.kind = RowKind::toolGroup;
        row.text = "Shell 执行 2 次 · 已完成";
        rows.push_back(row);
    }
    {
        Row row;
        row.id = "tool-1";
        row.kind = RowKind::tool;
        row.tool.title = "shell";
        row.tool.status = "已完成";
        row.tool.completed = true;
        rows.push_back(row);
    }
    {
        Row row;
        row.id = "activity-1";
        row.kind = RowKind::activity;
        row.activityText = "正在思考中…";
        row.activityBusy = true;
        rows.push_back(row);
    }
    {
        Row row;
        row.id = "in-2";
        row.text = "我会先核对远端发布记录，再确认目前能下载到哪个版本。";
        row.timestamp = "1月1日 08:02";
        rows.push_back(row);
    }

    sk_sp<SkFontMgr> fontManager = SkFontMgr_New_CoreText(nullptr);
    sk_sp<SkUnicode> unicode = SkUnicodes::Apple::Make();
    if (!fontManager || !unicode) {
        std::fprintf(stderr, "missing font manager or unicode\n");
        return 1;
    }
    SkiaMessageRenderer renderer(style, std::move(fontManager), std::move(unicode));
    const float height = renderer.layout(std::move(rows));
    const int pixelHeight = static_cast<int>(std::ceil(height));
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(static_cast<int>(style.width), pixelHeight));
    if (!surface) return 1;
    surface->getCanvas()->clear(SkColorSetARGB(255, 255, 255, 255));
    renderer.draw(surface->getCanvas());
    WritePpm(surface.get(), output);
    std::printf("wrote %s (%dx%d, %zu rows)\n", output, static_cast<int>(style.width), pixelHeight,
                renderer.rowCount());
    return 0;
}
