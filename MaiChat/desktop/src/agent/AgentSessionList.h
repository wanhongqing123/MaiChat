// 文件作用：桌面端创作中心和 Agent 会话；AgentSessionList 负责列表内容、选择状态和滚动行为，本文件给出其声明。
// 类型关系：AgentSessionList final : public QWidget；审阅时可据此追踪父类、接口或回调契约。
// 对外边界：本文件给出 AgentSessionList 的类型和函数声明；参数、返回值和对象生命周期以此为准。
#pragma once

#include <QHash>
#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <memory>
#include <optional>
#include "MaiConversationProtocol.h"

class AgentController;
class QPushButton;

// AI 助手的会话列表。
//
// ── 为什么要有它 ────────────────────────────────────────────────
//
// 一开始只做了一个固定会话，想法是"别让用户分不清在跟哪个说话"。真跑起来之后
// 这个想法站不住：**聊天记录是要回去翻的**。一个会话意味着上一件事的记录只能
// 靠"清空重来"扔掉，而扔掉之后就再也找不回来了。
//
// 核心本来就是多会话的（每个带自己的工作目录），这里只是把它显示出来。
//
// ── 和 IM 那边的联系人列表没有关系 ──────────────────────────────
//
// 它们长得像，但不共用一行代码：那边一项是"一个人"，带头像、未读数、在线状态；
// 这边一项是"一段工作"，带标题和工作目录。硬凑到一起会让两边都别扭。
class AgentSessionList final : public QWidget {
    Q_OBJECT

public:
    explicit AgentSessionList(QWidget* parent = nullptr);
    explicit AgentSessionList(AgentController& controller, QWidget* parent = nullptr);
    ~AgentSessionList() override;

    // 从存储重新拉一遍并重画。轮次结束、标题变了、新建会话之后都要调。
    void refresh();
    // IDs from the last ordinary local-root projection, including collapsed
    // groups. This getter does not query SQL or inspect visible widget rows.
    QStringList projectedLocalRootIds() const;
    // External threads share the device tree but have no native editor menus.
    void setConnectorReady(bool ready);
    void setRemoteSessions(const QJsonArray& sessions);
    void setRemoteDevices(const QJsonArray& devices);
    // Ordinary backend catalog values; no native JSON/store/credentials enter this list.
    struct Indicator {
        QIcon icon;
        QString description;
        QString group;
        // No sharing action for closed rows or providers that manage it separately.
        std::optional<bool> sharing;
    };
    // Only the connector page supplies groups. The Creator and remote
    // device trees retain their own buttons and flat session ordering.
    QWidget* connectorToolbar() const;
    QPushButton* addConnectorGroup(const QString& key, const QString& name, const QIcon& icon);
    void setCodexSessions(const std::vector<MaiConversationSessionInfo>& sessions, bool hasMore = false,
                          const QHash<QString, Indicator>& indicators = {});
    void setCurrentCodex(const QString& originalThreadId);

    // 高亮某一项（不发 selected 信号，避免和调用方来回打架）。
    void setCurrent(const QString& sessionId);
    void setCurrentRemote(const QJsonObject& session);
    void revealRemoteGroup(const QJsonObject& device);

signals:
    // Emitted on the GUI thread after the existing ordinary refresh projected
    // all local roots; includes collapsed groups and adds no database query.
    void localRootIdsProjected(const QStringList& sessionIds);
    // 用户挑了一个会话。
    void selected(const QString& sessionId);
    void remoteSelected(const QJsonObject& session);
    void deleteSessionRequested(const QString& sessionId);
    void remoteCreateRequested(const QJsonObject& device);
    void connectorSharingRequested(const QString& thread, bool enabled);
    void connectorDeleteRequested(const QString& thread);
    void connectorRenameRequested(const QString& thread, const QJsonObject& remote);
    void remoteEditRequested(const QJsonObject& session, bool workspace);
    void remoteDeleteRequested(const QJsonObject& session);
    // 用户按了本机设备标题中的 +。**这里不建会话**——建在哪个目录是面板的事，
    // 列表只负责说"用户想开一个新的"。
    void newSessionRequested();
    void codexSessionAction(const QString& thread, const QString& title, const QString& action);
    void codexSelected(const QString& originalThreadId);
    void moreCodexSessionsRequested();

private:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void updateLocalCreateButton();
    void showSessionMenu(const QPoint& position);
    void showCodexSessionMenu(const QString& thread, const QString& title, const QPoint& position);
    void showLocalSessionMenu(const QString& sessionId, const QPoint& position);
    void showRemoteSessionMenu(const QJsonObject& session, const QPoint& position);
    void showRemoteDeviceMenu(const QJsonObject& device, const QPoint& position);
    struct Runtime;
    std::unique_ptr<Runtime> runtime_;
};
