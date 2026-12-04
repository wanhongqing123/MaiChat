// 文件作用：Android 本地测试；MessageQuoteTest 负责覆盖对应类的状态和数据行为，本文件给出其验证。
// 运行边界：仅供自动化验证使用，不作为正式 App 或 Agent 的用户功能入口。
// 覆盖场景：buildsPrivacySafeDigestSnapshotsForEveryMessageKind、collapsesWhitespaceAndTruncatesLongText、message、withImage。
package com.kongshang.maichat;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;

import java.io.File;
import java.lang.reflect.Field;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.json.JSONArray;
import org.json.JSONObject;

public class MessageQuoteTest {
    @Rule public final TemporaryFolder owned = new TemporaryFolder();
    @Test
    public void buildsPrivacySafeDigestSnapshotsForEveryMessageKind() {
        RemoteIMMessage image = message("[图片消息] /private/user/photo.jpg");
        image = withImage(image);
        assertEquals("image", MessageQuote.kind(image));
        assertEquals("[图片]", MessageQuote.digest(image));

        RemoteIMMessage file = new RemoteIMMessage(
            "file-1", "sdk-file-1", "alice", "owner", "[文件消息] secret.xlsx",
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 1,
            null, null,
            new RemoteIMFileAttachment("/private/payroll/secret.xlsx", "C:\\薪资\\2026年薪资表.xlsx", "application/xlsx", 10),
            null, RemoteIMOrigin.HUMAN
        );
        assertEquals("[文件] 2026年薪资表.xlsx", MessageQuote.digest(file));
    }

    @Test
    public void collapsesWhitespaceAndTruncatesLongText() {
        String longText = "第一行\n\t" + "很长".repeat(80);
        String digest = MessageQuote.digest(message(longText));
        assertEquals(MessageQuote.DIGEST_LIMIT + 1, digest.length());
        assertEquals(true, digest.endsWith("…"));
        assertEquals(false, digest.contains("\n"));
    }

    @Test public void canonicalToolQuoteUsesTheStableCardKeyWithoutAnSdkMessage() throws Exception {
        RemoteIMMessage tool = canonicalTool("");
        assertEquals(tool.id(), MessageQuote.from(tool).messageId());
        assertEquals("alice", MessageQuote.from(tool).senderId());
    }

    @Test public void anSdkFragmentCannotReplaceTheCanonicalToolQuoteKey() throws Exception {
        RemoteIMMessage tool = canonicalTool("sdk-fragment-only");
        assertEquals(tool.id(), MessageQuote.from(tool).messageId());
    }

    @Test public void ordinaryUnsentMessagesAndIncompleteMetadataKeepTheRemoteIdContract() throws Exception {
        RemoteIMMessage unsent = new RemoteIMMessage("ordinary-local", "", "owner", "alice", "尚未发送",
            RemoteIMMessage.Direction.OUTGOING, RemoteIMMessage.Status.PENDING, 1,
            null, null, null, null, RemoteIMOrigin.HUMAN);
        assertEquals("", MessageQuote.from(unsent).messageId());
        RemoteIMMessage incomplete = canonicalTool("");
        incomplete.setToolCard(incomplete.toolCardScope(),
            new JSONObject(incomplete.toolCardJson()).put("turnId", "").toString());
        assertEquals("", MessageQuote.from(incomplete).messageId());
        RemoteIMMessage mismatched = canonicalTool("");
        mismatched.setToolCard(mismatched.toolCardScope(),
            new JSONObject(mismatched.toolCardJson()).put("cardKey", "other-card").toString());
        assertEquals("", MessageQuote.from(mismatched).messageId());
        assertEquals("sdk-text-1", MessageQuote.from(message("普通已发送消息")).messageId());
    }

    @Test public void aRealToolQuoteResolvesOnlyInsideItsCurrentOwnerSdkAndPeer() throws Exception {
        File root = owned.newFolder("quote");
        RemoteIMSessionController controller = new RemoteIMSessionController(
            new LocalSettingsStore(new File(root, "settings")), new LocalChatHistoryStore(new File(root, "history")));
        try {
            controller.login("owner");
            Field credential = RemoteIMSessionController.class.getDeclaredField("imCredential");
            credential.setAccessible(true);
            credential.set(controller, new MaiChatAuthClient.Credential(123, "owner", "owned-fixture", Long.MAX_VALUE));
            RemoteIMMessage tool = canonicalTool("");
            controller.chatState().addRestoredMessage(tool);
            RemoteIMQuote quote = MessageQuote.from(tool);
            assertSame("The actual quote path must find its logical card without a fragment SDK ID",
                tool, controller.findQuotedMessage("alice", quote.messageId()));
            assertNull(controller.findQuotedMessage("other-peer", quote.messageId()));
            credential.set(controller, new MaiChatAuthClient.Credential(456, "owner", "owned-fixture", Long.MAX_VALUE));
            assertNull(controller.findQuotedMessage("alice", quote.messageId()));
        } finally { controller.destroy(); }
    }

    static RemoteIMMessage canonicalTool(String remoteId) throws Exception {
        String scope = "[\"123\",\"owner\"]";
        String id = "tool-card:" + new JSONArray().put(scope).put("alice").put("owned-source")
            .put("owned-thread").put("owned-turn").put("owned-item");
        RemoteIMMessage message = new RemoteIMMessage(id, remoteId, "alice", "owner", "echo owned quote",
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 1,
            null, null, null, null, RemoteIMOrigin.MACHINE);
        message.setToolCard(scope, new JSONObject().put("schema", "multi-ai-code-tool-card").put("version", 1)
            .put("cardKey", id).put("scopeKey", scope).put("peerId", "alice")
            .put("sourceSessionId", "owned-source").put("threadId", "owned-thread").put("turnId", "owned-turn")
            .put("itemId", "owned-item").put("toolType", "commandExecution").put("phase", "completed")
            .put("title", "echo owned quote").put("output", "owned quote")
            .put("item", new JSONObject().put("id", "owned-item").put("type", "commandExecution")
                .put("command", "echo owned quote")).toString());
        return message;
    }

    private static RemoteIMMessage message(String text) {
        return new RemoteIMMessage(
            "text-1", "sdk-text-1", "alice", "owner", text,
            RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 1,
            null, null, null, null, RemoteIMOrigin.HUMAN
        );
    }

    private static RemoteIMMessage withImage(RemoteIMMessage source) {
        return new RemoteIMMessage(
            source.id(), source.remoteId(), source.fromUserId(), source.toUserId(), source.text(),
            source.direction(), source.status(), source.createdAtMillis(),
            new RemoteIMImageAttachment("/private/user/photo.jpg", 100, 100, 10),
            null, null, null, source.origin()
        );
    }
}
