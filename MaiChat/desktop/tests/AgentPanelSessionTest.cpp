#include "support/BundledUiFonts.h"
// Exercise the shared Creator controls with an in-process MaiAgent owner.
// All prompts terminate in the capturing model. No network or clipboard.
#include <QApplication>
#include <QDir>
#include <QDragEnterEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStyleOptionButton>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <mutex>

#include "agent/AgentController.h"
#include "agent/AgentSessionList.h"
#include "agent/AgentToolGroupWidget.h"
#include "agent/DesktopMaiAgentConversationSource.h"
#include "agent/DesktopSessionAttachments.h"
#include "markdown/TypographyTokens.h"
#include "ui/ComposerTextEdit.h"
#include "ui/ConversationSourceView.h"
#include "ui/UiZoom.h"

namespace {
class MimeComposer final : public ComposerTextEdit {
public:
    using ComposerTextEdit::canInsertFromMimeData;
    using ComposerTextEdit::insertFromMimeData;
};

QString ownedComposerText() {
    return QString::fromUtf8("OWNED: https://example.invalid/issue/42\nChange-Id: I0123456789 中文 🙂 **literal**");
}

QString ownedComposerHtml() {
    return QStringLiteral("<p style=\"background-color:#111111\"><span style=\"color:#c5c5c5;"
                          "background-color:#111111;font-family:'Courier New';font-size:28px;font-weight:700\">"
                          "OWNED: <a href=\"https://example.invalid/issue/42\">https://example.invalid/issue/42</a>"
                          "<br>Change-Id: I0123456789 中文 🙂 **literal**</span></p>");
}

void dropOwnedComposerMime(QTextEdit& editor, const QMimeData& mime) {
    auto* target = editor.viewport();
    const QPointF position(target->width() / 2.0, target->height() / 2.0);
    QDragEnterEvent enter(position.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &enter);
    QDragMoveEvent move(position.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &move);
    QDropEvent drop(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &drop);
}
// Capture only isolated local fixtures; no user history or model request is involved.
bool captureAgentFixture(QWidget& panel, const QString& name) {
    const QString output = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
    if (output.isEmpty()) return true;
    if (!QDir().mkpath(output)) return false;
    QTest::qWait(80);
    return panel.grab().save(QDir(output).filePath(name + QStringLiteral(".png")));
}
class SilentModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                    const std::atomic<bool>& cancel) override {
        (void)request;
        (void)sink;
        (void)cancel;
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
};

class CapturingModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                    const std::atomic<bool>& cancel) override {
        (void)cancel;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            request_ = request;
        }
        if (sink.onText) sink.onText("done");
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
    MaiModelRequest request() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return request_;
    }

private:
    mutable std::mutex mutex_;
    MaiModelRequest request_;
};

}  // namespace

class AgentPanelSessionTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void toolGroupArrowIsLargerAndKeepsItsClickTarget_data();
    void toolGroupArrowIsLargerAndKeepsItsClickTarget();
    void localSessionMenuOffersDelete();
    void desktopAgentSuppliesMarkdownSystemPrompt();
    void composerTextMimeUsesOnlyLiteralText_data();
    void composerTextMimeUsesOnlyLiteralText();
    void composerMimeHandlerAndInlineImagesKeepTheirExistingPath();
    void normalAgentComposerDropsSourceFormattingAndSendsLiteralText();
    void composerDraftsStayInTheirSessions();
    void importedImageSurvivesSwitchAndReachesModel();
};

void AgentPanelSessionTest::toolGroupArrowIsLargerAndKeepsItsClickTarget_data() {
    QVERIFY(registerBundledUiFonts());
    QTest::addColumn<QString>("family");
    QTest::addColumn<QString>("preset");
    QTest::addColumn<qreal>("zoom");
    // Exercise the real preference path: a child with its own QSS can retain
    // the application font despite setFont() on its parent fixture.
    const auto families = UiZoom::availableFontFamilyIds();
    for (int index = 0; index < families.size(); ++index)
        for (const auto& preset : {QStringLiteral("standard"), QStringLiteral("extraLarge")})
            for (qreal zoom : {0.8, 1.0, 2.0}) {
                const auto name = QStringLiteral("font%1-%2-zoom%3").arg(index).arg(preset).arg(zoom).toLatin1();
                QTest::newRow(name.constData()) << families[index] << preset << zoom;
            }
}

void AgentPanelSessionTest::toolGroupArrowIsLargerAndKeepsItsClickTarget() {
    QFETCH(QString, family);
    QFETCH(QString, preset);
    QFETCH(qreal, zoom);
    const qreal oldZoom = UiZoom::factor();
    const QString oldPreset = UiZoom::textPreset();
    const QString oldFamily = UiZoom::fontFamilyId();
    const QFont oldAppFont = qApp->font();
    const auto restore = qScopeGuard([oldZoom, oldPreset, oldFamily, oldAppFont] {
        UiZoom::setFactor(oldZoom);
        UiZoom::setTextPreset(oldPreset);
        UiZoom::setFontFamilyId(oldFamily);
        qApp->setFont(oldAppFont);
        UiZoom::refreshText();
    });
    UiZoom::setFactor(zoom);
    UiZoom::setTextPreset(preset);
    UiZoom::setFontFamilyId(family);
    QFont appFont = qApp->font();
    appFont.setHintingPreference(QFont::PreferNoHinting);
    qApp->setFont(appFont);
    UiZoom::refreshText();
    AgentToolGroupWidget group(QStringLiteral("owned-disclosure"));
    group.setTitle(QStringLiteral("Shell 执行 3 次 · 已完成"));
    group.addDetail(new QLabel(QStringLiteral("Owned tool output")));
    group.show();
    QVERIFY(QTest::qWaitForWindowExposed(&group));
    auto* button = group.disclosureButton();
    QCOMPARE(button->font().family(), UiZoom::fontFamilies().first());
    auto* arrow = group.findChild<QWidget*>(QStringLiteral("agentToolGroupChevron"));
    QVERIFY(arrow);
    QVERIFY(arrow->width() >= UiZoom::s(24));
    QVERIFY(arrow->testAttribute(Qt::WA_TransparentForMouseEvents));
    QVERIFY(button->height() >= UiZoom::s(30));
    QVERIFY(!group.isExpanded());
    QTest::mouseClick(button, Qt::LeftButton, Qt::NoModifier, arrow->mapTo(button, arrow->rect().center()));
    QVERIFY(group.isExpanded());
    QTest::mouseClick(button, Qt::LeftButton);
    QVERIFY(!group.isExpanded());
    const QString evidence = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
    const QString tag = QString::fromLatin1(QTest::currentDataTag());
    if (!evidence.isEmpty()) {
        QDir().mkpath(evidence);
        QVERIFY(group.grab().save(QDir(evidence).filePath(QStringLiteral("larger-tool-disclosure-%1.png").arg(tag))));
    }
    // The button paints its own text while the chevron is a child widget.
    // Its text size hint does not include that child's layout footprint.
    QStyleOptionButton option;
    option.initFrom(button);
    option.text = button->text();
    const QRect content = button->style()->subElementRect(QStyle::SE_PushButtonContents, &option, button);
    const QRect ink = button->fontMetrics().boundingRect(content,
        Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, button->text());
    const QRect chevron(arrow->mapTo(button, QPoint()), arrow->size());
    const qreal dpr = button->devicePixelRatioF();
    QImage textOnly(button->size() * dpr, QImage::Format_ARGB32_Premultiplied);
    textOnly.setDevicePixelRatio(dpr);
    textOnly.fill(Qt::white);
    button->render(&textOnly, QPoint(), QRegion(), QWidget::DrawWindowBackground);
    QImage withChildren(textOnly.size(), textOnly.format());
    withChildren.setDevicePixelRatio(dpr);
    withChildren.fill(Qt::white);
    button->render(&withChildren);
    int erasedInk = 0;
    for (int y = 0; y < textOnly.height(); ++y)
        for (int x = 0; x < textOnly.width(); ++x)
            if (textOnly.pixelColor(x, y).lightness() < 200 &&
                withChildren.pixelColor(x, y).lightness() > 230) ++erasedInk;
    qInfo() << "tool-summary" << button->size() << button->font() << "content" << content
            << "ink" << ink << "chevron" << chevron << "erased-ink" << erasedInk;
    if (!evidence.isEmpty()) {
        QVERIFY(textOnly.save(QDir(evidence).filePath(QStringLiteral("tool-summary-text-only-%1.png").arg(tag))));
        QVERIFY(withChildren.save(QDir(evidence).filePath(QStringLiteral("tool-summary-with-chevron-%1.png").arg(tag))));
    }
    QVERIFY2(ink.right() + UiZoom::s(4) <= chevron.left(),
             "Summary text and chevron must have separate layout space");
    QVERIFY2(content.contains(ink), "The entire summary text must fit the button's text content area");
    QCOMPARE(erasedInk, 0);
}

void AgentPanelSessionTest::localSessionMenuOffersDelete() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    AgentController controller(std::make_unique<SilentModel>(), QString());
    const QString sessionId = controller.createSession(directory.path(), QStringLiteral("测试对话"));
    QVERIFY(!sessionId.isEmpty());
    const QString anotherId = controller.createSession(directory.path(), QStringLiteral("另一段对话"));
    QVERIFY(!anotherId.isEmpty());
    AgentSessionList list(controller);
    list.resize(330, 480);
    list.show();
    list.refresh();
    list.setCurrent(sessionId);
    auto* rows = list.findChild<QListWidget*>();
    QVERIFY(rows != nullptr);
    QListWidgetItem* sessionRow = nullptr;
    for (int index = 0; index < rows->count(); ++index) {
        if (rows->item(index)->data(Qt::UserRole).toString() == anotherId) sessionRow = rows->item(index);
    }
    QVERIFY(sessionRow != nullptr);
    if (qEnvironmentVariableIsSet("MAICHAT_SESSION_LIST_SCREENSHOT"))
        QVERIFY(list.grab().save(qEnvironmentVariable("MAICHAT_SESSION_LIST_SCREENSHOT")));
    const QRect row = rows->visualItemRect(sessionRow);
    QSignalSpy requested(&list, &AgentSessionList::deleteSessionRequested);
    QSignalSpy selected(&list, &AgentSessionList::selected);
    QTest::mouseClick(rows->viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(row.right() - UiZoom::s(24), row.center().y()));
    auto* menu = list.findChild<QMenu*>(QStringLiteral("agentSessionMenu"));
    QTRY_VERIFY(menu != nullptr && menu->isVisible());
    const QImage menuPixels = menu->grab().toImage();
    QCOMPARE(menuPixels.pixelColor(menuPixels.width() / 2, 0),
             QColor(QString::fromLatin1(TypographyTokens::kBorderColor)));
    if (qEnvironmentVariableIsSet("MAICHAT_SESSION_MENU_SCREENSHOT"))
        QVERIFY(menu->grab().save(qEnvironmentVariable("MAICHAT_SESSION_MENU_SCREENSHOT")));
    QCOMPARE(menu->actions().size(), 1);
    QCOMPARE(menu->actions().first()->text(), QStringLiteral("删除对话"));
    menu->actions().first()->trigger();
    QCOMPARE(requested.size(), 1);
    QCOMPARE(requested.takeFirst().at(0).toString(), anotherId);
    QCOMPARE(selected.size(), 0);
    menu->close();
}

void AgentPanelSessionTest::desktopAgentSuppliesMarkdownSystemPrompt() {
    auto model = std::make_unique<CapturingModel>();
    CapturingModel* observer = model.get();
    AgentController controller(std::move(model), QString());
    const QString sessionId = controller.createSession(QDir::currentPath());
    QVERIFY(controller.sendPrompt(sessionId, QStringLiteral("show repositories")));
    controller.agent().waitIdle();

    const MaiModelRequest request = observer->request();
    QVERIFY(!request.messages.empty());
    QCOMPARE(request.messages.front().role, MaiModelRole::User);
    // 核对普通 Desktop 工厂的实际模型请求，费用暂停不应误伤本地工具或其它视频专家。
    const auto hasTool = [&request](const std::string& name) {
        return std::any_of(request.tools.begin(), request.tools.end(),
                           [&name](const MaiToolSpec& tool) { return tool.name == name; });
    };
    QVERIFY(!hasTool("wan_video"));
    for (const char* image : {"wan_image", "kling_bailian_image", "minimax_image", "glm_image", "seedream_image"})
        QVERIFY2(!hasTool(image), image);
    QVERIFY(!hasTool("kling_bailian_video"));
    QVERIFY(!hasTool("minimax_video"));
    QVERIFY(!hasTool("file_read"));
    QVERIFY(hasTool("apply_patch"));
    QVERIFY(hasTool("exec_command"));
    const QString prompt = QString::fromStdString(request.baseInstructions);
    QVERIFY(
        prompt.contains(QStringLiteral("Paid image and video generation is temporarily disabled to control costs.")));
    QVERIFY(!prompt.contains(QStringLiteral("Other listed video models are separate")));
    QVERIFY(!prompt.contains(QStringLiteral("For Kling video, use")));
    QVERIFY(!prompt.contains(QStringLiteral("wan_video mode=")));
    QVERIFY(!prompt.contains(QStringLiteral("For Kling images use")));
    QVERIFY(!prompt.contains(QStringLiteral("For MiniMax images use")));
    QVERIFY(!prompt.contains(QStringLiteral("for Wan images use")));
    QVERIFY(prompt.contains(QStringLiteral("GitHub Flavored Markdown")));
    QVERIFY(prompt.contains(QStringLiteral("table row")));
    QVERIFY(prompt.contains(QStringLiteral("delimiter row")));
    QVERIFY(prompt.contains(QStringLiteral("ask the user to choose")));
    QVERIFY(prompt.contains(QStringLiteral("A model choice is")));
    QVERIFY(prompt.contains(QStringLiteral("Classify an input rejection")));
    QVERIFY(prompt.contains(QStringLiteral("FFmpeg/OpenCV edit")));
    QVERIFY(prompt.contains(QStringLiteral("FFmpeg oil-paint-style derivative")));
    QVERIFY(prompt.contains(QStringLiteral("explicitly forbids a recognizable real-person")));
}

void AgentPanelSessionTest::composerTextMimeUsesOnlyLiteralText_data() {
    QTest::addColumn<QString>("format");
    for (const char* format : {"plain", "html", "markdown", "qrichtext", "markdown-only", "html-only"})
        QTest::newRow(format) << QString::fromLatin1(format);
}

void AgentPanelSessionTest::composerTextMimeUsesOnlyLiteralText() {
    QFETCH(QString, format);
    MimeComposer editor;
    QMimeData mime;
    const QString text = ownedComposerText();
    // text/markdown 排第一时，Qt 6.12 默认解析分支会绕过 acceptRichText。
    if (format.startsWith(QStringLiteral("markdown"))) mime.setData("text/markdown", text.toUtf8());
    if (format == QStringLiteral("html") || format == QStringLiteral("html-only")) mime.setHtml(ownedComposerHtml());
    if (format == QStringLiteral("qrichtext")) mime.setData("application/x-qrichtext", ownedComposerHtml().toUtf8());
    if (!format.endsWith(QStringLiteral("-only"))) mime.setText(text);
    editor.insertFromMimeData(&mime);
    const QString expected = format == QStringLiteral("html-only") ? QString() : text;
    QCOMPARE(editor.toPlainText(), expected);
    QCOMPARE(editor.canInsertFromMimeData(&mime), format != QStringLiteral("html-only"));
    for (QTextBlock block = editor.document()->begin(); block.isValid(); block = block.next()) {
        QCOMPARE(block.blockFormat().background().style(), Qt::NoBrush);
        for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
            const QTextCharFormat style = fragment.fragment().charFormat();
            QCOMPARE(style.background().style(), Qt::NoBrush);
            QVERIFY(!style.isAnchor());
            QVERIFY(!style.font().bold());
            QVERIFY(style.foreground().color() != QColor(QStringLiteral("#c5c5c5")));
        }
    }
    if (!expected.isEmpty()) {
        editor.undo();
        QVERIFY(editor.toPlainText().isEmpty());
        editor.redo();
        QCOMPARE(editor.toPlainText(), expected);
    }
}

void AgentPanelSessionTest::composerMimeHandlerAndInlineImagesKeepTheirExistingPath() {
    MimeComposer editor;
    editor.setPlainText(QStringLiteral("existing draft"));
    QImage image(4, 3, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);
    QMimeData mime;
    mime.setImageData(image);
    mime.setHtml(ownedComposerHtml());
    int calls = 0;
    bool originalMime = false;
    QImage handledImage;
    editor.setMimeHandler([&](const QMimeData* original) {
        ++calls;
        originalMime = original == &mime;
        handledImage = qvariant_cast<QImage>(original->imageData());
        return true;
    });
    QVERIFY(editor.canInsertFromMimeData(&mime));
    QCOMPARE(calls, 0); // 可插入性查询不能调用有副作用的业务 handler。
    editor.insertFromMimeData(&mime);
    QCOMPARE(calls, 1);
    QVERIFY(originalMime);
    QCOMPARE(handledImage, image);
    QCOMPARE(editor.toPlainText(), QStringLiteral("existing draft"));
    mime.setText(QStringLiteral("ALT TEXT MUST NOT LEAK"));
    editor.insertFromMimeData(&mime);
    QCOMPARE(calls, 2);
    QCOMPARE(editor.toPlainText(), QStringLiteral("existing draft"));
    // 纯文本粘贴策略不能禁止业务层用 QTextCursor 插入内联图片。
    editor.document()->addResource(QTextDocument::ImageResource, QUrl(QStringLiteral("owned-image")), image);
    QTextCursor cursor = editor.textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.insertImage(QStringLiteral("owned-image"));
    QVERIFY(editor.toPlainText().contains(QChar(0xFFFC)));
}

void AgentPanelSessionTest::normalAgentComposerDropsSourceFormattingAndSendsLiteralText() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto model = std::make_unique<CapturingModel>();
    auto* captured = model.get();
    AgentController controller(std::move(model), QString());
    ConversationSourceView panel;
    panel.resize(900, 600);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QString session = controller.createSession(directory.path());
    bindMaiAgentConversation(panel, controller, "fixture", session.toStdString());
    auto* editor = panel.findChild<ComposerTextEdit*>(QStringLiteral("conversationSourceComposer"));
    QVERIFY(editor);
    QMimeData mime;
    mime.setHtml(ownedComposerHtml());
    mime.setText(ownedComposerText());
    dropOwnedComposerMime(*editor, mime);
    QCOMPARE(editor->toPlainText(), ownedComposerText());
    QVERIFY(captureAgentFixture(panel, QStringLiteral("composer-owned-source-formatting")));
    QVERIFY(!editor->acceptRichText());
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    auto* send = panel.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(send);
    QTRY_VERIFY(send->isEnabled());
    QTest::mouseClick(send, Qt::LeftButton);
    QVERIFY(finished.wait(15000));
    const auto request = captured->request();
    QVERIFY(!request.messages.empty());
    QCOMPARE(QString::fromStdString(request.messages.back().content), ownedComposerText());
}

void AgentPanelSessionTest::composerDraftsStayInTheirSessions() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    AgentController controller(std::make_unique<SilentModel>(), QString());
    ConversationSourceView view;
    const auto first = controller.createSession(workspace.path()).toStdString();
    const auto second = controller.createSession(workspace.path()).toStdString();
    QVERIFY(!first.empty() && !second.empty() && first != second);
    bindMaiAgentConversation(view, controller, "fixture", first);
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    QVERIFY(editor);
    editor->setPlainText("unsent in first session");
    bindMaiAgentConversation(view, controller, "fixture", second);
    QVERIFY(editor->toPlainText().isEmpty());
    editor->setPlainText("unsent in second session");
    bindMaiAgentConversation(view, controller, "fixture", first);
    QCOMPARE(editor->toPlainText(), "unsent in first session");
    bindMaiAgentConversation(view, controller, "fixture", second);
    QCOMPARE(editor->toPlainText(), "unsent in second session");
    QVERIFY(controller.agent().listMessages(first).empty());
    QVERIFY(controller.agent().listMessages(second).empty());
}

void AgentPanelSessionTest::importedImageSurvivesSwitchAndReachesModel() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString imagePath = directory.filePath(QStringLiteral("pasted.png"));
    QImage image(32, 24, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);
    QVERIFY(image.save(imagePath, "PNG"));

    auto model = std::make_unique<CapturingModel>();
    CapturingModel* captured = model.get();
    AgentController controller(std::move(model), QString());
    ConversationSourceView panel;
    panel.resize(700, 500);
    panel.show();
    panel.enableInlineImages([&] { return directory.path(); });
    const auto first = controller.createSession(directory.path());
    const auto second = controller.createSession(directory.path());
    QVERIFY(controller.setModel(first, "glm-5.3-flash"));
    bindMaiAgentConversation(panel, controller, "fixture", first.toStdString());
    panel.appendFiles({imagePath});
    auto* send = panel.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(send);
    QTRY_VERIFY(send->isEnabled() && panel.hasDraftText());
    QVERIFY(QFile::remove(imagePath));
    bindMaiAgentConversation(panel, controller, "fixture", second.toStdString());
    QVERIFY(!panel.hasDraftText());
    bindMaiAgentConversation(panel, controller, "fixture", first.toStdString());
    QVERIFY(panel.hasDraftText());
    QTRY_VERIFY(send->isEnabled());
    QSignalSpy finished(&controller, &AgentController::turnFinished);
    auto* editor = panel.findChild<ComposerTextEdit*>("conversationSourceComposer");
    QVERIFY(editor);
    QTest::keyClick(editor, Qt::Key_Return);
    // The worker cannot have delivered its queued receipt in this call stack.
    // The original file was removed before sending, so only draft pixels work.
    auto* preview = panel.findChild<QLabel*>("messageImageLabel");
    QVERIFY(preview && !preview->pixmap().isNull());
    QCOMPARE(preview->pixmap().toImage().pixelColor(0, 0), QColor(Qt::blue));
    QVERIFY(!panel.findChild<QLabel*>("messageStatusLabel"));
    QTRY_COMPARE(finished.count(), 1);
    const auto request = captured->request();
    QVERIFY(!request.messages.empty());
    QCOMPARE(request.messages.back().images.size(), std::size_t(1));
    const auto imported = QString::fromStdString(request.messages.back().images.front().path);
    QCOMPARE(QFileInfo(imported).canonicalPath(), DesktopSessionAttachments::attachmentDirectory(directory.path()));
    QCOMPARE(QImage(imported).pixelColor(0, 0), QColor(Qt::blue));
    QTRY_COMPARE(panel.findChildren<QLabel*>("messageImageLabel").size(), 1);
}

QTEST_MAIN(AgentPanelSessionTest)
#include "AgentPanelSessionTest.moc"
