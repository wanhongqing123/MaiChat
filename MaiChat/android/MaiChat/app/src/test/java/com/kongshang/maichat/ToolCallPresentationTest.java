// 文件作用：对照真实创作中心和普通 IM 工具视图，验证两入口共享卡片、披露箭头和详情视觉。
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.graphics.drawable.GradientDrawable;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.LinearLayout;
import android.widget.TextView;
import androidx.test.core.app.ApplicationProvider;
import java.util.Arrays;
import java.util.Set;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi", shadows = {
    AIAssistantSessionDrawerTest.OwnedController.class})
public final class ToolCallPresentationTest {
    private static final String SCOPE = "[\"123\",\"owner\"]";
    private Activity activity;
    private AIAssistantController controller;
    private AIAssistantPanel panel;

    @Test public void toolSummaryAndExpandedTitleUseTheBodyInset() {
        TextView summary = ToolCallPresentation.groupSummary(ApplicationProvider.getApplicationContext());
        LinearLayout card = new LinearLayout(ApplicationProvider.getApplicationContext());
        ToolCallPresentation.applyCard(card);
        // mdpi fixture, same 13dp gutter as text inside a mixed message.
        assertEquals(13, summary.getPaddingLeft());
        assertEquals(13, summary.getPaddingRight());
        assertEquals(summary.getPaddingLeft(), card.getPaddingLeft());
        assertEquals(summary.getPaddingRight(), card.getPaddingRight());
    }

    @After public void close() {
        if (panel != null) panel.setForeground(false);
        if (controller != null) controller.close();
        if (activity != null) activity.finish();
    }

    @Test public void standaloneToolHasNoMessageTimeBelowIt() throws Exception {
        View creator = creatorRow(true);
        assertTrue(creator instanceof MessageRowView);
        assertEquals(1, ((MessageRowView)creator).getChildCount());
    }

    @Test public void ordinaryImCardUsesTheCreatorTitleAndCardAppearance() throws Exception {
        View creator = creatorRow(true);
        MessageToolCardView creatorCard = creator.findViewWithTag(MessageToolCardView.TAG);
        TextView creatorTitle = (TextView) creatorCard.getChildAt(0);
        assertEquals("Shell", creatorTitle.getText().toString());
        assertNotNull(creatorTitle);
        RemoteIMToolCardView im = imCard("completed", new RemoteIMToolCardView.State());
        TextView imTitle = (TextView) im.getChildAt(0);
        assertEquals("IM titles must use the creator's DETAIL role",
            creatorTitle.getTag(R.id.typography_role), imTitle.getTag(R.id.typography_role));
        assertEquals(creatorTitle.getTextSize(), imTitle.getTextSize(), .01f);
        assertEquals(creatorTitle.getCurrentTextColor(), imTitle.getCurrentTextColor());
        assertEquals(creatorTitle.getGravity(), imTitle.getGravity());
        assertEquals(creatorTitle.getMinHeight(), imTitle.getMinHeight());
        assertSameBox((View) creatorTitle.getParent(), im);
        assertArrow(imTitle);
        assertEquals("Both entries use the same trailing status renderer",
            badge(creatorTitle).getClass(), badge(imTitle).getClass());
    }

    @Test public void ordinaryImDetailsUseOneCreatorDetailSurface() throws Exception {
        View creator = creatorRow(true);
        TextView creatorDetail = text(creator, "owned input");
        assertNotNull(creatorDetail);
        RemoteIMToolCardView im = imCard("completed", new RemoteIMToolCardView.State());
        im.getChildAt(0).performClick();
        View details = im.getChildAt(1);
        assertEquals(View.VISIBLE, details.getVisibility());
        // The selectable text is inside a field. Compare the two shared
        // detail containers, then compare the text views independently.
        MessageToolCardView creatorCard = creator.findViewWithTag(MessageToolCardView.TAG);
        assertNotNull(creatorCard);
        View creatorFields = creatorCard.getChildAt(1);
        assertSame(creatorDetail, text(creatorFields, "owned input"));
        assertSameBox(creatorFields, details);
        TextView input = text(details, "echo call");
        assertNotNull(input);
        assertEquals(creatorDetail.getTag(R.id.typography_role), input.getTag(R.id.typography_role));
        assertEquals(creatorDetail.getCurrentTextColor(), input.getCurrentTextColor());
        assertTrue(input.isTextSelectable());
        assertNotNull(text(details, "参数"));
        assertNotNull(text(details, "输出"));
    }

    @Test public void ordinaryImGroupUsesTheCreatorDisclosureAndBottomGap() throws Exception {
        TextView creatorSummary = text(creatorRow(false), "Shell 执行 1 次");
        assertNotNull(creatorSummary);
        ChatMessageList list = new ChatMessageList(activity, message -> new TextView(activity));
        // The production disclosure checks that the current row is attached.
        activity.setContentView(list);
        list.update(Arrays.asList(ChatToolMessageListTest.card("a", "", "completed"),
            ChatToolMessageListTest.card("b", "", "completed")), null, 0, SCOPE, "owner", "peer");
        list.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY));
        list.layout(0, 0, 400, 800);
        TextView imSummary = text(list, "Shell 执行 2 次");
        assertNotNull(imSummary);
        assertArrow(imSummary);
        assertEquals(creatorSummary.getTextSize(), imSummary.getTextSize(), .01f);
        assertEquals(creatorSummary.getCurrentTextColor(), imSummary.getCurrentTextColor());
        assertEquals(creatorSummary.getMinHeight(), imSummary.getMinHeight());
        assertEquals(creatorSummary.getPaddingTop(), imSummary.getPaddingTop());
        assertEquals(creatorSummary.getPaddingBottom(), imSummary.getPaddingBottom());
        assertTrue("A list row wrapper must preserve the creator's summary bottom margin",
            imSummary.getLayoutParams() instanceof ViewGroup.MarginLayoutParams);
        assertEquals(((ViewGroup.MarginLayoutParams) creatorSummary.getLayoutParams()).bottomMargin,
            ((ViewGroup.MarginLayoutParams) imSummary.getLayoutParams()).bottomMargin);
        assertFalse(((ToolCallPresentation.Indicator) imSummary.getCompoundDrawablesRelative()[2]).expanded);
        assertTrue(imSummary.performClick());
        assertEquals("The wrapper must retain group disclosure", 3, list.getCount());
    }

    @Test public void mountedCardRefreshesStatusBadgeWithoutLosingDisclosureOrSelection() throws Exception {
        RemoteIMToolCardView.State state = new RemoteIMToolCardView.State();
        RemoteIMToolCardView im = imCard("running", state);
        TextView summary = (TextView) im.getChildAt(0);
        assertEquals(MaiChatTheme.LINK, ((Number) ReflectionHelpers.getField(badge(summary), "ink")).intValue());
        summary.performClick();
        TextView input = text(im.getChildAt(1), "echo call");
        assertNotNull(input);
        android.text.Selection.setSelection((android.text.Spannable) input.getText(), 1, 5);
        im.setCard(card("completed"));
        assertSame(summary, im.getChildAt(0));
        assertSame(input, text(im.getChildAt(1), "echo call"));
        assertTrue(state.expanded);
        assertEquals(1, input.getSelectionStart());
        assertEquals(5, input.getSelectionEnd());
        assertEquals(MaiChatTheme.SUCCESS, ((Number) ReflectionHelpers.getField(badge(summary), "ink")).intValue());
        im.setCard(card("failed"));
        assertEquals(MaiChatTheme.DANGER, ((Number) ReflectionHelpers.getField(badge(summary), "ink")).intValue());
        assertEquals(26, android.graphics.Color.alpha(badge(summary).fill));
        assertArrow(summary);
    }

    private View creatorRow(boolean expanded) throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        controller = new AIAssistantController(activity, "http://owned.invalid");
        panel = new AIAssistantPanel(activity, controller);
        JSONObject part = new JSONObject().put("id", "call").put("kind", "tool")
            .put("tool", "shell").put("state", "completed").put("input", "owned input")
            .put("output", "owned output");
        JSONObject message = new JSONObject().put("id", "owned-message").put("role", "assistant")
            .put("parts", new JSONArray().put(part));
        JSONObject data = new JSONObject().put("sessions", new JSONArray())
            .put("devices", new JSONArray()).put("messages", new JSONArray().put(message));
        panel.onState(new AIAssistantController.State(data, null, "owned-session", "", "deepseek-flash",
            "on-request", "", "", "", 0, false, true));
        // Changing sessions clears disclosure choices; select this fixture's group only
        // after its owned snapshot has become the active creator conversation.
        if (expanded) {
            Set<String> choices = ReflectionHelpers.getField(panel, "expanded");
            choices.add("tools:owned-message:call"); choices.add("call");
        }
        BaseAdapter adapter = ReflectionHelpers.getField(panel, "adapter");
        return adapter.getView(0, null, new LinearLayout(activity));
    }

    private static RemoteIMToolCard card(String phase) throws Exception {
        return RemoteIMToolCard.read(ChatToolMessageListTest.card("call", "", phase), SCOPE, "owner", "peer");
    }
    private static RemoteIMToolCardView imCard(String phase, RemoteIMToolCardView.State state) throws Exception {
        return new RemoteIMToolCardView(ApplicationProvider.getApplicationContext(), card(phase), state);
    }
    private static void assertArrow(TextView view) {
        assertTrue(view.getCompoundDrawablesRelative()[2] instanceof ToolCallPresentation.Indicator);
        assertEquals(android.text.TextUtils.TruncateAt.END, view.getEllipsize());
        assertTrue(view.getMinHeight() >= 44);
    }
    private static ToolCallPresentation.Indicator badge(TextView view) {
        assertArrow(view);
        ToolCallPresentation.Indicator result = (ToolCallPresentation.Indicator) view.getCompoundDrawablesRelative()[2];
        assertFalse(result.status.isEmpty());
        assertFalse(view.getText().toString().startsWith(result.status + " "));
        return result;
    }
    private static void assertSameBox(View expected, View actual) {
        assertEquals(expected.getPaddingLeft(), actual.getPaddingLeft());
        assertEquals(expected.getPaddingTop(), actual.getPaddingTop());
        assertEquals(expected.getPaddingRight(), actual.getPaddingRight());
        assertEquals(expected.getPaddingBottom(), actual.getPaddingBottom());
        if (actual instanceof MessageToolCardView) {
            assertNull(actual.getBackground());
            assertNull(expected.getBackground());
            return;
        }
        assertTrue(actual.getBackground() instanceof GradientDrawable);
        GradientDrawable expectedBackground = (GradientDrawable) expected.getBackground();
        GradientDrawable actualBackground = (GradientDrawable) actual.getBackground();
        assertEquals(expectedBackground.getColor().getDefaultColor(), actualBackground.getColor().getDefaultColor());
        assertEquals(expectedBackground.getCornerRadius(), actualBackground.getCornerRadius(), .01f);
    }
    private static TextView text(View root, String fragment) {
        if (root.getVisibility() != View.VISIBLE) return null;
        if (root instanceof TextView && ((TextView) root).getText().toString().contains(fragment)) return (TextView) root;
        if (root instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) root).getChildCount(); i++) {
            TextView found = text(((ViewGroup) root).getChildAt(i), fragment);
            if (found != null) return found;
        }
        return null;
    }
}
