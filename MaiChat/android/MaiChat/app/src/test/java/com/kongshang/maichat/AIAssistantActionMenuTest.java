// Real View interactions for the creation action popup; no Agent, network or account is started.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import java.util.ArrayList;
import java.util.List;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.shadows.ShadowAlertDialog;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, manifest = Config.NONE)
public final class AIAssistantActionMenuTest {
    @Test public void openAiLocalAndRemoteMenusOfferTheModelAndAllFiveEfforts() {
        for (boolean remote : new boolean[]{false, true}) {
            AIAssistantActionMenu menu = menu(remote);
            menu.update("gpt-6.1-sol", false, "medium", "on-request", true, true, true);
            click(menu, "主模型");
            assertNull(option(menu, "本地模型"));
            assertNull(option(menu, "Particle-1（免费）"));
            for (String[] choice : new String[][]{
                    {"GPT-6.3 Astra","gpt-6.3-astra"}, {"GPT-6.2 Astra","gpt-6.2-astra"},
                    {"GPT-6.2 Sol","gpt-6.2-sol"}, {"GPT-6.1 Terra","gpt-6.1-terra"},
                    {"GPT-6 Luna","gpt-6-luna"}}) {
                option(menu, choice[0]).performClick();
                assertEquals(choice[1], modelSelections.get(modelSelections.size() - 1));
            }
            assertNotNull(option(menu, "GPT-6.1 Sol"));
            menu.update("gpt-6-luna", false, "medium", "on-request", true, true, true);
            option(menu, "GPT-6.1 Sol").performClick();
            assertEquals("gpt-6.1-sol", modelSelections.get(modelSelections.size() - 1));
            menu.update("gpt-6.1-sol", false, "medium", "on-request", true, true, true);
            click(menu, "思考强度");
            for (String title : new String[]{"低", "中", "高", "超高", "最高"})
                assertNotNull(option(menu, title));
            assertTrue(option(menu, "中").isSelected());
            option(menu, "超高").performClick();
            assertEquals("xhigh", efforts.get(efforts.size() - 1));
        }
    }
    // On short screens the existing ScrollView must reach the last model at full row height.
    @Test @org.robolectric.annotation.GraphicsMode(org.robolectric.annotation.GraphicsMode.Mode.NATIVE)
    @Config(sdk = 34, manifest = Config.NONE, qualifiers = "w360dp-h800dp-xhdpi")
    public void expandedPickerCanScrollToLastModelAndRestoreTheFiveEfforts() throws Exception {
        AIAssistantActionMenu menu = menu();
        ViewGroup host = (ViewGroup) menu.getParent();
        host.removeView(menu);
        android.widget.ScrollView scroll = new android.widget.ScrollView(menu.getContext());
        scroll.addView(menu);
        host.addView(scroll);
        click(menu, "主模型");
        menu.update("gpt-6-luna", false, "medium", "on-request", true, true, true);
        // After provider filtering the six OpenAI rows need a shorter viewport to force scrolling.
        int width = 528, height = 480;
        scroll.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(height, View.MeasureSpec.EXACTLY));
        scroll.layout(0, 0, width, height);
        View last = option(menu, "GPT-6 Luna");
        assertTrue(last.isSelected());
        android.graphics.Rect bounds = new android.graphics.Rect();
        last.getDrawingRect(bounds);
        menu.offsetDescendantRectToMyCoords(last, bounds);
        assertTrue(bounds.top > height);
        scroll.scrollTo(0, bounds.bottom - height);
        assertEquals(height, bounds.bottom - scroll.getScrollY());
        assertTrue(last.getHeight() >= 80);
        android.widget.TextView active = (android.widget.TextView)
            ((ViewGroup) heading(menu, "主模型")).getChildAt(2);
        assertEquals("GPT-6 Luna", active.getText().toString());
        assertTrue(active.getWidth() > 0);
        captureMenu(menu, "models.png");
        click(menu, "思考强度");
        menu.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED));
        menu.layout(0, 0, width, menu.getMeasuredHeight());
        assertTrue(option(menu, "中").isSelected());
        assertNotNull(option(menu, "超高"));
        captureMenu(menu, "effort.png");
    }

    @Test @org.robolectric.annotation.GraphicsMode(org.robolectric.annotation.GraphicsMode.Mode.NATIVE)
    @Config(sdk = 34, qualifiers = "mdpi")
    public void collapsedLocalMenu() throws Exception {
        AIAssistantActionMenu menu = menu(false);
        menu.update("deepseek-flash", false, "high", "on-request", true, true, true);
        MobilePageReturnTest.capture(menu, "creator-menu", 264, 700);
    }

    static void captureMenu(View menu, String name) throws Exception {
        String directory = System.getenv("MAICHAT_MODEL_MENU_CAPTURE");
        if (directory == null || directory.isEmpty()) return;
        android.graphics.Bitmap bitmap = android.graphics.Bitmap.createBitmap(
            menu.getWidth(), menu.getHeight(), android.graphics.Bitmap.Config.ARGB_8888);
        try (java.io.FileOutputStream file = new java.io.FileOutputStream(new java.io.File(directory, name))) {
            bitmap.eraseColor(MaiChatTheme.PANEL);
            menu.draw(new android.graphics.Canvas(bitmap));
            assertTrue(bitmap.compress(android.graphics.Bitmap.CompressFormat.PNG, 100, file));
        } finally { bitmap.recycle(); }
    }

    @Test public void opusLocalAndRemoteMenusOfferTheModelAndAllFiveEfforts() {
        for (boolean remote : new boolean[]{false, true}) {
            AIAssistantActionMenu menu = menu(remote);
            menu.update("gpt-6-luna", false, "medium", "on-request", true, true, true);
            click(menu, "主模型");
            assertNull(option(menu, "Claude Opus 5.5"));
            assertNull(option(menu, "anthropic/claude-fable-5.2"));
            assertNotNull(option(menu, "GPT-6.2 Sol"));
            option(menu, "GPT-6.2 Sol").performClick();
            assertEquals("gpt-6.2-sol", modelSelections.get(modelSelections.size() - 1));
            menu.update("gpt-6.2-sol", false, "medium", "on-request", true, true, true);
            click(menu, "思考强度");
            for (String title : new String[]{"低", "中", "高", "超高", "最高"})
                assertNotNull(option(menu, title));
            assertTrue(option(menu, "中").isSelected());
            option(menu, "超高").performClick();
            assertEquals("xhigh", efforts.get(efforts.size() - 1));
        }
    }
    @Test public void astraMenusOfferFiveEffortsAndSwitchBackToThreeForOtherModels() {
        for (boolean remote : new boolean[]{false, true}) {
            AIAssistantActionMenu menu = menu(remote);
            menu.update("gpt-6.2-astra", false, "medium", "on-request", true, true, true);
            click(menu, "思考强度");
            for (String title : new String[]{"低", "中", "高", "超高", "最高"})
                assertNotNull("Missing Astra effort: " + title, option(menu, title));
            assertTrue(option(menu, "中").isSelected());
            option(menu, "超高").performClick();
            assertEquals("xhigh", efforts.get(efforts.size() - 1));
            menu.update("gpt-6.2-astra", false, "xhigh", "on-request", true, true, true);
            assertTrue(option(menu, "超高").isSelected());
            for (String model : new String[]{"glm-5.4", "deepseek-flash"}) {
                menu.update(model, false, "high", "on-request", true, true, true);
                assertNull(option(menu, "中"));
                assertNull(option(menu, "超高"));
                assertNotNull(option(menu, "低"));
                assertNotNull(option(menu, "最高"));
                assertTrue(option(menu, "高").isSelected());
            }
        }
    }

    @Test public void providerBrowsingDoesNotChangeModelUntilOneIsChosen() {
        AIAssistantActionMenu menu = menu();
        click(menu, "主模型");
        assertNotNull(option(menu, "deepseek-flash"));
        assertNotNull(option(menu, "deepseek-v4-pro"));
        assertNull(option(menu, "GPT-6.2 Astra"));
        assertNull(option(menu, "glm-5.4"));
        click(menu, "模型提供商");
        assertTrue(option(menu, "DeepSeek").isSelected());
        click(menu, "智谱 GLM");
        assertTrue(modelSelections.isEmpty());
        assertFalse(heading(menu, "思考强度").isEnabled());
        assertNull(option(menu, "deepseek-flash"));
        assertNotNull(option(menu, "glm-5.3-flash"));
        click(menu, "glm-5.4");
        assertEquals(List.of("glm-5.4"), modelSelections);
        menu.update("glm-5.4", false, "high", "on-request", true, true, true);
        assertNull(option(menu, "本地模型"));
        assertNull(option(menu, "低"));
        click(menu, "思考强度");
        assertNull(option(menu, "glm-5.4"));
        assertNotNull(option(menu, "低"));
    }

    private final List<String> efforts = new ArrayList<>(), policies = new ArrayList<>();
    private final List<String> modelSelections = new ArrayList<>();
    private int clears;

    private AIAssistantActionMenu menu() { return menu(false); }
    private AIAssistantActionMenu menu(boolean remote) {
        Activity activity = Robolectric.buildActivity(Activity.class).setup().get();
        FrameLayout host = new FrameLayout(activity);
        activity.setContentView(host);
        AIAssistantActionMenu menu = new AIAssistantActionMenu(activity,
            new AIAssistantActionMenu.Listener() {
                @Override public void selectModel(String model) { modelSelections.add(model); }
                @Override public void selectEffort(String effort) { efforts.add(effort); }
                @Override public void selectPolicy(String policy) { policies.add(policy); }
                @Override public void clearConversation() { clears++; }
            }, () -> { }, remote);
        host.addView(menu);
        menu.update("deepseek-flash", false, "high", "on-request", true, true, true);
        return menu;
    }

    @Test public void remoteModelMenuKeepsCloudAndEffortButNeverOffersLocalPathsOrAccountPolicy() {
        AIAssistantActionMenu menu = menu(true);
        click(menu, "模型提供商");
        assertNull(option(menu, "OpenAI"));
        assertNull(option(menu, "智谱 GLM"));
        click(menu, "DeepSeek");
        assertNull(option(menu, "glm-5.4"));
        assertNull(option(menu, "本地模型"));
        assertNull(heading(menu, "操作权限"));
        assertNull(heading(menu, "清空当前对话"));
        option(menu, "deepseek-v4-pro").performClick();
        assertEquals(List.of("deepseek-v4-pro"), modelSelections);
        menu.update("deepseek-flash", true, "high", "on-request", false, false, false);
        assertTrue(option(menu, "deepseek-flash").isSelected());
        assertFalse(option(menu, "deepseek-v4-pro").isSelected());
        assertFalse(option(menu, "deepseek-v4-pro").isEnabled());
        menu.update("deepseek-v4-pro", false, "max", "on-request", true, true, false);
        assertTrue(option(menu, "deepseek-v4-pro").isSelected());
        click(menu, "思考强度");
        assertNull(option(menu, "glm-5.4"));
        assertNotNull(option(menu, "最高"));
    }

    @Test public void providerPrecedesPrimaryModelAndSharesTheExistingInlineMenu() {
        AIAssistantActionMenu menu = menu();
        View primary = heading(menu, "主模型");
        assertNotNull(primary);
        assertSame(menu.getChildAt(0), heading(menu, "模型提供商"));
        click(menu, "主模型");
        assertNotNull(option(menu, "deepseek-flash"));
        assertNull(option(menu, "本地模型"));
        assertTrue(option(menu, "deepseek-flash").isSelected());
        option(menu, "deepseek-flash").performClick();
        assertTrue("Selecting the current source must be a no-op", modelSelections.isEmpty());
        click(menu, "模型提供商");
        click(menu, "OpenAI");
        option(menu, "GPT-6 Luna").performClick();
        assertEquals(List.of("gpt-6-luna"), modelSelections);
        menu.update("gpt-6-luna", false, "medium", "on-request", true, true, true);
        assertNotNull("Choosing a source must keep its options in this menu", option(menu, "GPT-6 Luna"));
        click(menu, "思考强度");
        assertNull(option(menu, "本地模型"));
        assertNotNull(option(menu, "低"));
    }

    @Test public void preparingKeepsTheCommittedSourceAndFailedRestoreStillAllowsRecovery() {
        AIAssistantActionMenu menu = menu();
        click(menu, "主模型");
        menu.update("deepseek-flash", true, "high", "on-request", false, false, false);
        assertTrue(option(menu, "deepseek-flash").isSelected());
        assertFalse(option(menu, "deepseek-v4-pro").isSelected());
        assertFalse(option(menu, "deepseek-v4-pro").isEnabled());
        option(menu, "deepseek-v4-pro").performClick();
        assertTrue(modelSelections.isEmpty());

        menu.update("local:old", false, "high", "on-request", false, true, false);
        assertFalse(heading(menu, "主模型").isEnabled());
        click(menu, "模型提供商");
        click(menu, "DeepSeek");
        assertFalse(option(menu, "deepseek-flash").isSelected());
        assertTrue(heading(menu, "主模型").isEnabled());
        assertFalse(heading(menu, "思考强度").isEnabled());
        option(menu, "deepseek-flash").performClick();
        assertEquals(List.of("deepseek-flash"), modelSelections);
        assertNull(option(menu, "本地模型"));
    }

    @Test public void headingsExpandInsideOneContentAndOnlyOneSectionRemainsOpen() {
        AIAssistantActionMenu menu = menu();
        Object parent = menu.getParent();
        click(menu, "思考强度");
        assertNotNull("Effort options must appear inside the original popup", option(menu, "低"));
        assertNotNull(option(menu, "高"));
        assertNotNull(option(menu, "最高"));
        assertSame(parent, menu.getParent());
        assertNull("Expanding must not create a centered system dialog", ShadowAlertDialog.getLatestAlertDialog());
        click(menu, "操作权限");
        assertNull(option(menu, "低"));
        assertNotNull(option(menu, "请求批准"));
        assertNotNull(option(menu, "帮我批准"));
        assertNotNull(option(menu, "完全访问"));
        click(menu, "操作权限");
        assertNull(option(menu, "完全访问"));
    }

    @Test public void choosingAnOptionKeepsTheSectionOpenAndSameValueDoesNotSaveAgain() {
        AIAssistantActionMenu menu = menu();
        click(menu, "思考强度");
        assertNotNull("The acknowledged effort needs its frozen display label", option(menu, "高"));
        assertTrue(option(menu, "高").isSelected());
        option(menu, "高").performClick();
        assertTrue(efforts.isEmpty());
        option(menu, "最高").performClick();
        assertEquals(List.of("max"), efforts);
        assertNotNull("Selection must keep this popup section open", option(menu, "低"));
        menu.update("deepseek-flash", false, "max", "on-request", true, true, true);
        assertTrue(option(menu, "最高").isSelected());
        assertFalse(option(menu, "高").isSelected());
        click(menu, "操作权限");
        assertTrue(option(menu, "请求批准").isSelected());
        option(menu, "请求批准").performClick();
        assertTrue(policies.isEmpty());
        option(menu, "完全访问").performClick();
        assertEquals(List.of("never"), policies);
        assertNotNull(option(menu, "帮我批准"));
    }

    @Test public void stateChangesDisableOpenOptionsAndDoNotApplyAStaleSelection() {
        AIAssistantActionMenu menu = menu();
        click(menu, "操作权限");
        menu.update("deepseek-flash", false, "high", "on-request", false, false, false);
        View choice = option(menu, "完全访问");
        assertNotNull(choice);
        assertFalse(choice.isEnabled());
        choice.performClick();
        assertTrue(policies.isEmpty());
        assertFalse(heading(menu, "思考强度").isEnabled());
        click(menu, "清空当前对话");
        assertEquals(0, clears);
        menu.update("deepseek-flash", false, "high", "unless-trusted", true, true, true);
        assertTrue(option(menu, "帮我批准").isSelected());
        option(menu, "请求批准").performClick();
        assertEquals(List.of("on-request"), policies);
    }

    private static void click(View root, String title) {
        View heading = heading(root, title);
        assertNotNull("Missing popup heading: " + title, heading);
        heading.performClick();
    }

    private static View heading(View root, String title) {
        if (root.getVisibility() != View.VISIBLE) return null;
        if (title.contentEquals(root.getContentDescription() == null ? "" : root.getContentDescription()))
            return root;
        if (root instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) root;
            for (int i = 0; i < group.getChildCount(); i++) {
                View found = heading(group.getChildAt(i), title);
                if (found != null) return found;
            }
        }
        return null;
    }

    private static View option(View root, String title) {
        // Match a visible choice's accessible label, not a heading subtitle that happens
        // to contain the same current value. GONE groups remain in the stable View tree.
        View found = heading(root, title);
        return found != null && found.isClickable() ? found : null;
    }
}
