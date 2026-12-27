package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Instrumentation;
import android.content.ComponentName;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.os.Binder;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.Selection;
import android.text.Spannable;
import android.text.TextUtils;
import android.util.Log;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.PixelCopy;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Base64;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.TimeUnit;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

/** Real window/input regression using only owned fixtures and production rows. */
@RunWith(AndroidJUnit4.class)
public final class ChatToolGroupsInstrumentedTest {
    private static final String OWNER = "owned-tool-owner";
    private static final String PEER = "owned-tool-peer";
    private static final String SCOPE = "[\"123\",\"owned-tool-owner\"]";
    private static final String SOURCE = "owned-tool-session";
    private static final String BOUNDARY = "Owned ordinary text: \u5de5\u5177\u8c03\u7528 999 \u6b21 is plain prose.";
    private static final String TRAILING = "Owned ordinary text after the tool calls.";
    private static final long CREATED_AT = 1796160000000L;
    private Instrumentation instrumentation;
    private Context target;
    private MainActivity factory;
    private RemoteIMSessionController ownedSession;
    private MarkdownPresentationTestActivity activity;
    private ChatMessageList list;
    private NativeRemoteToolEvents reducer;
    private List<RemoteIMMessage> cards;
    private String prefix;
    private File cache;
    private File evidence;
    private final Set<String> preferenceNames = Collections.synchronizedSet(new LinkedHashSet<>());

    private final class OwnedContext extends ContextWrapper {
        OwnedContext(Context resources) { super(resources); }
        @Override public Context getApplicationContext() { return this; }
        @Override public File getCacheDir() { return cache; }
        @Override public File getFilesDir() { return cache; }
        @Override public SharedPreferences getSharedPreferences(String name, int mode) {
            String owned = prefix + name;
            preferenceNames.add(owned);
            return target.getSharedPreferences(owned, mode);
        }
        @Override public Context createConfigurationContext(Configuration configuration) {
            return new OwnedContext(super.createConfigurationContext(configuration));
        }
    }

    @Before public void startOnlyOwnedFixtureWindowAndUnattachedRowFactory() throws Exception {
        instrumentation = InstrumentationRegistry.getInstrumentation();
        target = instrumentation.getTargetContext();
        assertTrue("This fixture must run against the isolated application ID",
                target.getPackageName().endsWith(".isolated"));
        prefix = "owned-im-tools-" + UUID.randomUUID() + "-";
        cache = new File(target.getCacheDir(), prefix);
        assertTrue(cache.mkdirs());
        onMain(() -> {
            Context context = new OwnedContext(target);
            ActivityInfo info = target.getPackageManager().getActivityInfo(new ComponentName(target, MainActivity.class), 0);
            // Attach resources only, exactly as MessageStatusInstrumentedTest does.
            // MainActivity.onCreate and its account, SDK and Agent lifecycle never run.
            factory = (MainActivity) instrumentation.newActivity(MainActivity.class, context, new Binder(), null,
                    new Intent(context, MainActivity.class), info, "Owned IM tool factory", null, null, null);
            factory.setTheme(R.style.AppTheme);
            MaiChatTheme.configure(factory);
            MaiChatTypography.configure(factory);
            MarkdownRenderer.initialize(factory);
            Field session = MainActivity.class.getDeclaredField("session");
            session.setAccessible(true);
            assertNull("An unattached row factory cannot have an IM session", session.get(factory));
        });
        reducer = new NativeRemoteToolEvents();
        cards = canonicalCards();
        LocalSettingsStore settings = new LocalSettingsStore(new File(cache, "owned-im-settings"));
        settings.save(new RemoteIMSettings(OWNER));
        ownedSession = new RemoteIMSessionController(settings, new LocalChatHistoryStore(new File(cache, "owned-im-history")));
        ownedSession.chatState().upsertContact(new RemoteIMContact(PEER, "Owned tool peer"));
        ownedSession.chatState().selectPeer(PEER);
        onMain(() -> {
            Field session = MainActivity.class.getDeclaredField("session"); session.setAccessible(true); session.set(factory, ownedSession);
            Field peer = MainActivity.class.getDeclaredField("activeChatUserId"); peer.setAccessible(true); peer.set(factory, PEER);
            Field owner = MainActivity.class.getDeclaredField("displayedOwner"); owner.setAccessible(true); owner.set(factory, OWNER);
        });
        CountDownLatch prepared = new CountDownLatch(1);
        List<MarkdownRenderer.Presentation> texts = new ArrayList<>();
        texts.add(new MarkdownRenderer.Presentation("Owned IM tool fixture", null));
        texts.add(new MarkdownRenderer.Presentation(BOUNDARY, CREATED_AT + 1));
        texts.add(new MarkdownRenderer.Presentation(TRAILING, CREATED_AT + 10));
        MarkdownRenderer.preparePresentations(texts, () -> true, prepared::countDown);
        assertTrue("Owned ordinary text is prepared", prepared.await(10, TimeUnit.SECONDS));
        Intent launch = new Intent(target, MarkdownPresentationTestActivity.class)
                .putExtra("markdown_fixture", "Owned IM tool fixture").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        activity = (MarkdownPresentationTestActivity) instrumentation.startActivitySync(launch);
        onMain(() -> {
            list = new ChatMessageList(activity, new ChatMessageList.Renderer() {
                @Override public View messageView(RemoteIMMessage message) { return productionRow(message, null, null); }
                @Override public View toolView(RemoteIMMessage message, RemoteIMToolCard card,
                        RemoteIMToolCardView.State state) { return productionRow(message, card, state); }
            });
            list.setBackgroundColor(MaiChatTheme.PAGE);
            int padding = MaiChatTheme.dp(activity, 16);
            list.setPadding(padding, padding, padding, padding);
            activity.setContentView(list);
        });
        awaitState("Owned Activity gets window focus and a native list layout",
                () -> activity.hasWindowFocus() && list.isLaidOut() && list.getWidth() > 0 && list.getHeight() > 0);
    }

    @After public void releaseOnlyOwnedFixtureResourcesAndRetainReportedEvidence() throws Exception {
        if (activity != null) onMain(() -> {
            if (list != null) list.setAdapter(null);
            activity.finish();
        });
        if (factory != null) onMain(() -> {
            Field executor = MainActivity.class.getDeclaredField("mediaExecutor");
            executor.setAccessible(true);
            ((ExecutorService) executor.get(factory)).shutdownNow();
        });
        if (reducer != null) reducer.close();
        if (ownedSession != null) {
            for (String name : new String[]{"ioExecutor", "messageHistoryExecutor"}) {
                Field field = RemoteIMSessionController.class.getDeclaredField(name); field.setAccessible(true);
                ((ExecutorService) field.get(ownedSession)).shutdownNow();
            }
        }
        if (target != null) for (String name : preferenceNames) assertTrue(target.deleteSharedPreferences(name));
        if (cache != null && cache.exists()) deleteOwned(cache, cache.getCanonicalPath());
        // Root pulls the reported PNGs before removing this unique evidence directory.
        if (evidence != null) Log.i("ChatToolGroupsTest", "ownedEvidenceRetained=" + evidence.getAbsolutePath());
    }

    @Test public void realTouchesDiscloseThreeCallsAndPreserveDisclosureAcrossUpdateAndSearch() throws Exception {
        onMain(() -> list.update(cards, null, 1, SCOPE, OWNER, PEER));
        awaitState("Three canonical completed calls initially become one collapsed summary",
                () -> list.getCount() == 1 && visibleCards().isEmpty() && summary("\u5de5\u5177\u8c03\u7528 3 \u6b21") != null);
        capture("01-collapsed-summary");

        tapSummary("\u5de5\u5177\u8c03\u7528 3 \u6b21");
        awaitState("Real summary tap reveals all three original production cards",
                () -> list.getCount() == 4 && visibleCards().size() == 3);
        onMain(() -> {
            for (int index = 0; index < cards.size(); ++index) {
                assertEquals(cards.get(index).id(), ((RemoteIMMessage) list.getItemAtPosition(index + 1)).id());
            }
            assertNull("Output stays undisclosed until its own call is tapped", shownText(list, output(1)));
        });
        capture("02-three-calls");

        View[] firstDisclosure = new View[1];
        onMain(() -> firstDisclosure[0] = visibleCards().get(0).getChildAt(0));
        tap(firstDisclosure[0]);
        awaitState("The first call's real disclosure tap shows its native output",
                () -> shownText(list, output(1)) != null);
        capture("03-first-call-output");

        List<RemoteIMMessage> updated = new ArrayList<>(cards);
        updated.add(ordinary("owned-trailing", TRAILING, CREATED_AT + 10));
        onMain(() -> list.update(updated, null, 2, SCOPE, OWNER, PEER));
        awaitState("A normal list update retains group and per-call disclosure",
                () -> list.getCount() == 5 && shownText(list, output(1)) != null);
        tapSummary("\u5de5\u5177\u8c03\u7528 3 \u6b21");
        awaitState("A second real summary tap hides the original members",
                () -> list.getCount() == 2 && visibleCards().isEmpty());

        RemoteIMQuote actualQuote = MessageQuote.from(cards.get(1));
        assertEquals(cards.get(1).id(), actualQuote.messageId());
        onMain(() -> list.showMessage(actualQuote.messageId()));
        awaitState("Searching a hidden member expands the group and positions that original row",
                () -> list.getCount() == 5 && visibleMessageRow(actualQuote.messageId()) != null);
        onMain(() -> {
            View found = visibleMessageRow(actualQuote.messageId());
            assertNotNull(found.findViewWithTag(RemoteIMToolCardView.TAG));
            Rect bounds = new Rect();
            assertTrue("The located member occupies real screen pixels", found.getGlobalVisibleRect(bounds));
            assertFalse(bounds.isEmpty());
        });
    }

    @Test public void ordinaryTextBreaksTheRunAndCannotPretendToBeAToolSummary() throws Exception {
        RemoteIMMessage boundary = ordinary("owned-boundary", BOUNDARY, CREATED_AT + 1);
        List<RemoteIMMessage> values = Arrays.asList(cards.get(0), boundary, cards.get(1), cards.get(2));
        onMain(() -> list.update(values, null, 1, SCOPE, OWNER, PEER));
        awaitState("Plain text separates the one-call summary from the remaining two-call summary",
                () -> list.getCount() == 3 && summary("\u5de5\u5177\u8c03\u7528 1 \u6b21") != null
                        && summary("\u5de5\u5177\u8c03\u7528 2 \u6b21") != null
                        && shownText(list, BOUNDARY) != null);
        onMain(() -> {
            assertTrue(list.getItemAtPosition(0) instanceof ChatMessageRows.Group);
            ChatMessageRows.Group single = (ChatMessageRows.Group) list.getItemAtPosition(0);
            assertEquals(1, single.members.size()); assertEquals(cards.get(0).id(), single.members.get(0).id());
            assertEquals(boundary.id(), ((RemoteIMMessage) list.getItemAtPosition(1)).id());
            assertNull(summary("\u5de5\u5177\u8c03\u7528 3 \u6b21"));
            assertTrue(visibleCards().isEmpty());
        });
        tapSummary("\u5de5\u5177\u8c03\u7528 1 \u6b21");
        awaitState("The independent one-call group expands without revealing the following two calls",
                () -> list.getCount() == 4 && visibleCards().size() == 1 && shownText(list, BOUNDARY) != null);
        onMain(() -> {
            assertEquals(cards.get(0).id(), ((RemoteIMMessage) list.getItemAtPosition(1)).id());
            assertEquals(boundary.id(), ((RemoteIMMessage) list.getItemAtPosition(2)).id());
            assertEquals(1, visibleCards().size());
            assertNull(visibleMessageRow(cards.get(1).id())); assertNull(visibleMessageRow(cards.get(2).id()));
        });
        tapSummary("\u5de5\u5177\u8c03\u7528 2 \u6b21");
        awaitState("The independent two-call group expands around the unchanged ordinary row",
                () -> list.getCount() == 6 && visibleCards().size() == 3 && shownText(list, BOUNDARY) != null);
    }

    /** A real native snapshot keeps a long command only in selectable detail and owned SQLite. */
    @Test public void longCommandStaysOnlyInExpandedDetail() throws Exception {
        String marker = "OWNED_LONG_PYTHON_SCRIPT";
        StringBuilder source = new StringBuilder("python3 - <<'PY'\n# " + marker + "\n\n")
                .append("def render_owned_rows():\n\tmessage = \"中文 😀\"\n\n");
        for (int index = 0; index < 28; ++index) {
            source.append("\tprint(message, \"owned row ").append(index)
                    .append(" preserves tabs, blank lines, Unicode and the complete Python input\")\n");
        }
        String script = source.append("\nrender_owned_rows()\nPY\n").toString();
        assertTrue("The entire fixture fits the first native detail disclosure", script.length() < 8192);
        assertTrue("The complete UTF-8 command remains below the fixture budget",
                script.getBytes(StandardCharsets.UTF_8).length < 8192);
        assertTrue("The command is long enough to expose accidental title duplication", script.length() > 2500);
        String cwd = "/owned/python-workspace";
        String itemId = "owned-long-python-call";
        JSONObject item = new JSONObject().put("id", itemId).put("type", "commandExecution")
                .put("command", script).put("cwd", cwd).put("status", "completed")
                .put("aggregatedOutput", "Owned Python result").put("exitCode", 0).put("durationMs", 25);
        JSONObject event = new JSONObject().put("protocolVersion", 1).put("provider", "codex")
                .put("sessionId", SOURCE).put("threadId", "owned-long-thread").put("turnId", "owned-long-turn")
                .put("itemId", itemId).put("messageId", "owned-long-event").put("sequence", 0)
                .put("toolType", "commandExecution").put("kind", "tool_completed")
                .put("truncated", false).put("originalBytes", item.toString().getBytes(StandardCharsets.UTF_8).length)
                .put("item", item);
        byte[] raw = event.toString().getBytes(StandardCharsets.UTF_8);
        NativeRemoteToolEvents.Result result = null;
        int frameCount = (raw.length + 5119) / 5120;
        for (int index = 0; index < frameCount; ++index) {
            JSONObject frame = new JSONObject().put("namespace", "multi-ai-code-tool").put("version", 1)
                    .put("transferId", "owned-long-transfer").put("sourceSessionId", SOURCE)
                    .put("partIndex", index).put("partCount", frameCount)
                    .put("data", Base64.getEncoder().encodeToString(Arrays.copyOfRange(raw,
                            index * 5120, Math.min(raw.length, (index + 1) * 5120))));
            result = reducer.processFrame(SCOPE, PEER, frame.toString().getBytes(StandardCharsets.UTF_8), CREATED_AT);
            if (index + 1 < frameCount) assertFalse("Partial frames cannot create a presentation", result.updated());
        }
        assertNotNull(result);
        assertTrue("Real native frames produce the canonical long-command card", result.updated());
        assertTrue(result.isNewCard);
        String canonicalJson = result.cardJson;
        JSONObject canonical = new JSONObject(canonicalJson);
        String rawTitle = canonical.getString("title");
        assertFalse(rawTitle.isEmpty());
        assertEquals(script, canonical.getJSONObject("item").getString("command"));
        RemoteIMMessage candidate = new RemoteIMMessage(result.cardKey, "", PEER, OWNER, rawTitle,
                RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, CREATED_AT,
                null, null, null, null, RemoteIMOrigin.MACHINE);
        candidate.setToolCard(SCOPE, canonicalJson);
        String databaseName = prefix + "long-command.db";
        try {
            try (AndroidChatHistoryStore store = new AndroidChatHistoryStore(new OwnedContext(target), databaseName)) {
                store.setToolScope(SCOPE);
                AndroidChatHistoryStore.ToolCardReceipt saved = store.upsertToolCard(
                        OWNER, SCOPE, PEER, "owned-long-transfer", candidate);
                assertTrue(saved.applied); assertTrue(saved.inserted);
            }
            RemoteIMMessage persisted = persistedToolMessage(databaseName);
            assertEquals(canonicalJson, persisted.toolCardJson());
            assertEquals(script, new JSONObject(persisted.toolCardJson()).getJSONObject("item").getString("command"));
            onMain(() -> list.update(Collections.singletonList(persisted), null, 1, SCOPE, OWNER, PEER));
            awaitState("A single canonical call initially presents the same collapsed group summary",
                    () -> list.getCount() == 1 && visibleCards().isEmpty() && summary("工具调用 1 次") != null);
            onMain(() -> {
                assertTrue(summary("工具调用 1 次").getText().toString().contains("Shell ×1"));
                assertNull(visibleMessageRow(persisted.id()));
                assertEquals(0, shownTextCount(list, marker));
            });
            capture("long-command-00-summary");
            tapSummary("工具调用 1 次");
            awaitState("A single real long-command card has one collapsed heading",
                    () -> list.getCount() == 2 && visibleCards().size() == 1
                            && visibleMessageRow(persisted.id()) != null && shownText(list, "Shell") != null);
            TextView[] heading = new TextView[1];
            onMain(() -> {
                MessageToolCardView card = visibleCards().get(0);
                assertSame(card, visibleMessageRow(persisted.id()).findViewWithTag(RemoteIMToolCardView.TAG));
                heading[0] = (TextView) card.getChildAt(0);
                assertEquals("Shell", heading[0].getText().toString());
                assertEquals("已运行 Shell，展开详情", heading[0].getContentDescription().toString());
                assertEquals(1, heading[0].getMaxLines()); assertEquals(1, heading[0].getLineCount());
                assertEquals(TextUtils.TruncateAt.END, heading[0].getEllipsize());
                assertTrue(heading[0].getMinHeight() >= MaiChatTheme.dp(activity, 44));
                assertFalse(heading[0].getText().toString().contains(marker));
                assertFalse(heading[0].getText().toString().contains(rawTitle));
                assertEquals(0, shownTextCount(list, marker));
                assertNull(shownText(list, cwd));
                assertNull(shownText(list, "Owned Python result"));
            });
            capture("long-command-01-collapsed");
            tap(heading[0]);
            awaitState("A real disclosure tap mounts the complete original command only once",
                    () -> shownText(list, marker) != null && shownText(list, marker).getLayout() != null);
            onMain(() -> {
                assertEquals("Shell", heading[0].getText().toString());
                assertEquals(1, heading[0].getLineCount());
                assertEquals("Only the actual parameter TextView contains the script", 1, shownTextCount(list, marker));
                TextView input = shownText(list, marker);
                assertTrue(input.isTextSelectable());
                assertEquals(script, input.getText().toString());
                assertArrayEquals(script.getBytes(StandardCharsets.UTF_8),
                        input.getText().toString().getBytes(StandardCharsets.UTF_8));
                TextView directory = shownText(list, cwd), output = shownText(list, "Owned Python result");
                assertNotNull(directory); assertNotNull(output);
                assertEquals(cwd, directory.getText().toString());
                assertEquals("Owned Python result", output.getText().toString());
                assertTrue(directory.isTextSelectable()); assertTrue(output.isTextSelectable());
                assertEquals(1, shownTextCount(list, cwd));
                ViewGroup parameters = nativeField(input, "参数");
                ViewGroup workingDirectory = nativeField(directory, "工作目录");
                ViewGroup results = nativeField(output, "输出");
                ViewGroup sections = (ViewGroup) parameters.getParent();
                assertSame(sections, workingDirectory.getParent()); assertSame(sections, results.getParent());
                assertTrue(sections.indexOfChild(parameters) < sections.indexOfChild(workingDirectory));
                assertTrue(sections.indexOfChild(workingDirectory) < sections.indexOfChild(results));
            });
            capture("long-command-02-expanded");
            onMain(() -> {
                TextView input = shownText(list, marker);
                assertTrue(input.getText() instanceof Spannable);
                assertTrue("Selection stays inside the owned native input", input.requestFocus());
                // Exercise the mounted TextView's selection without reading or writing the system clipboard.
                Selection.setSelection((Spannable) input.getText(), 0, script.length());
                assertEquals(0, input.getSelectionStart()); assertEquals(script.length(), input.getSelectionEnd());
                String selected = input.getText().subSequence(input.getSelectionStart(), input.getSelectionEnd()).toString();
                assertEquals(script, selected);
                assertArrayEquals(script.getBytes(StandardCharsets.UTF_8), selected.getBytes(StandardCharsets.UTF_8));
            });
            capture("long-command-03-selected");
            RemoteIMMessage after = persistedToolMessage(databaseName);
            assertEquals("Displaying and selecting cannot rewrite persisted canonical JSON", canonicalJson, after.toolCardJson());
            assertEquals(rawTitle, new JSONObject(after.toolCardJson()).getString("title"));
            assertEquals(script, new JSONObject(after.toolCardJson()).getJSONObject("item").getString("command"));
            assertEquals(cwd, new JSONObject(after.toolCardJson()).getJSONObject("item").getString("cwd"));
            writeEvidence("long-command", new JSONObject().put("scope", SCOPE).put("messageId", persisted.id())
                    .put("itemId", itemId).put("commandCharacters", script.length())
                    .put("commandUtf8Bytes", script.getBytes(StandardCharsets.UTF_8).length).put("frames", frameCount)
                    .put("groupInitiallyCollapsed", true).put("groupCount", 1)
                    .put("collapsedHeading", "Shell").put("headingLines", 1).put("scriptTextViews", 1)
                    .put("sections", "参数 / 工作目录 / 输出").put("workingDirectorySeparate", true)
                    .put("selectionStart", 0).put("selectionEnd", script.length()).put("selectedBytesEqual", true)
                    .put("canonicalJsonUnchanged", true).put("persistedCommandUnchanged", true)
                    .put("boundary", "isolated APK; actual native reducer, production IM row and owned SQLite; owned list PixelCopy only; selection set on actual TextView and extracted in-process; no clipboard, command execution, provider, account or original-user data access"));
        } finally {
            if (target.getDatabasePath(databaseName).exists()) assertTrue(target.deleteDatabase(databaseName));
        }
    }

    private RemoteIMMessage persistedToolMessage(String databaseName) throws Exception {
        try (AndroidChatHistoryStore store = new AndroidChatHistoryStore(new OwnedContext(target), databaseName)) {
            store.setToolScope(SCOPE);
            List<RemoteIMMessage> messages = store.loadConversationPage(OWNER, PEER, null, null, 2).messages();
            assertEquals("Only this fixture's unique database is opened", 1, messages.size());
            return messages.get(0);
        }
    }

    private List<RemoteIMMessage> canonicalCards() throws Exception {
        List<RemoteIMMessage> values = new ArrayList<>();
        for (int index = 1; index <= 3; ++index) {
            String itemId = "owned-call-" + index;
            JSONObject item = new JSONObject().put("id", itemId).put("type", "commandExecution")
                    .put("command", "printf owned-call-" + index).put("status", "completed")
                    .put("aggregatedOutput", output(index)).put("exitCode", 0).put("durationMs", 25);
            // These are existing protocol fixtures; canonical card JSON is never handwritten.
            JSONObject event = new JSONObject().put("protocolVersion", 1).put("provider", "codex")
                    .put("sessionId", SOURCE).put("threadId", "owned-thread").put("turnId", "owned-turn")
                    .put("itemId", itemId).put("messageId", "owned-event-" + index).put("sequence", 0)
                    .put("toolType", "commandExecution").put("kind", "tool_completed")
                    .put("truncated", false).put("originalBytes", 256).put("item", item);
            JSONObject envelope = new JSONObject().put("namespace", "multi-ai-code-tool").put("version", 1)
                    .put("transferId", "owned-transfer-" + index).put("sourceSessionId", SOURCE)
                    .put("partIndex", 0).put("partCount", 1)
                    .put("data", Base64.getEncoder().encodeToString(event.toString().getBytes(StandardCharsets.UTF_8)));
            NativeRemoteToolEvents.Result result = reducer.processFrame(SCOPE, PEER,
                    envelope.toString().getBytes(StandardCharsets.UTF_8), CREATED_AT + index);
            assertTrue("A real completed JNI event produces its canonical card", result.updated());
            assertTrue(result.isNewCard);
            RemoteIMMessage message = new RemoteIMMessage(result.cardKey, "", PEER, OWNER,
                    new JSONObject(result.cardJson).getString("title"),
                    RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, CREATED_AT + index,
                    null, null, null, null, RemoteIMOrigin.MACHINE);
            message.setToolCard(SCOPE, result.cardJson);
            values.add(message);
        }
        return values;
    }

    private RemoteIMMessage ordinary(String id, String text, long time) {
        return new RemoteIMMessage(id, "owned-remote-" + id, PEER, OWNER, text,
                RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, time,
                null, null, null, null, RemoteIMOrigin.HUMAN);
    }

    private static String output(int index) { return "Owned output " + index + "\n\u4e2d\u6587\ud83d\ude00"; }

    private View productionRow(RemoteIMMessage message, RemoteIMToolCard card, RemoteIMToolCardView.State state) {
        try {
            // Interactive production actions require their original domain row
            // in the current owned session; no SDK/account lifecycle is started.
            ownedSession.chatState().mergeMessages(Collections.singletonList(message));
            Method method = MainActivity.class.getDeclaredMethod("messageBubble", RemoteIMMessage.class,
                    RemoteIMContact.class, RemoteIMApprovalDisplayPolicy.State.class,
                    RemoteIMToolCard.class, RemoteIMToolCardView.State.class);
            method.setAccessible(true);
            return (View) method.invoke(factory, message, null, RemoteIMApprovalDisplayPolicy.State.AVAILABLE, card, state);
        } catch (Exception error) {
            throw new AssertionError("Cannot invoke the production message bubble", error);
        }
    }

    private boolean summaryRoleReported;
    private TextView summary(String text) {
        // The real summary now belongs to a typed ToolRun in MessageRowView.
        // Check that role before descending, so ordinary Markdown cannot pass
        // as a summary merely by containing the same words.
        for (int index = 0; index < list.getChildCount(); ++index) {
            View child = list.getChildAt(index);
            if (!(child instanceof MessageRowView) || !child.isShown()) continue;
            try {
                Field field = MessageRowView.class.getDeclaredField("value"); field.setAccessible(true);
                MessagePresentation value = (MessagePresentation) field.get(child);
                for (MessagePresentation.Block block : value.blocks) if (block instanceof MessagePresentation.ToolRun
                        && ((MessagePresentation.ToolRun) block).title.contains(text)) {
                    MessagePresentation.ToolRun run = (MessagePresentation.ToolRun) block;
                    TextView found = summaryText(child, run.title);
                    if (found != null && !summaryRoleReported) {
                        summaryRoleReported = true;
                        Bundle report = new Bundle();
                        report.putString("ownedToolSummaryRow", child.getClass().getSimpleName());
                        report.putString("ownedToolSummaryBlock", block.getClass().getSimpleName());
                        report.putInt("ownedToolSummaryOriginalCount", run.originalMembers.size());
                        report.putString("ownedToolSummaryVisibleText", found.getText().toString());
                        instrumentation.sendStatus(0, report);
                    }
                    return found;
                }
            } catch (ReflectiveOperationException error) { throw new AssertionError("Read the actual shared row's source role", error); }
        }
        return null;
    }
    private static TextView summaryText(View root, String actualTitle) {
        if (!root.isShown()) return null;
        if (root instanceof TextView && actualTitle.contentEquals(root.getContentDescription() == null ? "" : root.getContentDescription()))
            return (TextView) root;
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); index++) {
            TextView found = summaryText(((ViewGroup) root).getChildAt(index), actualTitle);
            if (found != null) return found;
        }
        return null;
    }

    private List<MessageToolCardView> visibleCards() {
        List<MessageToolCardView> result = new ArrayList<>();
        collectCards(list, result);
        return result;
    }

    private static void collectCards(View root, List<MessageToolCardView> result) {
        if (!root.isShown()) return;
        if (root instanceof MessageToolCardView) result.add((MessageToolCardView) root);
        if (root instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) root;
            for (int index = 0; index < group.getChildCount(); ++index) collectCards(group.getChildAt(index), result);
        }
    }

    private static TextView shownText(View root, String text) {
        if (!root.isShown()) return null;
        if (root instanceof TextView && ((TextView) root).getText().toString().contains(text)) return (TextView) root;
        if (root instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) root;
            for (int index = 0; index < group.getChildCount(); ++index) {
                TextView found = shownText(group.getChildAt(index), text);
                if (found != null) return found;
            }
        }
        return null;
    }

    private static int shownTextCount(View root, String text) {
        if (!root.isShown()) return 0;
        int count = root instanceof TextView && ((TextView) root).getText().toString().contains(text) ? 1 : 0;
        if (root instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) root).getChildCount(); ++index) {
            count += shownTextCount(((ViewGroup) root).getChildAt(index), text);
        }
        return count;
    }

    private static ViewGroup nativeField(TextView value, String label) {
        assertTrue(value.getParent() instanceof ViewGroup);
        ViewGroup block = (ViewGroup) value.getParent();
        assertTrue(block.getChildAt(0) instanceof TextView);
        assertEquals(label, ((TextView) block.getChildAt(0)).getText().toString());
        assertSame(value, block.getChildAt(1));
        return block;
    }

    private View visibleMessageRow(String id) {
        for (int index = 0; index < list.getChildCount(); ++index) {
            Object item = list.getItemAtPosition(list.getFirstVisiblePosition() + index);
            if (item instanceof RemoteIMMessage && id.equals(((RemoteIMMessage) item).id())) return list.getChildAt(index);
        }
        return null;
    }

    private void tapSummary(String text) throws Exception {
        View[] view = new View[1];
        onMain(() -> { view[0] = summary(text); assertNotNull(view[0]); });
        tap(view[0]);
    }

    private void tap(View view) throws Exception {
        int[] point = new int[2];
        onMain(() -> {
            assertTrue("Only the owned Activity receives input", activity.hasWindowFocus());
            Rect visible = new Rect();
            assertTrue(view.getGlobalVisibleRect(visible));
            assertTrue("The complete disclosure touch target is visible", visible.height() >= MaiChatTheme.dp(activity, 40));
            // UiAutomation accepts screen coordinates. The root-relative
            // visible rectangle excludes the status bar on a non-fullscreen host.
            int[] origin = new int[2];
            view.getRootView().getLocationOnScreen(origin);
            point[0] = origin[0] + visible.centerX();
            point[1] = origin[1] + visible.centerY();
        });
        long time = SystemClock.uptimeMillis();
        MotionEvent down = MotionEvent.obtain(time, time, MotionEvent.ACTION_DOWN, point[0], point[1], 0);
        down.setSource(InputDevice.SOURCE_TOUCHSCREEN);
        try {
            assertTrue("System input accepts the real disclosure DOWN", instrumentation.getUiAutomation().injectInputEvent(down, true));
            SystemClock.sleep(60);
            MotionEvent up = MotionEvent.obtain(time, SystemClock.uptimeMillis(), MotionEvent.ACTION_UP, point[0], point[1], 0);
            up.setSource(InputDevice.SOURCE_TOUCHSCREEN);
            try {
                assertTrue("System input accepts the real disclosure UP", instrumentation.getUiAutomation().injectInputEvent(up, true));
            } finally { up.recycle(); }
        } finally { down.recycle(); }
        instrumentation.waitForIdleSync();
    }

    private void capture(String stage) throws Exception {
        CountDownLatch rendered = new CountDownLatch(1);
        onMain(() -> { list.invalidate(); list.postOnAnimation(() -> list.postOnAnimation(rendered::countDown)); });
        assertTrue("Owned window renders before pixel copy", rendered.await(5, TimeUnit.SECONDS));
        Bitmap[] pixels = new Bitmap[1];
        int[] result = {-1};
        CountDownLatch copied = new CountDownLatch(1);
        onMain(() -> {
            assertTrue(activity.hasWindowFocus());
            int[] location = new int[2]; list.getLocationInWindow(location);
            Rect bounds = new Rect(location[0], location[1], location[0] + list.getWidth(), location[1] + list.getHeight());
            pixels[0] = Bitmap.createBitmap(list.getWidth(), list.getHeight(), Bitmap.Config.ARGB_8888);
            // PixelCopy reads this Activity's surface only, cropped to its owned list.
            // System bars, other applications and account content cannot enter the PNG.
            PixelCopy.request(activity.getWindow(), bounds, pixels[0], value -> {
                result[0] = value; copied.countDown();
            }, new Handler(Looper.getMainLooper()));
        });
        try {
            assertTrue("Owned Activity pixels are available", copied.await(5, TimeUnit.SECONDS));
            assertEquals(PixelCopy.SUCCESS, result[0]);
            if (evidence == null) {
                File external = target.getExternalFilesDir(null);
                assertNotNull(external);
                evidence = new File(external, prefix);
                assertTrue(evidence.mkdirs());
            }
            File image = new File(evidence, stage + ".png");
            try (FileOutputStream output = new FileOutputStream(image)) {
                assertTrue(pixels[0].compress(Bitmap.CompressFormat.PNG, 100, output));
            }
            Bundle report = new Bundle();
            report.putString("smallcapturepath", image.getAbsolutePath());
            report.putString("ownedToolStage", stage);
            instrumentation.sendStatus(0, report);
            Log.i("ChatToolGroupsTest", "smallcapturepath=" + image.getAbsolutePath());
        } finally {
            if (pixels[0] != null) pixels[0].recycle();
        }
    }

    private void writeEvidence(String name, JSONObject receipt) throws Exception {
        assertNotNull("A receipt accompanies the retained owned-window captures", evidence);
        File report = new File(evidence, name + ".json");
        try (FileOutputStream output = new FileOutputStream(report)) {
            output.write(receipt.toString(2).getBytes(StandardCharsets.UTF_8));
        }
        Bundle status = new Bundle();
        status.putString("ownedToolReportPath", report.getAbsolutePath());
        instrumentation.sendStatus(0, status);
        Log.i("ChatToolGroupsTest", "ownedToolReportPath=" + report.getAbsolutePath());
    }

    private interface CheckedAction { void run() throws Exception; }
    private interface CheckedCondition { boolean get() throws Exception; }

    private void onMain(CheckedAction action) throws Exception {
        Throwable[] failure = new Throwable[1];
        instrumentation.runOnMainSync(() -> {
            try { action.run(); } catch (Throwable error) { failure[0] = error; }
        });
        if (failure[0] != null) throw new AssertionError("Owned fixture main-thread action failed", failure[0]);
    }

    private void awaitState(String description, CheckedCondition condition) throws Exception {
        long deadline = SystemClock.uptimeMillis() + 10000;
        boolean[] ready = {false};
        do {
            instrumentation.waitForIdleSync();
            onMain(() -> ready[0] = condition.get());
            if (ready[0]) return;
            SystemClock.sleep(40);
        } while (SystemClock.uptimeMillis() < deadline);
        fail(description);
    }

    private static void deleteOwned(File file, String root) throws Exception {
        String path = file.getCanonicalPath();
        assertTrue("Cleanup stays within this fixture's cache", path.equals(root) || path.startsWith(root + File.separator));
        File[] children = file.listFiles();
        if (children != null) for (File child : children) deleteOwned(child, root);
        assertTrue(file.delete());
    }
}
