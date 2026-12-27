#include "agent/CreatorWelcome.h"
#include "agent/StarterCatalog.h"
#include "markdown/MarkdownTheme.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <utility>

namespace {
constexpr auto kInk = "#171717";
constexpr auto kInkSoft = "#737373";
constexpr auto kAccent = "#171717";

QLabel* makeLabel(const QString& text, UiZoom::TextRole role, const char* color, bool bold = false) {
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    // 换行标签必须让布局按"给定宽度算高度"来量，否则它只按一行高算。
    label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QFont font = label->font();
    font.setPixelSize(UiZoom::textPixels(role));
    font.setBold(bold);
    UiZoom::setFont(label, role, font);
    UiPalette::setStyleSheet(label, QStringLiteral("color:%1;background:transparent;").arg(color));
    return label;
}

// Native buttons provide keyboard/accessibility behavior; their size must come
// from the wrapping child labels instead of QPushButton's single-line text hint.
class WelcomeToolRow final : public QPushButton {
public:
    explicit WelcomeToolRow(QWidget* parent) : QPushButton(parent) {
        QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        policy.setHeightForWidth(true);
        setSizePolicy(policy);
        setAutoDefault(false);
    }

    QSize sizeHint() const override {
        return layout() ? layout()->totalSizeHint() : QPushButton::sizeHint();
    }
    QSize minimumSizeHint() const override {
        return layout() ? layout()->totalMinimumSize() : QPushButton::minimumSizeHint();
    }
    int heightForWidth(int width) const override {
        return layout() ? layout()->totalHeightForWidth(width) : QPushButton::heightForWidth(width);
    }
};

// Keep the scroll area and composer stable when session/model capabilities
// change. Only the passive directory content is replaced, and only when its
// actual public declarations differ; no tool or model request runs here.
class WelcomeView final : public QScrollArea {
public:
    WelcomeView(QWidget* parent, std::function<void(const QString&)> fillDraft)
        : QScrollArea(parent), fillDraft_(std::move(fillDraft)) {
        setObjectName(QStringLiteral("agentWelcomeView"));
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        // The welcome list is a separate scroll area from MarkdownView. Give
        // it the same quiet thumb and suppress platform arrow/line buttons;
        // otherwise Windows exposes native boxed arrows beside the cards.
        const auto theme = MarkdownTheme::standard(1.0);
        UiZoom::setStyle(this, QStringLiteral(
            "QScrollArea#agentWelcomeView{background:#ffffff;border:0;}"
            "QScrollBar:vertical{background:transparent;width:8px;margin:0;}"
            "QScrollBar::handle:vertical{background:%1;border-radius:4px;min-height:24px;}"
            "QScrollBar::handle:vertical:hover{background:%2;}"
            "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{"
            "height:0;border:0;background:transparent;}"
            "QScrollBar::up-arrow:vertical,QScrollBar::down-arrow:vertical{image:none;}"
            "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:transparent;}")
            .arg(theme.scrollBarHandle.name(), theme.scrollBarHandleHover.name()));
    }

    void setTools(const std::vector<MaiToolSpec>& tools) {
        QStringList declarations;
        for (const auto& tool : tools)
            declarations.append(QString::fromStdString(tool.name) + QChar(0) +
                                QString::fromStdString(tool.description));
        if (widget() && declarations == declarations_) return;
        declarations_ = declarations;
        const int previousScroll = verticalScrollBar()->value();
        auto* canvas = new QWidget(this);
        canvas->setObjectName(QStringLiteral("agentWelcomeCanvas"));
        auto* canvasLayout = new QVBoxLayout(canvas);
        canvasLayout->setSizeConstraint(QLayout::SetMinimumSize);
        canvasLayout->setContentsMargins(UiZoom::s(20), UiZoom::s(24), UiZoom::s(20), UiZoom::s(24));
        auto* centered = new QHBoxLayout;
        centered->addStretch(0);
        auto* content = new QWidget(canvas);
        content->setMaximumWidth(UiZoom::s(1100));
        content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        auto* contentLayout = new QVBoxLayout(content);
        contentLayout->setSizeConstraint(QLayout::SetMinimumSize);
        contentLayout->setContentsMargins(0, 0, 0, 0);
        contentLayout->setSpacing(0);

        auto* sparkle = makeLabel(QStringLiteral("✦"), UiZoom::TextRole::Display, kAccent, true);
        sparkle->setObjectName(QStringLiteral("agentWelcomeSparkle"));
        sparkle->setAlignment(Qt::AlignCenter);
        sparkle->setFixedSize(UiZoom::s(36), UiZoom::s(36));
        sparkle->setTextInteractionFlags(Qt::NoTextInteraction);
        UiZoom::setStyle(
            sparkle, QStringLiteral("QLabel#agentWelcomeSparkle{background:#f0f0f0;color:#171717;border-radius:15px;}"));
        contentLayout->addWidget(sparkle, 0, Qt::AlignHCenter);
        auto* heading = makeLabel(QStringLiteral("从这里开始创作"), UiZoom::TextRole::Title, kInk, true);
        heading->setObjectName(QStringLiteral("agentWelcomeHeading"));
        heading->setAlignment(Qt::AlignCenter);
        heading->setTextInteractionFlags(Qt::NoTextInteraction);
        contentLayout->addSpacing(UiZoom::s(10));
        contentLayout->addWidget(heading);
        contentLayout->addSpacing(UiZoom::s(12));

        auto* instruction = makeLabel(
            QStringLiteral("可以直接说“使用某工具帮我完成……”；写清工具名、目标和完成条件。点击条目只填入草稿，编辑后再发送。"),
            UiZoom::TextRole::Detail, kInkSoft);
        instruction->setObjectName(QStringLiteral("agentWelcomeInstruction"));
        instruction->setTextInteractionFlags(Qt::NoTextInteraction);
        contentLayout->addWidget(instruction);
        contentLayout->addSpacing(UiZoom::s(6));
        auto* boundary = makeLabel(
            QStringLiteral("工具是否可用取决于当前平台与配置；不支持或找不到目标时，请说明原因，不要换其他方式反复尝试。"),
            UiZoom::TextRole::Metadata, kInkSoft);
        boundary->setObjectName(QStringLiteral("agentWelcomeBoundary"));
        boundary->setTextInteractionFlags(Qt::NoTextInteraction);
        contentLayout->addWidget(boundary);
        contentLayout->addSpacing(UiZoom::s(14));

        const auto features = desktopStarterCatalog(tools);
        for (const StarterEntry& feature : features) {
            auto* button = new WelcomeToolRow(content);
            button->setObjectName(QStringLiteral("agentWelcomeFeature"));
            button->setProperty("toolNames", feature.toolNames);
            button->setAccessibleName(feature.name);
            const QString toolText = feature.toolNames.isEmpty()
                                         ? QString()
                                         : QStringLiteral("可用工具：%1").arg(feature.toolNames.join(QStringLiteral("、")));
            button->setAccessibleDescription(feature.purpose + QLatin1Char('\n') + toolText + QLatin1Char('\n') +
                                             feature.example);
            button->setCursor(Qt::PointingHandCursor);
            UiZoom::setStyle(button, QStringLiteral(
                "QPushButton#agentWelcomeFeature{background:#ffffff;border:1px solid #ededed;border-radius:10px;}"
                "QPushButton#agentWelcomeFeature:hover{background:#fafafa;border-color:#dedede;}"
                "QPushButton#agentWelcomeFeature:focus{border-color:#171717;}"
                "QPushButton#agentWelcomeFeature:pressed{background:#f5f5f5;}"));
            auto* rowLayout = new QHBoxLayout(button);
            rowLayout->setContentsMargins(UiZoom::s(14), UiZoom::s(10), UiZoom::s(14), UiZoom::s(10));
            rowLayout->setSpacing(UiZoom::s(12));
            auto* symbol = makeLabel(feature.symbol, UiZoom::TextRole::Detail, kAccent, true);
            symbol->setAlignment(Qt::AlignCenter);
            symbol->setTextInteractionFlags(Qt::NoTextInteraction);
            symbol->setAttribute(Qt::WA_TransparentForMouseEvents);
            symbol->setFixedSize(UiZoom::s(28), UiZoom::s(28));
            UiPalette::setStyleSheet(symbol,
                UiZoom::scaleQss(QStringLiteral("QLabel{background:#f5f5f5;color:#171717;border-radius:7px;}")));
            rowLayout->addWidget(symbol, 0, Qt::AlignTop);
            auto* textLayout = new QVBoxLayout;
            textLayout->setSpacing(UiZoom::s(3));
            auto* name = makeLabel(feature.name, UiZoom::TextRole::Detail, kInk, true);
            name->setObjectName(QStringLiteral("agentWelcomeFeatureName"));
            auto* purpose = makeLabel(feature.purpose, UiZoom::TextRole::Detail, kInkSoft);
            purpose->setObjectName(QStringLiteral("agentWelcomeFeaturePurpose"));
            auto* example = makeLabel(feature.example, UiZoom::TextRole::Metadata, kAccent);
            example->setObjectName(QStringLiteral("agentWelcomeFeatureExample"));
            QList<QLabel*> labels{name, purpose};
            if (!toolText.isEmpty()) {
                auto* available = makeLabel(toolText, UiZoom::TextRole::Metadata, kInkSoft);
                available->setObjectName(QStringLiteral("agentWelcomeFeatureTools"));
                labels.append(available);
            }
            labels.append(example);
            for (QLabel* label : labels) {
                label->setMinimumWidth(0);
                label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
                label->setTextInteractionFlags(Qt::NoTextInteraction);
                // Text belongs to the button's hit target, including after wrapping.
                label->setAttribute(Qt::WA_TransparentForMouseEvents);
                textLayout->addWidget(label);
            }
            rowLayout->addLayout(textLayout, 1);
            QObject::connect(button, &QPushButton::clicked, button, [fillDraft = fillDraft_, text = feature.example] {
                if (fillDraft) fillDraft(text);
            });
            contentLayout->addWidget(button);
            contentLayout->addSpacing(UiZoom::s(6));
        }
        centered->addWidget(content, 1);
        centered->addStretch(0);
        canvasLayout->addLayout(centered);
        canvasLayout->addStretch(1);
        setWidget(canvas);
        verticalScrollBar()->setValue(previousScroll);
    }

private:
    const std::function<void(const QString&)> fillDraft_;
    QStringList declarations_;
};

} // namespace

QWidget* createCreatorWelcome(QWidget* parent, const std::vector<MaiToolSpec>& tools,
                                       std::function<void(const QString&)> fillDraft) {
    auto* welcome = new WelcomeView(parent, std::move(fillDraft));
    welcome->setTools(tools);
    return welcome;
}

void updateCreatorWelcome(QWidget* welcome, const std::vector<MaiToolSpec>& tools) {
    if (auto* view = dynamic_cast<WelcomeView*>(welcome)) view->setTools(tools);
}
