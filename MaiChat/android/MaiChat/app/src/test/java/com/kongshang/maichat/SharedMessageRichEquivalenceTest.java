// Owned ordinary production factories/adapters; no account/SDK/model/clipboard.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.app.Activity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import java.util.Collections;
import java.util.concurrent.ExecutorService;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk=34,qualifiers="w400dp-h800dp-mdpi",shadows={AIAssistantSessionDrawerTest.OwnedController.class,
    AIAssistantSessionDrawerTest.OwnedImageLoader.class})
public final class SharedMessageRichEquivalenceTest {
    private static final String RAW=" \tLiteral **Markdown** <owned> 🙂\n```text\n\tkeep indentation\n```\n ";
    private Activity activity;
    private MainActivity imHost;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    @Before public void setup() {
        activity=Robolectric.buildActivity(Activity.class).setup().get();
        imHost=Robolectric.buildActivity(MainActivity.class).get();
        MaiChatTheme.configure(imHost); MaiChatTypography.configure(imHost); MarkdownRenderer.initialize(imHost);
        controller=new AIAssistantController(activity,"http://owned.invalid");
        panel=new AIAssistantPanel(activity,controller);
    }
    @After public void close() {
        panel.setForeground(false);controller.close();activity.finish();
        ((ExecutorService)ReflectionHelpers.getField(imHost,"mediaExecutor")).shutdownNow();
    }
    @Test public void incomingTextUsesTheSameConcreteRendererAndImInsets() throws Exception { equivalent(false); }
    @Test public void creatorUserUsesTheSameMarkdownRendererAndOutgoingBubble() throws Exception { equivalent(true); }
    @Test public void markdownAndMultilineCaptionsNeverReserveATimestampColumn() throws Exception {
        for (String src : new String[] {
                "```java\nString result = veryLongIdentifierForHorizontalScrolling;\n```",
                "| 失败信息 | 预期 | 实际 |\n| --- | --- | --- |\n| 音频启动 | 成功 | 降级 |",
                "1. 首次启动\n2. 再次打开\n3. 检查结果" }) {
            for (boolean attachment : new boolean[]{false, true}) {
                RemoteIMMessage m = new RemoteIMMessage("im-id", "sdk-id", "peer", "owner", src,
                    RemoteIMMessage.Direction.INCOMING, RemoteIMMessage.Status.RECEIVED, 1000,
                    null, null, attachment ? new RemoteIMFileAttachment("/owned/test.txt", "test.txt", "text/plain", 3) : null,
                    null, RemoteIMOrigin.HUMAN);
                View im = ReflectionHelpers.callInstanceMethod(imHost, "messageBubble",
                    ReflectionHelpers.ClassParameter.from(RemoteIMMessage.class, m),
                    ReflectionHelpers.ClassParameter.from(RemoteIMContact.class, null),
                    ReflectionHelpers.ClassParameter.from(RemoteIMApprovalDisplayPolicy.State.class, RemoteIMApprovalDisplayPolicy.State.AVAILABLE));
                for (int width : new int[]{320, 400}) {
                    im.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
                        View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
                    im.layout(0, 0, width, im.getMeasuredHeight());
                    MarkdownContentView text = find(im, MarkdownContentView.class);
                    assertNotNull(text);
                    assertEquals(src, text.getMarkdown());
                    assertEquals("Reserve only the existing 13dp body inset on each side. attachment=" + attachment,
                        width - 26, text.getWidth());
                }
            }
        }
    }

    private void equivalent(boolean outgoing) throws Exception {
        RemoteIMMessage message=new RemoteIMMessage("owned-im","owned-sdk",outgoing?"owned-owner":"owned-peer",
            outgoing?"owned-peer":"owned-owner",RAW,outgoing?RemoteIMMessage.Direction.OUTGOING:RemoteIMMessage.Direction.INCOMING,
            outgoing?RemoteIMMessage.Status.SENT:RemoteIMMessage.Status.RECEIVED,1000,null,null,null,null,RemoteIMOrigin.HUMAN);
        View im=ReflectionHelpers.callInstanceMethod(imHost,"messageBubble",
            ReflectionHelpers.ClassParameter.from(RemoteIMMessage.class,message),
            ReflectionHelpers.ClassParameter.from(RemoteIMContact.class,null),
            ReflectionHelpers.ClassParameter.from(RemoteIMApprovalDisplayPolicy.State.class,RemoteIMApprovalDisplayPolicy.State.AVAILABLE));
        JSONObject original=new JSONObject().put("id","owned-agent").put("role",outgoing?"user":"assistant").put("created",1000)
            .put("parts",new JSONArray().put(new JSONObject().put("id","owned-text").put("kind","text").put("text",RAW)));
        String before=original.toString();
        JSONObject data=new JSONObject().put("sessions",new JSONArray()).put("messages",new JSONArray().put(original));
        panel.onState(OwnedPresentationState.publish(controller,data,null,"owned-agent-session"));
        android.widget.BaseAdapter adapter=ReflectionHelpers.getField(panel,"adapter");
        View creator=adapter.getView(0,null,new LinearLayout(activity));
        assertEquals(MessageRowView.class,im.getClass());assertEquals(im.getClass(),creator.getClass());
        assertNoOldCreatorRow(creator);
        View imBubble=((ViewGroup)((ViewGroup)im).getChildAt(0)).getChildAt(0);
        View creatorBubble=((ViewGroup)((ViewGroup)creator).getChildAt(0)).getChildAt(0);
        assertEquals(13,imBubble.getPaddingLeft());assertEquals(11,imBubble.getPaddingTop());
        assertEquals(imBubble.getPaddingLeft(),creatorBubble.getPaddingLeft());assertEquals(imBubble.getPaddingTop(),creatorBubble.getPaddingTop());
        assertEquals(imBubble.getPaddingRight(),creatorBubble.getPaddingRight());assertEquals(imBubble.getPaddingBottom(),creatorBubble.getPaddingBottom());
        MarkdownContentView imText=find(im,MarkdownContentView.class), creatorText=find(creator,MarkdownContentView.class);
        assertNotNull(imText);assertNotNull(creatorText);
        assertEquals(RAW,imText.getContentDescription());assertEquals(RAW,creatorText.getContentDescription());
        assertEquals("Adapter/view work cannot rewrite the original source",before,original.toString());
    }
    // ListView can reattach a history row without creating a new renderer.
    // A detached run must not accumulate stale clickable copies of its cards.
    @Test public void recycledHistoryKeepsOneCardPerCallAndOpensTheTappedDetail() throws Exception {
        JSONArray parts = new JSONArray();
        for (int i = 0; i < 2; i++) {
            parts.put(new JSONObject().put("id", "part-" + i).put("kind", "tool")
                    .put("tool", "same-tool").put("callId", "call-" + i)
                    .put("state", "completed").put("input", "{}").put("output", "result-" + i));
        }
        JSONObject message = new JSONObject().put("id", "history").put("role", "assistant")
                .put("sessionId", "owned-session").put("parts", parts);
        JSONObject data = new JSONObject().put("sessions", new JSONArray()).put("messages", new JSONArray().put(message));
        panel.onState(OwnedPresentationState.publish(controller, data, null, "owned-session"));
        android.widget.BaseAdapter adapter = ReflectionHelpers.getField(panel, "adapter");
        LinearLayout host = new LinearLayout(activity);
        activity.setContentView(host);
        View row = adapter.getView(0, null, host);
        host.addView(row);
        assertTrue(row.isAttachedToWindow());
        for (int i = 0; i < 2; i++) {
            host.removeView(row);
            assertFalse(row.isAttachedToWindow());
            host.addView(row);
            java.util.List<MessageToolCardView> cards = new java.util.ArrayList<>();
            collectCards(row, cards);
            assertEquals(2, cards.size());
            ViewGroup calls = (ViewGroup) cards.get(0).getParent();
            View summary = ((ViewGroup) calls.getParent()).getChildAt(0);
            assertTrue(summary.performClick());
            assertTrue(cards.get(1).isShown());
            assertTrue(cards.get(1).getChildAt(0).performClick());
            assertFalse(cards.get(0).getChildAt(1).isShown());
            assertTrue(cards.get(1).getChildAt(1).isShown());
            assertTrue(cards.get(1).getChildAt(0).performClick());
            assertTrue(summary.performClick());
            assertFalse(cards.get(1).isShown());
        }
    }

    private static void collectCards(View view, java.util.List<MessageToolCardView> cards) {
        if (view instanceof MessageToolCardView) cards.add((MessageToolCardView) view);
        else if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); i++) collectCards(group.getChildAt(i), cards);
        }
    }

    @Test public void durationOnlyShellUsesOneSummaryAndNoArgumentsInBothAgents() throws Exception {
        for (String session : new String[]{"owned-session", "hcx_owned"}) {
            JSONObject part = new JSONObject().put("kind","tool").put("tool","commandExecution")
                .put("id","call").put("state","completed").put("durationMs",53);
            JSONObject message = new JSONObject().put("id","original").put("turnId","turn")
                .put("role","assistant").put("created",100).put("sessionId",session).put("parts",new JSONArray().put(part));
            JSONObject data = new JSONObject().put("sessions",new JSONArray()).put("messages",new JSONArray().put(message));
            AIAssistantController.State state = OwnedPresentationState.publish(controller,data,null,session);
            MessagePresentation value = AIAssistantMessagePresentation.project(state,message,Collections.emptySet(),new NoRemoteMedia());
            MessagePresentation.ToolRun run = (MessagePresentation.ToolRun)value.blocks.get(0);
            assertFalse(run.expanded);
            assertEquals("Shell 执行 1 次 · 已完成",run.title);
            MessagePresentation.Tool tool = run.calls.get(0);
            assertEquals("已完成 Shell",tool.title);
            assertEquals("53 毫秒",tool.metadata);
            assertTrue(tool.fields.isEmpty());
            assertEquals("call",tool.source.partId);
            assertEquals(session,tool.source.scope.conversationId);
            assertEquals("commandExecution",part.getString("tool"));
        }
    }

    @Test public void orderedTextToolMediaKeepTrueIdsAndExactSelectableFieldsWithoutMutatingSource() throws Exception {
        String command=" \tpython - <<'PY'\nprint('🙂 <owned>')\nPY\t ";
        String directory=" /owned/工作目录 🙂\t ",output=" \n<raw-output>🙂\t ";
        JSONObject tool=new JSONObject().put("id","prt-owned-tool").put("kind","tool").put("tool","exec_command")
            .put("callId","call-owned-exact").put("state","completed").put("input",new JSONObject().put("cmd",command).put("workdir",directory).toString())
            .put("output",output).put("error","");
        JSONArray parts=new JSONArray().put(new JSONObject().put("id","prt-first").put("kind","text").put("text",RAW)).put(tool)
            .put(new JSONObject().put("id","prt-image").put("kind","image").put("path","owned-image.png"))
            .put(new JSONObject().put("id","prt-last").put("kind","text").put("text","Owned last text"));
        JSONObject message=new JSONObject().put("id","msg-owned-original").put("sessionId","owned-session").put("role","assistant").put("parts",parts);
        String before=message.toString();
        JSONObject data=new JSONObject().put("sessions",new JSONArray()).put("messages",new JSONArray().put(message));
        AIAssistantController.State state=OwnedPresentationState.publish(controller,data,null,"owned-session");
        MessagePresentation value=AIAssistantMessagePresentation.project(state,message,Collections.emptySet(),new NoRemoteMedia());
        assertEquals(4,value.blocks.size());
        assertTrue(value.blocks.get(0) instanceof MessagePresentation.Text);assertTrue(value.blocks.get(1) instanceof MessagePresentation.ToolRun);
        assertTrue(value.blocks.get(2) instanceof MessagePresentation.Media);assertTrue(value.blocks.get(3) instanceof MessagePresentation.Text);
        MessagePresentation.Tool call=((MessagePresentation.ToolRun)value.blocks.get(1)).calls.get(0);
        assertEquals("msg-owned-original",call.source.messageId);assertEquals("prt-owned-tool",call.source.partId);assertEquals("call-owned-exact",call.source.callId);
        assertEquals("owned-session",call.source.scope.conversationId);
        assertEquals(command,field(call,"input"));assertEquals(directory,field(call,"workingDirectory"));assertEquals(output,field(call,"output"));
        assertFalse(field(call,"input").contains(directory));assertEquals(before,message.toString());
        assertFalse(message.has("displayFiles"));assertFalse(tool.has("_displayFile"));
    }
    @Test public void childQuestionAnswerKeepsItsRealSessionPartAndNoParentQuoteCapability() throws Exception {
        JSONObject part=new JSONObject().put("id","prt-question").put("kind","tool").put("tool","question").put("callId","call-question")
            .put("state","completed").put("input",new JSONObject().put("question","Owned question?").toString()).put("output","Owned exact answer");
        JSONObject message=new JSONObject().put("id","msg-child-original").put("sessionId","owned-child").put("questionProjection",true)
            .put("role","assistant").put("parts",new JSONArray().put(part));
        String before=message.toString();
        JSONObject data=new JSONObject().put("sessions",new JSONArray()).put("messages",new JSONArray().put(message));
        AIAssistantController.State state=OwnedPresentationState.publish(controller,data,null,"owned-root");
        MessagePresentation value=AIAssistantMessagePresentation.project(state,message,Collections.emptySet(),new NoRemoteMedia());
        assertFalse(value.enabled(MessagePresentation.Action.QUOTE));assertEquals("msg-child-original",value.source.messageId);
        assertEquals("owned-child",value.source.scope.conversationId);assertEquals("owned-root",value.visibleScope.conversationId);
        assertEquals(2,value.blocks.size());
        assertEquals("prt-question",value.blocks.get(0).source.partId);assertEquals("call-question",value.blocks.get(0).source.callId);
        assertEquals("prt-question",value.blocks.get(1).source.partId);
        assertEquals("Owned exact answer",((MessagePresentation.Text)value.blocks.get(1)).raw);assertEquals(before,message.toString());
    }
    private static String field(MessagePresentation.Tool tool,String name) {
        for(MessagePresentation.ToolField field:tool.fields)if(field.name.equals(name))return field.shown;
        throw new AssertionError("Missing real tool field: "+name);
    }
    private static final class NoRemoteMedia implements AIAssistantMessagePresentation.MediaLookup {
        @Override public MessagePresentation.Media remote(MessagePresentation.Source source,String key,JSONObject part) { throw new AssertionError("No remote I/O in this owned projection fixture"); }
        @Override public boolean videoCircle(JSONObject part){return false;}
        @Override public boolean cloudSave(){return false;}
    }
    private static void assertNoOldCreatorRow(View view) {
        assertFalse(view.getClass().getName().equals(AIAssistantPanel.class.getName()+"$MessageRow"));
        if(view instanceof ViewGroup)for(int i=0;i<((ViewGroup)view).getChildCount();i++)assertNoOldCreatorRow(((ViewGroup)view).getChildAt(i));
    }
    private static <T extends View>T find(View view,Class<T> type) {
        if(type.isInstance(view))return type.cast(view);
        if(view instanceof ViewGroup)for(int i=0;i<((ViewGroup)view).getChildCount();i++){T result=find(((ViewGroup)view).getChildAt(i),type);if(result!=null)return result;}
        return null;
    }
}
