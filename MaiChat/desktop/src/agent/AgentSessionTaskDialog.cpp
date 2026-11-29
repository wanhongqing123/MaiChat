#include "agent/AgentSessionTaskDialog.h"

#include <QDateTimeEdit>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStringDecoder>
#include <QTextEdit>
#include <QComboBox>
#include <QUuid>
#include <QVBoxLayout>

#include "ui/UiZoom.h"

namespace {
QString taskStatus(const QString& state) {
    if (state == QStringLiteral("scheduled")) return QStringLiteral("待执行");
    if (state == QStringLiteral("started")) return QStringLiteral("执行中");
    if (state == QStringLiteral("completed")) return QStringLiteral("已完成");
    if (state == QStringLiteral("failed")) return QStringLiteral("失败");
    if (state == QStringLiteral("canceled")) return QStringLiteral("已取消");
    if (state == QStringLiteral("missed")) return QStringLiteral("已错过");
    if (state == QStringLiteral("uncertain")) return QStringLiteral("执行结果待确认");
    return QStringLiteral("状态未知");
}

QString timeText(qint64 value) {
    return value > 0
               ? QDateTime::fromMSecsSinceEpoch(value).toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
               : QStringLiteral("未提供");
}

QString repeatText(qint64 seconds) {
    if (seconds == 0) return QStringLiteral("一次性");
    if (seconds % 86400 == 0) return QStringLiteral("每 %1 天").arg(seconds / 86400);
    if (seconds % 3600 == 0) return QStringLiteral("每 %1 小时").arg(seconds / 3600);
    if (seconds % 60 == 0) return QStringLiteral("每 %1 分钟").arg(seconds / 60);
    return QStringLiteral("每 %1 秒").arg(seconds);
}
}  // namespace

struct AgentSessionTaskDialog::Runtime {
    Request request;
    QStackedWidget* pages = nullptr;
    QListWidget* list = nullptr;
    QLabel* error = nullptr;
    QLabel* listInfo = nullptr;
    QPushButton* edit = nullptr;
    QPushButton* cancel = nullptr;
    QPushButton* more = nullptr;
    QPushButton* create = nullptr;
    QPushButton* refresh = nullptr;
    QLineEdit* title = nullptr;
    QTextEdit* instruction = nullptr;
    QDateTimeEdit* due = nullptr;
    QComboBox* unit = nullptr;
    QSpinBox* interval = nullptr;
    QPushButton* save = nullptr;
    QLabel* readState = nullptr;
    QJsonObject editing;
    QJsonObject retryRequest;
    QByteArray instructionBytes;
    QString displayedInstruction;
    qint64 instructionTotal = -1;
    qint64 revision = 0;
    qint64 nextOffset = 0;
    quint64 generation = 0;
    bool loaded = false;
    bool busy = false;
    bool shown = false;
};

AgentSessionTaskDialog::AgentSessionTaskDialog(const QString& ownerTitle, Request request, QWidget* parent)
    : QDialog(parent), runtime_(std::make_unique<Runtime>()) {
    runtime_->request = std::move(request);
    setObjectName(QStringLiteral("agentSessionTaskDialog"));
    setWindowTitle(QStringLiteral("定时任务 · %1").arg(ownerTitle));
    resize(UiZoom::s(640), UiZoom::s(560));
    auto* root = new QVBoxLayout(this);
    auto* boundary = new QLabel(
        QStringLiteral("任务在会话所属设备执行，沿用该会话的模型与审批策略，可能消耗模型额度。"
                       "需 MaiChat 保持运行、设备唤醒且在线；关闭或系统挂起时不能保证准时执行。时间按本机时区显示。"),
        this);
    boundary->setWordWrap(true);
    root->addWidget(boundary);
    runtime_->pages = new QStackedWidget(this);
    root->addWidget(runtime_->pages, 1);
    auto* listPage = new QWidget(this);
    auto* column = new QVBoxLayout(listPage);
    column->setContentsMargins(0, 0, 0, 0);
    runtime_->listInfo = new QLabel(QStringLiteral("打开后读取所属会话的任务。"), listPage);
    runtime_->listInfo->setWordWrap(true);
    column->addWidget(runtime_->listInfo);
    runtime_->list = new QListWidget(listPage);
    runtime_->list->setObjectName(QStringLiteral("agentScheduledTaskList"));
    runtime_->list->setWordWrap(true);
    column->addWidget(runtime_->list, 1);
    auto* actions = new QHBoxLayout;
    auto* create = new QPushButton(QStringLiteral("新建任务"), listPage);
    runtime_->create = create;
    create->setObjectName(QStringLiteral("agentScheduledTaskNew"));
    runtime_->edit = new QPushButton(QStringLiteral("查看 / 修改"), listPage);
    runtime_->cancel = new QPushButton(QStringLiteral("取消任务"), listPage);
    auto* refresh = new QPushButton(QStringLiteral("刷新"), listPage);
    runtime_->refresh = refresh;
    runtime_->more = new QPushButton(QStringLiteral("加载更多"), listPage);
    for (auto* button : {create, runtime_->edit, runtime_->cancel, refresh, runtime_->more}) actions->addWidget(button);
    column->addLayout(actions);
    runtime_->pages->addWidget(listPage);

    auto* editor = new QWidget(this);
    auto* editorColumn = new QVBoxLayout(editor);
    editorColumn->setContentsMargins(0, 0, 0, 0);
    auto* form = new QFormLayout;
    runtime_->title = new QLineEdit(editor);
    runtime_->title->setObjectName(QStringLiteral("agentScheduledTaskTitle"));
    // 存储允许 240 个 UTF-8 字节。先完整显示合法长标题，保存时再做字节检查，
    // 否则仅改间隔也会把控件自动截断误判为用户编辑，覆盖原题目。
    runtime_->title->setMaxLength(240);
    form->addRow(QStringLiteral("任务标题"), runtime_->title);
    runtime_->due = new QDateTimeEdit(editor);
    runtime_->due->setObjectName(QStringLiteral("agentScheduledTaskTime"));
    runtime_->due->setCalendarPopup(true);
    runtime_->due->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    form->addRow(QStringLiteral("下次执行"), runtime_->due);
    auto* repeat = new QHBoxLayout;
    runtime_->interval = new QSpinBox(editor);
    runtime_->interval->setObjectName(QStringLiteral("agentScheduledTaskInterval"));
    runtime_->interval->setRange(1, 31'622'400);
    runtime_->unit = new QComboBox(editor);
    runtime_->unit->setObjectName(QStringLiteral("agentScheduledTaskRepeatUnit"));
    runtime_->unit->addItem(QStringLiteral("不重复"), 0);
    runtime_->unit->addItem(QStringLiteral("秒"), 1);
    runtime_->unit->addItem(QStringLiteral("分钟"), 60);
    runtime_->unit->addItem(QStringLiteral("小时"), 3600);
    runtime_->unit->addItem(QStringLiteral("天"), 86400);
    repeat->addWidget(runtime_->interval);
    repeat->addWidget(runtime_->unit);
    form->addRow(QStringLiteral("固定重复间隔"), repeat);
    editorColumn->addLayout(form);
    runtime_->readState = new QLabel(editor);
    runtime_->readState->setWordWrap(true);
    editorColumn->addWidget(runtime_->readState);
    runtime_->instruction = new QTextEdit(editor);
    runtime_->instruction->setObjectName(QStringLiteral("agentScheduledTaskInstruction"));
    runtime_->instruction->setAcceptRichText(false);
    runtime_->instruction->setPlaceholderText(QStringLiteral("到期后交给 Agent 执行的完整任务说明"));
    editorColumn->addWidget(runtime_->instruction, 1);
    auto* editorActions = new QHBoxLayout;
    auto* back = new QPushButton(QStringLiteral("返回列表"), editor);
    runtime_->save = new QPushButton(QStringLiteral("保存任务"), editor);
    runtime_->save->setObjectName(QStringLiteral("agentScheduledTaskSave"));
    editorActions->addWidget(back);
    editorActions->addStretch(1);
    editorActions->addWidget(runtime_->save);
    editorColumn->addLayout(editorActions);
    runtime_->pages->addWidget(editor);
    runtime_->error = new QLabel(this);
    runtime_->error->setObjectName(QStringLiteral("agentScheduledTaskError"));
    runtime_->error->setTextFormat(Qt::PlainText);
    runtime_->error->setWordWrap(true);
    runtime_->error->setStyleSheet(QStringLiteral("color:#b42318;"));
    root->addWidget(runtime_->error);
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, this);
    close->button(QDialogButtonBox::Close)->setText(QStringLiteral("关闭"));
    connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(close);
    connect(create, &QPushButton::clicked, this, [this] { showEditor(); });
    connect(runtime_->edit, &QPushButton::clicked, this, [this] {
        if (auto* item = runtime_->list->currentItem()) showEditor(item->data(Qt::UserRole).toJsonObject());
    });
    connect(runtime_->list, &QListWidget::currentRowChanged, this, [this] { updateSelection(); });
    connect(runtime_->cancel, &QPushButton::clicked, this, &AgentSessionTaskDialog::cancelTask);
    connect(refresh, &QPushButton::clicked, this, [this] { loadList(); });
    connect(runtime_->more, &QPushButton::clicked, this, [this] { loadList(true); });
    connect(back, &QPushButton::clicked, this, [this] { loadList(); });
    connect(runtime_->save, &QPushButton::clicked, this, &AgentSessionTaskDialog::saveTask);
    connect(runtime_->unit, &QComboBox::currentIndexChanged, this,
            [this] { runtime_->interval->setEnabled(!runtime_->busy && runtime_->unit->currentData().toInt() != 0); });
    updateSelection();
    runtime_->create->setEnabled(false);
    runtime_->refresh->setEnabled(false);
    runtime_->more->hide();
}

AgentSessionTaskDialog::~AgentSessionTaskDialog() = default;

void AgentSessionTaskDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (runtime_->shown) return;
    // 构造阶段不发请求；即使实例先创建、稍后才显示，也会在实际打开后读取。
    QMetaObject::invokeMethod(
        this,
        [this] {
            if (isVisible() && !runtime_->shown) {
                runtime_->shown = true;
                loadList();
            }
        },
        Qt::QueuedConnection);
}

void AgentSessionTaskDialog::setError(const QString& error) {
    runtime_->error->setText(error);
}

void AgentSessionTaskDialog::send(QJsonObject request, Completion completion) {
    if (!runtime_->request) {
        completion({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("任务管理通道不可用")}});
        return;
    }
    if (!request.contains(QStringLiteral("requestId")))
        request.insert(QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    QPointer<AgentSessionTaskDialog> guard(this);
    runtime_->request(request, [guard, completion = std::move(completion)](const QJsonObject& result) {
        if (guard && guard->isVisible()) completion(result);
    });
}

void AgentSessionTaskDialog::loadList(bool append) {
    if (runtime_->busy) return;
    const auto generation = ++runtime_->generation;
    runtime_->pages->setCurrentIndex(0);
    setError({});
    runtime_->busy = true;
    runtime_->listInfo->setText(QStringLiteral("正在读取任务…"));
    updateSelection();
    send(
        {{QStringLiteral("action"), QStringLiteral("session_task_list")},
         {QStringLiteral("offset"), append ? runtime_->nextOffset : 0},
         {QStringLiteral("limit"), 10}},
        [this, append, generation](const QJsonObject& result) {
            if (generation != runtime_->generation) return;
            runtime_->busy = false;
            if (!result.value(QStringLiteral("ok")).toBool()) {
                setError(result.value(QStringLiteral("error")).toString(QStringLiteral("读取任务失败")));
                runtime_->listInfo->setText(QStringLiteral("读取未完成，可重新刷新。"));
                updateSelection();
                return;
            }
            if (!result.value(QStringLiteral("tasks")).isArray()) {
                setError(QStringLiteral("所属设备未返回完整任务列表，请检查版本后重试。"));
                updateSelection();
                return;
            }
            if (!append) runtime_->list->clear();
            for (const auto& value : result.value(QStringLiteral("tasks")).toArray()) {
                const auto task = value.toObject();
                QListWidgetItem* item = nullptr;
                for (int index = 0; index < runtime_->list->count(); ++index) {
                    auto* existing = runtime_->list->item(index);
                    if (existing->data(Qt::UserRole).toJsonObject().value(QStringLiteral("task_id")) ==
                        task.value(QStringLiteral("task_id"))) {
                        item = existing;
                        break;
                    }
                }
                if (!item) item = new QListWidgetItem(runtime_->list);
                QString text = QStringLiteral("%1  ·  %2\n%3  ·  %4")
                                   .arg(task.value(QStringLiteral("title")).toString(),
                                        taskStatus(task.value(QStringLiteral("status")).toString()),
                                        timeText(task.value(QStringLiteral("execute_at_utc_ms")).toInteger()),
                                        repeatText(task.value(QStringLiteral("repeat_interval_seconds")).toInteger()));
                const auto last = task.value(QStringLiteral("last_outcome")).toString();
                if (!last.isEmpty())
                    text += QStringLiteral("\n上次：%1 · %2")
                                .arg(taskStatus(last),
                                     timeText(task.value(QStringLiteral("last_finished_at_utc_ms")).toInteger()));
                if (!task.value(QStringLiteral("error")).toString().isEmpty())
                    text += QStringLiteral("\n") + task.value(QStringLiteral("error")).toString();
                item->setText(text);
                item->setData(Qt::UserRole, task);
            }
            runtime_->nextOffset = result.value(QStringLiteral("next_offset")).toInteger();
            runtime_->more->setVisible(result.value(QStringLiteral("has_more")).toBool());
            runtime_->listInfo->setText(runtime_->list->count() == 0
                                            ? QStringLiteral("此会话尚无定时任务。点击“新建任务”添加。")
                                            : QStringLiteral("已显示 %1 项。可查看完整说明；仅待执行任务可修改或取消。")
                                                  .arg(runtime_->list->count()));
            updateSelection();
        });
}

void AgentSessionTaskDialog::updateSelection() {
    runtime_->create->setEnabled(!runtime_->busy);
    runtime_->refresh->setEnabled(!runtime_->busy);
    runtime_->more->setEnabled(!runtime_->busy);
    auto* item = runtime_->list->currentItem();
    runtime_->edit->setEnabled(item && !runtime_->busy);
    runtime_->cancel->setEnabled(item && !runtime_->busy &&
                                 item->data(Qt::UserRole).toJsonObject().value(QStringLiteral("status")).toString() ==
                                     QStringLiteral("scheduled"));
}

void AgentSessionTaskDialog::showEditor(const QJsonObject& task) {
    if (runtime_->busy) return;
    const auto generation = ++runtime_->generation;
    runtime_->editing = task;
    runtime_->retryRequest = {};
    runtime_->instructionBytes.clear();
    runtime_->displayedInstruction.clear();
    runtime_->instructionTotal = -1;
    runtime_->revision = task.value(QStringLiteral("revision")).toInteger();
    runtime_->loaded = task.isEmpty();
    runtime_->title->setText(task.value(QStringLiteral("title")).toString());
    runtime_->instruction->clear();
    runtime_->due->setDateTime(
        task.isEmpty() ? QDateTime::currentDateTime().addSecs(300)
                       : QDateTime::fromMSecsSinceEpoch(task.value(QStringLiteral("execute_at_utc_ms")).toInteger()));
    const qint64 seconds = task.value(QStringLiteral("repeat_interval_seconds")).toInteger();
    int unit = 0;
    qint64 count = 1;
    if (seconds > 0) {
        unit = 1;
        count = seconds;
        for (int index = 4; index >= 2; --index)
            if (seconds % runtime_->unit->itemData(index).toInt() == 0) {
                unit = index;
                count = seconds / runtime_->unit->itemData(index).toInt();
                break;
            }
    }
    runtime_->unit->setCurrentIndex(unit);
    runtime_->interval->setValue(int(count));
    const bool writable = task.isEmpty() || task.value(QStringLiteral("status")) == QStringLiteral("scheduled");
    runtime_->title->setReadOnly(!writable);
    runtime_->due->setEnabled(writable);
    runtime_->unit->setEnabled(writable);
    runtime_->interval->setEnabled(writable && unit != 0);
    runtime_->instruction->setReadOnly(!writable || !runtime_->loaded);
    runtime_->save->setEnabled(writable && runtime_->loaded);
    runtime_->readState->setText(task.isEmpty()
                                     ? QStringLiteral("至少间隔60秒，最多366天；固定间隔不会因本次运行较长而顺延。")
                                     : QStringLiteral("正在完整读取任务说明…"));
    runtime_->pages->setCurrentIndex(1);
    setError({});
    if (!task.isEmpty())
        loadInstruction(task.value(QStringLiteral("task_id")).toString(), runtime_->revision, 0, generation);
}

void AgentSessionTaskDialog::loadInstruction(const QString& taskId, qint64 revision, qint64 offset,
                                             quint64 generation) {
    if (generation != runtime_->generation || !isVisible()) return;
    send(
        {{QStringLiteral("action"), QStringLiteral("session_task_get")},
         {QStringLiteral("task_id"), taskId},
         {QStringLiteral("expected_revision"), revision},
         {QStringLiteral("instruction_offset_bytes"), offset},
         {QStringLiteral("instruction_limit_bytes"), 4096}},
        [this, taskId, revision, offset, generation](const QJsonObject& result) {
            if (generation != runtime_->generation) return;
            if (!result.value(QStringLiteral("ok")).toBool()) {
                setError(result.value(QStringLiteral("error"))
                             .toString(QStringLiteral("读取完整说明失败，请返回列表刷新后重试")));
                return;
            }
            const auto task = result.value(QStringLiteral("task")).toObject();
            const auto encoded = result.value(QStringLiteral("instruction_base64")).toString().toLatin1();
            const auto bytes = QByteArray::fromBase64(encoded);
            const auto total = result.value(QStringLiteral("instruction_total_bytes")).toInteger(-1);
            const auto next = result.value(QStringLiteral("next_offset_bytes")).toInteger(-1);
            const bool complete = result.value(QStringLiteral("complete")).toBool();
            const qint64 consumed = offset + bytes.size();
            if (task.value(QStringLiteral("task_id")).toString() != taskId ||
                task.value(QStringLiteral("revision")).toInteger() != revision || bytes.toBase64() != encoded ||
                bytes.size() > 4096 || total < 0 || total > 16384 || consumed > total ||
                (complete ? (next != 0 || consumed != total) : (next != consumed || next <= offset || next >= total)) ||
                runtime_->instructionBytes.size() != offset ||
                (runtime_->instructionTotal >= 0 && runtime_->instructionTotal != total)) {
                setError(QStringLiteral("任务说明已变化或读取不完整，请返回列表重新读取。"));
                return;
            }
            runtime_->instructionTotal = total;
            runtime_->instructionBytes += bytes;
            if (!complete) {
                QMetaObject::invokeMethod(
                    this,
                    [this, taskId, revision, next, generation] { loadInstruction(taskId, revision, next, generation); },
                    Qt::QueuedConnection);
                return;
            }
            QStringDecoder decoder(QStringDecoder::Utf8);
            const QString text = decoder(runtime_->instructionBytes);
            if (decoder.hasError()) {
                setError(QStringLiteral("原任务说明的编码无法完整读取，未覆盖原文。"));
                return;
            }
            runtime_->loaded = true;
            runtime_->editing = task;
            runtime_->instruction->setPlainText(text);
            runtime_->displayedInstruction = runtime_->instruction->toPlainText();
            const bool writable = runtime_->editing.value(QStringLiteral("status")) == QStringLiteral("scheduled");
            runtime_->title->setReadOnly(!writable);
            runtime_->due->setEnabled(writable);
            runtime_->unit->setEnabled(writable);
            runtime_->interval->setEnabled(writable && runtime_->unit->currentData().toInt() != 0);
            runtime_->instruction->setReadOnly(!writable);
            runtime_->save->setEnabled(writable);
            runtime_->readState->setText(writable
                                             ? QStringLiteral("说明已完整读取；若任务被其他操作修改，保存时会提示。")
                                             : QStringLiteral("此任务已开始或结束，仅供查看。"));
        });
}

void AgentSessionTaskDialog::saveTask() {
    if (runtime_->busy || !runtime_->loaded) return;
    const auto title = runtime_->title->text().trimmed();
    const auto instruction = runtime_->instruction->toPlainText();
    const qint64 repeat = qint64(runtime_->interval->value()) * runtime_->unit->currentData().toInt();
    const qint64 when = runtime_->due->dateTime().toMSecsSinceEpoch();
    const bool creating = runtime_->editing.isEmpty();
    const bool titleChanged =
        creating || runtime_->title->text() != runtime_->editing.value(QStringLiteral("title")).toString();
    const bool instructionChanged = creating || instruction != runtime_->displayedInstruction;
    const bool timeChanged =
        creating || when != runtime_->editing.value(QStringLiteral("execute_at_utc_ms")).toInteger();
    const bool repeatChanged =
        creating || repeat != runtime_->editing.value(QStringLiteral("repeat_interval_seconds")).toInteger();
    if ((titleChanged && (title.isEmpty() || title.toUtf8().size() > 240)) ||
        (instructionChanged && (instruction.trimmed().isEmpty() || instruction.toUtf8().size() > 16384))) {
        setError(QStringLiteral("请填写简短标题及完整任务说明；任务说明过长时请先精简。"));
        return;
    }
    if ((timeChanged && (when <= QDateTime::currentMSecsSinceEpoch() + 1000 ||
                         when > QDateTime::currentMSecsSinceEpoch() + 366LL * 86400000)) ||
        (repeatChanged && repeat != 0 && (repeat < 60 || repeat > 31622400))) {
        setError(QStringLiteral("请选择未来366天内的执行时间；重复间隔至少60秒、最多366天。"));
        return;
    }
    if (!titleChanged && !instructionChanged && !timeChanged && !repeatChanged) {
        loadList();
        return;
    }
    QJsonObject request{{QStringLiteral("action"),
                         creating ? QStringLiteral("session_task_create") : QStringLiteral("session_task_update")}};
    if (titleChanged) request.insert(QStringLiteral("title"), title);
    // QTextEdit 会把 CRLF 规范化；未编辑的完整原文必须省略，不覆盖库中的源字节。
    if (instructionChanged) request.insert(QStringLiteral("instruction"), instruction);
    if (timeChanged) request.insert(QStringLiteral("execute_at_utc_ms"), when);
    if (repeatChanged) request.insert(QStringLiteral("repeat_interval_seconds"), repeat);
    if (!creating) {
        request.insert(QStringLiteral("task_id"), runtime_->editing.value(QStringLiteral("task_id")));
        request.insert(QStringLiteral("expected_revision"), runtime_->revision);
    }
    auto previous = runtime_->retryRequest;
    previous.remove(QStringLiteral("requestId"));
    if (previous != request) {
        request.insert(QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces));
        runtime_->retryRequest = request;
    }
    runtime_->busy = true;
    updateSelection();
    runtime_->save->setEnabled(false);
    runtime_->title->setEnabled(false);
    runtime_->instruction->setEnabled(false);
    runtime_->due->setEnabled(false);
    runtime_->unit->setEnabled(false);
    runtime_->interval->setEnabled(false);
    setError({});
    send(runtime_->retryRequest, [this](const QJsonObject& result) {
        runtime_->busy = false;
        runtime_->title->setEnabled(true);
        runtime_->instruction->setEnabled(true);
        runtime_->due->setEnabled(true);
        runtime_->unit->setEnabled(true);
        runtime_->interval->setEnabled(runtime_->unit->currentData().toInt() != 0);
        runtime_->save->setEnabled(true);
        if (!result.value(QStringLiteral("ok")).toBool()) {
            setError(result.value(QStringLiteral("error"))
                         .toString(QStringLiteral("未确认保存结果，原草稿保留，可重试相同请求。")));
            return;
        }
        runtime_->retryRequest = {};
        loadList();
    });
}

void AgentSessionTaskDialog::cancelTask() {
    auto* item = runtime_->list->currentItem();
    if (!item || runtime_->busy) return;
    const auto task = item->data(Qt::UserRole).toJsonObject();
    if (task.value(QStringLiteral("status")) != QStringLiteral("scheduled")) return;
    runtime_->busy = true;
    send({{QStringLiteral("action"), QStringLiteral("session_task_cancel")},
          {QStringLiteral("task_id"), task.value(QStringLiteral("task_id"))}},
         [this](const QJsonObject& result) {
             runtime_->busy = false;
             if (!result.value(QStringLiteral("ok")).toBool()) {
                 setError(result.value(QStringLiteral("error")).toString(QStringLiteral("取消任务失败")));
                 updateSelection();
                 return;
             }
             loadList();
         });
}
