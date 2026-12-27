// Desktop projection of MaiAppStorage. Enumeration and removal stay in the
// shared core. The modal only submits a frozen preview after confirmation.
#include "ui/DesktopStorageDialog.h"
#include "ui/AppMessageDialog.h"
#include "ui/UiZoom.h"
#include "MaiAppStorage.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <optional>
#include <utility>
#include <QPointer>
#include <QPushButton>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <limits>

namespace {
using Target = MaiAppStorageTarget;
QString sizeText(quint64 bytes) {
    return QLocale().formattedDataSize(qint64(qMin<quint64>(bytes, std::numeric_limits<qint64>::max())),
                                       1, QLocale::DataSizeSIFormat);
}

QString nameFor(const std::string& target) {
    if (target == "temporary") return QObject::tr("临时文件");
    if (target == "cache") return QObject::tr("缓存");
    return QObject::tr("创作工作区");
}
QColor tint(const std::string& target) {
    if (target == "temporary") return QColor("#e58b21");
    if (target == "cache") return QColor("#13a59b");
    return QColor("#4388e6");
}

class UsageBar final : public QWidget {
public:
    std::vector<MaiAppStorageSummary> data;
    explicit UsageBar(QWidget* parent) : QWidget(parent) { setFixedHeight(UiZoom::s(10)); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath clip;
        clip.addRoundedRect(rect(), height()/2., height()/2.);
        p.setClipPath(clip);
        p.fillRect(rect(), palette().midlight());
        double total = 0, offset = 0;
        for (const auto& r : data) total += r.bytes;
        if (total == 0) return;
        for (const auto& r : data) {
            const double next = offset + r.bytes;
            p.fillRect(QRectF(width()*offset/total, 0, width()*r.bytes/total, height()), tint(r.target));
            offset = next;
        }
    }
};
} // namespace

struct DesktopStorageDialog::Worker {
    Roots roots;
    std::atomic<bool> cancelled{false};
    std::string session = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    std::unique_ptr<MaiAppStorage> service;
    std::string previewId;
    MaiAppStorageContext context() const {
        MaiAppStorageContext ctx;
        ctx.sessionId = session;
        ctx.cancel = &cancelled;
        return ctx;
    }
    // Only one operation at a time per dialog. Do not admit the OS temporary
    // root, symlinks, nested directories or unbounded workspace selections.
    std::optional<MaiAppStoragePreview> scan(const QString& target) {
        previewId.clear();
        if (!service) {
            for (const auto& path : {roots.temporary, roots.cache, roots.workspace}) {
                if (path.isEmpty() || !QDir::isAbsolutePath(path) || QFileInfo(path).isSymLink() ||
                    !QDir().mkpath(path)) return {};
            }
            service = std::make_unique<MaiAppStorage>(MaiAppStoragePaths{
                roots.temporary.toStdString(), roots.cache.toStdString(), roots.workspace.toStdString()});
        }
        MaiAppStorageSelection selection;
        if (target == "temporary") selection.target = Target::Temporary;
        else if (target == "cache") selection.target = Target::Cache;
        else if (!target.isEmpty() && target != "app") return {};
        auto result = service->preview(selection, context());
        if (!result) return {};
        auto& plan = result.value();
        // App selection excludes workspace files. Also enforce the UI's
        // allowlist on the exact set handed back for confirmation.
        if (std::any_of(plan.candidates.begin(), plan.candidates.end(), [](const auto& file) {
            return file.target != "temporary" && file.target != "cache";
        })) return {};
        if (!target.isEmpty()) previewId = plan.id;
        return std::move(plan);
    }
    QString cleanup() {
        const auto id = std::exchange(previewId, {});
        if (!service || id.empty() || cancelled) return {};
        const auto result = service->cleanup(id, context());
        if (!result) return QObject::tr("清理未完成，请重新预览。");
        return QObject::tr("已释放 %1，跳过 %2 个文件").arg(sizeText(result.value().reclaimedBytes))
                .arg(qulonglong(result.value().skippedFiles));
    }
};

DesktopStorageDialog::DesktopStorageDialog(Roots roots, std::function<bool()> current, QWidget* parent)
    : QDialog(parent), worker_(std::make_shared<Worker>()), isCurrent_(std::move(current)) {
    worker_->roots = std::move(roots);
    setObjectName("desktopStorage");
    setWindowTitle(tr("存储空间"));
    setWindowModality(Qt::WindowModal);
    setMinimumWidth(UiZoom::s(440));
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(24, 22, 24, 20);
    box->setSpacing(14);
    auto* summary = new QHBoxLayout;
    summary->addWidget(new QLabel(tr("预计可清理"), this));
    summary->addStretch();
    refresh_ = new QPushButton(tr("刷新"), this);
    refresh_->setAutoDefault(false);
    summary->addWidget(refresh_);
    box->addLayout(summary);
    estimate_ = new QLabel("—", this);
    estimate_->setObjectName("storageEstimate");
    UiZoom::setStyle(estimate_, "font-size: @title; font-weight: 600;");
    box->addWidget(estimate_);
    preview_ = new QPushButton(tr("预览清理"), this);
    preview_->setObjectName("storagePreview");
    preview_->setMinimumHeight(UiZoom::s(36));
    preview_->setAutoDefault(false);
    box->addWidget(preview_);
    total_ = new QLabel(this);
    box->addWidget(total_);
    rows_ = new QWidget(this);
    box->addWidget(rows_);
    auto* rules = new QPushButton(tr("清理规则"), this);
    rules->setCheckable(true);
    rules->setAutoDefault(false);
    rules->setObjectName("storageRules");
    auto* text = new QLabel(tr("只清理至少 24 小时未修改的临时文件和缓存。聊天记录、受保护的模型和创作工作区均保留。"), this);
    text->setWordWrap(true);
    text->hide();
    connect(rules, &QPushButton::toggled, text, &QWidget::setVisible);
    notice_ = new QLabel(this);
    notice_->setWordWrap(true);
    notice_->hide();
    box->addWidget(notice_);
    box->addWidget(text);
    auto* footer = new QHBoxLayout;
    footer->addWidget(rules);
    footer->addStretch();
    auto* close = new QPushButton(tr("关闭"), this);
    footer->addWidget(close);
    box->addLayout(footer);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(refresh_, &QPushButton::clicked, this, [this] { scan(); });
    connect(preview_, &QPushButton::clicked, this, [this] { scan("app"); });
    connect(this, &QDialog::finished, this, [this] { worker_->cancelled = true; });
    scan();
}

DesktopStorageDialog::~DesktopStorageDialog() { worker_->cancelled = true; }

void DesktopStorageDialog::setBusy(bool busy) {
    busy_ = busy;
    refresh_->setEnabled(!busy);
    preview_->setEnabled(!busy);
    rows_->setEnabled(!busy);
}

void DesktopStorageDialog::scan(const QString& target) {
    if (busy_ || !isCurrent_() || worker_->cancelled) return;
    setBusy(true);
    auto* watcher = new QFutureWatcher<std::optional<MaiAppStoragePreview>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, target] {
        watcher->deleteLater();
        if (worker_->cancelled || !isCurrent_()) { reject(); return; }
        auto result = watcher->result();
        setBusy(false);
        if (!result) {
            notice_->setText(tr("读取存储空间失败，请刷新重试。"));
            notice_->show();
            preview_->setEnabled(false);
            rows_->setEnabled(false);
            return;
        }
        auto& plan = *result;
        if (!target.isEmpty()) {
            if (plan.candidates.empty()) {
                notice_->setText(tr("暂无可清理项"));
                notice_->show();
                return;
            }
            QPointer<DesktopStorageDialog> guard(this);
            const auto message = tr("本次可释放 %1，删除后无法恢复。").arg(sizeText(plan.candidateBytes)) +
                (plan.limited ? tr("仅处理预览中的文件。") : QString());
            const auto action = tr("清理 %1 个文件").arg(qulonglong(plan.candidates.size()));
            if (AppMessageDialog::confirm(this, tr("确认清理？"), message, action, true) &&
                guard && !worker_->cancelled && isCurrent_()) clean();
            return;
        }
        auto& entries = plan.summaries;
        std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.bytes > b.bytes; });
        quint64 total = 0, eligible = 0;
        auto* content = new QWidget(this);
        auto* layout = new QVBoxLayout(content);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(10);
        auto* bar = new UsageBar(content);
        bar->data = entries;
        layout->addWidget(bar);
        for (const auto& entry : entries) {
            const bool allowed = entry.target == "temporary" || entry.target == "cache";
            total += entry.bytes;
            if (allowed) eligible += entry.eligibleBytes;
            auto* row = new QHBoxLayout;
            auto* dot = new QLabel("●", content);
            dot->setStyleSheet(QString("color:%1;").arg(tint(entry.target).name()));
            row->addWidget(dot);
            row->addWidget(new QLabel(nameFor(entry.target), content));
            row->addStretch();
            row->addWidget(new QLabel(sizeText(entry.bytes), content));
            if (allowed) {
                auto* button = new QPushButton(tr("清理"), content);
                const auto key = QString::fromStdString(entry.target);
                button->setObjectName("storageClean-" + key);
                button->setAutoDefault(false);
                button->setEnabled(entry.eligibleFiles > 0);
                button->setToolTip(tr("可清理 %1").arg(sizeText(entry.eligibleBytes)));
                connect(button, &QPushButton::clicked, this, [this, key] { scan(key); });
                row->addWidget(button);
            } else {
                row->addWidget(new QLabel(tr("仅统计"), content));
            }
            layout->addLayout(row);
        }
        delete this->layout()->replaceWidget(rows_, content);
        delete rows_;
        rows_ = content;
        content->show();
        total_->setText(tr("分类占用   %1").arg(sizeText(total)));
        estimate_->setText(sizeText(eligible));
        preview_->setEnabled(eligible > 0);
        if (plan.limited || std::any_of(entries.begin(), entries.end(), [](const auto& r){ return r.truncated; })) {
            notice_->setText(tr("本次预览仅涵盖部分文件。"));
            notice_->show();
        }
        adjustSize();
    });
    watcher->setFuture(QtConcurrent::run([worker = worker_, target] { return worker->scan(target); }));
}

void DesktopStorageDialog::clean() {
    setBusy(true);
    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        watcher->deleteLater();
        if (worker_->cancelled || !isCurrent_()) { reject(); return; }
        notice_->setText(watcher->result());
        notice_->show();
        setBusy(false);
        scan();
    });
    watcher->setFuture(QtConcurrent::run([worker = worker_] { return worker->cleanup(); }));
}
