// 文件作用：用真实创作中心媒体卡片检查图片尺寸与后续正文位置。
// 只替换图像解码交付和 Controller 初始化；普通 View 测量与卡片方法保持产品实现。
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.drawable.BitmapDrawable;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.List;
import java.io.File;
import java.lang.reflect.Method;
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
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;

@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi", shadows = {
    AIAssistantSessionDrawerTest.OwnedController.class,
    AIAssistantMediaCardLayoutTest.OwnedImages.class})
public final class AIAssistantMediaCardLayoutTest {
    private Activity activity;
    private AIAssistantController controller;
    private AIAssistantPanel panel;
    private LinearLayout root, card;
    private TextView following;
    private int availableWidth = 400;
    private int sourceRevision;

    @Before public void setup() throws Exception {
        activity = Robolectric.buildActivity(Activity.class).setup().get();
        controller = new AIAssistantController(activity, "http://owned.invalid");
        panel = new AIAssistantPanel(activity, controller);
        root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        root.addView(card, new LinearLayout.LayoutParams(-1, -2));
        following = new TextView(activity);
        following.setText("Owned following reply");
        root.addView(following, new LinearLayout.LayoutParams(-1, -2));
        activity.setContentView(root);
        OwnedImages.immediate = null;
        OwnedImages.target = null;
    }

    @After public void close() {
        panel.setForeground(false);
        controller.close();
        OwnedImages.immediate = null;
        OwnedImages.target = null;
    }

    private void render(String type) throws Exception {
        assertTrue("Exercise an ordinary image or video message", type.equals("image") || type.equals("video"));
        sourceRevision++;
        JSONObject owner = null;
        JSONObject part = new JSONObject().put("id", "owned-media-part-" + sourceRevision).put("kind", type);
        if (type.equals("image")) {
            AIAssistantSessionDrawerTest.OwnedController.cachedImage = new File(activity.getCacheDir(), "owned-card-" + sourceRevision + ".png").getPath();
            owner = new JSONObject().put("id", "owned-media-layout").put("device_slot", "owned-desktop")
                .put("device_id", "owned-device").put("login_session_id", "owned-login").put("online", true).put("busy", false);
            part.put("remoteImage", new JSONObject().put("state", "ready"));
        } else {
            File ownedRoot = new File(activity.getCacheDir(), "owned-video-layout-" + System.nanoTime());
            File workspace = new File(ownedRoot, "Workspace"); assertTrue(workspace.mkdirs());
            String path = "owned-video.mp4";
            java.nio.file.Files.write(new File(workspace, path).toPath(), new byte[]{1, 2, 3, 4});
            org.robolectric.util.ReflectionHelpers.setField(controller, "root", ownedRoot);
            part.put("path", path).put("mimeType", "video/mp4");
        }
        JSONObject message = new JSONObject().put("id", "owned-image-message-" + sourceRevision).put("role", "assistant").put("created", 1).put("completed", 2)
            .put("parts", new JSONArray().put(part));
        JSONObject data = new JSONObject().put("sessions", new JSONArray()).put("messages", new JSONArray().put(message));
        panel.onState(OwnedPresentationState.publish(controller, data, owner, "owned-media-layout"));
        activity.setContentView(panel); layoutPanel();
        assertNotNull("The production adapter must deliver the actual thumbnail", OwnedImages.target);
        // Isolate the actual shared media component from ordinary message/time
        // chrome for these aspect/blank-height assertions; no private Creator
        // renderer or replacement media factory is invoked.
        card = mediaComponent(OwnedImages.target);
        ((ViewGroup) card.getParent()).removeView(card);
        root.removeAllViews(); root.addView(card, new LinearLayout.LayoutParams(-1, -2));
        root.addView(following, new LinearLayout.LayoutParams(-1, -2)); activity.setContentView(root);
        layout();
    }
    private void layoutPanel() {
        org.robolectric.Shadows.shadowOf(android.os.Looper.getMainLooper()).idle();
        panel.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY));
        panel.layout(0, 0, 400, 800);
    }

    private void layout() {
        root.measure(View.MeasureSpec.makeMeasureSpec(availableWidth, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(2000, View.MeasureSpec.AT_MOST));
        root.layout(0, 0, availableWidth, root.getMeasuredHeight());
    }

    @Test public void landscapeScreenshotDoesNotReserveBlankHeightBeforeTheFollowingText() throws Exception {
        Bitmap screenshot = Bitmap.createBitmap(1600, 1000, Bitmap.Config.ARGB_8888);
        OwnedImages.immediate = screenshot;
        render("image");
        ViewGroup preview = (ViewGroup) card.getChildAt(0);
        assertEquals(220, preview.getWidth());
        assertEquals("A 16:10 screenshot must not reserve the old fixed 240dp frame", 138, preview.getHeight());
        assertEquals(138, following.getTop());
        assertSame(screenshot, ((BitmapDrawable) OwnedImages.target.getDrawable()).getBitmap());
        assertEquals(ImageView.ScaleType.FIT_CENTER, OwnedImages.target.getScaleType());
        assertTrue(preview.isClickable());
    }

    @Test public void portraitSquareAndWideImagesKeepTheirOwnAspectRatio() throws Exception {
        // Shared IM thumbnail limits are 220x180; preserve exact aspect and
        // physical bounds instead of retaining Creator's old 240-height style.
        int[][] cases = {{1600, 900, 220, 124}, {100, 400, 45, 180},
            {100, 100, 180, 180}, {400, 100, 220, 55}};
        for (int[] item : cases) {
            OwnedImages.immediate = Bitmap.createBitmap(item[0], item[1], Bitmap.Config.ARGB_8888);
            render("image");
            assertEquals(item[2], card.getChildAt(0).getWidth());
            assertEquals(item[3], card.getChildAt(0).getHeight());
            assertEquals(item[3], following.getTop());
        }
    }

    @Test public void asynchronousImageDeliveryMeasuresTheSameViewsWithoutLeavingPlaceholderSpace() throws Exception {
        render("image");
        View preview = card.getChildAt(0);
        ImageView image = OwnedImages.target;
        Bitmap screenshot = Bitmap.createBitmap(1600, 1000, Bitmap.Config.ARGB_8888);
        image.setImageBitmap(screenshot);
        layout();
        assertSame(preview, card.getChildAt(0));
        assertSame(image, ((ViewGroup) preview).getChildAt(0));
        assertEquals(138, preview.getHeight());
        assertEquals(138, following.getTop());
        assertSame(screenshot, ((BitmapDrawable) image.getDrawable()).getBitmap());
    }

    @Test public void narrowAndExpandedParentsMeasureTheSameImageWithoutClippingOrBlankHeight() throws Exception {
        Bitmap screenshot = Bitmap.createBitmap(1600, 1000, Bitmap.Config.ARGB_8888);
        OwnedImages.immediate = screenshot;
        render("image");
        ViewGroup preview = (ViewGroup) card.getChildAt(0);
        ImageView image = OwnedImages.target;
        for (int width : new int[] {120, 400, 0, 90, 400}) {
            availableWidth = width;
            layout();
            int expectedWidth = Math.min(220, width);
            int expectedHeight = Math.round(expectedWidth * 1000f / 1600);
            assertEquals(expectedWidth, preview.getWidth());
            assertEquals(expectedWidth, image.getWidth());
            assertEquals(expectedHeight, preview.getHeight());
            assertEquals(expectedHeight, following.getTop());
            assertSame(preview, card.getChildAt(0));
            assertSame(image, preview.getChildAt(0));
            assertSame(screenshot, ((BitmapDrawable) image.getDrawable()).getBitmap());
        }
    }

    @Test public void videoKeepsItsExistingFallbackFrameAndPlaybackTarget() throws Exception {
        render("video");
        View preview = card.getChildAt(0);
        // Creator now uses the same IM media surface rather than its old
        // 280x181 private factory. The ordinary IM fallback remains 190dp high.
        assertEquals(260, preview.getWidth());
        assertEquals(190, preview.getHeight());
        assertTrue(preview.isClickable());
        assertTrue(((FrameLayout) preview).getChildCount() > 1);
    }

    @Test public void adjacentAssistantImagesAndReplyUseOneIOS14PointGap() throws Exception {
        List<View> images = assistantImages(false, false);
        assertEquals(2, images.size());
        View after = described(panel, "Owned after images");
        assertNotNull(after);
        assertSame(images.get(0).getParent(), images.get(1).getParent());
        assertEquals(14, images.get(1).getTop() - images.get(0).getBottom());
        assertEquals(14, after.getTop() - images.get(1).getBottom());
        assertEquals("Spacing belongs outside the measured image", 138, images.get(0).getHeight());
    }

    @Test public void textBeforeAnImageDoesNotStackItsExistingMarginWithTheIOSGap() throws Exception {
        List<View> images = assistantImages(true, false);
        View before = described(panel, "Owned before images");
        View after = described(panel, "Owned after images");
        assertNotNull(before); assertNotNull(after);
        assertEquals(14, images.get(0).getTop() - before.getBottom());
        assertEquals(14, images.get(1).getTop() - images.get(0).getBottom());
        assertEquals(14, after.getTop() - images.get(1).getBottom());
    }

    @Test public void aLastImageDoesNotAddAnotherGapOutsideTheMessage() throws Exception {
        List<View> images = assistantImages(false, true);
        assertEquals(14, images.get(1).getTop() - images.get(0).getBottom());
        assertEquals(0, ((LinearLayout.LayoutParams) images.get(1).getLayoutParams()).bottomMargin);
    }

    @Test public void anImageArtifactCaptionUsesTheCommonImCaptionInsets() throws Exception {
        OwnedImages.immediate = Bitmap.createBitmap(1600, 1000, Bitmap.Config.ARGB_8888);
        File owner = new File(activity.getCacheDir(), "owned-caption-" + System.nanoTime());
        File workspace = new File(owner, "Workspace"); assertTrue(workspace.mkdirs());
        java.nio.file.Files.write(new File(workspace, "owned-caption.png").toPath(), new byte[]{1,2,3,4});
        org.robolectric.util.ReflectionHelpers.setField(controller, "root", owner);
        JSONObject artifact = new JSONObject().put("delivery", "current_ai_session").put("type", "image")
            .put("path", "owned-caption.png").put("mime_type", "image/png").put("caption", "Owned image caption");
        JSONObject part = new JSONObject().put("id", "owned-caption-part").put("kind", "tool").put("tool", "agent_send_media")
            .put("state", "completed").put("output", artifact.toString());
        JSONObject message = new JSONObject().put("id", "owned-caption-message").put("role", "assistant").put("created", 1).put("completed", 2)
            .put("parts", new JSONArray().put(part));
        JSONObject data = new JSONObject().put("sessions", new JSONArray()).put("messages", new JSONArray().put(message));
        panel.onState(OwnedPresentationState.publish(controller, data, null, "owned-local-caption"));
        activity.setContentView(panel); layoutPanel();
        assertNotNull("Owned artifact metadata must reach the shared production image", OwnedImages.target);
        View image = mediaComponent(OwnedImages.target);
        View caption = described(panel, "Owned image caption"); assertNotNull(caption);
        assertEquals("The common caption keeps IM's native Markdown content inset", 4, caption.getPaddingTop());
        assertEquals(4, caption.getPaddingBottom());
        assertEquals("Caption follows the actual image without a second fixed frame", image.getBottom(), caption.getTop());
    }

    private static LinearLayout mediaComponent(ImageView thumbnail) {
        View ancestor = thumbnail;
        while (ancestor.getParent() instanceof View) {
            ancestor = (View) ancestor.getParent();
            // Locate the production image/video stage by its role rather than
            // assuming that the thumbnail always has exactly two ancestors.
            if (ancestor instanceof MaiImageMessageRow || ancestor instanceof FrameLayout) {
                assertTrue("The actual media stage belongs to its shared component", ancestor.getParent() instanceof LinearLayout);
                return (LinearLayout) ancestor.getParent();
            }
        }
        throw new AssertionError("The actual thumbnail must have a production media stage");
    }

    private List<View> assistantImages(boolean leadingText, boolean lastImage) throws Exception {
        OwnedImages.immediate = Bitmap.createBitmap(1600, 1000, Bitmap.Config.ARGB_8888);
        AIAssistantSessionDrawerTest.OwnedController.cachedImage =
            new File(activity.getCacheDir(), "owned-remote-image.png").getAbsolutePath();
        JSONObject owner = new JSONObject().put("id", "owned-room").put("device_slot", "windows")
            .put("device_id", "owned-device").put("login_session_id", "owned-login").put("online", true);
        JSONArray parts = new JSONArray();
        if (leadingText) parts.put(new JSONObject().put("id", "before").put("kind", "text").put("text", "Owned before images"));
        for (int index = 0; index < 2; index++) parts.put(new JSONObject().put("id", "image-" + index)
            .put("kind", "image").put("remoteImage", new JSONObject().put("state", "ready")));
        if (!lastImage) parts.put(new JSONObject().put("id", "after").put("kind", "text").put("text", "Owned after images"));
        JSONObject message = new JSONObject().put("id", "owned-message").put("role", "assistant")
            .put("created", 1).put("completed", 2).put("fragmentContinues", lastImage).put("parts", parts);
        JSONObject data = new JSONObject().put("sessions", new JSONArray().put(owner))
            .put("messages", new JSONArray().put(message)).put("remoteSelectionGeneration", 3);
        activity.setContentView(panel);
        panel.onState(OwnedPresentationState.publish(controller, data, owner, "owned-room"));
        panel.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(800, View.MeasureSpec.EXACTLY));
        panel.layout(0, 0, 400, 800);
        List<View> result = new ArrayList<>();
        collectImages(panel, result);
        return result;
    }

    private static void collectImages(View view, List<View> result) {
        if ("会话图片".contentEquals(view.getContentDescription() == null ? "" : view.getContentDescription())) result.add(view);
        else if (view instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) view).getChildCount(); index++)
            collectImages(((ViewGroup) view).getChildAt(index), result);
    }
    private static View described(View view, String text) {
        if (text.contentEquals(view.getContentDescription() == null ? "" : view.getContentDescription())) return view;
        if (view instanceof ViewGroup) for (int index = 0; index < ((ViewGroup) view).getChildCount(); index++) {
            View result = described(((ViewGroup) view).getChildAt(index), text);
            if (result != null) return result;
        }
        return null;
    }

    @Implements(value = MessageImageLoader.class, isInAndroidSdk = false)
    public static final class OwnedImages {
        static Bitmap immediate;
        static ImageView target;
        @Implementation protected static void __staticInitializer__() { }
        @Implementation protected static void load(String path, int width, int height,
                ImageView view, MessageImageLoader.MissingHandler missing) {
            target = view;
            if (immediate != null) view.setImageBitmap(immediate);
        }
    }
}
