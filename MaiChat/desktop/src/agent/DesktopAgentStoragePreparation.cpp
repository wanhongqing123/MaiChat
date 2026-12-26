#include "storage/LocalMessageDatabase.h"
#include "agent/DesktopAgentStoragePreparation.h"
#include "ui/DesktopBrand.h"
#include "agent/DesktopSessionDatabaseUseCheck.h"
#include "ui/UiPalette.h"

#include <QApplication>
#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QDialog>
#include <QFrame>
#include <QFontMetrics>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <atomic>

namespace {
// Presentation only: closing or rejecting requests cancellation, but the card
// remains alive until the existing opener reaches its safe-stop boundary.
class StoragePreparationDialog final : public QDialog {
public:
    explicit StoragePreparationDialog(QWidget* parent)
        : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint) {
        setObjectName(QStringLiteral("agentStoragePreparation"));
        setWindowTitle(DesktopBrand::displayName());
        setWindowModality(Qt::ApplicationModal);
        setAttribute(Qt::WA_QuitOnClose, false);
        setAttribute(Qt::WA_TranslucentBackground);
        const int bodyPixels = font().pixelSize() > 0 ? font().pixelSize()
            : QFontMetrics(font()).height();
        const qreal scale = qMax(0.8, bodyPixels / TypographyTokens::kBody);
        const auto px = [scale](int value) { return qMax(1, qRound(value * scale)); };
        auto* carrier = new QVBoxLayout(this);
        auto* panel = new QFrame(this);
        panel->setObjectName(QStringLiteral("agentStoragePreparationPanel"));
        carrier->addWidget(panel);
        auto* shadow = new QGraphicsDropShadowEffect(panel);
        shadow->setBlurRadius(px(20));
        shadow->setOffset(0, px(5));
        shadow->setColor(QColor(0, 0, 0, 26));
        panel->setGraphicsEffect(shadow);
        // Include the downward shadow offset, not just a symmetric blur guess.
        const QRect extent = shadow->boundingRectFor(QRectF(0, 0, 1, 1)).toAlignedRect();
        carrier->setContentsMargins(qMax(0, -extent.left()), qMax(0, -extent.top()),
                                    qMax(0, extent.right()), qMax(0, extent.bottom()));
        auto* column = new QVBoxLayout(panel);
        column->setContentsMargins(px(24), px(20), px(24), px(20));
        column->setSpacing(px(14));
        auto* heading = new QHBoxLayout;
        title_ = new QLabel(QStringLiteral("正在打开本地会话"), panel);
        title_->setObjectName(QStringLiteral("agentStoragePreparationTitle"));
        title_->setWordWrap(true);
        QFont headingFont = font();
        headingFont.setPixelSize(qMax(1, qRound(bodyPixels * TypographyTokens::kHeading3Ratio)));
        headingFont.setBold(true);
        title_->setFont(headingFont);
        heading->addWidget(title_, 1);
        close_ = new QToolButton(panel);
        close_->setObjectName(QStringLiteral("agentStoragePreparationClose"));
        close_->setText(QStringLiteral("×"));
        close_->setAccessibleName(QStringLiteral("取消启动"));
        close_->setFixedSize(px(28), px(28));
        heading->addWidget(close_);
        column->addLayout(heading);
        description_ = new QLabel(QStringLiteral("准备这台电脑上保存的会话记录，完成后进入主界面。"), panel);
        description_->setObjectName(QStringLiteral("agentStoragePreparationDescription"));
        description_->setWordWrap(true);
        QFont detailFont = font();
        detailFont.setPixelSize(qMax(1, qRound(bodyPixels * TypographyTokens::kDetailRatio)));
        description_->setFont(detailFont);
        column->addWidget(description_);
        auto* activity = new QProgressBar(panel);
        activity->setObjectName(QStringLiteral("agentStoragePreparationActivity"));
        activity->setRange(0, 0); // The opener reports phases, not a measurable percentage.
        activity->setTextVisible(false);
        activity->setFixedHeight(px(6));
        column->addWidget(activity);
        auto* actions = new QHBoxLayout;
        actions->addStretch(1);
        cancel_ = new QPushButton(QStringLiteral("取消"), panel);
        cancel_->setObjectName(QStringLiteral("agentStoragePreparationCancel"));
        cancel_->setCursor(Qt::PointingHandCursor);
        actions->addWidget(cancel_);
        column->addLayout(actions);
        connect(cancel_, &QPushButton::clicked, this, [this] { requestCancel(); });
        connect(close_, &QToolButton::clicked, this, [this] { requestCancel(); });
        UiPalette::setStyleSheet(this, QStringLiteral(R"(
            QDialog#agentStoragePreparation {background:transparent;border:0;}
            QFrame#agentStoragePreparationPanel {background:#ffffff;border:1px solid #dedede;border-radius:%1px;}
            QLabel {background:transparent;border:0;color:#737373;}
            QLabel#agentStoragePreparationTitle {color:#171717;}
            QProgressBar {background:#f0f0f0;border:0;border-radius:%2px;}
            QProgressBar::chunk {background:#737373;border-radius:%2px;}
            QPushButton {background:#f0f0f0;color:#404040;border:1px solid #dedede;
                border-radius:%3px;padding:%4px %5px;}
            QPushButton:hover {background:#dedede;}
            QPushButton:disabled {color:#a3a3a3;}
            QToolButton {background:transparent;color:#737373;border:0;border-radius:%3px;}
            QToolButton:hover {background:#f0f0f0;}
        )").arg(qRound(TypographyTokens::kPopupRadius * scale)).arg(px(3)).arg(px(8)).arg(px(8)).arg(px(18)));
        const auto* display = parent ? parent->screen() : QGuiApplication::primaryScreen();
        const int available = display ? display->availableGeometry().width() - px(32) : px(480);
        setMinimumWidth(qMax(240, qMin(px(440), available)));
    }

    void setLabelText(const QString& text) { title_->setText(text); }
    void setCancelHandler(std::function<void()> handler) { cancelHandler_ = std::move(handler); }
    void reject() override { requestCancel(); }

protected:
    void closeEvent(QCloseEvent* event) override {
        event->ignore();
        requestCancel();
    }

private:
    void requestCancel() {
        if (cancelRequested_) return;
        cancelRequested_ = true;
        cancel_->setEnabled(false);
        close_->setEnabled(false);
        description_->setText(QStringLiteral("请稍候，等待本地会话安全停止。"));
        if (cancelHandler_) cancelHandler_();
    }
    QLabel* title_ = nullptr;
    QLabel* description_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QToolButton* close_ = nullptr;
    std::function<void()> cancelHandler_;
    bool cancelRequested_ = false;
};
}  // namespace

QString accountAgentDirectory(const QString& ownerUserId) {
    if (ownerUserId.isEmpty()) return {};
    QString root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (root.isEmpty()) root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (root.isEmpty()) return {};
    const QString account = QString::fromLatin1(
        QCryptographicHash::hash(ownerUserId.toUtf8(), QCryptographicHash::Sha256).toHex());
    return QDir(root).filePath(QStringLiteral("Agent/Accounts/%1").arg(account));
}

QString agentDatabasePath(const QString& ownerUserId) {
    const QString root = accountAgentDirectory(ownerUserId);
    // Directory creation belongs to the opening worker, including failures.
    return root.isEmpty() ? QString() : QDir(root).filePath(QStringLiteral("agent.db"));
}

// Both storage callers use the same cancellable worker and delayed dialog.
template <typename Result, typename Opener>
static Result prepareStorage(const QString& databasePath, QWidget* parent, Opener opener, int progressDelayMs) {
    if (databasePath.isEmpty()) return {nullptr, QStringLiteral("无法确定本地会话保存位置。"), false};
    StoragePreparationDialog progress(parent);
    auto canceled = std::make_shared<std::atomic_bool>(false);
    progress.setCancelHandler([&] {
        canceled->store(true);
        progress.setLabelText(QStringLiteral("正在取消，请稍候…"));
    });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, &progress,
                     [canceled] { canceled->store(true); });

    MaiSqliteStoreOpenOptions options;
    options.isCanceled = [canceled] { return canceled->load(); };
    // The worker owns no widgets. Phase updates are queued to the GUI thread;
    // cancellation text wins over any progress already in the event queue.
    options.progress = [&progress, canceled](const std::string& phase) {
        const bool migrating = phase.rfind("migration", 0) == 0 || phase == "migrating";
        QMetaObject::invokeMethod(&progress, [&progress, canceled, migrating] {
            if (!canceled->load()) progress.setLabelText(migrating
                ? QStringLiteral("正在整理本地会话，请稍候…")
                : QStringLiteral("正在准备本地会话…"));
        }, Qt::QueuedConnection);
    };
    QFutureWatcher<std::shared_ptr<Result>> watcher;
    QEventLoop loop;
    QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    QTimer delay;
    delay.setSingleShot(true);
    QObject::connect(&delay, &QTimer::timeout, &progress, [&] {
        if (!watcher.isFinished()) progress.show();
    });
    watcher.setFuture(QtConcurrent::run([databasePath, opener = std::move(opener), options, canceled] {
        auto result = std::make_shared<Result>();
        auto opened = opener(databasePath, options);
        if (!opened) {
            result->error = opened.error().code() == MaiErrorCode::Busy
                                ? QStringLiteral(
                                      "该账号的本地会话库仍被其他App占用。请先退出旧版或另一份MaiCh"
                                      "at，再重试。")
                                : QString::fromUtf8(opened.error().message().c_str());
            result->canceled = opened.error().code() == MaiErrorCode::Canceled;
        } else if (!opened.value()) {
            result->error = QStringLiteral("本地会话未能打开。");
        } else if (canceled->load()) {
            // A cancel racing the final ready boundary still prevents startup.
            result->canceled = true;
        } else {
            result->store = std::move(opened.value());
        }
        return result;
    }));
    delay.start(qMax(0, progressDelayMs));
    if (!watcher.isFinished()) loop.exec();
    // aboutToQuit may end nested event loops. Keep borrowed callbacks alive
    // until the worker observes cancellation and reaches its safe boundary.
    watcher.waitForFinished();
    delay.stop();
    progress.hide();
    return std::move(*watcher.result());
}

DesktopMessageStorageResult prepareDesktopMessageStorage(const QString& path, QWidget* parent) {
    return prepareStorage<DesktopMessageStorageResult>(path, parent,
        [](const QString& file, const MaiSqliteStoreOpenOptions& options)
            -> MaiResult<std::unique_ptr<LocalMessageDatabase>> {
            if (options.isCanceled())
                return MaiError::make(MaiErrorCode::Canceled, "Startup storage preparation was canceled");
            auto messages = std::make_unique<LocalMessageDatabase>(file);
            if (!messages->isOpen())
                return MaiError::make(MaiErrorCode::Internal, "Local IM history could not be opened or migrated");
            return messages;
        }, 200);
}

DesktopAgentStoragePreparationResult prepareDesktopAgentStorage(
    const QString& databasePath, QWidget* parent, DesktopAgentStorageOpener opener, int progressDelayMs) {
    if (!opener)
        opener = [](const QString& path, const MaiSqliteStoreOpenOptions& options)
            -> MaiResult<std::unique_ptr<MaiSessionStore>> {
            const auto selected = maiCurrentSessionDatabasePath(path.toStdString());
            if (!selected) return selected.error();
            // Only the current store participates in ownership checks. A legacy App may keep
            // its separate old database open; it is not a source for this startup.
            const auto inUse = checkDesktopSessionDatabaseUse(MaiFilePath::fromUtf8(selected.value()));
            if (inUse) return inUse;
            return makeMaiCurrentSessionStore(path.toStdString(), options);
        };
    return prepareStorage<DesktopAgentStoragePreparationResult>(databasePath, parent, std::move(opener), progressDelayMs);
}
