package com.kongshang.maichat;

import static org.junit.Assert.assertEquals;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;
import org.junit.Test;
import org.junit.runner.RunWith;

// Exercise the same native Markdown parser used by message bodies, without a live account.
@RunWith(AndroidJUnit4.class)
public class NotificationMarkdownInstrumentedTest {
    private static RemoteIMMessage message(String text) {
        return new RemoteIMMessage("peer", "android", text, RemoteIMMessage.Direction.INCOMING,
                RemoteIMMessage.Status.RECEIVED, 1, null, null);
    }

    private static String preview(RemoteIMMessage row, int count) throws Exception {
        FutureTask<String> task = new FutureTask<>(() ->
                RemoteIMNewMessageNotificationPolicy.aggregatedPreview(row, count));
        new Thread(task).start();
        return task.get(5, TimeUnit.SECONDS);
    }

    @Test public void bodyAndUnreadAreIndependentOfFormatting() throws Exception {
        String source = "## **进度**\n\n- 已完成 [详情](https://example.org/path)\n- `a_b` 与 ~~旧版~~";
        RemoteIMMessage row = message(source);
        assertEquals("3 条新消息：进度 已完成 详情 a_b 与 旧版", preview(row, 3));
        assertEquals(source, row.text());
        assertEquals("查完了。没有匹配，查看报告和 file_name",
                preview(message("查完了。**没有匹配**，查看[报告](https://example.invalid/private)和 `file_name`"), 1));
    }

    @Test public void formattingIsRemovedBeforeTheLimit() throws Exception {
        String url = "https://example.org/" + "a".repeat(120);
        assertEquals("状态 更新完成", preview(message("[**状态**](" + url + ") 更新完成"), 1));
        assertEquals("文".repeat(80) + "…", preview(message("**" + "文".repeat(81) + "**"), 1));
    }

    @Test public void handlesLinksEntitiesAndEmojiAtTheBoundary() throws Exception {
        assertEquals("打开文档 & 继续", preview(message("打开[文档](https://example.org) &amp; **继续**"), 1));
        assertEquals("字".repeat(79) + "…", preview(message("**" + "字".repeat(79) + "😀**"), 1));
        assertEquals("新消息", preview(message("---"), 1));
        assertEquals("键 值 进度 完成", preview(message("|键|值|\n|---|---|\n|**进度**|完成|"), 1));
    }

    @Test public void preservesCodeAndCaptionWithoutUnmaskingTheFilePath() throws Exception {
        RemoteIMMessage row = new RemoteIMMessage("peer", "android", "**说明** `**原样**`",
                RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 1,
                new RemoteIMImageAttachment("/private/photo.png", 10, 10, 200), null);
        assertEquals("说明 **原样**", preview(row, 1));
        assertEquals("2 * 3 = 6", preview(message("2 * 3 = 6"), 1));
    }
}
