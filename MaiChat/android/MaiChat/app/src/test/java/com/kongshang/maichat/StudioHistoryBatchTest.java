package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.os.Looper;
import androidx.test.core.app.ApplicationProvider;
import java.io.IOException;
import java.time.Duration;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;

// Exercise roster activation, real channel scheduling and room projection without a network or account.
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34)
public final class StudioHistoryBatchTest {
    private StudioChannel channel;
    private final List<JSONObject> requests = new ArrayList<>();
    private final List<String> downloads = new ArrayList<>();

    private interface Pages { StudioPhone.Reply read(int index) throws Exception; }

    private void start(Pages pages) { start("account", "phone", pages); }

    private void start(String owner, String user, Pages pages) {
        StudioPhone phone = new StudioPhone((path, method, body) -> { throw new AssertionError(path); },
            (operation, body) -> {
                switch (operation) {
                    case "roster":
                        return new StudioPhone.Reply(200, new JSONObject().put("app_id","maistudio")
                            .put("owner_id",owner).put("human",user).put("self",user)
                            .put("expires",System.currentTimeMillis()+600000).put("history_version",1)
                            .put("peers",new JSONObject()).put("devices",new JSONArray()));
                    case "directory": return new StudioPhone.Reply(200, new JSONObject().put("studios",new JSONArray()));
                    case "history":
                        requests.add(body);
                        return pages.read(requests.size()-1);
                    case "download":
                        assertTrue(body.getBoolean("history"));
                        downloads.add(body.getString("file_id"));
                        return new StudioPhone.Reply(404,new JSONObject());
                    default: throw new AssertionError(operation);
                }
            });
        channel = new StudioChannel(phone, owner, user, () -> true, null,
            ApplicationProvider.getApplicationContext().getCacheDir(), null, Runnable::run, null,
            (receiver, main, transport, roster, devices, dir, account, login, lifetime, current, push, policy) ->
                (device, frame, file, done) -> { throw new AssertionError("history cannot send"); });
        channel.refresh();
        Shadows.shadowOf(Looper.getMainLooper()).idle();
    }

    @After public void close() { if (channel != null) channel.close(); }

    private static void advance(int seconds) {
        Shadows.shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(seconds));
    }
    private static JSONObject source() throws Exception {
        return new JSONObject().put("deviceId","pc").put("imUserId","ms_host")
            .put("deviceName","Windows").put("grantId","grant").put("platform","windows");
    }
    private static JSONObject row(int n) throws Exception {
        return source().put("session","room").put("position",n).put("turnId","desktop-"+n)
            .put("itemId","item"+n).put("text","row "+n).put("seq",1).put("expires",200).put("created",n);
    }
    private static StudioPhone.Reply page(long next, boolean more, JSONArray rows) throws Exception {
        return new StudioPhone.Reply(200, new JSONObject().put("ownerId","account").put("human","phone")
            .put("sources",new JSONArray().put(source())).put("now",100)
            .put("next",next).put("more",more).put("rows",rows));
    }

    @Test public void coldOpenAndReopenUseOneLargeReadEach() throws Exception {
        // The same optional sample is emitted by services/auth/studio-history-batch.test.js.
        String sample = System.getenv("STUDIO_BATCH_SAMPLE");
        String payload;
        if (sample == null || sample.isEmpty()) {
            JSONArray rows = new JSONArray();
            for (int i=1;i<=7473;i++) rows.put(row(i));
            payload = page(7473,false,rows).body.toString();
        } else {
            payload = new String(java.nio.file.Files.readAllBytes(new java.io.File(sample).toPath()),
                java.nio.charset.StandardCharsets.UTF_8);
        }
        assertTrue(payload.length() > 1024 * 1024);
        for (int pass=0;pass<2;pass++) {
            requests.clear();
            JSONObject body = new JSONObject(payload);
            String pc = body.getJSONArray("sources").getJSONObject(0).getString("deviceId");
            start(body.getString("ownerId"), body.getString("human"), i -> new StudioPhone.Reply(200,body));
            assertEquals(1,requests.size());
            assertEquals(0,requests.get(0).getLong("after"));
            assertEquals(1,requests.get(0).getInt("history_batch"));
            assertTrue(requests.get(0).getBoolean("recent_desktop"));
            assertEquals(7473,channel.inbox.history.cursor);
            assertEquals(7473,channel.inbox.history.sources.get(pc).room("room").history.size());
            assertTrue(downloads.isEmpty());
            channel.close();
        }
    }

    @Test public void oldPagesAdvanceOnlyByNextAndDeduplicatePreview() throws Exception {
        start(i -> {
            if (i == 0) return page(7,true,new JSONArray().put(row(1)).put(row(80)));
            if (i == 1) return page(80,false,new JSONArray().put(row(2)).put(row(80)));
            return page(80,false,new JSONArray());
        });
        assertEquals(2,requests.size());
        assertEquals(0,requests.get(0).getLong("after"));
        assertEquals(7,requests.get(1).getLong("after"));
        assertTrue(requests.get(0).getBoolean("recent_desktop"));
        assertFalse(requests.get(1).has("recent_desktop"));
        List<StudioInbox.Turn> rows = channel.inbox.history.sources.get("pc").room("room").history;
        assertEquals(3,rows.size());
        assertEquals("row 2",rows.get(1).response);
        assertEquals("row 80",rows.get(2).response);
        advance(15);
        assertEquals(5,requests.size());
        assertFalse(requests.get(3).has("recent_desktop"));
        assertTrue(requests.get(4).getBoolean("recent_desktop"));
        for (JSONObject request : requests) {
            assertEquals(1,request.getInt("history_batch"));
            assertEquals(1,request.getInt("chat_version"));
        }
    }

    @Test public void recentInputAndReplyStayVisibleAcrossToolBackfill() throws Exception {
        // The old small-page response includes a peek beyond next. Replay the exact
        // service fixture when supplied, otherwise keep a minimal two-page example.
        String sample = System.getenv("STUDIO_CHAT_PREVIEW_SAMPLE");
        JSONArray pages;
        if (sample == null || sample.isEmpty()) {
            JSONObject input = row(41).put("kind","input").put("turnId","mac-input")
                .put("itemId","mac-input").put("text","original").put("seq",0);
            JSONObject answer = row(41).put("kind","result").put("turnId","mac-input")
                .put("itemId","mac-final").put("text","answer").put("seq",1000001);
            JSONObject question = row(83).put("kind","input").put("turnId","follow-up")
                .put("itemId","follow-up").put("text","next question").put("seq",0);
            JSONArray preview = new JSONArray().put(input).put(answer).put(question);
            pages = new JSONArray().put(page(20,true,preview).body).put(page(83,false,preview).body);
        } else {
            pages = new JSONArray(new String(java.nio.file.Files.readAllBytes(new java.io.File(sample).toPath()),
                java.nio.charset.StandardCharsets.UTF_8));
        }
        JSONObject first = pages.getJSONObject(0);
        String pc = first.getJSONArray("sources").getJSONObject(0).getString("deviceId");
        start(first.getString("ownerId"), first.getString("human"), i -> {
            if (i > 0) {
                assertEquals(pages.getJSONObject(i-1).getLong("next"), requests.get(i).getLong("after"));
                assertRecentPair(channel.inbox.history.sources.get(pc).room("room").history);
            }
            return new StudioPhone.Reply(200,pages.getJSONObject(i));
        });
        assertEquals(pages.length(), requests.size());
        assertEquals(83,channel.inbox.history.cursor);
        assertRecentPair(channel.inbox.history.sources.get(pc).room("room").history);
    }

    private static void assertRecentPair(List<StudioInbox.Turn> turns) {
        assertEquals(2,turns.size());
        assertEquals("mac-input",turns.get(0).turnId());
        assertEquals("answer",turns.get(0).response);
        assertEquals("mac-final",turns.get(0).responseId);
        assertEquals("follow-up",turns.get(1).turnId());
    }

    @Test public void failedBatchUsesSameCursorThenRestoresBatch() throws Exception {
        start(i -> {
            if (i == 0) return page(41,true,new JSONArray().put(row(1)));
            if (i == 1) throw new IOException("oversized");
            if (i == 2) return page(42,true,new JSONArray().put(row(2)));
            return page(43,false,new JSONArray().put(row(3)));
        });
        assertEquals(2,requests.size());
        advance(1);
        assertEquals(4,requests.size());
        assertEquals(41,requests.get(2).getLong("after"));
        assertEquals(1,requests.get(2).getInt("chat_version"));
        assertFalse(requests.get(2).has("history_batch"));
        assertFalse(requests.get(2).has("recent_desktop"));
        assertEquals(42,requests.get(3).getLong("after"));
        assertEquals(1,requests.get(3).getInt("history_batch"));
        assertEquals(43,channel.inbox.history.cursor);
    }

    @Test public void nonAdvancingPageAndFailedSmallReadDoNotLoop() {
        start(i -> page(0,true,new JSONArray()));
        advance(2);
        assertEquals(2,requests.size());
        assertFalse(requests.get(1).has("history_batch"));
        assertTrue(requests.get(1).optBoolean("recent_desktop"));
        assertEquals(0,channel.inbox.history.cursor);
        channel.close();
        advance(60);
        assertEquals(2,requests.size());
    }

    @Test public void deniedAndRateLimitedReadsRetainBackoff() {
        for (int status : new int[]{401,403,429}) {
            requests.clear();
            start(i -> new StudioPhone.Reply(status,new JSONObject()));
            advance(29);
            assertEquals(1,requests.size());
            advance(1);
            assertEquals(2,requests.size());
            assertEquals(1,requests.get(1).optInt("history_batch"));
            channel.close();
        }
    }

    @Test public void tenThousandRowsAndOneMoreKeepAttachmentsSeparate() throws Exception {
        JSONArray full = new JSONArray();
        for (int i=1;i<10000;i++) full.put(row(i));
        full.put(row(10000).put("turnId","pic").put("itemId","pic").put("kind","attachment")
            .put("fileId","file").put("text","image").put("attachment",
                new JSONObject().put("kind","image").put("name","photo.png").put("size",23)));
        start(i -> {
            assertTrue(downloads.isEmpty());
            return i == 0 ? page(10000,true,full) : page(10001,false,new JSONArray().put(row(10001)));
        });
        assertEquals(10001,channel.inbox.history.cursor);
        assertEquals(10001,channel.inbox.history.sources.get("pc").room("room").history.size());
        assertEquals(2,requests.size());
        assertEquals(10000,requests.get(1).getLong("after"));
        assertEquals(java.util.Collections.singletonList("file"),downloads);
        full.put(row(10001));
        assertThrows(IOException.class, () -> new StudioHistory.Page(page(10001,false,full).body));
    }
}
