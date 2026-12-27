// 文件作用：验证桌面端创作中心页面在真实窗口中的布局和视觉状态。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include <QApplication>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QFont>
#include <QFontDatabase>
#include <QFile>
#include <QImage>
#include <QPushButton>
#include <QTest>

#include "app/RemoteIMApplication.h"
#include "ui/ConversationSourceView.h"
#include "im/FakeRemoteIMClient.h"
#include "agent/AgentController.h"
#include "agent/DesktopMaiAgentConversationSource.h"
#include "MaiMemoryStore.h"
#include "MaiSessionStore.h"
#include "markdown/MarkdownLabel.h"
#include "ui/MainWindow.h"

// 真实创作中心与内存会话共用消息投影，不访问账号或调用模型。
// 用法 agent_page_visual_probe <输出路径.png> [Markdown 样例路径]

namespace {

const char* const kAnswer = R"(先说结论：**换成自己绘制之后**，下面这些原来做不到的东西现在都有了。

## 能力

- 代码块有圆角和浅底
- 行内代码是带内边距的胶囊，比如 `MarkdownLayout::paint`
- 任务列表是真的复选框：
  - [x] 块树
  - [x] 排版
  - [ ] 迁 IM

```cpp
// 一篇内容排一次版，多次绘制，按可见区裁剪
layout.paint(&painter, origin, clip);
```

> [!TIP]
> 主题和 IM 共用一份 `MarkdownTheme`，外观要调只改一个地方。

| 层 | 职责 |
| --- | --- |
| MarkdownDocument | 文本 → 块树 |
| MarkdownLayout | 块树 → 像素 |
| MarkdownView | 整个展示区 |
)";

}  // namespace

// 启动真实创作中心窗口供人工核对布局；这类视觉探针不能替代用户交互测试。
int main(int argc, char** argv) {
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    QApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    // Product main registers this same shared face; probes must do so as well.
    if (QFontDatabase::addApplicationFont(QStringLiteral(MAICHAT_CODE_FONT_FILE)) < 0) return 2;
    QString fixture;
    if (argc > 2) {
        QFile file(QString::fromLocal8Bit(argv[2]));
        if (!file.open(QIODevice::ReadOnly)) return 2;
        fixture = QString::fromUtf8(file.readAll());
    }
#ifdef Q_OS_WIN
    // 和 main.cpp 设的应用字体保持一致，否则中文落到宋体，截图不代表真机。
    QFont appFont;
    appFont.setFamilies({QStringLiteral("Segoe UI"), QStringLiteral("Microsoft YaHei UI"),
                         QStringLiteral("Microsoft YaHei")});
    appFont.setPixelSize(13);
    app.setFont(appFont);
#endif
    const QString output =
        argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("agent-page.png");

    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication imApplication(QStringLiteral("desktop-user"), std::move(client));
    QTemporaryDir workspace;
    if (!workspace.isValid()) return 2;
    auto store = makeMaiMemoryStore();
    MaiSession session;
    session.id = "owned-creator-preview";
    session.directory = workspace.path().toStdString();
    session.created = session.updated = 1000;
    store->putSession(session);
    MaiMessage user;
    user.role = MaiRole::User;
    user.id = "msg-1";
    user.turnId = "msg-2";
    user.created = user.completed = 1000;
    user.parts.push_back({"prompt", MaiTextPart{"请展示 Markdown 排版效果。"}, 1000});
    store->putMessage(session.id, user);
    MaiMessage answer;
    answer.role = MaiRole::Assistant;
    answer.id = answer.turnId = user.turnId;
    answer.created = answer.completed = 2000;
    const QString content = fixture.isEmpty() ? QString::fromUtf8(kAnswer) : fixture;
    answer.parts.push_back({"text", MaiTextPart{content.toStdString()}, 2000});
    store->putMessage(session.id, answer);
    AgentController controller(AgentController::ModelConfig{}, QString(), std::move(store), {});
    MainWindow window(imApplication);
    window.resize(1295, 857);
    window.show();
    QTest::qWaitForWindowExposed(&window);

    auto* nav = window.findChild<QPushButton*>(QStringLiteral("agentNavButton"));
    if (nav == nullptr) {
        qWarning("agentNavButton not found");
        return 1;
    }
    nav->click();
    auto* panel = window.findChild<ConversationSourceView*>(QStringLiteral("codexConversationPanel"));
    if (!panel) return 1;
    bindMaiAgentConversation(*panel, controller, "fixture", session.id);
    if (!QTest::qWaitFor([&] {
            for (auto* body : panel->findChildren<MarkdownLabel*>("messageMarkdownView"))
                if (body->isVisible() && body->markdown() == content) return true;
            return false;
        })) return 1;
    QCoreApplication::processEvents();

    const QImage image = window.grab().toImage();
    if (!image.save(output)) {
        qWarning("failed to save %s", qPrintable(output));
        return 1;
    }
    qInfo("wrote %s (%dx%d)", qPrintable(output), image.width(), image.height());
    return 0;
}
