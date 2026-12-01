#include "ui/UiPalette.h"
#include "agent/AgentSessionTaskDialog.h"

#include <QDateTimeEdit>
#include <QCalendarWidget>
#include <QApplication>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QScreen>
#include <QScrollArea>
#include <QHideEvent>
#include <QTimeZone>
#include <QWindow>
#include <QStyledItemDelegate>
#include <QStyleOption>
#include <QDialogButtonBox>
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

// Keep the ordinary Qt input behavior while drawing clear, platform-independent
// dropdown/spin cues. Styling the button borders alone otherwise exposes native
// boxed corners, or removes the glyph entirely on some widget styles.
void paintInputCue(QWidget& widget, bool up, qreal verticalFraction) {
    QPainter painter(&widget);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(widget.isEnabled() ? QStringLiteral("#737373") : QStringLiteral("#a3a3a3")),
                        qMax(qreal(1), UiZoom::factor() * 1.3), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    const qreal x = widget.width() - UiZoom::s(12);
    const qreal y = widget.height() * verticalFraction;
    const qreal half = UiZoom::s(3);
    const qreal direction = up ? -1 : 1;
    painter.drawLine(QPointF(x - half, y - direction * half / 2), QPointF(x, y + direction * half / 2));
    painter.drawLine(QPointF(x, y + direction * half / 2), QPointF(x + half, y - direction * half / 2));
}

class TaskDateEdit final : public QDateTimeEdit {
public:
    using QDateTimeEdit::QDateTimeEdit;
protected:
    void paintEvent(QPaintEvent* event) override {
        QDateTimeEdit::paintEvent(event);
        paintInputCue(*this, false, 0.5);
    }
};

class TaskRepeatBox final : public QComboBox {
public:
    using QComboBox::QComboBox;
protected:
    void paintEvent(QPaintEvent* event) override {
        QComboBox::paintEvent(event);
        paintInputCue(*this, false, 0.5);
    }
};

class TaskIntervalSpin final : public QSpinBox {
public:
    using QSpinBox::QSpinBox;
protected:
    void paintEvent(QPaintEvent* event) override {
        QSpinBox::paintEvent(event);
        paintInputCue(*this, true, 0.25);
        paintInputCue(*this, false, 0.75);
    }
};

class TaskList final : public QListWidget {
public:
    using QListWidget::QListWidget;
protected:
    void keyPressEvent(QKeyEvent* event) override {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && currentIndex().isValid()) {
            // Qt's platform list behavior may ignore Return, including after
            // activation. Consume it here so the newly shown editor's default
            // Save button cannot receive the same key event.
            event->accept();
            emit activated(currentIndex());
            return;
        }
        QListWidget::keyPressEvent(event);
    }
};

// Rows are a compact projection of the same typed metadata retained in
// UserRole. Editing and cancellation still use the original complete object.
class TaskRowDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override {
        return QSize(UiZoom::s(300), UiZoom::s(38));
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const auto task = index.data(Qt::UserRole).toJsonObject();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRect row = option.rect.adjusted(UiZoom::s(2), UiZoom::s(2), -UiZoom::s(2), -UiZoom::s(3));
        if (option.state & (QStyle::State_Selected | QStyle::State_MouseOver)) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(UiPalette::resolveColor(QColor(QStringLiteral("#f5f5f5"))));
            painter->drawRoundedRect(row, UiZoom::s(10), UiZoom::s(10));
        }
        const QRect body = row.adjusted(UiZoom::s(8), 0, -UiZoom::s(8), 0);
        const int radius = UiZoom::s(7);
        const QPoint center(body.left() + radius, body.center().y());
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(UiPalette::secondary(), UiZoom::s(1)));
        painter->drawEllipse(center, radius, radius);
        painter->drawLine(center, center - QPoint(0, radius / 2));
        painter->drawLine(center, center + QPoint(radius / 2, 0));

        const QString state = task.value(QStringLiteral("status")).toString();
        const auto due = task.value(QStringLiteral("execute_at_utc_ms")).toInteger();
        const auto date = QDateTime::fromMSecsSinceEpoch(due).toLocalTime();
        const auto interval = task.value(QStringLiteral("repeat_interval_seconds")).toInteger();
        QString schedule = taskStatus(state);
        if (state == QStringLiteral("scheduled") && due > 0) {
            if (interval == 86400) schedule = QStringLiteral("每天 %1").arg(date.toString(QStringLiteral("HH:mm")));
            else if (interval > 0) schedule = repeatText(interval) + QStringLiteral(" · ") + date.toString(QStringLiteral("HH:mm"));
            else schedule = date.toString(QStringLiteral("MM-dd HH:mm"));
        }
        QFont timeFont = option.font;
        timeFont.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Metadata));
        painter->setFont(timeFont);
        painter->setPen(state == QStringLiteral("failed") ? UiPalette::danger() : UiPalette::secondary());
        const int timeWidth = painter->fontMetrics().horizontalAdvance(schedule);
        painter->drawText(body, Qt::AlignRight | Qt::AlignVCenter, schedule);
        const QRect titleRect = body.adjusted(2 * radius + UiZoom::s(8), 0, -timeWidth - UiZoom::s(10), 0);
        QFont title = option.font;
        title.setPixelSize(UiZoom::textPixels(UiZoom::TextRole::Detail));
        painter->setFont(title);
        painter->setPen(UiPalette::text());
        painter->drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(task.value(QStringLiteral("title")).toString(),
                                                           Qt::ElideRight, titleRect.width()));
        painter->restore();
    }
};
}  // namespace

struct AgentSessionTaskDialog::Runtime {
    Request request;
    QFrame* surface = nullptr;
    QStackedWidget* pages = nullptr;
    QListWidget* list = nullptr;
    QLabel* error = nullptr;
    QLabel* listInfo = nullptr;
    QPushButton* cancel = nullptr;
    QPushButton* more = nullptr;
    QPushButton* refresh = nullptr;
    QLineEdit* title = nullptr;
    QTextEdit* instruction = nullptr;
    QDateTimeEdit* due = nullptr;
    QComboBox* unit = nullptr;
    QSpinBox* interval = nullptr;
    QPushButton* save = nullptr;
    QLabel* readState = nullptr;
    QLabel* heading = nullptr;
    QLabel* detailInfo = nullptr;
    QWidget* editorActions = nullptr;
    QWidget* cancelConfirmation = nullptr;
    QPushButton* advanced = nullptr;
    QWidget* advancedPanel = nullptr;
    QLabel* repeatPrefix = nullptr;
    QPointer<QWidget> shade;
    QPointer<QWidget> anchor;
    QJsonObject cancelCandidate;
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
    : QDialog(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint),
      runtime_(std::make_unique<Runtime>()) {
    runtime_->request = std::move(request);
    setObjectName(QStringLiteral("agentSessionTaskDialog"));
    setWindowTitle(QStringLiteral("定时任务 · %1").arg(ownerTitle));
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowModality(Qt::NonModal);
    UiZoom::setFont(this, UiZoom::TextRole::Detail, font());
    // Reserve transparent margins around the painted card, so the soft shadow
    // is inside the tool window rather than clipped by its native rectangle.
    auto* carrier = new QVBoxLayout(this);
    carrier->setSpacing(0);
    runtime_->surface = new QFrame(this);
    runtime_->surface->setObjectName(QStringLiteral("agentScheduledTaskPanel"));
    runtime_->surface->setProperty("maichatPopupSurface", true);
    runtime_->surface->setProperty("maichatPopupRole", QStringLiteral("message"));
    runtime_->surface->setProperty("maichatPopupRadiusFactor", 1.25);
    carrier->addWidget(runtime_->surface);
    auto* shadow = new QGraphicsDropShadowEffect(runtime_->surface);
    shadow->setBlurRadius(UiZoom::s(20));
    shadow->setOffset(0, UiZoom::s(5));
    shadow->setColor(QColor(0, 0, 0, 26));
    runtime_->surface->setGraphicsEffect(shadow);
    UiZoom::setStyle(this, QStringLiteral(R"(
        QDialog#agentSessionTaskDialog {background:transparent;border:0;}
        QFrame#agentScheduledTaskPanel {background:#ffffff;border:1px solid #dedede;border-radius:20px;}
        QLabel {background:transparent;border:0;color:#737373;font-family:@font;font-size:@metadata;}
        QLabel#agentScheduledTaskHeading {color:#171717;font-size:@heading3;font-weight:600;}
        QLabel#agentScheduledTaskListHeading {color:#737373;font-size:@metadata;font-weight:400;}
        QListWidget,QScrollArea {background:transparent;border:0;outline:0;}
        QWidget#agentScheduledTaskFields {background:#ffffff;border:0;}
        QFrame#agentScheduledTaskSchedule,QFrame#agentScheduledTaskAdvancedRow {
            background:#ffffff;border:1px solid #dedede;border-radius:12px;}
        QLineEdit#agentScheduledTaskTitle,QTextEdit#agentScheduledTaskInstruction {
            border:1px solid #dedede;border-radius:12px;padding:12px 14px;}
        QLineEdit#agentScheduledTaskTitle {font-size:@body;font-weight:400;}
        QFrame#agentScheduledTaskSchedule QComboBox,QFrame#agentScheduledTaskSchedule QSpinBox,
        QFrame#agentScheduledTaskSchedule QDateTimeEdit {background:transparent;border:0;padding:6px 26px 6px 4px;}
        QPushButton#agentScheduledTaskAdvanced {background:transparent;border:0;color:#737373;text-align:left;padding:6px 0;}
        QPushButton {background:#f5f5f5;border:1px solid transparent;border-radius:8px;
                     color:#404040;padding:7px 12px;font-family:@font;font-size:@detail;}
        QPushButton:hover {background:#f0f0f0;}
        QPushButton:focus {border-color:#b3b3b3;}
        QPushButton:disabled {color:#a3a3a3;}
        QPushButton[compactIcon="true"] {padding:0;}
        QPushButton#agentScheduledTaskClose,QPushButton#agentScheduledTaskRefresh {background:transparent;color:#737373;border:0;}
        QPushButton#agentScheduledTaskClose:hover,QPushButton#agentScheduledTaskRefresh:hover {background:#f5f5f5;}
        QPushButton#agentScheduledTaskSave {background:#171717;color:#ffffff;border-radius:18px;padding:7px 18px;}
        QPushButton#agentScheduledTaskSave:hover {background:#404040;}
        QPushButton#agentScheduledTaskCancel,QPushButton#agentScheduledTaskConfirmCancel {color:#c62828;background:transparent;}
        QPushButton#agentScheduledTaskCancel:hover,QPushButton#agentScheduledTaskConfirmCancel:hover {background:#fff1f1;}
        QLineEdit,QTextEdit,QDateTimeEdit,QSpinBox,QComboBox {background:#ffffff;color:#171717;
            border:1px solid #dedede;border-radius:8px;padding:6px;font-family:@font;font-size:@detail;}
        QLineEdit:focus,QTextEdit:focus,QDateTimeEdit:focus {border-color:#b3b3b3;}
        QComboBox::drop-down,QDateTimeEdit::drop-down {border:0;background:transparent;width:24px;}
        QSpinBox::up-button,QSpinBox::down-button {border:0;background:transparent;width:24px;}
        QComboBox::down-arrow,QDateTimeEdit::down-arrow,QSpinBox::up-arrow,QSpinBox::down-arrow {image:none;}
        QFrame#agentScheduledTaskCancelConfirmation {background:#fafafa;border:1px solid #dedede;border-radius:10px;}
        QScrollBar:vertical {background:transparent;width:8px;margin:0;}
        QScrollBar::handle:vertical {background:#dedede;min-height:24px;border-radius:4px;}
        QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical {height:0;border:0;}
        QScrollBar::up-arrow:vertical,QScrollBar::down-arrow:vertical {image:none;}
        QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical {background:transparent;}
    )"));
    auto* root = new QVBoxLayout(runtime_->surface);
    root->setContentsMargins(UiZoom::s(16), UiZoom::s(14), UiZoom::s(16), UiZoom::s(12));
    root->setSpacing(UiZoom::s(10));
    auto* header = new QHBoxLayout;
    runtime_->heading = new QLabel(QStringLiteral("定时任务"), this);
    runtime_->heading->setObjectName(QStringLiteral("agentScheduledTaskListHeading"));
    runtime_->heading->setToolTip(QStringLiteral("<p>%1</p>").arg(ownerTitle.toHtmlEscaped()));
    header->addWidget(runtime_->heading, 1);
    runtime_->refresh = new QPushButton(QStringLiteral("↻"), this);
    runtime_->refresh->setObjectName(QStringLiteral("agentScheduledTaskRefresh"));
    runtime_->refresh->setAccessibleName(QStringLiteral("刷新任务"));
    runtime_->refresh->setToolTip(QStringLiteral("刷新任务"));
    runtime_->refresh->setProperty("compactIcon", true);
    runtime_->refresh->setFixedSize(UiZoom::s(30), UiZoom::s(30));
    header->addWidget(runtime_->refresh);
    auto* close = new QPushButton(QStringLiteral("×"), this);
    close->setObjectName(QStringLiteral("agentScheduledTaskClose"));
    close->setAccessibleName(QStringLiteral("关闭任务面板"));
    close->setProperty("compactIcon", true);
    close->setFixedSize(UiZoom::s(30), UiZoom::s(30));
    connect(close, &QPushButton::clicked, this, [this] {
        if (runtime_->pages->currentIndex() == 1 && !runtime_->busy) loadList();
        else reject();
    });
    header->addWidget(close);
    root->addLayout(header);
    runtime_->pages = new QStackedWidget(this);
    // Each presentation sets its own height. A hidden editor must not impose
    // its minimum size on a one-row list.
    runtime_->pages->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    root->addWidget(runtime_->pages, 1);
    auto* listPage = new QWidget(this);
    auto* column = new QVBoxLayout(listPage);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(UiZoom::s(4));
    runtime_->listInfo = new QLabel(QStringLiteral("正在读取任务…"), listPage);
    runtime_->listInfo->setAlignment(Qt::AlignCenter);
    column->addWidget(runtime_->listInfo);
    runtime_->list = new TaskList(listPage);
    runtime_->list->setObjectName(QStringLiteral("agentScheduledTaskList"));
    runtime_->list->setItemDelegate(new TaskRowDelegate(runtime_->list));
    runtime_->list->setMouseTracking(true);
    runtime_->list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    column->addWidget(runtime_->list, 1);
    runtime_->more = new QPushButton(QStringLiteral("加载更多"), listPage);
    column->addWidget(runtime_->more, 0, Qt::AlignHCenter);
    runtime_->pages->addWidget(listPage);

    auto* editor = new QWidget(this);
    auto* editorColumn = new QVBoxLayout(editor);
    editorColumn->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(editor);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* fields = new QWidget(scroll);
    fields->setObjectName(QStringLiteral("agentScheduledTaskFields"));
    auto* fieldsColumn = new QVBoxLayout(fields);
    fieldsColumn->setContentsMargins(0, 0, UiZoom::s(4), 0);
    fieldsColumn->setSpacing(UiZoom::s(10));
    runtime_->detailInfo = new QLabel(fields);
    runtime_->detailInfo->setTextFormat(Qt::PlainText);
    runtime_->detailInfo->setWordWrap(true);
    fieldsColumn->addWidget(runtime_->detailInfo);
    runtime_->title = new QLineEdit(fields);
    runtime_->title->setObjectName(QStringLiteral("agentScheduledTaskTitle"));
    runtime_->title->setAccessibleName(QStringLiteral("任务名称"));
    // Preserve the complete legal stored title; validate UTF-8 bytes on save.
    runtime_->title->setMaxLength(240);
    runtime_->title->setPlaceholderText(QStringLiteral("任务名称"));
    runtime_->title->setMinimumHeight(UiZoom::s(48));
    fieldsColumn->addWidget(runtime_->title);
    runtime_->instruction = new QTextEdit(fields);
    runtime_->instruction->setObjectName(QStringLiteral("agentScheduledTaskInstruction"));
    runtime_->instruction->setAccessibleName(QStringLiteral("任务内容"));
    runtime_->instruction->setAcceptRichText(false);
    runtime_->instruction->setMinimumHeight(UiZoom::s(160));
    runtime_->instruction->setPlaceholderText(QStringLiteral("描述到时需要做的事…"));
    fieldsColumn->addWidget(runtime_->instruction, 1);

    auto* schedule = new QFrame(fields);
    schedule->setObjectName(QStringLiteral("agentScheduledTaskSchedule"));
    auto* scheduleColumn = new QVBoxLayout(schedule);
    scheduleColumn->setContentsMargins(UiZoom::s(16), UiZoom::s(6), UiZoom::s(12), UiZoom::s(6));
    scheduleColumn->setSpacing(0);
    auto* repeat = new QHBoxLayout;
    repeat->addWidget(new QLabel(QStringLiteral("重复"), schedule));
    repeat->addStretch(1);
    runtime_->repeatPrefix = new QLabel(QStringLiteral("每"), schedule);
    repeat->addWidget(runtime_->repeatPrefix);
    runtime_->interval = new TaskIntervalSpin(schedule);
    runtime_->interval->setObjectName(QStringLiteral("agentScheduledTaskInterval"));
    runtime_->interval->setRange(1, 31'622'400);
    runtime_->interval->setFixedWidth(UiZoom::s(112));
    runtime_->unit = new TaskRepeatBox(schedule);
    runtime_->unit->setObjectName(QStringLiteral("agentScheduledTaskRepeatUnit"));
    runtime_->unit->addItem(QStringLiteral("不重复"), 0);
    runtime_->unit->addItem(QStringLiteral("秒"), 1);
    runtime_->unit->addItem(QStringLiteral("分钟"), 60);
    runtime_->unit->addItem(QStringLiteral("小时"), 3600);
    runtime_->unit->addItem(QStringLiteral("天"), 86400);
    runtime_->unit->setFixedWidth(UiZoom::s(128));
    runtime_->unit->setToolTip(QStringLiteral("按固定间隔重复，最少1分钟、最多366天；不是日历或夏令时规则。"));
    repeat->addWidget(runtime_->interval);
    repeat->addWidget(runtime_->unit);
    scheduleColumn->addLayout(repeat);
    auto* separator = new QFrame(schedule);
    separator->setFixedHeight(1);
    UiPalette::setStyleSheet(separator, QStringLiteral("background:#f0f0f0;border:0;"));
    scheduleColumn->addWidget(separator);
    auto* time = new QHBoxLayout;
    time->addWidget(new QLabel(QStringLiteral("时间"), schedule));
    time->addStretch(1);
    runtime_->due = new TaskDateEdit(schedule);
    runtime_->due->setObjectName(QStringLiteral("agentScheduledTaskTime"));
    runtime_->due->setAccessibleName(QStringLiteral("首次或下次执行时间"));
    runtime_->due->setCalendarPopup(true);
    // Only this conversation date picker uses the local message-surface role;
    // Qt continues to own popup focus, date selection and Escape behavior.
    if (auto* calendar = runtime_->due->calendarWidget()) {
        calendar->setObjectName(QStringLiteral("agentScheduledTaskCalendar"));
        calendar->setProperty("maichatPopupSurface", true);
        calendar->setProperty("maichatPopupRole", QStringLiteral("message"));
        calendar->setProperty("maichatPopupRadiusFactor", 0.75);
        UiZoom::setStyle(calendar, QStringLiteral("QCalendarWidget#agentScheduledTaskCalendar{background:#ffffff;}"));
    }
    runtime_->due->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    runtime_->due->setAlignment(Qt::AlignRight);
    runtime_->due->setMinimumWidth(UiZoom::s(260));
    time->addWidget(runtime_->due);
    scheduleColumn->addLayout(time);
    fieldsColumn->addWidget(schedule);

    runtime_->advanced = new QPushButton(QStringLiteral("高级  ▾"), fields);
    runtime_->advanced->setObjectName(QStringLiteral("agentScheduledTaskAdvanced"));
    runtime_->advanced->setCheckable(true);
    runtime_->advanced->setAutoDefault(false);
    runtime_->advanced->setToolTip(QStringLiteral("执行位置、时区与运行条件"));
    fieldsColumn->addWidget(runtime_->advanced, 0, Qt::AlignLeft);
    runtime_->advancedPanel = new QFrame(fields);
    runtime_->advancedPanel->setObjectName(QStringLiteral("agentScheduledTaskAdvancedPanel"));
    auto* advanced = new QVBoxLayout(runtime_->advancedPanel);
    advanced->setContentsMargins(0, 0, 0, 0);
    advanced->setSpacing(UiZoom::s(8));
    // Show supported execution details as distinct rows; values are read-only.
    const auto addDetail = [&](const QString& name, const QString& value) {
        auto* row = new QFrame(runtime_->advancedPanel);
        row->setObjectName(QStringLiteral("agentScheduledTaskAdvancedRow"));
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(UiZoom::s(16), UiZoom::s(10), UiZoom::s(16), UiZoom::s(10));
        layout->addWidget(new QLabel(name, row));
        auto* detail = new QLabel(value, row);
        detail->setTextFormat(Qt::PlainText);
        detail->setWordWrap(true);
        detail->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        layout->addWidget(detail, 1);
        advanced->addWidget(row);
    };
    addDetail(QStringLiteral("运行于"), ownerTitle);
    addDetail(QStringLiteral("时区"), QString::fromUtf8(QTimeZone::systemTimeZoneId()));
    addDetail(QStringLiteral("运行条件"),
              QStringLiteral("沿用当前会话的模型与审批设置。需应用运行、设备唤醒且在线，可能消耗模型额度。"));
    runtime_->advancedPanel->hide();
    fieldsColumn->addWidget(runtime_->advancedPanel);
    connect(runtime_->advanced, &QPushButton::toggled, this, [this, scroll](bool expanded) {
        runtime_->advanced->setText(expanded ? QStringLiteral("高级  ▴") : QStringLiteral("高级  ▾"));
        runtime_->advancedPanel->setVisible(expanded);
        if (runtime_->pages->currentIndex() != 1) return;
        positionForAnchor();
        if (expanded) {
            // On a short window bring all three details into view after the scroll area relayout.
            QMetaObject::invokeMethod(this, [this, scroll] {
                if (runtime_->advancedPanel->isVisible())
                    scroll->ensureWidgetVisible(runtime_->advancedPanel, 0, UiZoom::s(4));
            }, Qt::QueuedConnection);
        }
    });
    runtime_->readState = new QLabel(fields);
    runtime_->readState->setWordWrap(true);
    fieldsColumn->addWidget(runtime_->readState);
    scroll->setWidget(fields);
    editorColumn->addWidget(scroll, 1);
    runtime_->editorActions = new QWidget(editor);
    auto* actions = new QHBoxLayout(runtime_->editorActions);
    actions->setContentsMargins(0, 0, 0, 0);
    runtime_->cancel = new QPushButton(QStringLiteral("取消任务"), runtime_->editorActions);
    runtime_->cancel->setObjectName(QStringLiteral("agentScheduledTaskCancel"));
    actions->addStretch(1);
    actions->addWidget(runtime_->cancel);
    runtime_->save = new QPushButton(QStringLiteral("保存更改"), runtime_->editorActions);
    runtime_->save->setObjectName(QStringLiteral("agentScheduledTaskSave"));
    runtime_->save->setMinimumHeight(UiZoom::s(38));
    actions->addWidget(runtime_->save);
    editorColumn->addWidget(runtime_->editorActions);
    runtime_->cancelConfirmation = new QFrame(editor);
    runtime_->cancelConfirmation->setObjectName(QStringLiteral("agentScheduledTaskCancelConfirmation"));
    auto* confirmation = new QVBoxLayout(runtime_->cancelConfirmation);
    confirmation->addWidget(new QLabel(QStringLiteral("取消这个任务？"), runtime_->cancelConfirmation));
    auto* confirmationActions = new QHBoxLayout;
    auto* keep = new QPushButton(QStringLiteral("保留任务"), runtime_->cancelConfirmation);
    keep->setObjectName(QStringLiteral("agentScheduledTaskKeep"));
    auto* confirm = new QPushButton(QStringLiteral("确认取消"), runtime_->cancelConfirmation);
    confirm->setObjectName(QStringLiteral("agentScheduledTaskConfirmCancel"));
    confirmationActions->addStretch(1);
    confirmationActions->addWidget(keep);
    confirmationActions->addWidget(confirm);
    confirmation->addLayout(confirmationActions);
    runtime_->cancelConfirmation->hide();
    editorColumn->addWidget(runtime_->cancelConfirmation);
    runtime_->pages->addWidget(editor);

    runtime_->error = new QLabel(this);
    runtime_->error->setObjectName(QStringLiteral("agentScheduledTaskError"));
    runtime_->error->setTextFormat(Qt::PlainText);
    runtime_->error->setWordWrap(true);
    UiPalette::setStyleSheet(runtime_->error, QStringLiteral("color:#c62828;"));
    runtime_->error->hide();
    root->addWidget(runtime_->error);
    const auto openItem = [this](QListWidgetItem* item) {
        if (item && runtime_->pages->currentIndex() == 0) showEditor(item->data(Qt::UserRole).toJsonObject());
    };
    connect(runtime_->list, &QListWidget::itemClicked, this, openItem);
    connect(runtime_->list, &QListWidget::itemActivated, this, openItem);
    connect(runtime_->list, &QListWidget::currentRowChanged, this, [this] { updateSelection(); });
    connect(runtime_->cancel, &QPushButton::clicked, this, &AgentSessionTaskDialog::requestCancellation);
    connect(keep, &QPushButton::clicked, this, [this] {
        runtime_->cancelCandidate = {};
        runtime_->cancelConfirmation->hide();
        runtime_->editorActions->show();
    });
    connect(confirm, &QPushButton::clicked, this, &AgentSessionTaskDialog::cancelTask);
    connect(runtime_->refresh, &QPushButton::clicked, this, [this] { loadList(); });
    connect(runtime_->more, &QPushButton::clicked, this, [this] { loadList(true); });
    connect(runtime_->save, &QPushButton::clicked, this, &AgentSessionTaskDialog::saveTask);
    connect(runtime_->unit, &QComboBox::currentIndexChanged, this, [this] {
        const bool repeating = runtime_->unit->currentData().toInt() != 0;
        runtime_->interval->setVisible(repeating);
        runtime_->repeatPrefix->setVisible(repeating);
        runtime_->interval->setEnabled(!runtime_->busy && repeating);
    });
    runtime_->refresh->setEnabled(false);
    runtime_->more->hide();
    updatePagePresentation();
    updateSelection();
    qApp->installEventFilter(this);
}

AgentSessionTaskDialog::~AgentSessionTaskDialog() {
    if (qApp) qApp->removeEventFilter(this);
    delete runtime_->shade.data();
}

void AgentSessionTaskDialog::openAnchored(QWidget* anchor) {
    if (isVisible() && runtime_->pages->currentIndex() == 0) {
        close();
        return;
    }
    runtime_->anchor = anchor;
    positionForAnchor();
    show();
    raise();
    activateWindow();
}

void AgentSessionTaskDialog::positionForAnchor() {
    // Refresh with the current zoom and reserve the effect's actual asymmetric
    // bounds. The downward offset needs more room below than above the card.
    auto* shadow = static_cast<QGraphicsDropShadowEffect*>(runtime_->surface->graphicsEffect());
    shadow->setBlurRadius(UiZoom::s(20));
    shadow->setOffset(0, UiZoom::s(5));
    const QRect extent = shadow->boundingRectFor(QRectF(0, 0, 1, 1)).toAlignedRect();
    layout()->setContentsMargins(qMax(0, -extent.left()), qMax(0, -extent.top()),
                                qMax(0, extent.right()), qMax(0, extent.bottom()));
    const QMargins inset = layout()->contentsMargins();
    if (runtime_->pages->currentIndex() == 1) {
        QWidget* owner = editorOwner();
        QRect area = screen() ? screen()->availableGeometry() : QRect(0, 0, UiZoom::s(1000), UiZoom::s(800));
        QRect ownerRect;
        if (owner) {
            ownerRect = QRect(owner->mapToGlobal(QPoint()), owner->size());
            if (auto* ownerScreen = owner->screen()) area = ownerScreen->availableGeometry();
            // Small standalone owners should not force unusably tiny fields.
            if (ownerRect.width() >= UiZoom::s(600) && ownerRect.height() >= UiZoom::s(420))
                area = area.intersected(ownerRect);
        }
        area.adjust(UiZoom::s(24), UiZoom::s(24), -UiZoom::s(24), -UiZoom::s(24));
        const int desiredHeight = runtime_->advanced->isChecked() ? 700 : 560;
        resize(qMin(UiZoom::s(680) + inset.left() + inset.right(), area.width()),
               qMin(UiZoom::s(desiredHeight) + inset.top() + inset.bottom(), area.height()));
        const QPoint center = ownerRect.isValid() ? ownerRect.center() : area.center();
        QPoint position = center - QPoint(width() / 2, height() / 2);
        position.setX(qBound(area.left(), position.x(), qMax(area.left(), area.right() - width() + 1)));
        position.setY(qBound(area.top(), position.y(), qMax(area.top(), area.bottom() - height() + 1)));
        move(position);
        updateEditorShade();
        return;
    }
    const int availableHeight = screen() ? screen()->availableGeometry().height() - 16 : UiZoom::s(640);
    const int listHeight = 60 + qBound(1, runtime_->list->count(), 6) * 38
                              + (runtime_->more->isHidden() ? 0 : 38);
    resize(UiZoom::s(320) + inset.left() + inset.right(),
           qMin(UiZoom::s(listHeight) + inset.top() + inset.bottom(), availableHeight));
    if (!runtime_->anchor) return;
    const QRect anchor(runtime_->anchor->mapToGlobal(QPoint()), runtime_->anchor->size());
    // Keep the entire native carrier below the entry, including transparent
    // shadow pixels, so native hit testing still reaches a toolbar re-click.
    QPoint position(anchor.right() - width() + inset.right() + 1,
                    anchor.bottom() + UiZoom::s(8));
    if (auto* screen = QGuiApplication::screenAt(anchor.center())) {
        const QRect available = screen->availableGeometry().adjusted(8, 8, -8, -8);
        position.setX(qBound(available.left(), position.x(), qMax(available.left(), available.right() - width() + 1)));
        position.setY(qBound(available.top(), position.y(), qMax(available.top(), available.bottom() - height() + 1)));
    }
    move(position);
}

QWidget* AgentSessionTaskDialog::editorOwner() const {
    QWidget* owner = runtime_->anchor ? runtime_->anchor->window()
                                     : parentWidget() ? parentWidget()->window() : nullptr;
    return owner == this ? nullptr : owner;
}

void AgentSessionTaskDialog::updateEditorShade() {
    QWidget* owner = editorOwner();
    const bool editing = isVisible() && runtime_->pages->currentIndex() == 1;
    if (!editing || !owner) {
        if (runtime_->shade) runtime_->shade->hide();
        return;
    }
    if (runtime_->shade && runtime_->shade->parentWidget() != owner) delete runtime_->shade.data();
    if (!runtime_->shade) {
        auto* shade = new QWidget(owner);
        shade->setObjectName(QStringLiteral("agentTaskEditorShade"));
        shade->setFocusPolicy(Qt::NoFocus);
        UiPalette::setStyleSheet(shade, QStringLiteral("QWidget#agentTaskEditorShade{background:rgba(23,23,23,48);border:0;}"));
        runtime_->shade = shade;
    }
    runtime_->shade->setGeometry(owner->rect());
    runtime_->shade->show();
    runtime_->shade->raise();
    if (!QApplication::activePopupWidget()) raise();
}

void AgentSessionTaskDialog::hideEvent(QHideEvent* event) {
    if (runtime_->shade) runtime_->shade->hide();
    QDialog::hideEvent(event);
}

void AgentSessionTaskDialog::paintEvent(QPaintEvent*) {
    QStyleOption option;
    option.initFrom(this);
    QPainter painter(this);
    style()->drawPrimitive(QStyle::PE_Widget, &option, &painter, this);
}

bool AgentSessionTaskDialog::eventFilter(QObject* watched, QEvent* event) {
    if (isVisible() && runtime_->pages->currentIndex() == 1 && runtime_->shade && runtime_->shade->isVisible()) {
        QWidget* owner = editorOwner();
        auto* target = qobject_cast<QWidget*>(watched);
        if (!target && event->type() == QEvent::Shortcut)
            for (QObject* object = watched->parent(); object && !target; object = object->parent())
                target = qobject_cast<QWidget*>(object);
        const bool ownerInput = owner && ((target && target->window() == owner) || watched == owner->windowHandle());
        const auto type = event->type();
        if (ownerInput && (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonRelease ||
                           type == QEvent::MouseButtonDblClick || type == QEvent::Wheel ||
                           type == QEvent::KeyPress || type == QEvent::KeyRelease || type == QEvent::Shortcut)) {
            // The editor is a stable tool window, so its calendar can open
            // normally. The owner-only shade supplies modal input behavior
            // without hiding/reparenting the live draft or changing callbacks.
            if (type == QEvent::MouseButtonPress) { raise(); activateWindow(); }
            event->accept();
            return true;
        }
    }
    // Tool windows allow a date picker's own popup to receive focus normally.
    // Only the list dismisses on an outside press; editing never loses drafts
    // merely because the calendar or another application was activated.
    if (isVisible() && runtime_->pages->currentIndex() == 0 && event->type() == QEvent::MouseButtonPress) {
        const QPoint point = static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
        const bool onAnchor = runtime_->anchor &&
            QRect(runtime_->anchor->mapToGlobal(QPoint()), runtime_->anchor->size()).contains(point);
        const QRect surface(runtime_->surface->mapToGlobal(QPoint()), runtime_->surface->size());
        if (!surface.contains(point) && !onAnchor) close();
    }
    if (watched == this && isVisible() && runtime_->pages->currentIndex() == 0 &&
        event->type() == QEvent::WindowDeactivate) {
        // Defer until Qt has installed the new active window. Returning to the
        // owner is handled by the outside-press/toggle path; closing early on
        // its activation would reopen the list on the same toolbar click.
        QMetaObject::invokeMethod(this, [this] {
            const auto* active = QApplication::activeWindow();
            if (isVisible() && runtime_->pages->currentIndex() == 0 &&
                !QApplication::activePopupWidget() && active != this &&
                (!parentWidget() || active != parentWidget()->window())) close();
        }, Qt::QueuedConnection);
    }
    if (isVisible() && runtime_->anchor &&
        (watched == runtime_->anchor || watched == runtime_->anchor->window()) &&
        (event->type() == QEvent::Move || event->type() == QEvent::Resize)) positionForAnchor();
    else if (isVisible() && runtime_->pages->currentIndex() == 1 && watched == editorOwner() &&
             (event->type() == QEvent::Move || event->type() == QEvent::Resize)) positionForAnchor();
    return QDialog::eventFilter(watched, event);
}

void AgentSessionTaskDialog::updatePagePresentation() {
    const bool editing = runtime_->pages->currentIndex() == 1;
    const auto headingName = editing ? QStringLiteral("agentScheduledTaskHeading") : QStringLiteral("agentScheduledTaskListHeading");
    if (runtime_->heading->objectName() != headingName) {
        runtime_->heading->setObjectName(headingName);
        runtime_->heading->style()->unpolish(runtime_->heading);
        runtime_->heading->style()->polish(runtime_->heading);
    }
    runtime_->heading->setText(!editing ? QStringLiteral("定时任务")
        : runtime_->editing.value(QStringLiteral("status")) == QStringLiteral("scheduled") ? QStringLiteral("编辑任务")
                                                                                         : QStringLiteral("任务详情"));
    runtime_->refresh->setVisible(!editing);
    runtime_->cancelCandidate = {};
    runtime_->cancelConfirmation->hide();
    runtime_->editorActions->show();
    runtime_->save->setText(QStringLiteral("保存"));
    const bool writable = runtime_->editing.value(QStringLiteral("status")) == QStringLiteral("scheduled");
    runtime_->save->setVisible(editing && writable);
    runtime_->save->setDefault(editing && writable);
    QString info;
    if (editing && !runtime_->editing.isEmpty()) {
        info = taskStatus(runtime_->editing.value(QStringLiteral("status")).toString());
        const QString outcome = runtime_->editing.value(QStringLiteral("last_outcome")).toString();
        if (!outcome.isEmpty()) info += QStringLiteral(" · 上次%1").arg(taskStatus(outcome));
        const QString error = runtime_->editing.value(QStringLiteral("error")).toString();
        if (!error.isEmpty()) info += QStringLiteral("\n") + error;
    }
    runtime_->detailInfo->setText(info);
    runtime_->detailInfo->setVisible(!info.isEmpty() &&
        (runtime_->editing.value(QStringLiteral("status")) != QStringLiteral("scheduled") ||
         !runtime_->editing.value(QStringLiteral("error")).toString().isEmpty()));
    runtime_->interval->setVisible(runtime_->unit->currentData().toInt() != 0);
    runtime_->repeatPrefix->setVisible(runtime_->unit->currentData().toInt() != 0);
    runtime_->readState->setVisible(!runtime_->readState->text().isEmpty());
    if (auto* root = qobject_cast<QVBoxLayout*>(runtime_->surface->layout())) {
        const int margin = UiZoom::s(editing ? 24 : 16);
        root->setSpacing(UiZoom::s(editing ? 10 : 4));
        root->setContentsMargins(margin, UiZoom::s(editing ? 24 : 10), margin, UiZoom::s(editing ? 20 : 10));
    }
    // Supported execution conditions remain in Advanced, without a repeated footer.
    updateEditorShade();
    positionForAnchor();
}

void AgentSessionTaskDialog::requestCancellation() {
    if (runtime_->busy || !runtime_->loaded ||
        runtime_->editing.value(QStringLiteral("status")) != QStringLiteral("scheduled")) return;
    runtime_->cancelCandidate = runtime_->editing;
    runtime_->editorActions->hide();
    runtime_->cancelConfirmation->show();
}

void AgentSessionTaskDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    // A tool window can be hidden/restored without losing its live editor.
    // Re-establish its owner shade and geometry on every show, while keeping
    // the first-list-read gate independent of editor restoration.
    if (runtime_->pages->currentIndex() == 1) positionForAnchor();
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
    runtime_->error->setVisible(!error.isEmpty());
    if (!error.isEmpty() && runtime_->pages->currentIndex() == 1 && !runtime_->loaded) {
        runtime_->readState->setText(QStringLiteral("任务内容未读取完整"));
        runtime_->readState->show();
    }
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
    updatePagePresentation();
    setError({});
    runtime_->busy = true;
    runtime_->listInfo->setText(QStringLiteral("正在读取任务…"));
    runtime_->listInfo->show();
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
                item->setToolTip(text);
                item->setData(Qt::UserRole, task);
            }
            runtime_->nextOffset = result.value(QStringLiteral("next_offset")).toInteger();
            runtime_->more->setVisible(result.value(QStringLiteral("has_more")).toBool());
            runtime_->listInfo->hide();
            if (runtime_->list->count() == 0) {
                // An authoritative empty reply can arrive after the toolbar was opened.
                done(EmptyList);
                return;
            }
            updatePagePresentation();
            updateSelection();
        });
}

void AgentSessionTaskDialog::updateSelection() {
    // The initial read is queued from showEvent. Do not let a fast activation
    // open an editor before that read starts and subsequently replace its page.
    runtime_->refresh->setEnabled(runtime_->shown && !runtime_->busy);
    runtime_->more->setEnabled(!runtime_->busy);
    const bool scheduled = runtime_->editing.value(QStringLiteral("status")) == QStringLiteral("scheduled");
    runtime_->cancel->setVisible(runtime_->pages->currentIndex() == 1 && scheduled);
    runtime_->cancel->setEnabled(!runtime_->busy && runtime_->loaded && scheduled);
    runtime_->save->setEnabled(!runtime_->busy && runtime_->loaded && scheduled);
}

void AgentSessionTaskDialog::showEditor(const QJsonObject& task) {
    if (runtime_->busy || task.isEmpty()) return;
    const auto generation = ++runtime_->generation;
    runtime_->editing = task;
    runtime_->advanced->setChecked(false);
    runtime_->retryRequest = {};
    runtime_->instructionBytes.clear();
    runtime_->displayedInstruction.clear();
    runtime_->instructionTotal = -1;
    runtime_->revision = task.value(QStringLiteral("revision")).toInteger();
    runtime_->loaded = false;
    runtime_->title->setText(task.value(QStringLiteral("title")).toString());
    runtime_->instruction->clear();
    runtime_->due->setDateTime(
        QDateTime::fromMSecsSinceEpoch(task.value(QStringLiteral("execute_at_utc_ms")).toInteger()));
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
    const bool writable = task.value(QStringLiteral("status")) == QStringLiteral("scheduled");
    runtime_->title->setReadOnly(!writable);
    runtime_->due->setEnabled(writable);
    runtime_->unit->setEnabled(writable);
    runtime_->interval->setEnabled(writable && unit != 0);
    runtime_->instruction->setReadOnly(!writable || !runtime_->loaded);
    runtime_->save->setEnabled(writable && runtime_->loaded);
    runtime_->readState->setText(QStringLiteral("正在读取任务内容…"));
    runtime_->pages->setCurrentIndex(1);
    updatePagePresentation();
    updateSelection();
    setError({});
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
            runtime_->readState->setText(writable ? QString() : QStringLiteral("此任务仅供查看"));
            updatePagePresentation();
            updateSelection();
        });
}

void AgentSessionTaskDialog::saveTask() {
    if (runtime_->busy || !runtime_->loaded || runtime_->editing.isEmpty()) return;
    const auto title = runtime_->title->text().trimmed();
    const auto instruction = runtime_->instruction->toPlainText();
    const qint64 repeat = qint64(runtime_->interval->value()) * runtime_->unit->currentData().toInt();
    const qint64 when = runtime_->due->dateTime().toMSecsSinceEpoch();
    const bool titleChanged =
        runtime_->title->text() != runtime_->editing.value(QStringLiteral("title")).toString();
    const bool instructionChanged = instruction != runtime_->displayedInstruction;
    const bool timeChanged =
        when != runtime_->editing.value(QStringLiteral("execute_at_utc_ms")).toInteger();
    const bool repeatChanged =
        repeat != runtime_->editing.value(QStringLiteral("repeat_interval_seconds")).toInteger();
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
    QJsonObject request{{QStringLiteral("action"), QStringLiteral("session_task_update")},
                        {QStringLiteral("task_id"), runtime_->editing.value(QStringLiteral("task_id"))},
                        {QStringLiteral("expected_revision"), runtime_->revision}};
    if (titleChanged) request.insert(QStringLiteral("title"), title);
    // QTextEdit 会把 CRLF 规范化；未编辑的完整原文必须省略，不覆盖库中的源字节。
    if (instructionChanged) request.insert(QStringLiteral("instruction"), instruction);
    if (timeChanged) request.insert(QStringLiteral("execute_at_utc_ms"), when);
    if (repeatChanged) request.insert(QStringLiteral("repeat_interval_seconds"), repeat);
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
    if (runtime_->busy || runtime_->cancelCandidate.isEmpty()) return;
    // Confirmation captures the task itself, never a later list selection.
    const auto task = runtime_->cancelCandidate;
    if (task.value(QStringLiteral("status")) != QStringLiteral("scheduled")) return;
    runtime_->busy = true;
    runtime_->cancelCandidate = {};
    runtime_->cancelConfirmation->hide();
    runtime_->editorActions->show();
    updateSelection();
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
