#pragma once

#include <QDialog>
#include <QJsonObject>
#include <functional>
#include <memory>

// 普通任务管理投影；请求由本地 Controller 或已绑定所属设备的远端通道处理，不调用模型工具。
// 在 GUI 线程创建、显示和回调。构造不读取，首次显示后才读取；发送器必须绑定打开时的会话。
// 正常完成/错误各回调一次；所属会话/账号失效时调用方应关闭窗口，而非重定向到新会话。
// 完整指令按源字节分页后才允许编辑；窗口销毁或隐藏后不再处理迟到回执。
class AgentSessionTaskDialog final : public QDialog {
public:
    // A successful empty list also retires the toolbar entry for this owner.
    static constexpr int EmptyList = QDialog::Accepted + 1;

    using Completion = std::function<void(const QJsonObject&)>;
    using Request = std::function<void(const QJsonObject&, Completion)>;

    explicit AgentSessionTaskDialog(const QString& ownerTitle, Request request, QWidget* parent = nullptr);
    ~AgentSessionTaskDialog() override;
    // Anchor the lightweight list to its toolbar entry. Re-click toggles the
    // list; an editor stays open so a calendar/other window cannot lose drafts.
    void openAnchored(QWidget* anchor);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Runtime;
    std::unique_ptr<Runtime> runtime_;
    void loadList(bool append = false);
    void showEditor(const QJsonObject& task);
    void loadInstruction(const QString& taskId, qint64 revision, qint64 offset, quint64 generation);
    void saveTask();
    void cancelTask();
    void updateSelection();
    void updatePagePresentation();
    void positionForAnchor();
    QWidget* editorOwner() const;
    void updateEditorShade();
    void requestCancellation();
    void setError(const QString& error);
    void send(QJsonObject request, Completion completion);
};
