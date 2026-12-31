// Owned widget contracts only: never show a window, capture a screen, start an
// App, touch real account data or call a model provider.
#include "ui/ConversationMessageView.h"
#include "ui/ConversationProtocolPresentation.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QPlainTextEdit>
#include <QLayout>
#include <QMimeData>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QSemaphore>
#include <QScopeGuard>
#include <QFutureWatcher>
#include <type_traits>
#include <QMouseEvent>
#include <QtMath>
#include <QDesktopServices>
#include <QUrl>
#include <QDataStream>
#include <QHideEvent>
#include <QSlider>
#include <QTimer>
#include <QDir>
#include <QFileInfo>
#include <QVBoxLayout>
#include "ui/DesktopAudioPlayback.h"
#include "ui/UiZoom.h"
#include <QFontDatabase>

#include "agent/RemoteIMToolCardWidget.h"
#include "agent/AgentToolDetailRow.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownCodeCopyButtons.h"
#include "markdown/MarkdownLayout.h"
#include "markdown/MarkdownLayoutCache.h"
#include "markdown/MarkdownView.h"
#include <QSignalSpy>
#include "ui/ConversationMessageActions.h"
#include "widgets/ActionPopup.h"

class OwnedFileUrlReceiver final : public QObject {
    Q_OBJECT
public:
    QUrl value;
public slots:
    void receive(const QUrl& url) {
        value = url;
    }
};

class ConversationMessageViewTest : public QObject {
    Q_OBJECT
private slots:
    void protocolPreservesIncomingHumanAndDeliveryWithoutBodyMerging();
    void textKeepsItsIdentityRawSourceAndInlineTime();
    void recycledBodyExpiresOldLeaseAndUsesCurrentActions();
    void timelineDividersFollowRealMessageBoundaries();
    void toolRunKeepsRealPartRoutingAndLazyDetails();
    void toolMemberCallbackKeepsItsIdAfterReplacingTheRun();
    void incomingTextDoesNotShapeAnUnknownDefaultWidth();
    void paintedWidthRoundTripRetainsItsFontCacheIdentity();
    void shortChineseTimeKeepsItsMeasuredLine_data();
    void shortChineseTimeKeepsItsMeasuredLine();
    void attachmentCaptionOwnsInlineTime();
    void localFileReferenceCopiesAreExplicitAndExpireOnRebind();
    void localFileReferenceNativeRenderEvidence();
    void attachmentsKeepTimeInsideTheSameBubble_data();
    void attachmentsKeepTimeInsideTheSameBubble();
    void quoteAndToolDisclosureAreOwnedByTheRow();
    void sendApprovalShowsReadableRecipientAndBody();
    void approvalsUseProjectedState_data();
    void approvalsUseProjectedState();
    void menuOrderAndOwnerLifetimeAreShared();
    void clipboardPreparationUsesOwnedFiles();
    void voiceTimePrecedesBothBubbles();
    void voiceStripFitsShortAndLongRecordings();
    void lateCaptionKeepsTheAttachmentAndTimestamp();
    void retainedOwnerCannotInvokeActionsForAnOldSource();
    void asynchronousCopiesRecheckTheSource_data();
    void asynchronousCopiesRecheckTheSource();
    void streamingCodePreservesReadingState_data();
    void streamingCodePreservesReadingState();
    void replacementDoesNotRetainAnOldSelection();
    void opaqueSourceTargetsDoNotRequireSdkIds_data();
    void opaqueSourceTargetsDoNotRequireSdkIds();
    void rebindExpiresOldActionsAndCopies_data();
    void rebindExpiresOldActionsAndCopies();
    void timestampMovesOnlyBetweenLogicalTailFragments();
    void permissionStateUpdatesKeepTheBody();
    void deferredQuoteDoesNotReviveAfterRebind();
    void typedToolFieldsUseTheHostPagingBoundary();
    void toolCursorDistinguishesOutputFromBlankSpace();
    void pendingImageHasAnExplicitStablePlaceholder();
    void lateAttachmentValuesKeepTheirRow_data();
    void lateAttachmentValuesKeepTheirRow();
    void livePermissionAttachesAndRetractsWithoutRebuildingContent();
    void latePermissionMovesInlineTimeWithoutReplacingBody();
    void inlineVoiceOwnsTheExistingPlayback();
    void warmMetadataDoesNotPauseManuallyResumedVoice();
    void preparedVideoKeepsItsSourcePlaylist_data();
    void preparedVideoKeepsItsSourcePlaylist();
};

static ConversationMessageView::Presentation textPresentation();

void ConversationMessageViewTest::protocolPreservesIncomingHumanAndDeliveryWithoutBodyMerging() {
    RemoteIMMessage source;
    source.id = "owned-im-message";
    source.fromUserId = "owned-peer";
    source.toUserId = "owned-local";
    source.text = QStringLiteral("Owned body 中文");
    source.direction = RemoteIMMessageDirection::Incoming;
    source.status = RemoteIMMessageStatus::Received;
    source.hasQuote = true;
    source.quote = {"owned-original", "owned-author", "owned quote"};
    const auto projected = projectImConversationMessage(source);
    QCOMPARE(projected.role, MaiConversationRole::User);
    QCOMPARE(projected.direction, MaiConversationDirection::Incoming);
    auto result = conversationProtocolPresentation(projected, &projected.parts.front(), source, "12:34");
    QCOMPARE(result.message.direction, source.direction);
    QCOMPARE(result.message.status, source.status);
    QCOMPARE(result.message.text, source.text);
    QCOMPARE(result.logicalMessageId, source.id);
    QVERIFY(result.quote);
    QCOMPARE(result.quote->targetId, source.quote.msgId);
    source.direction = RemoteIMMessageDirection::Outgoing;
    source.status = RemoteIMMessageStatus::Pending;
    const auto pending = projectImConversationMessage(source);
    result = conversationProtocolPresentation(pending, &pending.parts.front(), source);
    QCOMPARE(result.message.status, RemoteIMMessageStatus::Pending);
    QCOMPARE(result.message.direction, RemoteIMMessageDirection::Outgoing);
    MaiConversationMessage compound;
    compound.id = "owned-agent";
    compound.parts = {{"first", MaiConversationPartKind::Text, "before"},
                      {"tool", MaiConversationPartKind::Tool, {}},
                      {"last", MaiConversationPartKind::Text, "after"}};
    result = conversationProtocolPresentation(compound, &compound.parts.back());
    QCOMPARE(result.message.id, QStringLiteral("last"));
    QCOMPARE(result.message.text, QStringLiteral("after"));
    QCOMPARE(result.logicalMessageId, QStringLiteral("owned-agent"));
}

void ConversationMessageViewTest::localFileReferenceCopiesAreExplicitAndExpireOnRebind() {
    // Clipboard assertions are confined to Qt's owned offscreen implementation.
    if (QGuiApplication::platformName() != QStringLiteral("offscreen")) QSKIP("Requires the offscreen clipboard");
    const QString previous = QApplication::clipboard()->text();
    const auto restoreClipboard = qScopeGuard([&] { QApplication::clipboard()->setText(previous); });
    auto value = textPresentation();
    value.timestamp.clear();
    const QString path = QStringLiteral("D:/Apollo Trial/ApolloStatBase.h");
    const QString reference = path + QStringLiteral(":141:2");
    value.message.text = QStringLiteral("[SDK 计时代码](<") + reference + QStringLiteral(">)");
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    auto* body = row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(body);
    body->setFixedSize(400, 180);
    QCOMPARE(body->markdown(), value.message.text);
    QVERIFY(body->plainText().contains(QStringLiteral("[文件] ") + reference));
    QPoint hit(-1, -1);
    // QtTest uses QPoint(0, 0) as its omitted-position sentinel and silently
    // substitutes the widget centre. Choose a real interior hit for injection.
    for (int y = 1; y < body->height() && hit.x() < 0; ++y)
        for (int x = 1; x < body->width() && hit.x() < 0; ++x)
            if (body->fileReferenceAt(QPoint(x, y))) hit = QPoint(x, y);
    QVERIFY(hit.x() >= 0);
    QVERIFY(!hit.isNull());
    QVERIFY(body->fileReferenceAt(hit).has_value());
    QVERIFY(body->linkAt(hit).isEmpty());
    int urlActivations = 0;
    connect(body, &MarkdownLabel::linkActivated, &row, [&](const QString&) { ++urlActivations; });
    const auto copyViaClick = [&](const QString& actionName, bool expire) {
        QApplication::clipboard()->setText(QStringLiteral("owned-clipboard-sentinel"));
        bool sawMenu = false, sawAction = false;
        QTimer::singleShot(0, &row, [&] {
            for (auto* window : QApplication::topLevelWidgets()) {
                auto* popup = dynamic_cast<ActionPopup*>(window);
                if (!popup || !popup->isVisible()) continue;
                const auto closePopup = qScopeGuard([popup] { popup->close(); });
                sawMenu = true;
                const auto menuActions = popup->findChildren<QAction*>();
                for (auto* action : menuActions) {
                    QVERIFY(!action->text().contains(QStringLiteral("打开")));
                    QVERIFY(!action->text().contains(QStringLiteral("预览")));
                    if (action->objectName() != actionName) continue;
                    sawAction = true;
                    if (expire) row.updateActions(actions);  // A→B→A expires the captured menu lease.
                    action->trigger();
                }
            }
        });
        QTest::mousePress(body, Qt::LeftButton, Qt::NoModifier, hit);
        QTest::mouseRelease(body, Qt::LeftButton, Qt::NoModifier, hit);
        QCoreApplication::processEvents();
        QVERIFY(sawMenu && sawAction);
        QCOMPARE(urlActivations, 0);
    };
    copyViaClick(QStringLiteral("messageCopyFileReferenceAction"), false);
    QCOMPARE(QApplication::clipboard()->text(), reference);
    copyViaClick(QStringLiteral("messageCopyFilePathAction"), false);
    QCOMPARE(QApplication::clipboard()->text(), path);
    copyViaClick(QStringLiteral("messageCopyFileReferenceAction"), true);
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned-clipboard-sentinel"));
    // A release from an old source may not open a popup in a new binding.
    int referenceActivations = 0;
    connect(body, &MarkdownLabel::fileReferenceActivated, &row,
            [&](const MarkdownFileReference&, const QPoint&) { ++referenceActivations; });
    QTest::mousePress(body, Qt::LeftButton, Qt::NoModifier, hit);
    row.updateActions(actions);
    QTest::mouseRelease(body, Qt::LeftButton, Qt::NoModifier, hit);
    QCOMPARE(referenceActivations, 0);
    QCOMPARE(body->markdown(), value.message.text);
}

void ConversationMessageViewTest::localFileReferenceNativeRenderEvidence() {
    const QString prefix = qEnvironmentVariable("MAICHAT_FILE_REFERENCE_RENDER_PREFIX");
    if (prefix.isEmpty()) QSKIP("Set MAICHAT_FILE_REFERENCE_RENDER_PREFIX for owned native rendering evidence");
#ifndef Q_OS_WIN
    QSKIP("Native Windows rendering evidence only");
#endif
    QVERIFY(QGuiApplication::platformName() != QStringLiteral("offscreen"));
    QVERIFY(QDir().mkpath(QFileInfo(prefix).absolutePath()));
    const QString path = QStringLiteral("D:/Apollo/u3player-trial/native/engine/inc/stats/ApolloStatBase.h:141");
    const QString source = QStringLiteral("[SDK 计时代码](") + path + QLatin1Char(')');
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    value.message.text = source;
    value.timestamp = QStringLiteral("12:34");
    value.availableWidth = 780;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    QWidget window;
    window.setWindowTitle(QStringLiteral("MaiChat shared row — owned file reference evidence"));
    window.setStyleSheet(QStringLiteral("background:#ffffff;"));
    auto* column = new QVBoxLayout(&window);
    column->setContentsMargins(24, 24, 24, 24);
    auto* row = new ConversationMessageView(value, actions, &window);
    column->addWidget(row);
    column->addStretch();
    window.resize(860, 260);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();
    auto* body = row->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(body);
    QCOMPARE(body->markdown(), source);
    QVERIFY(body->plainText().contains(QStringLiteral("SDK 计时代码 [文件] ") + path));
    QVERIFY(window.grab().save(prefix + QStringLiteral("-row.png")));
    QPoint hit(-1, -1);
    for (int y = 1; y < body->height() && hit.x() < 0; ++y)
        for (int x = 1; x < body->width() && hit.x() < 0; ++x)
            if (body->fileReferenceAt(QPoint(x, y))) hit = QPoint(x, y);
    QVERIFY(hit.x() >= 0 && !hit.isNull());
    QVERIFY(body->linkAt(hit).isEmpty());
    bool menuSaved = false, sawReference = false, sawPath = false, sawOpen = false;
    QTimer::singleShot(50, &window, [&] {
        for (auto* widget : QApplication::topLevelWidgets()) {
            auto* popup = dynamic_cast<ActionPopup*>(widget);
            if (!popup || !popup->isVisible()) continue;
            const auto closePopup = qScopeGuard([popup] { popup->close(); });
            for (auto* action : popup->findChildren<QAction*>()) {
                sawReference |= action->objectName() == QStringLiteral("messageCopyFileReferenceAction");
                sawPath |= action->objectName() == QStringLiteral("messageCopyFilePathAction");
                sawOpen |= action->text().contains(QStringLiteral("打开")) ||
                           action->text().contains(QStringLiteral("预览"));
            }
            menuSaved = popup->grab().save(prefix + QStringLiteral("-menu.png"));
            // Rendering only: close without triggering an action. This slot
            // never reads/writes the native clipboard or opens a local file.
        }
    });
    QTest::mouseClick(body, Qt::LeftButton, Qt::NoModifier, hit);
    QCoreApplication::processEvents();
    QVERIFY(menuSaved && sawReference && sawPath);
    QVERIFY(!sawOpen);
    QCOMPARE(body->markdown(), source);
}

static bool writeSilentVoice(const QString& path, quint32 seconds = 5) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    QDataStream stream(&file);
    stream.setByteOrder(QDataStream::LittleEndian);
    constexpr quint32 rate = 8000;
    const quint32 bytes = rate * seconds * 2;
    stream.writeRawData("RIFF", 4);
    stream << quint32(36 + bytes);
    stream.writeRawData("WAVEfmt ", 8);
    stream << quint32(16) << quint16(1) << quint16(1) << rate << rate * 2 << quint16(2) << quint16(16);
    stream.writeRawData("data", 4);
    stream << bytes;
    return stream.status() == QDataStream::Ok && file.write(QByteArray(bytes, 0)) == bytes;
}

void ConversationMessageViewTest::inlineVoiceOwnsTheExistingPlayback() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-silent.wav"));
    QVERIFY(writeSilentVoice(path));
    auto value = textPresentation();
    value.message.hasVoice = true;
    value.message.voice = {path, 0};
    value.attachmentState = ConversationMessageView::AttachmentState::Ready;
    bool current = true;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [&] { return current; };
    ConversationMessageView row(value, actions);
    auto* button = row.findChild<QPushButton*>(QStringLiteral("messageVoiceButton"));
    QVERIFY(button);
    auto* playback = row.findChild<DesktopAudioPlayback*>(QStringLiteral("messageAudioPlayback"));
    QVERIFY(playback);
    auto* duration = row.findChild<QLabel*>(QStringLiteral("messageVoiceDuration"));
    auto* progress = row.findChild<QSlider*>(QStringLiteral("messageVoiceProgress"));
    QVERIFY(duration && !progress);
    QTRY_COMPARE(duration->text(), QStringLiteral("0:05"));
    QCOMPARE(playback->state(), DesktopAudioPlayback::State::Stopped);
    row.resize(420, row.sizeHint().height());
    row.setAvailableWidth(row.width());
    row.show();
    QVERIFY(QTest::qWaitForWindowExposed(&row));
    auto capture = [&](const QString& phase) {
        const auto prefix = qEnvironmentVariable("MAICHAT_VOICE_SHOT");
        if (!prefix.isEmpty()) QVERIFY(row.grab().save(prefix + "-" + phase + ".png"));
    };
    capture("idle");
    QVERIFY(button->text().isEmpty());
    QVERIFY(button->accessibleName().contains("播放"));
    QVERIFY(!button->toolTip().isEmpty());
    const auto geometry = button->geometry();
    // The time label is part of the same hit area as the waveform.
    const QPoint timePoint = duration->mapTo(button, duration->rect().center());
    QVERIFY(!button->childAt(timePoint));
    QTest::mouseClick(button, Qt::LeftButton, {}, timePoint);
    QTRY_VERIFY(playback->state() == DesktopAudioPlayback::State::Playing && playback->positionUs() > 150000);
    QCOMPARE(duration->text(), QStringLiteral("0:05"));
    QVERIFY(button->text().isEmpty());
    QVERIFY(button->accessibleName().contains("暂停"));
    QCOMPARE(button->geometry(), geometry);
    QVERIFY(playback->seek(2500000));
    QTRY_VERIFY(playback->positionUs() >= 2300000);
    capture("playing");
    QTest::mouseClick(button, Qt::LeftButton);
    QTRY_COMPARE(playback->state(), DesktopAudioPlayback::State::Paused);
    QCOMPARE(button->geometry(), geometry);
    QVERIFY(button->accessibleName().contains("继续"));
    capture("paused");
    button->click();
    QTRY_COMPARE(playback->state(), DesktopAudioPlayback::State::Playing);
    ConversationMessageView::Permission permission;
    permission.targetId = QStringLiteral("owned-late-permission");
    permission.choices = {{ConversationMessageView::PermissionChoiceKind::Reject, "denied", "拒绝"}};
    row.updatePermission(permission);
    QCOMPARE(playback->state(), DesktopAudioPlayback::State::Playing);
    row.updatePermission(std::nullopt);
    QCOMPARE(playback->state(), DesktopAudioPlayback::State::Playing);
    const auto beforeRebind = playback->positionUs();
    row.updateActions(actions);
    QCOMPARE(playback->state(), DesktopAudioPlayback::State::Paused);
    const auto paused = playback->positionUs();
    QVERIFY(qAbs(paused - beforeRebind) < 60000);
    QTest::qWait(100);
    QVERIFY(qAbs(playback->positionUs() - paused) < 60000);
    QCOMPARE(row.findChild<DesktopAudioPlayback*>(), playback);
    button->click();
    QTRY_VERIFY(playback->state() == DesktopAudioPlayback::State::Playing && playback->positionUs() > paused);
    QCOMPARE(duration->text(), QStringLiteral("0:05"));
    QHideEvent hidden;
    QApplication::sendEvent(&row, &hidden);
    QCOMPARE(playback->state(), DesktopAudioPlayback::State::Paused);
    button->click();
    QTRY_COMPARE(playback->state(), DesktopAudioPlayback::State::Playing);
    current = false;  // owner disappears while retained, without a widget destruction
    QTRY_COMPARE(playback->state(), DesktopAudioPlayback::State::Paused);
    current = true;
    QTest::qWait(100);
    QCOMPARE(playback->state(), DesktopAudioPlayback::State::Paused);
}

void ConversationMessageViewTest::warmMetadataDoesNotPauseManuallyResumedVoice() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-warm-silent.wav"));
    QVERIFY(writeSilentVoice(path));
    auto value = textPresentation();
    value.message.hasVoice = true;
    value.message.voice = {path, 0};
    value.attachmentState = ConversationMessageView::AttachmentState::Ready;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    auto* button = row.findChild<QPushButton*>(QStringLiteral("messageVoiceButton"));
    auto* playback = row.findChild<DesktopAudioPlayback*>();
    QVERIFY(button && playback);
    button->click();
    QTRY_VERIFY(playback->state() == DesktopAudioPlayback::State::Playing && playback->positionUs() > 150000);
    row.updateActions(actions);  // retained-page activation is a new binding
    QCOMPARE(playback->state(), DesktopAudioPlayback::State::Paused);
    const auto paused = playback->positionUs();
    button->click();  // the user's explicit resume precedes the warm receipt
    QTRY_VERIFY(playback->state() == DesktopAudioPlayback::State::Playing && playback->positionUs() > paused);
    const auto beforeWarm = playback->positionUs();
    const auto source = row.actionLease();
    auto metadata = value.message;
    metadata.voice.durationSeconds = 5;
    row.updateText(value.message.text + QStringLiteral(" same-source warm text"));
    QVERIFY(row.updateAttachment(metadata, ConversationMessageView::AttachmentState::Ready));
    row.setTimestamp(QStringLiteral("02:45"));
    QVERIFY(source());  // ordinary data does not create a fresh action binding
    QCOMPARE(row.findChild<DesktopAudioPlayback*>(), playback);
    QCOMPARE(row.findChild<QPushButton*>(QStringLiteral("messageVoiceButton")), button);
    QCOMPARE(playback->state(), DesktopAudioPlayback::State::Playing);
    QTRY_VERIFY_WITH_TIMEOUT(playback->positionUs() > beforeWarm + 150000, 1000);
    QCOMPARE(playback->state(), DesktopAudioPlayback::State::Playing);
}

void ConversationMessageViewTest::preparedVideoKeepsItsSourcePlaylist_data() {
    QTest::addColumn<QString>("invalidation");
    QTest::newRow("source-playlist") << QString();
    QTest::newRow("owner-rebind") << QStringLiteral("owner");
    QTest::newRow("attachment-rebind") << QStringLiteral("attachment");
    QTest::newRow("destroy") << QStringLiteral("destroy");
}

void ConversationMessageViewTest::preparedVideoKeepsItsSourcePlaylist() {
    QFETCH(QString, invalidation);
    QTemporaryDir directory;
    const QString first = directory.filePath(QStringLiteral("first.mp4"));
    const QString second = directory.filePath(QStringLiteral("second.mp4"));
    const QString fixture = QFINDTESTDATA("../../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4");
    QVERIFY(QFile::copy(fixture, first));
    QVERIFY(QFile::copy(fixture, second));
    const QString cover = directory.filePath(QStringLiteral("cover.png"));
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(cover));
    auto value = textPresentation();
    value.message.hasVideo = true;
    value.message.video = {first, QStringLiteral("first.mp4"), cover, 1, 1};
    value.attachmentState = ConversationMessageView::AttachmentState::Ready;
    QList<ConversationMessageView::VideoPlaybackCompletion> pending;
    QList<ConversationMessageView::VideoPlayback> opened;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.previewVideo = [&](const auto& playback) { opened.append(playback); };
    actions.prepareVideoPlayback = [&](auto finish) { pending.append(std::move(finish)); };
    auto row = std::make_unique<ConversationMessageView>(value, actions);
    auto* button = row->findChild<QPushButton*>(QStringLiteral("messageVideoButton"));
    QVERIFY(button);
    button->click();
    button->click();
    QCOMPARE(pending.size(), 1);
    QVERIFY(opened.isEmpty());
    ConversationMessageView::VideoPlayback prepared{value.message.video, {first, second}, 123456};
    if (invalidation == QStringLiteral("destroy")) {
        row.reset();
        pending.first()(prepared, {});
        QVERIFY(opened.isEmpty());
        return;
    }
    if (!invalidation.isEmpty()) {
        if (invalidation == QStringLiteral("owner")) row->updateActions(actions);
        else {
            auto late = value.message;
            late.video.localPath = second;
            QVERIFY(row->updateAttachment(late, ConversationMessageView::AttachmentState::Ready));
            prepared.attachment = late.video;
        }
        button->click();
        QCOMPARE(pending.size(), 2);
        pending.first()(prepared, {});
        QVERIFY(opened.isEmpty());
        button->click();
        QCOMPARE(pending.size(), 2);  // an old completion must not clear a new flight
        pending.last()(prepared, {});
    } else pending.first()(prepared, {});
    QCOMPARE(opened.size(), 1);
    QCOMPARE(opened.first().attachment.localPath, invalidation == QStringLiteral("attachment") ? second : first);
    QCOMPARE(opened.first().playlist, QStringList({first, second}));
    QCOMPARE(opened.first().startPositionUs, qint64(123456));
    pending.last()(prepared, {});  // source completion is accepted once
    QCOMPARE(opened.size(), 1);
}

namespace {
template <class Actions, class = void>
struct HasSourceGuard : std::false_type {};
template <class Actions>
struct HasSourceGuard<Actions, std::void_t<decltype(std::declval<Actions&>().isCurrent)>> : std::true_type {};
template <class Actions>
void sourceGuard(Actions& actions, const std::function<bool()>& current) {
    if constexpr (HasSourceGuard<Actions>::value) actions.isCurrent = current;
}
// Run the same stale-owner behavior against the former two-argument boundary
// and the new source-aware one; availability of a field is not the assertion.
template <class Copy>
void invokeCopy(Copy copy, const QString& path, QWidget* owner, const std::function<bool()>& current) {
    if constexpr (std::is_invocable_v<Copy, const QString&, QWidget*, const std::function<bool()>&>)
        copy(path, owner, current);
    else
        copy(path, owner);
}
}  // namespace

void ConversationMessageViewTest::latePermissionMovesInlineTimeWithoutReplacingBody() {
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    auto* body = row.findChild<MarkdownLabel*>();
    QVERIFY(body->plainText().endsWith(value.timestamp));
    ConversationMessageView::Permission permission;
    permission.targetId = "per_late_source";
    permission.choices = {{ConversationMessageView::PermissionChoiceKind::Approve, "approved", "同意本次"},
                          {ConversationMessageView::PermissionChoiceKind::Reject, "denied", "拒绝"}};
    row.updatePermission(permission);
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QVERIFY(!body->plainText().contains(value.timestamp));
    QVERIFY(row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")));
    row.updatePermission(std::nullopt);
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QVERIFY(body->plainText().endsWith(value.timestamp));
    QVERIFY(!row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")));
}

void ConversationMessageViewTest::livePermissionAttachesAndRetractsWithoutRebuildingContent() {
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    ConversationToolPresentation tool;
    tool.messageId = "msg_real";
    tool.partId = value.message.id;
    tool.toolName = "exec_command";
    tool.state = "running";
    tool.fields[ConversationToolField::Output].text = "owned output";
    value.tool = tool;
    value.quote = ConversationMessageView::Quote{"msg_quote", {}, "owned snapshot"};
    QStringList targets;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.decidePermission = [&](const auto& decision) { targets.append(decision.targetId); };
    ConversationMessageView row(value, actions);
    auto* card = row.findChild<RemoteIMToolCardWidget*>();
    auto* time = row.findChild<QLabel*>(QStringLiteral("messageTimeLabel"));
    auto* quote = row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock"));
    QVERIFY(card && time && quote);
    const auto before = row.actionLease();
    ConversationMessageView::Permission permission;
    permission.targetId = "per_live_actual";
    permission.choices = {{ConversationMessageView::PermissionChoiceKind::Approve, "approved", "同意本次"},
                          {ConversationMessageView::PermissionChoiceKind::Reject, "denied", "拒绝"}};
    row.updatePermission(permission);
    QVERIFY(!before());
    auto* old = row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"));
    QVERIFY(old);
    old->click();
    QCOMPARE(targets, QStringList({permission.targetId}));
    const auto lease = row.actionLease();
    permission.targetId = "per_second_actual";
    row.updatePermission(permission);
    QVERIFY(!lease());
    old->click();
    QCOMPARE(targets.size(), 1);
    row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"))->click();
    QCOMPARE(targets.last(), permission.targetId);
    const auto active = row.actionLease();
    row.updatePermission(std::nullopt);
    QVERIFY(!active());
    QVERIFY(!row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")));
    QCOMPARE(row.findChild<RemoteIMToolCardWidget*>(), card);
    QCOMPARE(row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")), time);
    QCOMPARE(row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock")), quote);
}

void ConversationMessageViewTest::lateAttachmentValuesKeepTheirRow_data() {
    QTest::addColumn<int>("kind");
    QTest::newRow("image") << 0;
    QTest::newRow("voice") << 1;
    QTest::newRow("video") << 2;
    QTest::newRow("file") << 3;
}

void ConversationMessageViewTest::lateAttachmentValuesKeepTheirRow() {
    QFETCH(int, kind);
    QTemporaryDir directory;
    const QString imagePath = directory.filePath(QStringLiteral("owned.png"));
    QImage image(12, 8, QImage::Format_ARGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(imagePath));
    auto value = textPresentation();
    value.message.hasImage = kind == 0;
    value.message.hasVoice = kind == 1;
    value.message.hasVideo = kind == 2;
    value.message.hasFile = kind == 3;
    value.attachmentState = ConversationMessageView::AttachmentState::Pending;
    const QString object = kind == 0   ? QStringLiteral("messageImageLabel")
                           : kind == 1 ? QStringLiteral("messageVoiceButton")
                           : kind == 2 ? QStringLiteral("messageVideoButton")
                                       : QStringLiteral("messageFileButton");
    RemoteIMMessage ready = value.message;
    QString expected;
    if (kind == 0) {
        ready.image = {imagePath, 12, 8, 100};
        expected = imagePath;
    }
    if (kind == 1) {
        expected = directory.filePath(QStringLiteral("owned.wav"));
        QVERIFY(writeSilentVoice(expected));
        ready.voice = {expected, 17};
    }
    if (kind == 2) {
        expected = directory.filePath(QStringLiteral("owned.mp4"));
        QVERIFY(QFile::copy(QFINDTESTDATA("../../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4"), expected));
        ready.video = {expected, QStringLiteral("late.mp4"), imagePath, 42, 100};
    }
    if (kind == 3) {
        expected = directory.filePath(QStringLiteral("owned.md"));
        QFile file(expected);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("owned attachment");
        file.close();
        ready.file = {expected, QStringLiteral("late.md"), QStringLiteral("text/markdown"), 16};
    }
    int previews = 0, retries = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.previewImage = [&](const QString& path, QWidget*) {
        QCOMPARE(path, expected);
        ++previews;
    };
    actions.previewVideo = [&](const auto& file) {
        QCOMPARE(file.attachment.localPath, expected);
        ++previews;
    };
    actions.previewFile = [&](const auto& file) {
        QCOMPARE(file.localPath, expected);
        QCOMPARE(file.fileName, QStringLiteral("late.md"));
        ++previews;
    };
    actions.retryAttachment = [&] { ++retries; };
    ConversationMessageView row(value, actions);
    auto* control = row.findChild<QWidget*>(object);
    QVERIFY(control);
    auto* time = row.findChild<QLabel*>(QStringLiteral("messageTimeLabel"));
    auto* body = row.findChild<MarkdownLabel*>();
    if (kind == 0 || kind == 3) {
        QVERIFY(!time);
        QVERIFY(body);
        QVERIFY(body->plainText().endsWith(value.timestamp));
    } else {
        QVERIFY(time);
    }
    if (kind == 1) {
        QVERIFY(qobject_cast<QPushButton*>(control)->text().isEmpty());
        QVERIFY(control->accessibleName().contains("正在加载"));
    }
    const auto lease = row.actionLease();
    QVERIFY(row.updateAttachment(ready, ConversationMessageView::AttachmentState::Ready));
    QCOMPARE(row.findChild<QWidget*>(object), control);
    QCOMPARE(row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")), time);
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QVERIFY(lease());
    OwnedFileUrlReceiver receiver;
    if (kind == 1) QDesktopServices::setUrlHandler(QStringLiteral("file"), &receiver, "receive");
    const auto reset = qScopeGuard([&] {
        if (kind == 1) QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
    });
    const auto activate = [&] {
        if (auto* button = qobject_cast<QPushButton*>(control))
            button->click();
        else {
            QMouseEvent event(QEvent::MouseButtonRelease, QPointF(1, 1), QPointF(1, 1), Qt::LeftButton, Qt::NoButton,
                              Qt::NoModifier);
            QApplication::sendEvent(control, &event);
        }
    };
    if (kind == 0) {
        auto* label = qobject_cast<QLabel*>(control);
        QTRY_VERIFY(!label->pixmap().isNull());
    }
    activate();
    if (kind == 1) {
        QVERIFY(receiver.value.isEmpty());
        auto* audio = row.findChild<DesktopAudioPlayback*>();
        QVERIFY(audio);
        QCOMPARE(audio->source(), expected);
        QVERIFY(audio->state() == DesktopAudioPlayback::State::Starting || audio->state() == DesktopAudioPlayback::State::Playing);
    } else
        QCOMPARE(previews, 1);
    auto foreign = ready;
    foreign.id = QStringLiteral("different-fragment");
    QVERIFY(!row.updateAttachment(foreign, ConversationMessageView::AttachmentState::Ready));
    QVERIFY(row.updateAttachment(ready, ConversationMessageView::AttachmentState::Failed));
    activate();
    QCOMPARE(retries, 1);
    QCOMPARE(row.findChild<QWidget*>(object), control);
    QCOMPARE(row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")), time);
    if (kind == 0)
        QCOMPARE(qobject_cast<QLabel*>(control)->text(), QStringLiteral("图片加载失败"));
    else if (kind == 1) {
        QVERIFY(qobject_cast<QPushButton*>(control)->text().isEmpty());
        QVERIFY(control->accessibleName().contains("重试"));
        QVERIFY(control->toolTip().contains("加载失败"));
    } else if (kind == 2)
        QVERIFY(control->toolTip().contains(QStringLiteral("视频加载失败")));
    else
        QVERIFY(qobject_cast<QPushButton*>(control)->text().contains(QStringLiteral("加载失败")));
}

void ConversationMessageViewTest::pendingImageHasAnExplicitStablePlaceholder() {
    auto value = textPresentation();
    value.message.hasImage = true;
    value.message.text.clear();
    value.attachmentState = ConversationMessageView::AttachmentState::Pending;
    ConversationMessageView row(value, {});
    auto* image = row.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(image);
    QCOMPARE(image->text(), QStringLiteral("正在加载图片…"));
    QVERIFY(image->minimumWidth() > 0 && image->minimumHeight() > 0);
}

void ConversationMessageViewTest::toolCursorDistinguishesOutputFromBlankSpace() {
    auto value = textPresentation();
    value.message.text.clear();
    value.availableWidth = 720;
    ConversationToolPresentation tool;
    tool.messageId = "message";
    tool.partId = "command";
    tool.toolName = "exec_command";
    tool.state = "completed";
    tool.fields[ConversationToolField::Output] = {"owned output", {}, true, false, false, false};
    value.tool = tool;
    value.toolExpanded = true;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    row.resize(720, 360);
    row.show();
    auto* card = row.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    QCOMPARE(card->disclosureButton()->cursor().shape(), Qt::PointingHandCursor);
    QLabel* output = nullptr;
    for (auto* label : card->findChildren<QLabel*>("remoteAgentToolFieldText"))
        if (label->property("detailField") == "output") output = label;
    QVERIFY(output && output->isVisible());
    const auto hover = [&](int x) {
        const QPoint pos(x, output->fontMetrics().height() / 2);
        QMouseEvent move(QEvent::MouseMove, pos, output->mapToGlobal(pos), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(output, &move);
        return output->cursor().shape();
    };
    QCOMPARE(hover(3), Qt::IBeamCursor);
    QCOMPARE(hover(output->width() - 5), Qt::ArrowCursor);
}

void ConversationMessageViewTest::typedToolFieldsUseTheHostPagingBoundary() {
    auto value = textPresentation();
    QVERIFY(!value.message.hasToolCard);
    QVERIFY(!value.toolCard);
    ConversationToolPresentation tool;
    tool.messageId = "msg_real_source";
    tool.partId = "prt_real_source";
    tool.toolName = "exec_command";
    tool.displayName = "Shell";
    tool.state = "completed";
    const QString first = QStringLiteral("owned-first-") + QStringLiteral("x").repeated(9000);
    tool.fields[ConversationToolField::Output] = {first, QStringLiteral("继续加载"), true, true, true, false};
    value.tool = tool;
    value.toolExpanded = true;
    int reads = 0;
    bool current = true;
    ConversationMessageView* target = nullptr;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [&] { return current; };
    actions.loadToolField = [&](const ConversationToolFieldRequest& request) {
        QCOMPARE(request.messageId, tool.messageId);
        QCOMPARE(request.partId, tool.partId);
        QCOMPARE(request.field, ConversationToolField::Output);
        ++reads;
        auto page = tool;
        page.fields[ConversationToolField::Output].text += QStringLiteral("-owned-backend-next-page");
        page.fields[ConversationToolField::Output].canLoad = false;
        target->updateToolPresentation(page);
    };
    ConversationMessageView row(value, actions);
    target = &row;
    auto* card = row.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    QVERIFY(card->card().isEmpty());
    QLabel* output = nullptr;
    QPushButton* more = nullptr;
    for (auto* label : row.findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
        if (label->property("detailField") == QStringLiteral("output")) output = label;
    for (auto* button : row.findChildren<QPushButton*>(QStringLiteral("remoteAgentToolFieldMore")))
        if (button->property("detailField") == QStringLiteral("output")) more = button;
    QVERIFY(output && more);
    QCOMPARE(output->text(), first);
    output->setSelection(0, 5);
    current = false;
    more->click();
    QCOMPARE(reads, 0);
    current = true;
    more->click();
    QCOMPARE(reads, 1);
    QCOMPARE(row.findChild<RemoteIMToolCardWidget*>(), card);
    QCOMPARE(output->selectedText(), QStringLiteral("owned"));
    QVERIFY(output->text().endsWith(QStringLiteral("-owned-backend-next-page")));
    QVERIFY(more->isHidden());
    auto foreign = tool;
    foreign.partId = "prt_foreign";
    row.updateToolPresentation(foreign);
    QVERIFY(output->text().endsWith(QStringLiteral("-owned-backend-next-page")));
    QCOMPARE(AgentToolDetailRow::displayFields(), QStringList({"input", "cwd", "output", "error"}));
    QCOMPARE(AgentToolDetailRow::fields(), QStringList({"input", "output", "error"}));
}

void ConversationMessageViewTest::opaqueSourceTargetsDoNotRequireSdkIds_data() {
    QTest::addColumn<bool>("permission");
    QTest::newRow("core-quote") << false;
    QTest::newRow("core-permission") << true;
}

void ConversationMessageViewTest::opaqueSourceTargetsDoNotRequireSdkIds() {
    QFETCH(bool, permission);
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    QVERIFY(!value.message.hasQuote && !value.message.hasApprovalRequest);
    QVERIFY(value.message.quote.msgId.isEmpty() && value.message.approvalRequest.token.isEmpty());
    if (permission) {
        ConversationMessageView::Permission request;
        request.targetId = QStringLiteral("per_actual-core-request");
        request.choices = {
            {ConversationMessageView::PermissionChoiceKind::Approve, QStringLiteral("approved"),
             QStringLiteral("同意本次")},
            {ConversationMessageView::PermissionChoiceKind::Reject, QStringLiteral("denied"), QStringLiteral("拒绝")}};
        value.permission = request;
    } else
        value.quote = ConversationMessageView::Quote{QStringLiteral("msg_actual-core-target"), QStringLiteral("source"),
                                                     QStringLiteral("real source snapshot")};
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    if (permission)
        QVERIFY(row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")));
    else
        QVERIFY(row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock")));
}

void ConversationMessageViewTest::rebindExpiresOldActionsAndCopies_data() {
    QTest::addColumn<bool>("image");
    QTest::newRow("image-aba") << true;
    QTest::newRow("file-aba") << false;
}

void ConversationMessageViewTest::rebindExpiresOldActionsAndCopies() {
    QFETCH(bool, image);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned.png"));
    QImage pixels(2, 3, QImage::Format_ARGB32);
    pixels.fill(Qt::blue);
    QVERIFY(pixels.save(path));
    bool available = true;
    int oldReplies = 0, newReplies = 0;
    ConversationMessageView::Actions first;
    first.isCurrent = [&] { return available; };
    first.reply = [&] { ++oldReplies; };
    ConversationMessageView row(textPresentation(), first);
    auto* body = row.findChild<MarkdownLabel*>();
    body->selectAll();
    const QString selection = body->selectedText();
    const QPointer<QAction> oldRaw = row.findChild<QAction*>(QStringLiteral("copyOriginalDataAction"));
    const auto oldLease = row.actionLease();
    ActionPopup oldMenu(&row);
    ConversationMessageActions::Callbacks oldCallbacks;
    oldCallbacks.isCurrent = oldLease;
    oldCallbacks.reply = first.reply;
    ConversationMessageActions::populate(oldMenu, &row, oldCallbacks);
    auto* oldReply = oldMenu.findChild<QAction*>(QStringLiteral("messageReplyAction"));
    QVERIFY(oldReply);
    auto* pool = QThreadPool::globalInstance();
    const int threads = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    QSemaphore entered, release;
    pool->start([&] {
        entered.release();
        release.acquire();
    });
    const auto finish = qScopeGuard([&] {
        release.release();
        pool->waitForDone();
        pool->setMaxThreadCount(threads);
    });
    QVERIFY(entered.tryAcquire(1, 2000));
    QApplication::clipboard()->setText(QStringLiteral("owned sentinel"));
    if (image)
        ConversationMessageActions::copyImage(path, &row, oldLease);
    else
        ConversationMessageActions::copyFile(path, &row, oldLease);
    available = false;
    ConversationMessageView::Actions next;
    next.isCurrent = [&] { return available; };
    next.reply = [&] { ++newReplies; };
    row.updateActions(next);
    available = true;  // retained A->B->A, same mutable predicate returns true again
    QVERIFY(!oldLease());
    QVERIFY(row.actionLease()());
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QCOMPARE(body->selectedText(), selection);
    oldReply->trigger();
    QCOMPARE(oldReplies, 0);
    QCOMPARE(newReplies, 0);
    if (oldRaw) oldRaw->trigger();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    auto* raw = row.findChild<QAction*>(QStringLiteral("copyOriginalDataAction"));
    QVERIFY(raw);
    QVERIFY(raw != oldRaw.data());
    raw->trigger();
    QCOMPARE(QApplication::clipboard()->text(), textPresentation().message.text);
    QApplication::clipboard()->setText(QStringLiteral("owned sentinel"));
    release.release();
    QTRY_VERIFY(row.findChildren<QFutureWatcherBase*>().isEmpty());
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    ActionPopup fresh(&row);
    ConversationMessageActions::Callbacks freshCallbacks;
    freshCallbacks.isCurrent = row.actionLease();
    freshCallbacks.reply = next.reply;
    ConversationMessageActions::populate(fresh, &row, freshCallbacks);
    fresh.findChild<QAction*>(QStringLiteral("messageReplyAction"))->trigger();
    QCOMPARE(newReplies, 1);
    if (image)
        ConversationMessageActions::copyImage(path, &row, row.actionLease());
    else
        ConversationMessageActions::copyFile(path, &row, row.actionLease());
    QTRY_VERIFY(QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->hasUrls());
}

void ConversationMessageViewTest::timestampMovesOnlyBetweenLogicalTailFragments() {
    auto first = textPresentation();
    auto second = first;
    second.message.id = "part-tail";
    second.timestamp.clear();
    ConversationMessageView a(first, {}), b(second, {});
    auto* bodyA = a.findChild<MarkdownLabel*>();
    auto* bodyB = b.findChild<MarkdownLabel*>();
    a.setTimestamp({});
    b.setTimestamp(first.timestamp);
    QCOMPARE(a.findChild<MarkdownLabel*>(), bodyA);
    QCOMPARE(b.findChild<MarkdownLabel*>(), bodyB);
    QVERIFY(!bodyA->plainText().contains(first.timestamp));
    QVERIFY(bodyB->plainText().endsWith(first.timestamp));
}

void ConversationMessageViewTest::permissionStateUpdatesKeepTheBody() {
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    ConversationMessageView::Permission permission;
    permission.targetId = "per_actual-request";
    permission.choices = {{ConversationMessageView::PermissionChoiceKind::Approve, "approved", "同意本次"},
                          {ConversationMessageView::PermissionChoiceKind::Reject, "denied", "拒绝"}};
    value.permission = permission;
    int decisions = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.decidePermission = [&](const auto& decision) {
        QCOMPARE(decision.targetId, permission.targetId);
        QCOMPARE(decision.choiceKey, QStringLiteral("approved"));
        ++decisions;
    };
    ConversationMessageView row(value, actions);
    auto* body = row.findChild<MarkdownLabel*>();
    auto* old = row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"));
    QVERIFY(old);
    old->click();
    QCOMPARE(decisions, 1);
    row.setPermissionState(ConversationMessageView::ApprovalState::Sending);
    QCOMPARE(row.findChild<MarkdownLabel*>(), body);
    QVERIFY(!row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")));
    QVERIFY(row.findChild<QLabel*>(QStringLiteral("approvalSentLabel")));
    old->click();
    QCOMPARE(decisions, 1);
    row.setPermissionState(ConversationMessageView::ApprovalState::Available);
    row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"))->click();
    QCOMPARE(decisions, 2);
}

void ConversationMessageViewTest::deferredQuoteDoesNotReviveAfterRebind() {
    auto value = textPresentation();
    value.quote = ConversationMessageView::Quote{"msg_actual-core", {}, "source snapshot"};
    int oldCalls = 0, newCalls = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.openQuote = [&](const QString&) { ++oldCalls; };
    ConversationMessageView row(value, actions);
    auto* quote = row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock"));
    QVERIFY(quote);
    const auto release = [&] {
        QMouseEvent event(QEvent::MouseButtonRelease, QPointF(1, 1), QPointF(1, 1), Qt::LeftButton, Qt::NoButton,
                          Qt::NoModifier);
        QApplication::sendEvent(quote, &event);
    };
    release();
    actions.openQuote = [&](const QString& target) {
        QCOMPARE(target, value.quote->targetId);
        ++newCalls;
    };
    row.updateActions(actions);
    QCoreApplication::processEvents();
    QCOMPARE(oldCalls, 0);
    QCOMPARE(newCalls, 0);
    release();
    QCoreApplication::processEvents();
    QCOMPARE(newCalls, 1);
}

void ConversationMessageViewTest::streamingCodePreservesReadingState_data() {
    QTest::addColumn<bool>("keepSelection");
    QTest::newRow("existing-selection") << true;
    QTest::newRow("existing-horizontal-offset") << false;
}

void ConversationMessageViewTest::streamingCodePreservesReadingState() {
    QFETCH(bool, keepSelection);
    auto value = textPresentation();
    value.timestamp.clear();
    value.message.text = QStringLiteral("Before\n\n```text\nHEAD_") + QStringLiteral("0123456789").repeated(12) +
                         QStringLiteral("_TAIL_MARKER\n");  // streaming, unclosed fenced block
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    auto* body = row.findChild<MarkdownLabel*>();
    QVERIFY(body);
    body->resize(260, body->heightForWidth(260));
    MarkdownLayout reference;
    reference.layout(MarkdownDocument::parse(value.message.text), body->theme(), body->width());
    QCOMPARE(reference.codeBlocks().size(), 1);
    const auto& code = reference.codeBlocks().first();
    QVERIFY(code.maximumOffset() > 0);
    const auto mouse = [&](QEvent::Type type, const QPoint& point, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, QPointF(point), QPointF(point), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(body, &event);
    };
    const auto click = [&](const QPoint& point) {
        mouse(QEvent::MouseButtonPress, point, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, point, Qt::LeftButton, Qt::NoButton);
    };
    click(QPoint(qFloor(code.scrollTrack().right()), qRound(code.scrollTrack().center().y())));
    const QHash<int, qreal> offsets{{0, code.maximumOffset()}};
    const int start = reference.selectableText().indexOf(QStringLiteral("TAIL_MARKER"));
    const auto pointFor = [&](int position) {
        for (int y = qCeil(code.viewport.top()); y <= qFloor(code.viewport.bottom()); ++y)
            for (int x = qCeil(code.viewport.left()); x <= qFloor(code.viewport.right()); ++x)
                if (reference.positionAt(QPointF(x, y), offsets) == position) return QPoint(x, y);
        return QPoint(-1, -1);
    };
    const QPoint from = pointFor(start), to = pointFor(start + 11);
    QVERIFY(from.x() >= 0 && to.x() >= 0);
    const auto selectTail = [&] {
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    };
    selectTail();
    QCOMPARE(body->selectedText(), QStringLiteral("TAIL_MARKER"));
    if (!keepSelection) body->clearSelection();
    row.updateText(value.message.text + QStringLiteral("owned streamed second line\n"));
    body->resize(260, body->heightForWidth(260));
    if (!keepSelection) selectTail();  // same visible pixels must still address the old tail
    QCOMPARE(body->selectedText(), QStringLiteral("TAIL_MARKER"));
}

void ConversationMessageViewTest::replacementDoesNotRetainAnOldSelection() {
    auto value = textPresentation();
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    auto* body = row.findChild<MarkdownLabel*>();
    body->selectAll();
    QVERIFY(body->hasSelection());
    row.updateText(QStringLiteral("Different replacement"));
    QVERIFY(!body->hasSelection());
    QCOMPARE(body->markdown(), QStringLiteral("Different replacement"));
}

void ConversationMessageViewTest::retainedOwnerCannotInvokeActionsForAnOldSource() {
    bool current = false;
    QWidget owner;
    ActionPopup popup(&owner);
    ConversationMessageActions::Callbacks callbacks;
    int replies = 0;
    callbacks.reply = [&] { ++replies; };
    sourceGuard(callbacks, [&] { return current; });
    ConversationMessageActions::populate(popup, &owner, callbacks);
    auto* reply = popup.findChild<QAction*>(QStringLiteral("messageReplyAction"));
    QVERIFY(reply);
    reply->trigger();
    QCOMPARE(replies, 0);
    current = true;
    reply->trigger();
    QCOMPARE(replies, 1);
    current = false;
    reply->trigger();
    QCOMPARE(replies, 1);

    auto value = textPresentation();
    ConversationMessageView::Actions actions;
    sourceGuard(actions, [&] { return current; });
    ConversationMessageView row(value, actions);
    auto* original = row.findChild<QAction*>(QStringLiteral("copyOriginalDataAction"));
    QVERIFY(original);
    QApplication::clipboard()->setText(QStringLiteral("owned sentinel"));
    original->trigger();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    auto* body = row.findChild<MarkdownLabel*>();
    QVERIFY(body);
    current = true;
    body->selectAll();
    QVERIFY(body->hasSelection());
    current = false;
    body->copySelection();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    MarkdownCodeCopyButton code(&owner);
    code.configure(QStringLiteral("owned code"), body->theme(), 1, [&] { return current; });
    code.click();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    current = true;
    code.click();
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned code"));
}

void ConversationMessageViewTest::asynchronousCopiesRecheckTheSource_data() {
    QTest::addColumn<bool>("image");
    QTest::newRow("image-retained-owner") << true;
    QTest::newRow("file-retained-owner") << false;
}

void ConversationMessageViewTest::asynchronousCopiesRecheckTheSource() {
    QFETCH(bool, image);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned.png"));
    QImage pixels(2, 3, QImage::Format_ARGB32);
    pixels.fill(Qt::blue);
    QVERIFY(pixels.save(path));
    QWidget owner;
    bool current = true;
    auto* pool = QThreadPool::globalInstance();
    const int before = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    QSemaphore entered, release;
    pool->start([&] {
        entered.release();
        release.acquire();
    });
    const auto finish = qScopeGuard([&] {
        release.release();
        pool->waitForDone();
        pool->setMaxThreadCount(before);
    });
    QVERIFY(entered.tryAcquire(1, 2000));
    QApplication::clipboard()->setText(QStringLiteral("owned sentinel"));
    if (image)
        invokeCopy(&ConversationMessageActions::copyImage, path, &owner, [&] { return current; });
    else
        invokeCopy(&ConversationMessageActions::copyFile, path, &owner, [&] { return current; });
    QVERIFY(!owner.findChildren<QFutureWatcherBase*>().isEmpty());
    current = false;  // same QWidget, different account/session generation
    release.release();
    QTRY_VERIFY(owner.findChildren<QFutureWatcherBase*>().isEmpty());
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned sentinel"));
    if (image)
        invokeCopy(&ConversationMessageActions::copyImage, path, &owner, [&] { return current; });
    else
        invokeCopy(&ConversationMessageActions::copyFile, path, &owner, [&] { return current; });
    QVERIFY(owner.findChildren<QFutureWatcherBase*>().isEmpty());  // reject before I/O, too
}

static ConversationMessageView::Presentation textPresentation() {
    ConversationMessageView::Presentation value;
    value.message.id = QStringLiteral("part-owned");
    value.logicalMessageId = QStringLiteral("logical-owned");
    value.message.direction = RemoteIMMessageDirection::Outgoing;
    value.message.text = QStringLiteral("**owned text** and `source`");
    value.timestamp = QStringLiteral("12:34");
    value.availableWidth = 720;
    return value;
}

void ConversationMessageViewTest::recycledBodyExpiresOldLeaseAndUsesCurrentActions() {
    QWidget pool;
    auto a = textPresentation();
    a.message.direction = RemoteIMMessageDirection::Incoming;
    auto b = a;
    b.message.id = b.logicalMessageId = "second-id";
    b.message.text = "second body";
    b.timestamp = "15:40";
    int firstCalls = 0, replies = 0, forwards = 0;
    ConversationMessageView::Actions first, second;
    first.isCurrent = second.isCurrent = [] { return true; };
    first.reply = first.forward = [&] { ++firstCalls; };
    second.reply = [&] { ++replies; };
    second.forward = [&] { ++forwards; };
    ConversationMessageView rowA(a, first), rowB(b, second);
    rowA.resize(760, 120);
    rowB.resize(760, 120);
    rowA.show();
    rowB.show();
    QVERIFY(QTest::qWaitForWindowExposed(&rowB));
    auto* oldBody = rowA.findChild<MarkdownLabel*>();
    QVERIFY(oldBody);
    const auto expired = rowA.actionLease();
    oldBody->selectAll();
    QVERIFY(!rowA.parkTextBody(&pool));
    oldBody->clearSelection();
    rowA.clearFocus();
    QVERIFY(rowA.parkTextBody(&pool));
    QVERIFY(!expired());
    QWidget other;
    rowB.findChild<MarkdownLabel*>()->clearFocus();
    QVERIFY(rowB.parkTextBody(&other));
    rowB.restoreTextBody(&pool);
    QCOMPARE(rowB.findChild<MarkdownLabel*>(), oldBody);
    QCOMPARE(oldBody->markdown(), b.message.text);
    QCOMPARE(oldBody->property("messageTimestamp").toString(), b.timestamp);
    QVERIFY(!oldBody->hasSelection());
    QVERIFY(!expired());
    for (const char* name : {"messageReplyAction", "messageForwardAction"}) {
        bool found = false;
        QTimer::singleShot(0, &rowB, [&] {
            auto* popup = QApplication::activePopupWidget();
            if (!popup) return;
            if (auto* action = popup->findChild<QAction*>(name)) {
                found = true;
                action->trigger();
            }
            popup->close();
        });
        QContextMenuEvent menu(QContextMenuEvent::Mouse, QPoint(4, 4), oldBody->mapToGlobal(QPoint(4, 4)));
        QApplication::sendEvent(oldBody, &menu);
        QVERIFY(found);
    }
    QCOMPARE(firstCalls, 0);
    QCOMPARE(replies, 1);
    QCOMPARE(forwards, 1);
}

void ConversationMessageViewTest::textKeepsItsIdentityRawSourceAndInlineTime() {
    auto value = textPresentation();
    ConversationMessageView::Actions owned;
    owned.isCurrent = [] { return true; };
    ConversationMessageView row(value, owned);
    QCOMPARE(row.logicalMessageId(), value.logicalMessageId);
    auto* body = row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(body);
    QCOMPARE(body->markdown(), value.message.text);
    QCOMPARE(body->property("messageTimestamp").toString(), value.timestamp);
    QVERIFY(body->plainText().contains(QStringLiteral("owned text")));
    QVERIFY(body->plainText().endsWith(value.timestamp));
    QVERIFY(!row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")));
    auto* bubble = row.findChild<QWidget*>(QStringLiteral("messageBubbleOutgoing"));
    QVERIFY(bubble);
    QVERIFY(bubble->maximumWidth() <= value.availableWidth);
    const QString updated = QStringLiteral("**next** `Prepare`` raw");
    row.updateText(updated);
    QCOMPARE(row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView")), body);
    QCOMPARE(body->markdown(), updated);
    auto* original = body->findChild<QAction*>(QStringLiteral("copyOriginalDataAction"));
    QVERIFY(original);
    original->trigger();
    QCOMPARE(QApplication::clipboard()->text(), updated);
    row.setAvailableWidth(340);
    QVERIFY(bubble->maximumWidth() <= 340);
}

// Exercise the final bubble width, not just the unwrapped plainText string:
// a single source paragraph may still paint the timestamp on a second line.
void ConversationMessageViewTest::shortChineseTimeKeepsItsMeasuredLine_data() {
    QTest::addColumn<QString>("family");
    QTest::addColumn<QString>("preset");
    const QDir fonts(QFINDTESTDATA("../resources/fonts"));
    for (const QString& file : fonts.entryList({"*.ttf", "*.otf"}, QDir::Files))
        QFontDatabase::addApplicationFont(fonts.filePath(file));
    for (const QString& family : {QStringLiteral("system"), QStringLiteral("notoSans"), QStringLiteral("notoSerif")})
        for (const QString& preset : {QStringLiteral("small"), QStringLiteral("standard"), QStringLiteral("large"), QStringLiteral("extraLarge")})
            QTest::newRow(qPrintable(family + "-" + preset)) << family << preset;
}
void ConversationMessageViewTest::shortChineseTimeKeepsItsMeasuredLine() {
    QFETCH(QString, family);
    QFETCH(QString, preset);
    const auto previousFamily = UiZoom::fontFamilyId();
    const auto previousPreset = UiZoom::textPreset();
    const auto restore = qScopeGuard([&] { UiZoom::setFontFamilyId(previousFamily); UiZoom::setTextPreset(previousPreset); });
    UiZoom::setFontFamilyId(family);
    UiZoom::setTextPreset(preset);
    auto value = textPresentation();
    value.message.text = QStringLiteral("旧分支先留着吧");
    value.timestamp.clear(); // Creator assigns the tail time after constructing the fragment.
    ConversationMessageView row(value, {});
    row.setTimestamp(QStringLiteral("22:58"));
    row.resize(1000, 200);
    row.show(); // owned offscreen widget only
    QCoreApplication::processEvents();
    auto* body = row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(body);
    qInfo() << "short_time_geometry" << body->size() << body->heightForWidth(900)
            << body->heightForWidth(body->width());
    QCOMPARE(body->heightForWidth(body->width()), body->heightForWidth(900));
    const QString captures = qEnvironmentVariable("MAICHAT_LAYOUT_CAPTURE_DIR");
    if (!captures.isEmpty() && family == "system" && preset == "standard") {
        QVERIFY(QDir().mkpath(captures));
        QVERIFY(row.grab().save(captures + "/short-time.png"));
    }
    row.setTimestamp({});
    QCoreApplication::processEvents();
    QVERIFY(!body->plainText().contains("22:58"));
    QCOMPARE(body->heightForWidth(body->width()), body->heightForWidth(900));
}

void ConversationMessageViewTest::attachmentCaptionOwnsInlineTime() {
    auto value = textPresentation();
    value.message.text = QStringLiteral("有问题 时间换行泪");
    value.message.hasImage = true;
    QTemporaryDir directory;
    QImage ownedImage(280, 160, QImage::Format_RGB32);
    ownedImage.fill(QColor("#b8d8eb"));
    value.message.image.localPath = directory.filePath("owned.png");
    QVERIFY(ownedImage.save(value.message.image.localPath));
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    ConversationMessageView row(value, actions);
    row.resize(1000, 500);
    row.show();
    QCoreApplication::processEvents();
    auto* image = row.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(image);
    QTRY_VERIFY(!image->pixmap().isNull());
    auto* caption = row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(caption);
    QVERIFY2(caption->plainText().endsWith(value.timestamp), "Caption time must share the last text line");
    QVERIFY(!row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")));
    QCOMPARE(caption->heightForWidth(caption->width()), caption->heightForWidth(900));
    const QString captures = qEnvironmentVariable("MAICHAT_LAYOUT_CAPTURE_DIR");
    if (!captures.isEmpty()) {
        QVERIFY(QDir().mkpath(captures));
        QVERIFY(row.grab().save(captures + "/caption-time.png"));
    }
}

void ConversationMessageViewTest::timelineDividersFollowRealMessageBoundaries() {
    MarkdownView view;
    ConversationMessageView::bindTimelineDividers(view);
    QSignalSpy changed(&view, &MarkdownView::itemsChanged);
    const auto makeRow = [](const QString& message, const QString& part, bool tool = false) {
        auto value = textPresentation();
        value.logicalMessageId = message;
        value.message.id = part;
        value.timestamp.clear(); // Interior fragments have no logical-tail time.
        value.message.direction = RemoteIMMessageDirection::Incoming;
        value.message.text = QStringLiteral("owned **body** and selection");
        if (tool) {
            ConversationToolPresentation content;
            content.messageId = message;
            content.partId = part;
            content.toolName = "exec_command";
            content.state = "completed";
            value.tool = content;
        }
        ConversationMessageView::Actions actions;
        actions.isCurrent = [] { return true; };
        return new ConversationMessageView(value, actions);
    };
    auto* question = makeRow("msg_question", "part_question");
    auto* first = makeRow("msg_answer", "part_answer_1");
    auto* tool = makeRow("msg_answer", "part_answer_tool", true);
    auto* last = makeRow("msg_answer", "part_answer_2");
    view.beginBatchUpdates();
    view.addWidget("question", question);
    view.addWidget("first", first);
    view.addItem("notice", MarkdownView::Style::Notice, "owned passive notice");
    view.addWidget("tool", tool);
    view.addWidget("last", last);
    view.endBatchUpdates();
    QCOMPARE(changed.count(), 1);
    QVERIFY(!question->property("showMessageDivider").toBool());
    QVERIFY(first->property("showMessageDivider").toBool());
    QVERIFY(!tool->property("showMessageDivider").toBool());
    QVERIFY(!last->property("showMessageDivider").toBool());
    auto* body = first->findChild<MarkdownLabel*>();
    QVERIFY(body);
    body->selectAll();
    const QString selection = body->selectedText();
    const auto lease = first->actionLease();
    changed.clear();
    // A sibling can stream while the reader selects this existing fragment.
    // Inserting text inside a select-all range (including terminal LF/time)
    // is a different, non-contiguous selection contract.
    last->updateText(QStringLiteral("owned **body** and selection plus streamed tail"));
    view.updateItem("notice", "updated passive notice");
    QCoreApplication::processEvents();
    QCOMPARE(changed.count(), 0); // layout/text deltas never rerun boundary policy
    QCOMPARE(first->findChild<MarkdownLabel*>(), body);
    QCOMPARE(body->selectedText(), selection);
    QVERIFY(lease());

    auto* older = makeRow("msg_older", "part_older");
    view.beginBatchUpdates();
    view.addWidget("older", older);
    QVERIFY(view.moveItemBefore("older", "question"));
    view.endBatchUpdates();
    QVERIFY(!older->property("showMessageDivider").toBool());
    QVERIFY(question->property("showMessageDivider").toBool());
    QCOMPARE(first->findChild<MarkdownLabel*>(), body);
    QCOMPARE(body->selectedText(), selection);
    QVERIFY(lease());
    view.removeItem("older");
    QVERIFY(!question->property("showMessageDivider").toBool());
    QCOMPARE(body->selectedText(), selection);
    QVERIFY(lease());
    view.removeItem("first");
    QVERIFY(tool->property("showMessageDivider").toBool());
    QVERIFY(!last->property("showMessageDivider").toBool());
    auto page = view.takePage();
    QVERIFY(view.orderedWidgets().isEmpty());
    auto* other = makeRow("msg_other", "part_other");
    view.addWidget("other", other);
    QVERIFY(!other->property("showMessageDivider").toBool());
    view.restorePage(page);
    QCOMPARE(view.orderedWidgets().size(), 3);
    QVERIFY(!question->property("showMessageDivider").toBool());
    QVERIFY(tool->property("showMessageDivider").toBool());
    QVERIFY(!last->property("showMessageDivider").toBool());
}

void ConversationMessageViewTest::paintedWidthRoundTripRetainsItsFontCacheIdentity() {
    MarkdownLayoutCache::clear();
    const auto reset = qScopeGuard([] { MarkdownLayoutCache::clear(); });
    MarkdownLabel body;
    body.setTheme(MarkdownTheme::standard(1, QStringLiteral("sans-serif")));
    body.setMarkdown(QStringLiteral("Owned cached width 中文\n\n").repeated(10));
    for (const int width : {600, 800, 600}) {
        body.resize(width, 400);
        QVERIFY(body.plainText().contains(QStringLiteral("Owned cached width")));
    }
    QCOMPARE(MarkdownLayoutCache::misses(), 2);
    QCOMPARE(MarkdownLayoutCache::hits(), 1);
    body.setTheme(MarkdownTheme::standard(1, QStringLiteral("serif")));
    QVERIFY(!body.plainText().isEmpty());
    QCOMPARE(MarkdownLayoutCache::misses(), 3); // A different font is a new layout.
}

void ConversationMessageViewTest::incomingTextDoesNotShapeAnUnknownDefaultWidth() {
    MarkdownLayoutCache::clear();
    const auto reset = qScopeGuard([] { MarkdownLayoutCache::clear(); });
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    value.message.text = QStringLiteral("Owned wide paragraph 中文排版，不执行命令。\n\n").repeated(20);
    value.availableWidth = 1000;
    ConversationMessageView row(value, {});
    auto* body = row.findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(body);
    const auto padding = body->parentWidget()->layout()->contentsMargins();
    QVERIFY(body->heightForWidth(value.availableWidth - padding.left() - padding.right()) > 0);
    // The incoming column width is known before parsing. Its initial height
    // must not require shaping once at QWidget's default width and once again
    // at the actual column width, even before any window is shown.
    QCOMPARE(MarkdownLayoutCache::misses(), 1);
}

void ConversationMessageViewTest::toolMemberCallbackKeepsItsIdAfterReplacingTheRun() {
    const auto run = [](const QString& prefix) {
        QVector<ConversationToolPresentation> values;
        for (int i = 0; i < 6; ++i) {
            ConversationToolPresentation value;
            value.messageId = "owned-message";
            value.partId = prefix + QString::number(i);
            value.toolName = "exec_command";
            value.state = "completed";
            values.append(value);
        }
        return values;
    };
    RemoteIMToolCardWidget card("owned-replacement");
    card.setInteractionGuard([] { return true; });
    QVERIFY(card.setPresentations(run("original-part-")));
    QString observed;
    card.memberExpansionChanged = [&](const QString& part, bool expanded) {
        QVERIFY(expanded);
        QVERIFY(card.setPresentations(run("replacement-part-")));
        // Replacing the run can release its old storage before the receiver
        // finishes using this argument. Keep a same-sized unrelated run alive.
        const auto unrelated = run("unrelated-part-");
        QCOMPARE(unrelated.size(), 6);
        observed = part;
    };
    card.resize(720, 600);
    card.show();
    card.setExpanded(true);
    AgentToolDetailRow* member = nullptr;
    for (auto* widget : card.findChildren<QWidget*>())
        if (auto* detail = dynamic_cast<AgentToolDetailRow*>(widget);
            detail && detail->property("sourceToolPartId") == "original-part-3") member = detail;
    QVERIFY(member);
    auto* button = member->findChild<QPushButton*>("remoteAgentToolDisclosure");
    QVERIFY(button);
    button->click();
    QCOMPARE(observed, QStringLiteral("original-part-3"));
}

void ConversationMessageViewTest::toolRunKeepsRealPartRoutingAndLazyDetails() {
    auto value = textPresentation();
    value.message.text.clear();
    value.message.id = "part_run_0";
    value.logicalMessageId = "message_real_run";
    for (int i = 0; i < 6; ++i) {
        ConversationToolPresentation tool;
        tool.messageId = value.logicalMessageId;
        tool.partId = QStringLiteral("part_run_%1").arg(i);
        tool.toolName = i == 4 ? "write_stdin" : "exec_command";
        tool.state = "completed";
        tool.fields[ConversationToolField::Input].text = QStringLiteral("Owned input %1").arg(i);
        tool.fields[ConversationToolField::Input].canLoad = true;
        tool.fields[ConversationToolField::Input].button = "Read owned input";
        value.toolRun.append(tool);
    }
    value.tool = value.toolRun.first();
    QList<ConversationToolFieldRequest> requests;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.loadToolField = [&](const auto& request) { requests.append(request); };
    ConversationMessageView* current = nullptr;
    actions.toolMemberExpansionChanged = [&](const QString& part, bool expanded) {
        for (auto& member : value.toolRun) if (member.partId == part) member.expanded = expanded;
        if (current) current->updateToolRun(value.toolRun);
    };
    ConversationMessageView row(value, actions);
    current = &row;
    row.resize(720, 700);
    row.show();
    auto* card = row.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    QCOMPARE(card->detailCount(), 1); // Five hidden member field trees do not exist yet.
    QVERIFY(card->disclosureButton()->text().contains(QStringLiteral("Shell 执行 6 次")));
    card->disclosureButton()->click();
    QCOMPARE(card->detailCount(), 6);
    QVERIFY(requests.isEmpty()); // Run disclosure never reads every member.
    AgentToolDetailRow* third = nullptr;
    for (auto* widget : card->findChildren<QWidget*>())
        if (auto* detail = dynamic_cast<AgentToolDetailRow*>(widget);
            detail && detail->property("sourceToolPartId") == "part_run_3") third = detail;
    QVERIFY(third);
    auto* member = third->findChild<QPushButton*>("remoteAgentToolDisclosure");
    QVERIFY(member);
    QCoreApplication::processEvents();
    // Reproduce the six-Shell screenshot. A member uses the IM title and a
    // compact geometric chevron, even when the card has a wide detail body.
    QCOMPARE(member->text(), QStringLiteral("⌘  Shell · 已完成"));
    auto* arrow = member->findChild<QWidget*>("agentToolGroupChevron");
    QVERIFY(arrow);
    QCOMPARE(member->font().pixelSize(), card->disclosureButton()->font().pixelSize());
    QVERIFY(member->width() < third->width() / 2);
    const auto center = arrow->mapTo(member, arrow->rect().center());
    QVERIFY(center.x() <= member->fontMetrics().horizontalAdvance(member->text()) + UiZoom::s(34));
    QTest::mouseClick(member, Qt::LeftButton, Qt::NoModifier, center);
    QCoreApplication::processEvents();
    QCOMPARE(arrow->mapTo(member, arrow->rect().center()), center);
    QVERIFY(!third->findChild<QWidget*>("remoteAgentToolFields")->isHidden());
    for (auto* button : third->findChildren<QPushButton*>("remoteAgentToolFieldMore"))
        if (button->property("detailField") == "input") button->click();
    QCOMPARE(requests.size(), 1);
    QCOMPARE(requests.first().messageId, value.logicalMessageId);
    QCOMPARE(requests.first().partId, QStringLiteral("part_run_3"));
    auto next = value.toolRun;
    next[3].fields[ConversationToolField::Input].text = "Owned authoritative next input";
    const auto lease = row.actionLease();
    QVERIFY(row.updateToolRun(next));
    QVERIFY(card->isExpanded());
    QVERIFY(third && third->tool().value("id") == "part_run_3");
    QVERIFY(lease());
    auto foreign = next;
    foreign[2].messageId = "other_owner_message";
    QVERIFY(!row.updateToolRun(foreign));
    foreign = next;
    foreign[2].partId = foreign[1].partId;
    QVERIFY(!row.updateToolRun(foreign));
    QCOMPARE(card->detailCount(), 6);
}

void ConversationMessageViewTest::voiceStripFitsShortAndLongRecordings() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QWidget transcript;
    auto palette = transcript.palette();
    palette.setColor(QPalette::Window, Qt::white);
    transcript.setPalette(palette);
    auto* column = new QVBoxLayout(&transcript);
    column->setContentsMargins(16, 18, 16, 18);
    column->setSpacing(16);
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    QList<QPushButton*> controls;
    for (int seconds : {1, 12}) {
        const auto path = directory.filePath(QString::number(seconds) + ".wav");
        QVERIFY(writeSilentVoice(path, seconds));
        auto value = textPresentation();
        value.timestamp = seconds == 1 ? QStringLiteral("昨天 23:25") : QStringLiteral("00:37");
        value.message.text.clear();
        value.message.hasVoice = true;
        value.message.voice = {path, seconds};
        auto* row = new ConversationMessageView(value, actions, &transcript);
        column->addWidget(row);
        row->setAvailableWidth(300);
        auto* button = row->findChild<QPushButton*>("messageVoiceButton");
        QVERIFY(button && button->text().isEmpty());
        controls.append(button);
    }
    transcript.setFixedWidth(332);
    transcript.show();
    QVERIFY(QTest::qWaitForWindowExposed(&transcript));
    QVERIFY(controls.last()->width() > controls.first()->width());
    auto* audio = controls.last()->findChild<DesktopAudioPlayback*>();
    QVERIFY(audio);
    controls.last()->click();
    QTRY_COMPARE(audio->state(), DesktopAudioPlayback::State::Playing);
    QVERIFY(audio->seek(5200000));
    QTRY_VERIFY(audio->positionUs() >= 5000000);
    for (auto* button : controls) {
        const auto* label = button->findChild<QLabel*>("messageVoiceDuration");
        QVERIFY(label && button->rect().contains(label->geometry()));
        QVERIFY(transcript.rect().contains(button->mapTo(&transcript, button->rect().bottomRight())));
    }
    const auto prefix = qEnvironmentVariable("MAICHAT_VOICE_SHOT");
    if (!prefix.isEmpty()) QVERIFY(transcript.grab().save(prefix + "-strip.png"));
    controls.first()->click();
    QTRY_COMPARE(audio->state(), DesktopAudioPlayback::State::Stopped);
}

void ConversationMessageViewTest::voiceTimePrecedesBothBubbles() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned.wav"));
    QVERIFY(writeSilentVoice(path));
    for (bool outgoing : {true, false}) {
        auto value = textPresentation();
        value.message.direction = outgoing ? RemoteIMMessageDirection::Outgoing : RemoteIMMessageDirection::Incoming;
        value.message.text.clear();
        value.message.hasVoice = true;
        value.message.voice = {path, 1};
        value.attachmentState = ConversationMessageView::AttachmentState::Ready;
        ConversationMessageView row(value, {});
        row.resize(420, row.sizeHint().height());
        row.setAvailableWidth(row.width());
        row.show();
        auto* bubble = row.findChild<QWidget*>(outgoing ? "messageBubbleOutgoing" : "messageBubbleIncoming");
        QVERIFY(bubble);
        // Creator can clear and restore the clock without rebuilding the player.
        for (const auto& time : {value.timestamp, QStringLiteral("19:35")}) {
            row.setTimestamp(time);
            QCoreApplication::processEvents();
            auto* date = row.findChild<QLabel*>(QStringLiteral("messageTimeLabel"));
            QVERIFY(date);
            QCOMPARE(date->parentWidget(), &row);
            QCOMPARE(date->text(), time);
            QVERIFY(date->isVisible());
            QVERIFY(date->geometry().right() < bubble->x());
            QVERIFY(qAbs(date->geometry().center().y() - bubble->geometry().center().y()) <= 1);
            if (qEnvironmentVariableIsSet("MAICHAT_VOICE_SHOT"))
                row.grab().save(qEnvironmentVariable("MAICHAT_VOICE_SHOT") + (outgoing ? "-out.png" : "-in.png"));
            row.setTimestamp({});
            QVERIFY(!date->isVisible());
        }
    }
}

void ConversationMessageViewTest::attachmentsKeepTimeInsideTheSameBubble_data() {
    QTest::addColumn<int>("kind");
    QTest::addColumn<bool>("outgoing");
    for (int kind = 0; kind < 3; ++kind) {
        QTest::newRow(qPrintable(QStringLiteral("incoming-%1").arg(kind))) << kind << false;
        QTest::newRow(qPrintable(QStringLiteral("outgoing-%1").arg(kind))) << kind << true;
    }
}

void ConversationMessageViewTest::attachmentsKeepTimeInsideTheSameBubble() {
    QFETCH(int, kind);
    QFETCH(bool, outgoing);
    auto value = textPresentation();
    value.message.direction = outgoing ? RemoteIMMessageDirection::Outgoing : RemoteIMMessageDirection::Incoming;
    value.message.hasImage = kind == 0;
    value.message.hasVideo = kind == 1;
    value.message.hasFile = kind == 2;
    value.message.file.fileName = QStringLiteral("owned-attachment.txt");
    value.message.file.sizeBytes = 1024;
    ConversationMessageView row(value, {});
    auto* bubble = row.findChild<QWidget*>(outgoing ? QStringLiteral("messageBubbleOutgoing")
                                                    : QStringLiteral("messageBubbleIncoming"));
    auto* date = row.findChild<QLabel*>(QStringLiteral("messageTimeLabel"));
    QVERIFY(bubble);
    if (kind == 1) { // Video has no text caption in the shared row.
        QVERIFY(date);
        QCOMPARE(date->parentWidget(), bubble);
        QCOMPARE(date->property("messageTimestamp").toString(), value.timestamp);
    } else {
        QVERIFY(!date);
        auto* caption = row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
        QVERIFY(caption);
        QVERIFY(caption->plainText().endsWith(value.timestamp));
    }
    row.setAvailableWidth(360);
    QVERIFY(bubble->maximumWidth() <= 360);
    QVERIFY(bubble->maximumWidth() >= 280);
    QVERIFY(!row.findChild<QPushButton*>(QStringLiteral("loadEarlierButton")));
}

void ConversationMessageViewTest::quoteAndToolDisclosureAreOwnedByTheRow() {
    auto value = textPresentation();
    value.quote =
        ConversationMessageView::Quote{QStringLiteral("original-owned"), {}, QStringLiteral("original snapshot")};
    value.message.hasToolCard = true;
    const QJsonObject cardData =
        QJsonObject{{QStringLiteral("toolType"), QStringLiteral("commandExecution")},
                    {QStringLiteral("item"), QJsonObject{{QStringLiteral("command"), QStringLiteral("owned command")},
                                                         {QStringLiteral("status"), QStringLiteral("completed")}}}};
    value.toolCard = prepareRemoteIMToolCardPresentation(
        QString::fromUtf8(QJsonDocument(cardData).toJson(QJsonDocument::Compact)));
    int expansions = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.toolExpansionChanged = [&](bool) { ++expansions; };
    ConversationMessageView row(value, actions);
    auto* quote = row.findChild<QWidget*>(QStringLiteral("messageQuoteBlock"));
    QVERIFY(quote);
    QCOMPARE(quote->property("quoteTargetId").toString(), value.quote->targetId);
    auto* card = row.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    QCOMPARE(card->card(), cardData);
    card->disclosureButton()->click();
    QCOMPARE(expansions, 1);
    QVERIFY(card->isExpanded());
    auto updated = cardData;
    auto item = updated.value(QStringLiteral("item")).toObject();
    item.insert(QStringLiteral("aggregatedOutput"), QStringLiteral("streamed owned output"));
    updated.insert(QStringLiteral("item"), item);
    row.updateToolCard(prepareRemoteIMToolCardPresentation(
        QString::fromUtf8(QJsonDocument(updated).toJson(QJsonDocument::Compact))));
    QCOMPARE(row.findChild<RemoteIMToolCardWidget*>(), card);
    QCOMPARE(card->card(), updated);
    QVERIFY(card->isExpanded());
    QCOMPARE(expansions, 1);
}

void ConversationMessageViewTest::sendApprovalShowsReadableRecipientAndBody() {
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    ConversationMessageView::Permission permission;
    permission.targetId = "test-send";
    permission.description = QStringLiteral("工具审批\nmaichat_send_text\n"
        R"({"peer_id":"team-desktop","text":"请在新分支继续验证。\n第二行保留 <原文> 和路径 C:\\Test。"})");
    permission.choices = {{ConversationMessageView::PermissionChoiceKind::Approve, "allow", "仅允许本次"},
                          {ConversationMessageView::PermissionChoiceKind::Reject, "deny", "拒绝"}};
    value.permission = permission;
    ConversationMessageView row(std::move(value), {});
    auto* body = row.findChild<QPlainTextEdit*>("approvalDescription");
    QVERIFY(!row.findChild<QPushButton*>("approvalShowParameters"));
    auto* recipient = row.findChild<QLabel*>("approvalRecipient");
    QVERIFY(body && body->isReadOnly() && recipient);
    QVERIFY(recipient->text().contains("team-desktop"));
    QCOMPARE(body->toPlainText(), QStringLiteral("请在新分支继续验证。\n第二行保留 <原文> 和路径 C:\\Test。"));
    QVERIFY(!body->toPlainText().contains("peer_id"));
    if (const QString path = qEnvironmentVariable("MAICHAT_SEND_PREVIEW"); !path.isEmpty()) {
        row.resize(760, 310);
        row.show();
        QCoreApplication::processEvents();
        QVERIFY(row.grab().save(path));
    }
    for (const bool group : {false,true}) {
        auto preview = textPresentation();
        preview.message.direction = RemoteIMMessageDirection::Incoming;
        permission.description = group
            ? QStringLiteral("工具审批\nmaichat_send_group_text\n{\"group_id\":\"dev\",\"text\":\"report\"}")
            : QStringLiteral("工具审批\nmaichat_broadcast_text\n{\"peer_ids\":[\"alpha\",\"beta\"],\"text\":\"report\"}");
        preview.permission = permission;
        ConversationMessageView item(std::move(preview), {});
        const auto* label = item.findChild<QLabel*>("approvalRecipient");
        const auto* details = item.findChild<QPlainTextEdit*>("approvalDescription");
        QVERIFY(label && details && details->toPlainText().contains("report"));
        if (group) QVERIFY(label->text().contains("dev"));
        else QVERIFY(details->toPlainText().contains("alpha、beta"));
    }
    auto invalid = textPresentation();
    invalid.message.direction = RemoteIMMessageDirection::Incoming;
    permission.description = QStringLiteral("maichat_send_text\n{\"peer_id\":\"team-desktop\",\"text\":");
    invalid.permission = permission;
    ConversationMessageView malformed(std::move(invalid), {});
    QVERIFY(!malformed.findChild<QPlainTextEdit*>("approvalDescription")->toPlainText().contains("peer_id"));
    QVERIFY(!malformed.findChild<QPushButton*>("approvalApproveOnceButton")->isEnabled());
    QVERIFY(malformed.findChild<QPushButton*>("approvalRejectButton")->isEnabled());
}

void ConversationMessageViewTest::approvalsUseProjectedState_data() {
    QTest::addColumn<int>("state");
    for (int state = 0; state < 5; ++state)
        QTest::newRow(qPrintable(QStringLiteral("approval-%1").arg(state))) << state;
}

void ConversationMessageViewTest::approvalsUseProjectedState() {
    QFETCH(int, state);
    auto value = textPresentation();
    value.message.direction = RemoteIMMessageDirection::Incoming;
    ConversationMessageView::Permission permission;
    permission.targetId = QStringLiteral("per-owned");
    permission.choices = {
        {ConversationMessageView::PermissionChoiceKind::Approve, QStringLiteral("approved"),
         QStringLiteral("同意本次")},
        {ConversationMessageView::PermissionChoiceKind::Reject, QStringLiteral("denied"), QStringLiteral("拒绝")}};
    permission.state = static_cast<ConversationMessageView::ApprovalState>(state);
    value.permission = permission;
    int decisions = 0;
    ConversationMessageView::Actions actions;
    actions.isCurrent = [] { return true; };
    actions.decidePermission = [&](const ConversationMessageView::PermissionDecision& decision) {
        QCOMPARE(decision.targetId, QStringLiteral("per-owned"));
        QCOMPARE(decision.choiceKey, QStringLiteral("approved"));
        ++decisions;
    };
    ConversationMessageView row(value, actions);
    auto* approve = row.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"));
    QCOMPARE(approve != nullptr, state == 0);
    if (approve) {
        approve->click();
        QCOMPARE(decisions, 1);
    } else {
        QVERIFY(row.findChild<QLabel*>(QStringLiteral("approvalSentLabel")));
        QCOMPARE(decisions, 0);
    }
}

void ConversationMessageViewTest::menuOrderAndOwnerLifetimeAreShared() {
    auto* owner = new QWidget;
    ActionPopup popup(owner);
    ConversationMessageActions::Callbacks callbacks;
    int replies = 0;
    callbacks.reply = [&] { ++replies; };
    callbacks.isCurrent = [] { return true; };
    callbacks.forward = [] {};
    callbacks.copy = [] {};
    callbacks.copySource = [] {};
    callbacks.copyLink = [] {};
    callbacks.selectAll = [] {};
    ConversationMessageActions::populate(popup, owner, callbacks);
    const auto actions = popup.findChildren<QAction*>(QString(), Qt::FindDirectChildrenOnly);
    QStringList names;
    for (const auto* action : actions) names.append(action->objectName());
    QCOMPARE(names, QStringList({"messageReplyAction", "messageForwardAction", "messageCopyAction",
                                 "copyOriginalDataAction", "messageCopyLinkAction", "messageSelectAllAction"}));
    QVERIFY(!actions.first()->icon().isNull());
    actions.first()->trigger();
    QCOMPARE(replies, 1);
    delete owner;
    actions.first()->trigger();
    QCOMPARE(replies, 1);
}

void ConversationMessageViewTest::clipboardPreparationUsesOwnedFiles() {
    QTemporaryDir directory;
    const QString imagePath = directory.filePath(QStringLiteral("owned.png"));
    QImage image(2, 3, QImage::Format_ARGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(imagePath));
    QWidget owner;
    QApplication::clipboard()->clear();
    ConversationMessageActions::copyImage(imagePath, &owner, [] { return true; });
    QTRY_VERIFY(QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->hasImage());
    QCOMPARE(qvariant_cast<QImage>(QApplication::clipboard()->mimeData()->imageData()).size(), image.size());
    QApplication::clipboard()->clear();
    ConversationMessageActions::copyFile(imagePath, &owner, [] { return true; });
    QTRY_VERIFY(QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->hasUrls());
    QCOMPARE(QApplication::clipboard()->mimeData()->urls().first().toLocalFile(), imagePath);
}

void ConversationMessageViewTest::lateCaptionKeepsTheAttachmentAndTimestamp() {
    auto value = textPresentation();
    value.message.text.clear();
    value.message.hasFile = true;
    value.message.file.fileName = QStringLiteral("owned.txt");
    ConversationMessageView row(value, {});
    auto* file = row.findChild<QPushButton*>(QStringLiteral("messageFileButton"));
    auto* time = row.findChild<QLabel*>(QStringLiteral("messageTimeLabel"));
    QVERIFY(file);
    QVERIFY(time);
    row.updateText(QStringLiteral("late **owned caption**"));
    QCOMPARE(row.findChild<QPushButton*>(QStringLiteral("messageFileButton")), file);
    QVERIFY(!row.findChild<QLabel*>(QStringLiteral("messageTimeLabel")));
    auto* caption = row.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(caption);
    QCOMPARE(caption->markdown(), QStringLiteral("late **owned caption**"));
    QVERIFY(caption->plainText().endsWith(value.timestamp));
}

QTEST_MAIN(ConversationMessageViewTest)
#include "ConversationMessageViewTest.moc"
