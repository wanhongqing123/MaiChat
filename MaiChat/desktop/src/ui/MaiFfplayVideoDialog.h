// 文件作用：桌面端共用界面；MaiFfplayVideoDialog 负责对话框呈现、确认交互和结果回传，本文件给出其声明。
// 类型关系：MaiFfplayVideoDialog final : public QDialog；审阅时可据此追踪父类、接口或回调契约。
// 对外边界：本文件给出 MaiFfplayVideoDialog 的类型和函数声明；参数、返回值和对象生命周期以此为准。
// 公开入口：activeDialog、setTitle、setSize、setPosition。
// 直接依赖：MaiFfplayEntry.h；实现与这些接口协作。
#pragma once

#include <QDialog>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <thread>
#include <atomic>
#include <functional>
#include <memory>

#include "MaiFfplayEntry.h"

class QPushButton;
class QComboBox;
class QSlider;
class QLabel;
class QTimer;
class QWidget;
class QEvent;
class QAction;
class QToolButton;
struct MaiCloudVod;
#if defined(Q_OS_MAC)
class MaiMacVideoPlayback;
enum class MaiMacFullscreenPhase;
#endif

class MaiFfplayVideoDialog final : public QDialog {
    Q_OBJECT

public:
    explicit MaiFfplayVideoDialog(const QString& path, QWidget* parent = nullptr, int64_t startPositionUs = 0);
    MaiFfplayVideoDialog(const QString& displayName, std::shared_ptr<MaiCloudVod> source, QWidget* parent = nullptr);
    ~MaiFfplayVideoDialog() override;

    // 正式打开入口：启动同一播放会话，取得真实视频尺寸后才首次显示窗口。
    // 返回启动是否已接受，不代表首帧已呈现；解码失败会显示原有错误状态。
    // 隐藏准备可由普通 close 取消，不阻塞 GUI 等待媒体或等待可见后的首帧。
    bool prepareAndShow();
#if defined(Q_OS_WIN)
    // The native owner may move during QWidget mapping, after ShowEvent.
    // Keep its independent HUDs hidden until that transaction has returned.
    void setVisible(bool visible) override;
#endif

    static QPointer<MaiFfplayVideoDialog> activeDialog();
    bool sendCommand(const QString& command);
    bool seekPercent(double fraction);
    bool seekSeconds(double seconds);
    bool setSpeed(double speed);
    bool replay();
    // GUI 线程读取；仅真实定位/换片递增，供工具识别期间发生的用户导航。
    uint64_t navigationGeneration() const;
    // Assign source-prepared authorized local paths without filesystem I/O.
    // Missing/moved files are rechecked only when the user navigates to one.
    void setPlaylist(const QStringList& paths);
    bool navigateVideo(int direction);
    double speed() const {
        return playbackSpeed_;
    }
    bool isStarted() const {
        return started_;
    }
    bool isPlaying() const {
        return playing_;
    }
    uint64_t presentedFrames() const;
    // GUI 线程：原生 HDR 显示层报告真正首帧就绪，不伪造 FFplay 帧数。
    bool hasPresentedFrame() const;
    bool playbackStatus(MaiFfplayPlaybackStatus* output) const;
    // 原生 HDR 首帧就绪，或 Graphics 已接受保留 HLG/PQ 的帧后成立，供宿主诊断。
    bool hasPresentedHdrFrame() const;
    void setForwardAction(std::function<void(const QString&)> action);
    // Ordinary forwarding remains available independently of the compact UI.
    void forwardVideo();
    void setDocked(bool docked) {
        docked_ = docked;
    }

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    static bool presentVideo(void* userData, const MaiVideoFrame* frame, const MaiVideoSubtitle* subtitle);
    static bool presentRgba(void* userData, const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t stride);
    static int readCloudInput(void* userData, uint64_t offset, uint8_t* output, int capacity);
    static void setTitle(void* userData, const char* title);
    static void setSize(void* userData, int width, int height);
    static void setPosition(void* userData, int x, int y);
    static void setFullscreen(void* userData, int enabled);
    static void showWindow(void* userData);
    bool startPlayback();
    void finishPreparedShow();
    void stopPlayback(bool cancelCloudSource = false);
    void saveCopy();
    void updatePlayButton();
    // 标题与两行控制栏始终浮在完整视频视口上，不改变视频几何。
    void updateControlLayout();
    void revealControls();
    void scheduleControlHide();
    void updateWindowChrome();
    void setBuffering(bool buffering);
    void showPlaybackError(const QString& message);
    void syncAudioControls();
    void applyFullscreen(bool enabled);
    void toggleFullscreen();
    void toggleMaximized();
    void minimizeWindow();
    bool handleFrameMouse(QObject* watched, QEvent* event);

    QString path_;
    std::shared_ptr<MaiCloudVod> cloudSource_;
    QStringList playlist_;
    int playlistIndex_ = 0;
    QWidget* surface_ = nullptr;
    QWidget* overlay_ = nullptr;
    QWidget* titleBar_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QLabel* durationLabel_ = nullptr;
    QPushButton* maximizeButton_ = nullptr;
    QToolButton* volumeButton_ = nullptr;
    QSlider* volumeSlider_ = nullptr;
    QAction* muteAction_ = nullptr;
    QPushButton* pauseButton_ = nullptr;
    QAction* previousItemAction_ = nullptr;
    QPushButton* nextButton_ = nullptr;
    QComboBox* speedSelector_ = nullptr;
    QSlider* seekSlider_ = nullptr;
    QLabel* timeLabel_ = nullptr;
    QTimer* progressTimer_ = nullptr;
    QTimer* controlsHideTimer_ = nullptr;
    QLabel* errorLabel_ = nullptr;
    QWidget* bufferingIndicator_ = nullptr;
    MaiFfplayHost host_{};
    std::thread playbackThread_;
    void* nativeView_ = nullptr;
    uint64_t viewId_ = 0;
    bool started_ = false;
    bool initialShowPending_ = false;
#if defined(Q_OS_WIN)
    bool windowsOwnerMapping_ = false;
#endif
#if defined(Q_OS_MAC)
    // Cocoa may flush queued completions inside show(); do not reenter owner mapping.
    bool initialOwnerMapping_ = false;
#endif
    bool initialPresentationDone_ = false;
    // GUI 变更、worker 快照；旧排队尺寸/标题/全屏回调不得恢复已取消或被替换的打开。
    std::atomic<uint64_t> playbackOpenGeneration_{0};
    bool playing_ = true;
    // 倍速重建后须等新会话实际呈现首帧，再恢复暂停，不能按固定延时冻结未初始化的时钟。
    bool pauseAfterFirstFrame_ = false;
    bool firstFramePauseQueued_ = false;
    bool controlsPlaying_ = true;
    bool controlsSeeking_ = false;
    QTimer *scrubPreviewTimer_ = nullptr;
    double scrubPreviewFraction_ = 0;
    bool scrubPreviewPending_ = false;
    bool controlsVisible_ = true;
    bool hudOwnerActive_ = true;
    bool docked_ = false;
    double playbackSpeed_ = 1.0;
    int volumePercent_ = 100;
    bool audioMuted_ = false;
    // 未入队的准备期意图持续重试直到成功；已入队只等 FIFO 序号回执，
    // 不用超时/数值相等猜测完成，避免覆盖后续键盘或 Agent 的音量命令。
    bool volumeRequestPending_ = false;
    bool muteRequestPending_ = false;
    uint64_t volumeRequestReceipt_ = 0;
    uint64_t muteRequestReceipt_ = 0;
    uint64_t audioIntentRevision_ = 0;
    uint64_t volumeIntentRevision_ = 0;
    uint64_t muteIntentRevision_ = 0;
    // 低 8 位为设置，高位为意图版本。启动线程一次读取并回报消费版本，
    // GUI 不重发已经作为初始参数生效的设置，以免覆盖随后的工具命令。
    std::atomic<uint64_t> audioStartupSettings_{200};
    std::atomic<uint64_t> audioStartupConsumedRevision_{0};
    bool movingFrame_ = false;
    bool windowWasMaximized_ = false;
    // 解码线程只排队一次真实帧尺寸；GUI 只做一次默认定尺寸，重播/切速不覆盖用户窗口。
    std::atomic<bool> initialVideoSizeQueued_{false};
    bool initialVideoSizeApplied_ = false;
    bool initialPositionApplied_ = false;
    bool windowGeometryCustomized_ = false;
    Qt::Edges resizingFrame_;
    QPoint framePressGlobal_;
    QRect framePressGeometry_;
    int64_t startPositionUs_ = 0;
    uint64_t navigationGeneration_ = 0;
    std::atomic<bool> playbackFinished_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> presentedHdrFrame_{false};
    std::atomic<bool> hlgOutputRequested_{false};
    MaiFfplayHdrSourceInfo sourceInfo_{};
#if defined(Q_OS_MAC)
    void onMacFullscreenPhase(MaiMacFullscreenPhase phase);
    void applyMacFullscreenRequest();
    void* fullscreenObserver_ = nullptr;
    bool nativeFullscreenTransition_ = false;
    bool fullscreenRequestPending_ = false;
    bool requestedFullscreen_ = false;
    // AppKit 的全屏转场结束前保留窗口，避免销毁原生窗口打断整个 Space 转场。
    bool closeAfterFullscreen_ = false;
    bool closingOpacitySuppressed_ = false;
    qreal opacityBeforeClosing_ = 1.0;
    bool hasPendingWindowedState_ = false;
    bool pendingWindowedMaximized_ = false;
    bool minimizeAfterFullscreen_ = false;
    std::unique_ptr<MaiMacVideoPlayback> macPlayback_;
    std::atomic<bool> macPlaybackRequested_{false};
#endif
    std::function<void(const QString&)> forwardAction_;
};
