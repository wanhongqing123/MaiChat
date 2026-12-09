// Actual isolated windows/gestures, owned SQLite and production history workers.
// No normal Activity/account lifecycle, paid model request, clipboard or external app action.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Instrumentation;
import android.content.ComponentName;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.os.Binder;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.StrictMode;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.PixelCopy;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ScrollView;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.function.BiConsumer;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class AutomaticHistoryInstrumentedTest {
    private static final String OWNER = "owned-automatic-owner", PEER = "owned-automatic-peer", GROUP = "owned-automatic-group";
    private Instrumentation instrumentation;
    private Context target;
    private MarkdownPresentationTestActivity activity;
    private MainActivity factory;
    private RemoteIMSessionController session;
    private AndroidChatHistoryStore history;
    private AIAssistantController creator;
    private AIAssistantPanel creatorPanel;
    private String prefix, databaseName;
    private File cache, files, noBackup, evidence;
    private final Set<String> preferences = Collections.synchronizedSet(new LinkedHashSet<>());
    private final List<String> errors = new CopyOnWriteArrayList<>(), mainDiskViolations = new CopyOnWriteArrayList<>();
    private CountDownLatch pageRelease;
    private StrictMode.ThreadPolicy previousPolicy;
    private boolean newerGestureWarmed;
    private GroupScrollTrace groupScrollTrace;
    private boolean groupFingerHeld;
    private long groupFingerDownTime;
    private float groupFingerX, groupFingerY;
    private JSONObject groupInputReceipt;
    private final List<JSONObject> nativeFrameObservations = new ArrayList<>();

    private final class OwnedContext extends ContextWrapper {
        OwnedContext(Context base) { super(base); }
        @Override public Context getApplicationContext() { return this; }
        @Override public File getCacheDir() { return cache; }
        @Override public File getFilesDir() { return files; }
        @Override public File getNoBackupFilesDir() { return noBackup; }
        @Override public SharedPreferences getSharedPreferences(String name, int mode) {
            String owned = prefix + name; preferences.add(owned);
            return target.getSharedPreferences(owned, mode);
        }
    }

    @Before public void setup() throws Exception {
        instrumentation = InstrumentationRegistry.getInstrumentation();
        target = instrumentation.getTargetContext();
        assertTrue("Run only the isolated native application", BuildConfig.DEBUG && target.getPackageName().endsWith(".isolated"));
        assertTrue("This fixture cannot borrow an authenticated isolated account",
            MaiChatAuthClient.shared(target).accountId().isEmpty());
        prefix = "owned-auto-history-" + UUID.randomUUID() + "-";
        cache = new File(target.getCacheDir(), prefix);
        files = new File(cache, "files"); noBackup = new File(cache, "no-backup");
        assertTrue(files.mkdirs()); assertTrue(noBackup.mkdirs());
        evidence = new File(target.getExternalFilesDir("automatic-history"), prefix);
        assertTrue(evidence.mkdirs());
        onMain(() -> {
            Context context = new OwnedContext(target);
            ActivityInfo info = target.getPackageManager().getActivityInfo(new ComponentName(target, MainActivity.class), 0);
            factory = (MainActivity) instrumentation.newActivity(MainActivity.class, context, new Binder(), null,
                new Intent(context, MainActivity.class), info, "Owned automatic history factory", null, null, null);
            factory.setTheme(R.style.AppTheme);
            MaiChatTheme.configure(factory); MaiChatTypography.configure(factory); MarkdownRenderer.initialize(factory);
            assertNull("The factory must never run MainActivity.onCreate", field(factory, "session"));
        });
        activity = (MarkdownPresentationTestActivity) instrumentation.startActivitySync(new Intent(target,
            MarkdownPresentationTestActivity.class).putExtra("markdown_fixture", "Owned automatic history window")
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        await("Owned native window receives focus", () -> activity.hasWindowFocus());
    }

    @After public void cleanup() throws Exception {
        if (groupFingerHeld) releaseGroupFinger();
        if (pageRelease != null) pageRelease.countDown();
        if (groupScrollTrace != null) {
            onMain(groupScrollTrace::stop);
            // Serialization/output runs on the instrumentation thread even if
            // the unchanged source/pixel assertion failed on the UI thread.
            report("group-scroll-trace", groupScrollTrace.report());
        }
        if (groupInputReceipt != null) report("group-positive-input", groupInputReceipt);
        if (!nativeFrameObservations.isEmpty()) report("group-frame-observations", new JSONObject()
            .put("observations", new JSONArray(nativeFrameObservations)));
        if (previousPolicy != null) onMain(() -> StrictMode.setThreadPolicy(previousPolicy));
        if (creatorPanel != null) onMain(() -> { creatorPanel.setForeground(false); creatorPanel.closeLocalMusic(); });
        if (creator != null) {
            creator.close();
            Thread worker = (Thread) field(creator, "thread");
            worker.join(15_000);
            assertFalse("Owned Creator worker must stop before its workspace is retired", worker.isAlive());
        }
        if (session != null) {
            set(session, "destroyed", true);
            ((Handler) field(session, "mainHandler")).removeCallbacksAndMessages(null);
            ExecutorService io = (ExecutorService) field(session, "ioExecutor");
            io.shutdownNow(); assertTrue(io.awaitTermination(5, TimeUnit.SECONDS));
            ((ExecutorService) field(session, "messageHistoryExecutor")).shutdownNow();
        }
        if (history != null) history.close();
        if (databaseName != null && target.getDatabasePath(databaseName).exists()) assertTrue(target.deleteDatabase(databaseName));
        if (factory != null) {
            set(factory, "destroyed", true);
            ((ExecutorService) field(factory, "mediaExecutor")).shutdownNow();
        }
        if (activity != null) onMain(() -> activity.finish());
        instrumentation.waitForIdleSync();
        for (String name : preferences) target.deleteSharedPreferences(name);
        if (cache != null && cache.exists()) deleteOwned(cache, cache.getCanonicalPath());
        // Root collects the uniquely reported evidence directory before retiring it.
    }

    @Test public void privateImScrollLoadsSqlOffMainAndKeepsTheNewerReadingAnchor() throws Exception {
        prepareSession(false);
        final ChatMessageList[] mounted = new ChatMessageList[1];
        onMain(() -> {
            ChatMessageList list = new ChatMessageList(activity, message -> {
                try { return (View) invoke(factory, "messageBubble", new Class<?>[]{RemoteIMMessage.class,
                    RemoteIMContact.class, RemoteIMApprovalDisplayPolicy.State.class}, message, null,
                    RemoteIMApprovalDisplayPolicy.State.AVAILABLE); }
                catch (Exception failure) { throw new AssertionError(failure); }
            });
            int padding = MaiChatTheme.dp(activity, 12);
            list.setPadding(padding, padding, padding, padding);
            list.setClipToPadding(false);
            set(factory, "currentMessageList", list); set(factory, "activeChatUserId", PEER);
            set(factory, "displayedOwner", OWNER); set(factory, "chatEmptyState", new View(activity));
            set(factory, "chatHistoryOwner", OWNER); set(factory, "chatHistoryEpoch", 0);
            set(factory, "messageWindowSize", 20); set(factory, "waitingForChatEntry", false);
            invoke(factory, "configureChatHistoryPaging", new Class<?>[]{ChatMessageList.class, String.class}, list, PEER);
            set(session, "listener", new RemoteIMSessionController.Listener() {
                @Override public void onStateChanged() { call(factory, "refreshChatMessages"); }
                @Override public void onError(String error) { errors.add(error); }
            });
            mounted[0] = list; activity.setContentView(list);
            session.setConversationVisible(PEER, true);
            session.loadInitialMessages(PEER);
        });
        ChatMessageList list = mounted[0];
        await("The first real SQL page presents twenty rows", () -> list.getCount() == 20 && list.getChildCount() > 0);
        onMain(list::showLatest);
        await("The newest row is actually visible before scrolling", () -> list.getLastVisiblePosition() == 19);
        warmNewerGesture("im", list, () -> new WarmSnapshot(
                new Anchor(list.firstVisibleMessageId(), list.firstVisibleOffset()), list.getCount(),
                pageRequestCount("pageRequests", PEER), (String) field(factory, "draftText")),
            before -> list.restoreMessage(before.anchor.id, before.anchor.top));
        capture("im-before");
        holdIo(); enableDiskObservation();
        for (int attempt = 0; attempt < 6 && !loadingPrivate(); attempt++) drag(list, .18f, .88f);
        assertTrue("Actual upward browsing must issue an earlier SQL page", loadingPrivate());
        drag(list, .83f, .32f); // A newer gesture while the page is queued must win.
        stable();
        String[] anchor = new String[1]; int[] offset = new int[1];
        onMain(() -> { anchor[0] = list.firstVisibleMessageId(); offset[0] = list.firstVisibleOffset();
            assertEquals(2, ((Map<?, ?>) field(session, "pageRequests")).get(PEER)); });
        assertNotNull(anchor[0]);
        capture("im-held-newer-scroll");
        pageRelease.countDown();
        await("The second bounded page is prepared and applied", () -> list.getCount() == 40 && !session.isLoadingMessages(PEER));
        stable();
        onMain(() -> { assertEquals(anchor[0], list.firstVisibleMessageId()); assertEquals(offset[0], list.firstVisibleOffset()); });
        assertTrue(errors.toString(), errors.isEmpty());
        reportDiskObservations("im");
        assertTrue(mainDiskViolations.toString(), mainDiskViolations.isEmpty());
        capture("im-after");
        report("im", new JSONObject().put("rowsBefore", 20).put("rowsAfter", 40).put("anchor", anchor[0])
            .put("pixelOffset", offset[0]).put("pageRequests", 2).put("mainDiskViolations", new JSONArray(mainDiskViolations)));
    }

    @Test public void groupScrollHasNoPagingButtonAndKeepsItsMessagePixelAnchor() throws Exception {
        prepareSession(true);
        onMain(() -> {
            set(factory, "activeGroupId", GROUP); set(factory, "displayedOwner", OWNER);
            set(factory, "groupWindowSize", 20); set(factory, "groupStickToLatest", true);
            LinearLayout content = new LinearLayout(factory); content.setOrientation(LinearLayout.VERTICAL);
            set(factory, "content", content); activity.setContentView(content);
            set(session, "listener", new RemoteIMSessionController.Listener() {
                @Override public void onStateChanged() { call(factory, "renderGroupRows"); }
                @Override public void onError(String error) { errors.add(error); }
            });
            session.setGroupConversationVisible(GROUP, true);
            session.loadGroupMessages(GROUP, true);
            invoke(factory, "renderGroupDetail", new Class<?>[]{String.class}, GROUP);
        });
        ScrollView scroll = (ScrollView) field(factory, "groupScroll");
        await("Twenty owned group rows are loaded and mounted", () -> session.groupMessages(GROUP).size() == 20
            && ((ViewGroup) field(factory, "groupRows")).getChildCount() == 20 && scroll.getScrollY() > 0);
        onMain(() -> assertFalse("A group has no load-earlier control", hasPagingControl(activity.getWindow().getDecorView())));
        warmNewerGesture("group", scroll, () -> new WarmSnapshot(groupAnchor(scroll),
                ((ViewGroup) field(factory, "groupRows")).getChildCount(), pageRequestCount("groupPageRequests", GROUP),
                ((android.widget.EditText) field(factory, "groupDraftInput")).getText().toString()),
            before -> restoreGroupAnchor(scroll, before.anchor));
        capture("group-before"); holdIo();
        onMain(() -> { groupScrollTrace = new GroupScrollTrace(scroll); groupScrollTrace.start(); });
        enableDiskObservation();
        for (int attempt = 0; attempt < 8 && !loadingGroup(); attempt++) drag(scroll, .18f, .88f);
        assertTrue("Actual group browsing must issue its background page", loadingGroup());
        stable();
        Anchor[] anchor = new Anchor[1]; onMain(() -> anchor[0] = groupAnchor(scroll));
        assertNotNull(anchor[0]);
        JSONObject[] geometry = new JSONObject[2];
        String[] originalMarkdown = new String[1];
        onMain(() -> {
            groupScrollTrace.originalTag = anchor[0].id;
            groupScrollTrace.mark("held-read");
            View original = groupSourceRow(scroll, anchor[0].id, null);
            assertNotNull("The held anchor is an actual original source row", original);
            originalMarkdown[0] = groupMarkdown(original).getMarkdown();
            geometry[0] = groupGeometry(scroll, anchor[0]);
        });
        onMain(() -> groupScrollTrace.mark("held-capture-start"));
        report("group-held-geometry", geometry[0]); capture("group-held");
        onMain(() -> groupScrollTrace.mark("release-before"));
        pageRelease.countDown();
        onMain(() -> groupScrollTrace.mark("release-after"));
        await("The next group SQL page is applied", () -> session.groupMessages(GROUP).size() == 40
            && ((ViewGroup) field(factory, "groupRows")).getChildCount() == 40 && !session.isLoadingGroupMessages(GROUP));
        onMain(() -> groupScrollTrace.mark("page-ready"));
        stable();
        onMain(() -> { groupScrollTrace.mark("applied-read"); geometry[1] = groupGeometry(scroll, anchor[0]); });
        onMain(() -> groupScrollTrace.mark("applied-capture-start"));
        report("group-applied-geometry", geometry[1]); capture("group-applied");
        onMain(() -> {
            groupScrollTrace.mark("before-exact-assert");
            // At the old start boundary, prepending can expose a predecessor's
            // small tail above the original row's positive padding offset. The
            // reading anchor is the original source, not a newly selected first row.
            View retained = groupSourceRow(scroll, anchor[0].id, originalMarkdown[0]);
            Anchor after = retained == null ? null : new Anchor((String) retained.getTag(), retained.getTop() - scroll.getScrollY());
            assertNotNull(after);
            assertEquals(anchor[0].id, after.id); assertEquals(anchor[0].top, after.top);
            assertFalse(hasPagingControl(activity.getWindow().getDecorView())); });
        assertTrue(errors.toString(), errors.isEmpty());
        reportDiskObservations("group");
        assertTrue(mainDiskViolations.toString(), mainDiskViolations.isEmpty());
        capture("group-after");
        report("group", new JSONObject().put("rowsBefore", 20).put("rowsAfter", 40).put("anchor", anchor[0].id)
            .put("pixelOffset", anchor[0].top).put("mainDiskViolations", new JSONArray(mainDiskViolations))
            .put("anchorLookup", "original source ID, original tag/display ID and exact Markdown bytes")
            .put("originalSourceBytesPreserved", true));
    }

    /** A separate held-reader case; the original gesture/physics test stays unchanged. */
    @Test public void groupHeldFingerAtPositiveNearTopKeepsItsOriginalSourcePixelAnchor() throws Exception {
        prepareSession(true);
        onMain(() -> {
            set(factory, "activeGroupId", GROUP); set(factory, "displayedOwner", OWNER);
            set(factory, "groupWindowSize", 20); set(factory, "groupStickToLatest", true);
            LinearLayout content = new LinearLayout(factory); content.setOrientation(LinearLayout.VERTICAL);
            set(factory, "content", content); activity.setContentView(content);
            set(session, "listener", new RemoteIMSessionController.Listener() {
                @Override public void onStateChanged() { call(factory, "renderGroupRows"); }
                @Override public void onError(String error) { errors.add(error); }
            });
            session.setGroupConversationVisible(GROUP, true);
            session.loadGroupMessages(GROUP, true);
            invoke(factory, "renderGroupDetail", new Class<?>[]{String.class}, GROUP);
        });
        ScrollView scroll = (ScrollView) field(factory, "groupScroll");
        await("The positive-reader case mounts its first real owned SQL page", () -> session.groupMessages(GROUP).size() == 20
            && ((ViewGroup) field(factory, "groupRows")).getChildCount() == 20 && scroll.getScrollY() > 0);
        warmNewerGesture("group-positive", scroll, () -> new WarmSnapshot(groupAnchor(scroll),
                ((ViewGroup) field(factory, "groupRows")).getChildCount(), pageRequestCount("groupPageRequests", GROUP),
                ((android.widget.EditText) field(factory, "groupDraftInput")).getText().toString()),
            before -> restoreGroupAnchor(scroll, before.anchor));
        holdIo();
        onMain(() -> {
            groupScrollTrace = new GroupScrollTrace(scroll); groupScrollTrace.start();
            groupScrollTrace.mark("positive-owned-start");
            scroll.scrollTo(0, MaiChatTheme.dp(activity, 220));
            assertTrue("Ordinary setup remains above the automatic-load threshold", scroll.getScrollY() > MaiChatTheme.dp(activity, 120));
            assertEquals("Programmatic setup cannot manufacture an earlier request", 1, pageRequestCount("groupPageRequests", GROUP));
        });
        enableDiskObservation();
        browseGroupAndHold(scroll); // One real DOWN and small MOVEs; no UP or fling/stability wait.
        assertTrue("The real small gesture reaches the production older-page path", loadingGroup());
        onMain(() -> {
            assertEquals(2, pageRequestCount("groupPageRequests", GROUP));
            assertEquals(20, ((ViewGroup) field(factory, "groupRows")).getChildCount());
        });
        Anchor[] anchor = new Anchor[1]; String[] markdown = new String[1], draft = new String[1];
        JSONObject[] geometry = new JSONObject[2], compensation = new JSONObject[1];
        TextView[] retainedFocus = new TextView[1]; int[] retainedRange = new int[2];
        onMain(() -> {
            assertTrue("The held reader is above absolute top", scroll.getScrollY() > 0);
            assertTrue("The held reader is inside the real near-top threshold", scroll.getScrollY() <= MaiChatTheme.dp(activity, 120));
            anchor[0] = groupAnchor(scroll); assertNotNull(anchor[0]);
            groupScrollTrace.originalTag = anchor[0].id; groupScrollTrace.mark("positive-held-read");
            View original = groupSourceRow(scroll, anchor[0].id, null); assertNotNull(original);
            markdown[0] = groupMarkdown(original).getMarkdown();
            assertTrue("The actual original Markdown body owns focus before paging", groupMarkdown(original).findFocus() instanceof TextView);
            retainedFocus[0] = (TextView) groupMarkdown(original).findFocus();
            assertSame(retainedFocus[0], scroll.findFocus());
            assertTrue(retainedFocus[0].isTextSelectable());
            retainedRange[0] = retainedFocus[0].getSelectionStart(); retainedRange[1] = retainedFocus[0].getSelectionEnd();
            draft[0] = ((android.widget.EditText) field(factory, "groupDraftInput")).getText().toString();
            geometry[0] = groupGeometry(scroll, anchor[0]);
            assertFalse(hasPagingControl(activity.getWindow().getDecorView()));
        });
        report("group-positive-held-geometry", geometry[0]); capture("group-positive-held");
        onMain(() -> groupScrollTrace.mark("positive-release-before"));
        pageRelease.countDown();
        onMain(() -> groupScrollTrace.mark("positive-release-after"));
        await("The held-finger page completes its actual layout and restoration", () -> session.groupMessages(GROUP).size() == 40
            && ((ViewGroup) field(factory, "groupRows")).getChildCount() == 40 && !session.isLoadingGroupMessages(GROUP)
            && field(factory, "groupAnchorLayout") == null && !scroll.isLayoutRequested()
            && !((ViewGroup) field(factory, "groupRows")).isLayoutRequested());
        onMain(() -> {
            groupScrollTrace.mark("positive-applied-read");
            geometry[1] = groupGeometry(scroll, anchor[0]);
            compensation[0] = groupScrollTrace.heldSourceCompensation();
        });
        report("group-positive-applied-geometry", geometry[1]);
        report("group-positive-compensation", compensation[0]);
        capture("group-positive-applied");
        onMain(() -> {
            groupScrollTrace.mark("positive-before-source-assert");
            View retained = groupSourceRow(scroll, anchor[0].id, markdown[0]); assertNotNull(retained);
            assertEquals(anchor[0].id, retained.getTag());
            assertSame("Passive paging keeps the actual focused text widget", retainedFocus[0], groupMarkdown(retained).findFocus());
            assertSame(retainedFocus[0], scroll.findFocus());
            assertTrue(retainedFocus[0].isTextSelectable());
            assertEquals(retainedRange[0], retainedFocus[0].getSelectionStart());
            assertEquals(retainedRange[1], retainedFocus[0].getSelectionEnd());
            int after = retained.getTop() - scroll.getScrollY();
            assertTrue("The finger-held original source stays within one native pixel: before=" + anchor[0].top + " after=" + after,
                Math.abs(after - anchor[0].top) <= 1);
            assertEquals("The unsent owned group draft remains unchanged", draft[0],
                ((android.widget.EditText) field(factory, "groupDraftInput")).getText().toString());
            assertFalse(hasPagingControl(activity.getWindow().getDecorView()));
            assertEquals(2, pageRequestCount("groupPageRequests", GROUP));
        });
        assertEquals("The trace must remain a valid owned observation", "", compensation[0].getString("traceError"));
        assertEquals("The held case cannot rely on a truncated trace", 0, compensation[0].getInt("droppedEntries"));
        assertTrue("The trace must capture the actual old-page / new-layout / restored-source sequence", compensation[0].getBoolean("observed"));
        if (compensation[0].getBoolean("sameGeneration")) {
            assertTrue("With the same scroll intent, layout compensation preserves the latest observed source Y",
                Math.abs(compensation[0].getInt("sourceDelta")) <= 1);
            assertTrue("The actual scroll compensation equals the prepended content height",
                Math.abs(compensation[0].getInt("scrollDelta") - compensation[0].getInt("contentDelta")) <= 1);
        }
        assertTrue(errors.toString(), errors.isEmpty());
        reportDiskObservations("group-positive");
        assertTrue(mainDiskViolations.toString(), mainDiskViolations.isEmpty());
        report("group-positive", new JSONObject().put("rowsBefore", 20).put("rowsAfter", 40).put("anchor", anchor[0].id)
            .put("heldScrollY", geometry[0].getInt("scrollY")).put("pixelOffset", anchor[0].top)
            .put("focusAndSelectionRetained", true).put("fingerHeldDuringPage", groupFingerHeld).put("originalSourceBytesPreserved", true)
            .put("mainDiskViolations", new JSONArray(mainDiskViolations))
            .put("boundary", "Stationary held-reader regression: original focused text, selection and source pixel remain intact; earlier failure receipts retained"));
        // Cleanup sends a real UP even if any earlier assertion failed.
    }

    @Test public void creatorUsesItsOrdinaryAsyncReadAndRealUpwardGesturesWithoutModelRequests() throws Exception {
        OwnedReads reads = new OwnedReads();
        onMain(() -> {
            creator = new AIAssistantController(new OwnedContext(activity), "http://127.0.0.1:9", reads);
            creatorPanel = new AIAssistantPanel(activity, creator);
            activity.setContentView(creatorPanel);
        });
        await("Owned Creator initialization completes without sending a prompt", () -> creator.state.ready, 60_000);
        onMain(() -> {
            creator.acceptRemoteCatalog(new JSONArray().put(reads.owner), new JSONArray(), "owned-phone");
            creator.selectRemote(reads.owner, accepted -> { if (!accepted) errors.add("Owned remote selection rejected"); });
        });
        ListView list = (ListView) field(creatorPanel, "list");
        await("Owned remote history is presented by the real Creator panel", () -> creator.state.remoteSession != null
            && list.getCount() == 20 && list.getLastVisiblePosition() == 19);
        onMain(() -> { assertEquals(0, list.getHeaderViewsCount()); creatorPanel.composer.setText("Owned draft retained during history"); });
        warmNewerGesture("creator", list, () -> new WarmSnapshot(creatorAnchor(list), list.getCount(),
                reads.requests.get(), creatorPanel.composer.getText().toString()),
            before -> restoreCreatorAnchor(list, before.anchor));
        capture("creator-before"); enableDiskObservation();
        for (int attempt = 0; attempt < 6 && reads.pending == null; attempt++) drag(list, .18f, .88f);
        assertNotNull("A real near-top gesture must reach the ordinary held read seam", reads.pending);
        assertEquals(8, reads.olderLimit);
        drag(list, .83f, .32f); stable();
        Anchor[] before = new Anchor[1]; onMain(() -> before[0] = creatorAnchor(list));
        assertNotNull(before[0]);
        reads.pending.accept(creatorPage(93, 100), "");
        await("The bounded remote page finishes Markdown preparation and binding", () -> list.getCount() == 28
            && !creator.state.data.optBoolean("loadingOlder"));
        stable();
        onMain(() -> { Anchor after = creatorAnchor(list); assertNotNull(after);
            assertEquals(before[0].id, after.id); assertEquals(before[0].top, after.top);
            assertEquals("Owned draft retained during history", creatorPanel.composer.getText().toString());
            assertEquals(0, list.getHeaderViewsCount());
            assertEquals(0, creator.state.data.optJSONArray("outgoing").length()); });
        assertEquals("Only initial+one earlier read was admitted", 2, reads.requests.get());
        assertEquals("No model/remote command is part of this fixture", 0, reads.commands.get());
        assertTrue(errors.toString(), errors.isEmpty());
        reportDiskObservations("creator");
        assertTrue(mainDiskViolations.toString(), mainDiskViolations.isEmpty());
        capture("creator-after");
        report("creator", new JSONObject().put("rowsBefore", 20).put("rowsAfter", 28).put("olderLimit", 8)
            .put("anchor", before[0].id).put("pixelOffset", before[0].top).put("historyReads", reads.requests.get())
            .put("commands", reads.commands.get()).put("readOnlyConfigurationReads", reads.configurationReads.get())
            .put("mainDiskViolations", new JSONArray(mainDiskViolations))
            .put("boundary", "Real Panel/Controller/native initialization and gestures; only read-only remote transport is owned; no prompt or paid model; local Creator native SQLite pagination is not covered because no safe ordinary history-seeding API exists"));
    }

    /** Exhausted local history must still expose cached rows hidden by the re-entry window. */
    @Test public void groupReentryRevealsHiddenCachedRowsBeforeReadingSqlAgain() throws Exception {
        prepareSession(true, 80);
        onMain(() -> { session.setGroupConversationVisible(GROUP, true); session.loadGroupMessages(GROUP, true); });
        await("The first twenty of forty owned SQLite rows arrive", () -> session.groupMessages(GROUP).size() == 20
            && !session.isLoadingGroupMessages(GROUP));
        onMain(() -> session.loadGroupMessages(GROUP, false));
        await("The second owned SQLite page is retained", () -> session.groupMessages(GROUP).size() == 40
            && !session.isLoadingGroupMessages(GROUP));
        onMain(() -> session.loadGroupMessages(GROUP, false));
        await("The local reader has reached its real end", () -> !session.isLoadingGroupMessages(GROUP)
            && !session.hasEarlierGroupMessages(GROUP));
        onMain(() -> {
            session.setGroupConversationVisible(GROUP, false);
            session.setGroupConversationVisible(GROUP, true);
            set(factory, "activeGroupId", GROUP); set(factory, "displayedOwner", OWNER);
            set(factory, "groupWindowSize", 20); set(factory, "groupStickToLatest", true);
            LinearLayout content = new LinearLayout(factory); content.setOrientation(LinearLayout.VERTICAL);
            set(factory, "content", content); activity.setContentView(content);
            set(session, "listener", new RemoteIMSessionController.Listener() {
                @Override public void onStateChanged() { call(factory, "renderGroupRows"); }
                @Override public void onError(String error) { errors.add(error); }
            });
            invoke(factory, "renderGroupDetail", new Class<?>[]{String.class}, GROUP);
        });
        ScrollView scroll = (ScrollView) field(factory, "groupScroll");
        await("Re-entry mounts only its latest twenty cached rows", () -> ((ViewGroup) field(factory, "groupRows")).getChildCount() == 20
            && field(factory, "groupAnchorLayout") == null && scroll.getScrollY() > 0);
        await("The actual initial latest-end positioning reaches its visible terminal row", () -> {
            ViewGroup rows = (ViewGroup) field(factory, "groupRows");
            View latest = rows.findViewWithTag("group-message:owned-row-0119");
            return field(factory, "groupAnchorLayout") == null && !scroll.isLayoutRequested() && !rows.isLayoutRequested()
                && !scroll.canScrollVertically(1) && latest != null && latest.getGlobalVisibleRect(new Rect());
        });
        onMain(() -> nativeFrameObservations.add(groupFrameObservation(scroll, "reentry-latest-ready", "group-message:owned-row-0119")));
        // A real newer-direction input starts a current user intent, just as in
        // the existing native cases. A programmatic scrollTo does not cancel the
        // framework's initial fullScroll animation and cannot substitute for it.
        warmNewerGesture("group-reentry", scroll, () -> new WarmSnapshot(groupAnchor(scroll),
                ((ViewGroup) field(factory, "groupRows")).getChildCount(), pageRequestCount("groupPageRequests", GROUP),
                ((android.widget.EditText) field(factory, "groupDraftInput")).getText().toString()),
            before -> restoreGroupAnchor(scroll, before.anchor));
        int requests = pageRequestCount("groupPageRequests", GROUP);
        holdIo();
        int[] sourceTop = new int[1];
        onMain(() -> {
            assertFalse("Database exhaustion remains true before expanding the hidden cache", session.hasEarlierGroupMessages(GROUP));
            set(factory, "groupStickToLatest", false);
            // This separate cache case controls demand directly; the original
            // real gesture/finger tests continue to own input and physics coverage.
            nativeFrameObservations.add(groupFrameObservation(scroll, "reentry-before-position", "group-message:owned-row-0100"));
            set(factory, "restoringGroupScroll", true);
            scroll.scrollTo(0, 0);
            nativeFrameObservations.add(groupFrameObservation(scroll, "reentry-position-requested", "group-message:owned-row-0100"));
        });
        try { awaitOwnedDraw(scroll); }
        finally { onMain(() -> set(factory, "restoringGroupScroll", false)); }
        onMain(() -> nativeFrameObservations.add(groupFrameObservation(scroll, "reentry-position-drawn", "group-message:owned-row-0100")));
        await("The fixed original 0100 has actual window pixels after the positioning frame", () -> {
            View original = ((ViewGroup) field(factory, "groupRows")).findViewWithTag("group-message:owned-row-0100");
            return original != null && !scroll.isLayoutRequested() && !original.isLayoutRequested()
                && original.getGlobalVisibleRect(new Rect());
        });
        onMain(() -> {
            nativeFrameObservations.add(groupFrameObservation(scroll, "reentry-before-demand", "group-message:owned-row-0100"));
            View original = groupSourceRow(scroll, "group-message:owned-row-0100", null);
            assertNotNull(original); sourceTop[0] = original.getTop() - scroll.getScrollY();
            invoke(factory, "requestEarlierGroupMessages", new Class<?>[]{String.class, ScrollView.class}, GROUP, scroll);
        });
        await("Hidden cached rows must expand while the SQL worker stays held", () -> ((ViewGroup) field(factory, "groupRows")).getChildCount() == 40
            && !((Boolean) field(factory, "groupHistoryPending")) && field(factory, "groupAnchorLayout") == null);
        onMain(() -> {
            nativeFrameObservations.add(groupFrameObservation(scroll, "reentry-cache-applied", "group-message:owned-row-0100"));
            assertEquals("Cache expansion must precede any new SQL request", requests, pageRequestCount("groupPageRequests", GROUP));
            assertFalse(session.isLoadingGroupMessages(GROUP));
            View original = groupSourceRow(scroll, "group-message:owned-row-0100", null);
            assertNotNull("The original 0100 source remains visible", original);
            assertTrue("Cache expansion keeps the original viewport Y within one pixel",
                Math.abs(sourceTop[0] - (original.getTop() - scroll.getScrollY())) <= 1);
        });
        assertTrue(errors.toString(), errors.isEmpty());
        report("group-exhausted-reentry", new JSONObject().put("cachedRows", 40).put("visibleBefore", 20)
            .put("visibleAfter", 40).put("databaseHasEarlier", false).put("additionalSqlRequests", 0));
    }

    private void prepareSession(boolean group) throws Exception { prepareSession(group, 0); }
    private void prepareSession(boolean group, int firstRow) throws Exception {
        LocalSettingsStore settings = new LocalSettingsStore(new File(cache, "settings"));
        settings.save(new RemoteIMSettings(OWNER));
        session = new RemoteIMSessionController(settings, new LocalChatHistoryStore(new File(cache, "legacy")));
        session.addContact(PEER);
        databaseName = prefix + "history.db";
        history = new AndroidChatHistoryStore(new OwnedContext(target), databaseName);
        assertNotSame("Fixture SQLite seeding is never UI work", Looper.getMainLooper(), Looper.myLooper());
        history.upsertContact(OWNER, new RemoteIMContact(PEER, "Owned peer"));
        for (int index = firstRow; index < 120; index++) {
            String id = String.format(java.util.Locale.ROOT, "owned-row-%04d", index);
            String text = "Owned history row " + index + (group ? "\n\n后台加载。" : "\n\n**标签：**后台加载。")
                + "\n保持当前阅读位置和像素偏移。";
            if (group) history.upsertGroupMessage(OWNER, new RemoteIMGroupMessage(id, "sdk-" + id, GROUP, PEER,
                text, 1_000 + index, RemoteIMGroupMessage.Status.RECEIVED));
            else history.upsertMessage(OWNER, new RemoteIMMessage(id, "sdk-" + id, PEER, OWNER, text,
                RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 1_000 + index,
                null, null, null, null, RemoteIMOrigin.HUMAN));
        }
        onMain(() -> {
            set(session, "historyStore", history); set(session, "productionMode", true);
            set(session, "mainHandler", new Handler(Looper.getMainLooper()));
            set(factory, "session", session);
            if (group) {
                @SuppressWarnings("unchecked") Map<String, RemoteIMGroup> groups = (Map<String, RemoteIMGroup>) field(session, "groupsById");
                groups.put(GROUP, new RemoteIMGroup(GROUP, "Owned automatic group", 2));
            }
        });
    }
    private void holdIo() throws Exception {
        pageRelease = new CountDownLatch(1); CountDownLatch entered = new CountDownLatch(1);
        ((ExecutorService) field(session, "ioExecutor")).execute(() -> {
            entered.countDown();
            try { assertTrue("Root must release the owned queued page", pageRelease.await(30, TimeUnit.SECONDS)); }
            catch (InterruptedException canceled) { Thread.currentThread().interrupt(); }
        });
        assertTrue(entered.await(3, TimeUnit.SECONDS));
    }
    private void enableDiskObservation() {
        onMain(() -> {
            previousPolicy = StrictMode.getThreadPolicy();
            StrictMode.setThreadPolicy(new StrictMode.ThreadPolicy.Builder(previousPolicy)
                .detectDiskReads().detectDiskWrites()
                .penaltyListener(Runnable::run, violation -> {
                    // Record every frame without the throwable's message or any
                    // session/payload text. The listener itself performs no I/O.
                    StringBuilder stack = new StringBuilder(violation.getClass().getName());
                    for (StackTraceElement frame : violation.getStackTrace())
                        stack.append("\n\tat ").append(frame.toString());
                    mainDiskViolations.add(stack.toString());
                }).build());
        });
    }
    private static final class WarmSnapshot {
        final Anchor anchor;
        final int rows, requests;
        final String draft;
        WarmSnapshot(Anchor anchor, int rows, int requests, String draft) {
            this.anchor = anchor; this.rows = rows; this.requests = requests; this.draft = draft;
        }
    }
    private interface WarmCapture { WarmSnapshot capture() throws Exception; }
    private interface WarmRestore { void restore(WarmSnapshot snapshot) throws Exception; }
    private void warmNewerGesture(String phase, View surface, WarmCapture read, WarmRestore restore) throws Exception {
        assertNull("OEM warm-up must precede the StrictMode measurement window", previousPolicy);
        WarmSnapshot[] before = new WarmSnapshot[1], after = new WarmSnapshot[1];
        onMain(() -> {
            before[0] = read.capture();
            assertNotNull("Warm-up requires an actual original-message anchor", before[0].anchor);
            assertNotNull(before[0].anchor.id);
        });
        // Same owned Activity/window/list as the measurement. At the latest end,
        // a finger-up gesture targets newer content and cannot demand older rows.
        // The prior cold traces identify MediaTek's page-type classifier doing
        // code-cache directory checks on its first real scroll gesture.
        drag(surface, .83f, .32f);
        onMain(() -> restore.restore(before[0]));
        stable();
        onMain(() -> {
            after[0] = read.capture();
            assertNotNull(after[0].anchor);
            assertEquals("A newer warm-up gesture must not load an earlier page", before[0].requests, after[0].requests);
            assertEquals("Warm-up must not change the loaded rows", before[0].rows, after[0].rows);
            assertEquals("Warm-up restores the exact original message", before[0].anchor.id, after[0].anchor.id);
            assertEquals("Warm-up restores the original pixel offset", before[0].anchor.top, after[0].anchor.top);
            assertEquals("Warm-up must retain the owned unsent draft", before[0].draft, after[0].draft);
        });
        newerGestureWarmed = true;
        report(phase + "-oem-warmup", new JSONObject().put("rows", before[0].rows)
            .put("requestsBefore", before[0].requests).put("requestsAfter", after[0].requests)
            .put("anchor", before[0].anchor.id).put("pixelOffset", before[0].anchor.top)
            .put("draftUnchanged", true).put("strictModeArmed", false)
            .put("boundary", "A real newer-direction gesture warms the same owned window before measurement; prior unfiltered cold MediaTek TasksUtil.isFlutterApp/code-cache traces remain retained; the later paging window still requires zero unfiltered violations"));
    }
    private int pageRequestCount(String fieldName, String id) {
        Object count = ((Map<?, ?>) field(session, fieldName)).get(id);
        assertTrue("The initial owned page request must exist", count instanceof Integer);
        return (Integer) count;
    }
    private void restoreGroupAnchor(ScrollView scroll, Anchor anchor) {
        ViewGroup rows = (ViewGroup) field(factory, "groupRows");
        for (int index = 0; index < rows.getChildCount(); index++) {
            View row = rows.getChildAt(index);
            if (anchor.id.equals(row.getTag())) { scroll.scrollTo(0, row.getTop() - anchor.top); return; }
        }
        fail("The warm-up cannot discard its original group message");
    }
    private void restoreCreatorAnchor(ListView list, Anchor anchor) {
        for (int index = 0; index < list.getCount(); index++) {
            Object item = list.getItemAtPosition(index);
            if (item instanceof JSONObject && anchor.id.equals(((JSONObject) item)
                    .optString("displayId", ((JSONObject) item).optString("id")))) {
                list.setSelectionFromTop(index, anchor.top); return;
            }
        }
        fail("The warm-up cannot discard its original Creator message");
    }
    private boolean loadingPrivate() { boolean[] value = new boolean[1]; onMain(() -> value[0] = session.isLoadingMessages(PEER)); return value[0]; }
    private boolean loadingGroup() { boolean[] value = new boolean[1]; onMain(() -> value[0] = session.isLoadingGroupMessages(GROUP)); return value[0]; }
    private void stable() { SystemClock.sleep(600); instrumentation.waitForIdleSync(); }
    private void drag(View surface, float from, float to) {
        Rect[] bounds = new Rect[1]; onMain(() -> { bounds[0] = new Rect(); assertTrue(surface.getGlobalVisibleRect(bounds[0])); });
        Rect rect = bounds[0]; float x = rect.centerX();
        float start = rect.top + rect.height() * from, end = rect.top + rect.height() * to;
        long down = SystemClock.uptimeMillis();
        pointer(down, MotionEvent.ACTION_DOWN, x, start);
        for (int index = 1; index <= 16; index++) { SystemClock.sleep(22);
            pointer(down, MotionEvent.ACTION_MOVE, x, start + (end - start) * index / 16f); }
        pointer(down, MotionEvent.ACTION_UP, x, end);
        stable();
    }
    private void pointer(long down, int action, float x, float y) {
        MotionEvent event = MotionEvent.obtain(down, SystemClock.uptimeMillis(), action, x, y, 0);
        event.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        long eventTime = event.getEventTime();
        try { instrumentation.sendPointerSync(event); } finally { event.recycle(); }
        if (groupScrollTrace != null && (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_UP
                || action == MotionEvent.ACTION_CANCEL)) onMain(() -> groupScrollTrace.pointer(action, eventTime));
    }
    private void browseGroupAndHold(ScrollView scroll) throws Exception {
        long[] generation = new long[1];
        float[] path = new float[2];
        onMain(() -> {
            Rect global = new Rect(); assertTrue(scroll.getGlobalVisibleRect(global));
            int[] viewportOrigin = new int[2]; scroll.getLocationOnScreen(viewportOrigin);
            Rect bounds = new Rect(viewportOrigin[0], viewportOrigin[1], viewportOrigin[0] + scroll.getWidth(), viewportOrigin[1] + scroll.getHeight());
            assertEquals("The owned viewport is not partly clipped", scroll.getWidth(), global.width());
            assertEquals("The owned viewport is not partly clipped", scroll.getHeight(), global.height());
            JSONArray candidates = new JSONArray();
            int setupY = scroll.getScrollY(), threshold = MaiChatTheme.dp(activity, 120);
            int targetY = MaiChatTheme.dp(activity, 80);
            int touchSlop = android.view.ViewConfiguration.get(activity).getScaledTouchSlop();
            int travel = setupY - targetY + touchSlop;
            int minTravel = setupY - threshold + touchSlop, maxTravel = setupY + touchSlop;
            groupInputReceipt = new JSONObject().put("viewportBounds", bounds.toShortString())
                .put("viewportGlobalBounds", global.toShortString())
                .put("density", activity.getResources().getDisplayMetrics().density)
                .put("viewportHeightDp", bounds.height() / activity.getResources().getDisplayMetrics().density)
                .put("touchSlopPx", touchSlop).put("travelPx", travel).put("targetHeldY", targetY)
                .put("minTravelToLoadPx", minTravel).put("maxTravelBeforeTopPx", maxTravel)
                .put("systemEdgeInsetMinPx", MaiChatTheme.dp(activity, 24)).put("candidates", candidates).put("selected", false);
            assertTrue("The actual movement crosses the threshold without targeting absolute top", travel > minTravel && travel < maxTravel);
            ViewGroup rows = (ViewGroup) field(factory, "groupRows");
            for (int index = 0; index < rows.getChildCount(); index++) {
                View row = rows.getChildAt(index);
                if (!(row instanceof MessageRowView) || !(row instanceof ViewGroup) || ((ViewGroup) row).getChildCount() == 0) continue;
                View outer = ((ViewGroup) row).getChildAt(0);
                if (!outer.isShown()) continue;
                int[] origin = new int[2]; outer.getLocationOnScreen(origin);
                Rect visible = new Rect(origin[0], origin[1], origin[0] + outer.getWidth(), origin[1] + outer.getHeight());
                if (!visible.intersect(bounds)) continue;
                Rect blank = new Rect(visible.left, origin[1], visible.right, origin[1] + outer.getPaddingTop());
                boolean hasBlank = blank.intersect(bounds);
                candidates.put(new JSONObject().put("row", String.valueOf(row.getTag())).put("outerBounds", visible.toShortString())
                    .put("outerPaddingTop", outer.getPaddingTop()).put("blankBounds", blank.toShortString()).put("intersects", hasBlank));
                float x = bounds.exactCenterX(), y = blank.exactCenterY(), end = y + travel;
                if (!hasBlank || blank.height() < MaiChatTheme.dp(activity, 4) || !blank.contains(Math.round(x), Math.round(y))
                    || y <= bounds.top + MaiChatTheme.dp(activity, 24) || end >= bounds.bottom - MaiChatTheme.dp(activity, 24)) continue;
                View hit = deepestVisibleHit(outer, Math.round(x), Math.round(y));
                assertNotNull(hit);
                assertFalse("The actual blank start point cannot be selectable text", hit instanceof android.widget.TextView);
                assertFalse("The actual blank start point cannot be a button", hit.isClickable());
                assertFalse("The actual blank start point cannot open a long-press menu", hit.isLongClickable());
                assertTrue("The point is safely inside both system-back edges", x - bounds.left > MaiChatTheme.dp(activity, 24)
                    && bounds.right - x > MaiChatTheme.dp(activity, 24));
                groupFingerX = x; path[0] = y; path[1] = end;
                groupInputReceipt.put("selected", true).put("row", String.valueOf(row.getTag()))
                    .put("blankBounds", blank.toShortString()).put("hitClass", hit.getClass().getSimpleName())
                    .put("hitClickable", hit.isClickable()).put("hitLongClickable", hit.isLongClickable())
                    .put("x", x).put("startY", y).put("endY", end)
                    .put("leftInsetPx", x - bounds.left).put("rightInsetPx", bounds.right - x);
                break;
            }
            assertTrue("The actual shared row supplies a visible safe blank strip", groupInputReceipt.getBoolean("selected"));
            groupFingerY = path[0];
            generation[0] = ((Number) field(factory, "groupScrollGeneration")).longValue();
            groupInputReceipt.put("generationBefore", generation[0]).put("scrollYBefore", scroll.getScrollY());
            groupScrollTrace.mark("positive-hold-down-before");
        });
        groupFingerDownTime = SystemClock.uptimeMillis(); groupFingerHeld = true;
        pointer(groupFingerDownTime, MotionEvent.ACTION_DOWN, groupFingerX, groupFingerY);
        groupInputReceipt.put("downTimeMs", groupFingerDownTime).put("downInjectionReturnedMs", SystemClock.uptimeMillis());
        JSONArray moves = new JSONArray(); groupInputReceipt.put("moves", moves);
        // A child may own DOWN until ScrollView intercepts movement. Send the
        // real MOVEs immediately; requiring the parent to consume DOWN is invalid.
        for (int index = 1; index <= 16; index++) {
            SystemClock.sleep(22); // Input pacing only, matching the existing native gesture step.
            groupFingerY = path[0] + (path[1] - path[0]) * index / 16f;
            long injected = SystemClock.uptimeMillis();
            pointer(groupFingerDownTime, MotionEvent.ACTION_MOVE, groupFingerX, groupFingerY);
            moves.put(new JSONObject().put("index", index).put("x", groupFingerX).put("y", groupFingerY)
                .put("beforeInjectionMs", injected).put("injectionReturnedMs", SystemClock.uptimeMillis()));
        }
        onMain(() -> {
            long after = ((Number) field(factory, "groupScrollGeneration")).longValue();
            groupInputReceipt.put("generationAfterMoves", after).put("scrollYAfterMoves", scroll.getScrollY())
                .put("loadingAfterMoves", session.isLoadingGroupMessages(GROUP)).put("requestCountAfterMoves", pageRequestCount("groupPageRequests", GROUP))
                .put("fingerStillHeldAfterMoves", groupFingerHeld);
            groupScrollTrace.mark("positive-moves-held");
            assertTrue("Actual MOVEs must reach the production scroll path", after > generation[0]);
        });
    }
    private static View deepestVisibleHit(View root, int x, int y) {
        if (!root.isShown()) return null;
        int[] origin = new int[2]; root.getLocationOnScreen(origin);
        Rect bounds = new Rect(origin[0], origin[1], origin[0] + root.getWidth(), origin[1] + root.getHeight());
        if (!bounds.contains(x, y)) return null;
        if (root instanceof ViewGroup) for (int index = ((ViewGroup) root).getChildCount() - 1; index >= 0; index--) {
            View found = deepestVisibleHit(((ViewGroup) root).getChildAt(index), x, y);
            if (found != null) return found;
        }
        return root;
    }
    private void releaseGroupFinger() throws Exception {
        try {
            boolean pageStillHeld = pageRelease != null && pageRelease.getCount() != 0;
            pointer(groupFingerDownTime, MotionEvent.ACTION_UP, groupFingerX, groupFingerY);
            if (groupInputReceipt != null) groupInputReceipt.put("cleanupUpReturnedMs", SystemClock.uptimeMillis())
                .put("pageStillHeldAtCleanupUp", pageStillHeld);
        }
        finally { groupFingerHeld = false; }
    }
    private void awaitOwnedDraw(View surface) throws Exception {
        CountDownLatch delivered = new CountDownLatch(1);
        AtomicInteger draws = new AtomicInteger();
        ViewTreeObserver.OnDrawListener[] observer = new ViewTreeObserver.OnDrawListener[1];
        onMain(() -> {
            observer[0] = () -> {
                if (draws.getAndIncrement() != 0) return;
                // OnDraw follows the tree's accepted preDraw. Posting from it
                // delivers the receipt after that traversal finishes, rather than
                // inspecting global visibility inside the scrollTo callback.
                surface.post(() -> {
                    if (surface.getViewTreeObserver().isAlive()) surface.getViewTreeObserver().removeOnDrawListener(observer[0]);
                    delivered.countDown();
                });
            };
            surface.getViewTreeObserver().addOnDrawListener(observer[0]);
            surface.postInvalidateOnAnimation();
        });
        try { assertTrue("The owned positioning frame must actually draw", delivered.await(5, TimeUnit.SECONDS)); }
        finally {
            onMain(() -> {
                if (surface.getViewTreeObserver().isAlive()) surface.getViewTreeObserver().removeOnDrawListener(observer[0]);
            });
        }
    }
    private JSONObject groupFrameObservation(ScrollView scroll, String phase, String sourceTag) throws Exception {
        ViewGroup rows = (ViewGroup) field(factory, "groupRows");
        String observedTag = sourceTag.isEmpty() ? "group-message:owned-row-0100" : sourceTag;
        View original = rows.findViewWithTag(observedTag);
        MarkdownContentView body = original == null ? null : groupMarkdown(original);
        Rect viewport = new Rect(), source = new Rect(), window = new Rect();
        boolean viewportVisible = scroll.getGlobalVisibleRect(viewport);
        boolean sourceVisible = original != null && original.getGlobalVisibleRect(source);
        scroll.getWindowVisibleDisplayFrame(window);
        android.view.WindowInsets insets = scroll.getRootWindowInsets();
        return new JSONObject().put("phase", phase).put("uptimeMs", SystemClock.uptimeMillis())
            .put("windowFocus", activity.hasWindowFocus()).put("touchMode", scroll.isInTouchMode())
            .put("softInputMode", activity.getWindow().getAttributes().softInputMode)
            .put("imeVisible", insets == null ? JSONObject.NULL : insets.isVisible(android.view.WindowInsets.Type.ime()))
            .put("windowVisibleFrame", window.toShortString()).put("scrollY", scroll.getScrollY())
            .put("scrollLayoutRequested", scroll.isLayoutRequested()).put("rowsLayoutRequested", rows.isLayoutRequested())
            .put("viewportVisible", viewportVisible).put("viewportGlobalRect", viewport.toShortString())
            .put("observedSource", observedTag).put("sourceMounted", original != null)
            .put("sourceVisible", sourceVisible).put("sourceGlobalRect", source.toShortString())
            .put("sourceTop", original == null ? JSONObject.NULL : original.getTop())
            .put("sourceHeight", original == null ? 0 : original.getHeight())
            .put("sourceViewportY", original == null ? JSONObject.NULL : original.getTop() - scroll.getScrollY())
            .put("windowFocusOwner", ownedFocusObservation(activity.getWindow().getDecorView().findFocus()))
            .put("scrollFocusOwner", ownedFocusObservation(scroll.findFocus()))
            .put("sourceBody", ownedFocusObservation(body))
            .put("sourceBodyFocusOwner", ownedFocusObservation(body == null ? null : body.findFocus()));
    }
    private JSONObject ownedFocusObservation(View focused) throws Exception {
        JSONObject observed = new JSONObject().put("present", focused != null);
        if (focused == null) return observed;
        String sourceTag = "";
        for (View ancestor = focused; ancestor != null;) {
            Object tag = ancestor.getTag();
            if (tag instanceof String && ((String) tag).startsWith("group-message:owned-row-")) { sourceTag = (String) tag; break; }
            android.view.ViewParent parent = ancestor.getParent();
            ancestor = parent instanceof View ? (View) parent : null;
        }
        observed.put("class", focused.getClass().getSimpleName()).put("ownedSource", sourceTag)
            .put("focused", focused.isFocused()).put("attached", focused.isAttachedToWindow())
            .put("shown", focused.isShown()).put("focusable", focused.isFocusable())
            .put("focusableInTouchMode", focused.isFocusableInTouchMode());
        if (focused instanceof TextView) {
            TextView text = (TextView) focused;
            observed.put("selectable", text.isTextSelectable()).put("selectionStart", text.getSelectionStart())
                .put("selectionEnd", text.getSelectionEnd());
        }
        // Only owned view classes, known source IDs and state are recorded;
        // no account, message body, draft text or clipboard enters this receipt.
        return observed;
    }
    private final class GroupScrollTrace {
        private static final int MAX_ENTRIES = 1024;
        final ScrollView scroll;
        final ViewGroup rows;
        final List<JSONObject> entries = new ArrayList<>();
        final ViewTreeObserver.OnScrollChangedListener scrollObserver = () -> sample("scroll");
        final View.OnLayoutChangeListener layoutObserver = (view, l, t, r, b, ol, ot, or, ob) -> sample("rows-layout");
        final ViewTreeObserver.OnGlobalFocusChangeListener focusObserver = (oldFocus, newFocus) -> sample("focus-changed");
        String phase = "browsing", originalTag = "", traceError = "";
        long lastDown = -1, lastUp = -1;
        int dropped;
        boolean stopped;
        GroupScrollTrace(ScrollView scroll) { this.scroll = scroll; rows = (ViewGroup) field(factory, "groupRows"); }
        void start() {
            scroll.getViewTreeObserver().addOnScrollChangedListener(scrollObserver);
            scroll.getViewTreeObserver().addOnGlobalFocusChangeListener(focusObserver);
            rows.addOnLayoutChangeListener(layoutObserver);
            sample("start");
        }
        void pointer(int action, long eventTime) {
            if (action == MotionEvent.ACTION_DOWN) lastDown = eventTime;
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) lastUp = eventTime;
            sample(action == MotionEvent.ACTION_DOWN ? "input-down" : action == MotionEvent.ACTION_UP ? "input-up" : "input-cancel");
        }
        void mark(String name) { phase = name; sample("phase"); }
        void sample(String event) {
            if (stopped) return;
            if (entries.size() >= MAX_ENTRIES) { dropped++; return; }
            try {
                long now = SystemClock.uptimeMillis();
                Anchor first = groupAnchor(scroll);
                View original = null;
                if (!originalTag.isEmpty()) for (int index = 0; index < rows.getChildCount(); index++) {
                    View row = rows.getChildAt(index);
                    if (originalTag.equals(row.getTag())) { original = row; break; }
                }
                entries.add(new JSONObject().put("uptimeMs", now).put("event", event).put("phase", phase)
                    .put("lastDownMs", lastDown).put("lastUpMs", lastUp).put("sinceUpMs", lastUp < 0 ? -1 : now - lastUp)
                    .put("scrollY", scroll.getScrollY()).put("generation", field(factory, "groupScrollGeneration"))
                    .put("renderGeneration", field(factory, "groupRenderGeneration"))
                    .put("restoring", field(factory, "restoringGroupScroll"))
                    .put("pendingRestore", field(factory, "groupAnchorLayout") != null)
                    .put("historyPending", field(factory, "groupHistoryPending"))
                    .put("loading", session.isLoadingGroupMessages(GROUP))
                    .put("contentHeight", rows.getHeight()).put("rowCount", rows.getChildCount())
                    .put("firstId", first == null ? "" : first.id).put("firstY", first == null ? 0 : first.top)
                    .put("originalId", originalTag).put("originalY", original == null ? JSONObject.NULL : original.getTop() - scroll.getScrollY())
                    .put("originalHeight", original == null ? 0 : original.getHeight())
                    .put("windowObservation", groupFrameObservation(scroll, event, originalTag)));
            } catch (Exception error) { if (traceError.isEmpty()) traceError = error.getClass().getSimpleName() + ": " + error.getMessage(); }
        }
        void stop() {
            sample("stop"); stopped = true;
            if (scroll.getViewTreeObserver().isAlive()) {
                scroll.getViewTreeObserver().removeOnScrollChangedListener(scrollObserver);
                scroll.getViewTreeObserver().removeOnGlobalFocusChangeListener(focusObserver);
            }
            rows.removeOnLayoutChangeListener(layoutObserver);
        }
        JSONObject heldSourceCompensation() throws Exception {
            JSONObject before = null, layout = null, restored = null;
            for (JSONObject point : entries) {
                if (!originalTag.equals(point.optString("originalId")) || point.isNull("originalY")) continue;
                if (layout == null) {
                    if (point.getInt("rowCount") == 20) before = point;
                    if (point.getInt("rowCount") == 40 && point.getString("event").equals("rows-layout")) layout = point;
                } else if (point.getInt("rowCount") == 40 && !point.getBoolean("pendingRestore")) { restored = point; break; }
            }
            JSONObject result = new JSONObject().put("observed", before != null && layout != null && restored != null)
                .put("originalId", originalTag).put("traceError", traceError).put("droppedEntries", dropped);
            if (before != null && layout != null && restored != null) result
                .put("beforeMs", before.getLong("uptimeMs")).put("layoutMs", layout.getLong("uptimeMs")).put("restoredMs", restored.getLong("uptimeMs"))
                .put("beforeGeneration", before.getLong("generation")).put("restoredGeneration", restored.getLong("generation"))
                .put("sameGeneration", before.getLong("generation") == restored.getLong("generation"))
                .put("sourceBefore", before.getInt("originalY")).put("sourceAtLayout", layout.getInt("originalY"))
                .put("sourceRestored", restored.getInt("originalY")).put("sourceDelta", restored.getInt("originalY") - before.getInt("originalY"))
                .put("contentDelta", layout.getInt("contentHeight") - before.getInt("contentHeight"))
                .put("scrollDelta", restored.getInt("scrollY") - before.getInt("scrollY"));
            return result;
        }
        JSONObject report() throws Exception {
            return new JSONObject().put("maxEntries", MAX_ENTRIES).put("droppedEntries", dropped)
                .put("traceError", traceError).put("entries", new JSONArray(entries))
                .put("boundary", "Owned observation only; production scroll/touch listeners, gestures, stable600 timings and exact anchor assertions unchanged; no hidden flinger APIs, added waits or product changes");
        }
    }
    private static final class Anchor {
        final String id; final int top;
        Anchor(String id, int top) { this.id = id; this.top = top; }
    }
    private Anchor groupAnchor(ScrollView scroll) {
        ViewGroup rows = (ViewGroup) field(factory, "groupRows");
        for (int index = 0; index < rows.getChildCount(); index++) {
            View row = rows.getChildAt(index);
            if (row.getTag() instanceof String && row.getBottom() > scroll.getScrollY())
                return new Anchor((String) row.getTag(), row.getTop() - scroll.getScrollY());
        }
        return null;
    }
    private View groupSourceRow(ScrollView scroll, String originalTag, String originalMarkdown) throws Exception {
        assertTrue(originalTag.startsWith("group-message:"));
        String originalId = originalTag.substring("group-message:".length());
        ViewGroup rows = (ViewGroup) field(factory, "groupRows");
        for (int index = 0; index < rows.getChildCount(); index++) {
            View row = rows.getChildAt(index);
            if (!(row instanceof MessageRowView)) continue;
            MessagePresentation value = (MessagePresentation) field(row, "value");
            if (!originalId.equals(value.source.messageId)) continue;
            assertEquals("The source remains in its real group", GROUP, value.source.scope.conversationId);
            assertEquals("The source keeps its original display ID", originalId, value.displayRowId);
            assertEquals("The actual source row retains its original list tag", originalTag, row.getTag());
            MarkdownContentView body = groupMarkdown(row);
            assertNotNull("The original source has its real Markdown body", body);
            assertEquals("Copy and rendered source remain identical", value.copyBody, body.getMarkdown());
            if (originalMarkdown != null) assertArrayEquals("Paging preserves every original Markdown source byte",
                originalMarkdown.getBytes(StandardCharsets.UTF_8), body.getMarkdown().getBytes(StandardCharsets.UTF_8));
            assertTrue("The original source still occupies actual window pixels", row.getGlobalVisibleRect(new Rect()));
            return row;
        }
        return null;
    }
    private JSONObject groupGeometry(ScrollView scroll, Anchor expected) throws Exception {
        ViewGroup rows = (ViewGroup) field(factory, "groupRows");
        Anchor current = groupAnchor(scroll);
        JSONArray bounds = new JSONArray();
        for (int index = 0; index < rows.getChildCount(); index++) {
            View row = rows.getChildAt(index);
            JSONObject value = new JSONObject().put("tag", String.valueOf(row.getTag()))
                .put("type", row.getClass().getSimpleName()).put("top", row.getTop())
                .put("bottom", row.getBottom()).put("height", row.getHeight());
            if (row instanceof MessageRowView) {
                MessagePresentation source = (MessagePresentation) field(row, "value");
                value.put("sourceId", source.source.messageId).put("displayRowId", source.displayRowId);
                if (expected.id.equals(row.getTag()) || current != null && current.id.equals(row.getTag())) {
                    MarkdownContentView body = groupMarkdown(row);
                    if (body != null) value.put("markdown", body.getMarkdown()).put("visibleText", body.getText().toString());
                }
            }
            bounds.put(value);
        }
        return new JSONObject().put("expectedAnchor", expected.id).put("expectedTop", expected.top)
            .put("actualAnchor", current == null ? JSONObject.NULL : current.id).put("actualTop", current == null ? 0 : current.top)
            .put("scrollY", scroll.getScrollY()).put("scrollPaddingTop", scroll.getPaddingTop())
            .put("rowsPaddingTop", rows.getPaddingTop()).put("rowsHeight", rows.getHeight())
            .put("viewportHeight", scroll.getHeight()).put("scrollGeneration", field(factory, "groupScrollGeneration"))
            .put("pendingRestore", field(factory, "groupAnchorLayout") != null).put("bounds", bounds);
    }
    private static MarkdownContentView groupMarkdown(View root) {
        if (root instanceof MarkdownContentView) return (MarkdownContentView) root;
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); index++) {
            MarkdownContentView result = groupMarkdown(((ViewGroup) root).getChildAt(index));
            if (result != null) return result;
        }
        return null;
    }
    private Anchor creatorAnchor(ListView list) {
        Object item = list.getItemAtPosition(list.getFirstVisiblePosition());
        return item instanceof JSONObject && list.getChildCount() > 0
            ? new Anchor(((JSONObject) item).optString("displayId", ((JSONObject) item).optString("id")),
                list.getChildAt(0).getTop() - list.getPaddingTop()) : null;
    }
    private static boolean hasPagingControl(View view) {
        String description = String.valueOf(view.getContentDescription());
        if (description.contains("更早") || view instanceof Button && ((Button) view).getText().toString().contains("更早")) return true;
        if (view instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) view).getChildCount(); index++)
            if (hasPagingControl(((ViewGroup) view).getChildAt(index))) return true;
        return false;
    }
    private static JSONObject creatorPage(int from, int through) {
        try {
            JSONArray messages = new JSONArray();
            for (int index = from; index <= through; index++) messages.put(new JSONObject()
                .put("id", String.format(java.util.Locale.ROOT, "owned-creator-%04d", index)).put("role", "assistant")
                .put("created", index).put("completed", index + 1).put("parts", new JSONArray().put(new JSONObject()
                    .put("id", "owned-part-" + index).put("kind", "text").put("text", "Owned Creator row " + index
                        + "\n\n**标签：**后台历史保持阅读位置。\n\n保持当前正文与像素偏移。"))));
            return new JSONObject().put("ok", true).put("messages", messages).put("busy", false)
                .put("turnId", "").put("hasOlderMessages", true);
        } catch (Exception invalid) { throw new AssertionError(invalid); }
    }
    private static final class OwnedReads implements AIAssistantController.SessionReads {
        final JSONObject owner;
        final AtomicInteger requests = new AtomicInteger(), commands = new AtomicInteger(), configurationReads = new AtomicInteger();
        volatile BiConsumer<JSONObject, String> pending;
        volatile int olderLimit;
        OwnedReads() throws Exception {
            owner = new JSONObject().put("id", "owned-creator-history").put("device_slot", "owned-desktop")
                .put("login_session_id", "owned-login").put("online", true).put("busy", false);
        }
        @Override public void history(JSONObject target, String before, int limit, BiConsumer<JSONObject, String> completed) {
            requests.incrementAndGet();
            assertNotSame("The ordinary remote read must execute off the UI thread", Looper.getMainLooper(), Looper.myLooper());
            if (before.isEmpty()) completed.accept(creatorPage(101, 120), "");
            else { olderLimit = limit; pending = completed; }
        }
        @Override public String command(JSONObject owner, JSONObject request, BiConsumer<String, String> sent,
                BiConsumer<JSONObject, JSONObject> received) {
            if (!request.optString("action").equals("get_session")) {
                commands.incrementAndGet(); throw new AssertionError("No writing command/model request belongs to automatic history acceptance");
            }
            configurationReads.incrementAndGet();
            try {
                String id = request.getString("requestId");
                JSONObject envelope = new JSONObject().put("session_id", owner.getString("id"))
                    .put("from_slot", owner.getString("device_slot")).put("from_login_session_id", owner.getString("login_session_id"));
                JSONObject result = new JSONObject().put("ok", true).put("session", owner.getString("id"))
                    .put("requestId", id).put("model", "deepseek-flash").put("reasoningEffort", "high").put("wire", "responses");
                JSONObject receipt = new JSONObject().put("type", "command_result").put("command_id", id).put("result", result);
                sent.accept(id, "");
                new Handler(Looper.getMainLooper()).post(() -> received.accept(envelope, receipt));
                return id;
            } catch (Exception invalid) { throw new AssertionError(invalid); }
        }
    }
    private void capture(String name) throws Exception {
        Bitmap[] bitmap = new Bitmap[1]; CountDownLatch done = new CountDownLatch(1); AtomicInteger code = new AtomicInteger(-1);
        onMain(() -> {
            View decor = activity.getWindow().getDecorView();
            bitmap[0] = Bitmap.createBitmap(decor.getWidth(), decor.getHeight(), Bitmap.Config.ARGB_8888);
            PixelCopy.request(activity.getWindow(), bitmap[0], result -> { code.set(result); done.countDown(); }, new Handler(Looper.getMainLooper()));
        });
        assertTrue(done.await(5, TimeUnit.SECONDS)); assertEquals(PixelCopy.SUCCESS, code.get());
        try (FileOutputStream output = new FileOutputStream(new File(evidence, name + ".png"))) {
            assertTrue(bitmap[0].compress(Bitmap.CompressFormat.PNG, 100, output));
        } finally { bitmap[0].recycle(); }
    }
    private void report(String name, JSONObject observed) throws Exception {
        observed.put("applicationId", BuildConfig.APPLICATION_ID).put("versionCode", BuildConfig.VERSION_CODE)
            .put("evidenceDirectory", evidence.getAbsolutePath()).put("normalAccountAccessed", false);
        File report = new File(evidence, name + ".json");
        try (FileOutputStream output = new FileOutputStream(report)) { output.write(observed.toString(2).getBytes(StandardCharsets.UTF_8)); }
        Bundle status = new Bundle(); status.putString("automaticHistoryEvidence", evidence.getAbsolutePath());
        status.putString("automaticHistoryReport", report.getAbsolutePath()); instrumentation.sendStatus(0, status);
    }
    private void reportDiskObservations(String phase) throws Exception {
        // Retain the complete observation before the unchanged zero-violation
        // assertion fails; all file output stays on the instrumentation thread.
        report(phase + "-strictmode", new JSONObject()
            .put("phase", phase).put("mainDiskViolationCount", mainDiskViolations.size())
            .put("mainDiskViolations", new JSONArray(mainDiskViolations))
            .put("newerGestureWarmedBeforeMeasurement", newerGestureWarmed)
            .put("allPriorHistoryAssertionsPassed", true)
            .put("localCreatorNativeSqlCovered", false)
            .put("boundary", "Unfiltered StrictMode stacks; cause not classified; local Creator native SQLite pagination remains unverified"));
    }
    private interface Check { boolean ready() throws Exception; }
    private void await(String label, Check check) { await(label, check, 15_000); }
    private void await(String label, Check check, long timeout) {
        long until = SystemClock.uptimeMillis() + timeout; boolean[] ready = new boolean[1];
        do { onMain(() -> ready[0] = check.ready()); if (ready[0]) return; SystemClock.sleep(50); }
        while (SystemClock.uptimeMillis() < until);
        fail(label + "; errors=" + errors);
    }
    private interface Action { void run() throws Exception; }
    private void onMain(Action action) { instrumentation.runOnMainSync(() -> {
        try { action.run(); } catch (Exception failure) { throw new AssertionError(failure); }
    }); }
    private static Object field(Object target, String name) {
        try { Field member = target.getClass().getDeclaredField(name); member.setAccessible(true); return member.get(target); }
        catch (Exception failure) { throw new AssertionError(failure); }
    }
    private static void set(Object target, String name, Object value) {
        try { Field member = target.getClass().getDeclaredField(name); member.setAccessible(true); member.set(target, value); }
        catch (Exception failure) { throw new AssertionError(failure); }
    }
    private static Object invoke(Object target, String name, Class<?>[] types, Object... values) throws Exception {
        Method method = target.getClass().getDeclaredMethod(name, types); method.setAccessible(true); return method.invoke(target, values);
    }
    private static void call(Object target, String name) {
        try { invoke(target, name, new Class<?>[0]); } catch (Exception failure) { throw new AssertionError(failure); }
    }
    private static void deleteOwned(File file, String root) throws Exception {
        String actual = file.getCanonicalPath();
        assertTrue("Only this fixture's verified cache may be removed", actual.equals(root) || actual.startsWith(root + File.separator));
        if (file.isDirectory()) { File[] children = file.listFiles(); if (children != null) for (File child : children) deleteOwned(child, root); }
        assertTrue(file.delete());
    }
}
