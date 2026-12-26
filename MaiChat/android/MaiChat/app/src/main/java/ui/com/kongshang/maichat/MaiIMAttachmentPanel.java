// Shared chat and Creator attachment layout. Hosts own permissions and account checks.
package com.kongshang.maichat;

import android.content.Context;
import android.graphics.PorterDuff;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.EnumMap;
import java.util.Objects;
import java.util.function.Consumer;

/** Mirrors iOS ComposerAttachmentPanel. Surface-specific actions must never leak into IM. */
public final class MaiIMAttachmentPanel extends LinearLayout {
    public enum Action { ALBUM, CAMERA, FILE, VOICE_INPUT, MUSIC, SCREEN }
    private static final int COLUMNS = 4;
    private final EnumMap<Action, View> tiles = new EnumMap<>(Action.class);
    private final Consumer<Action> listener;

    public static View create(Context context, Consumer<Action> listener) {
        return new MaiIMAttachmentPanel(context, listener, "im-attachment-panel",
            Action.ALBUM, Action.CAMERA, Action.FILE, Action.VOICE_INPUT);
    }

    static MaiIMAttachmentPanel creator(Context context, Consumer<Action> listener) {
        MaiIMAttachmentPanel panel = new MaiIMAttachmentPanel(context, listener, "ai-attachment-panel",
            Action.ALBUM, Action.CAMERA, Action.FILE, Action.MUSIC, Action.SCREEN);
        panel.tiles.get(Action.ALBUM).setContentDescription("选择图片或视频");
        panel.tiles.get(Action.CAMERA).setContentDescription("拍照");
        panel.tiles.get(Action.FILE).setContentDescription("导入文本文件");
        panel.tiles.get(Action.MUSIC).setContentDescription("播放本地音乐");
        panel.tiles.get(Action.SCREEN).setContentDescription("开始或停止系统屏幕共享");
        return panel;
    }

    void setScreenSharing(boolean sharing) {
        View tile = tiles.get(Action.SCREEN);
        if (tile != null) ((TextView) tile.findViewWithTag("caption")).setText(sharing ? "停止共享" : "共享屏幕");
    }

    private MaiIMAttachmentPanel(Context context, Consumer<Action> listener, String tag, Action... actions) {
        super(context);
        this.listener = Objects.requireNonNull(listener);
        setTag(tag);
        setOrientation(VERTICAL);
        setBackgroundColor(MaiChatTheme.GROUPED_PAGE);
        // 6dp cell margins complete the 18dp outer inset and 12dp column spacing.
        setPadding(dp(12), dp(18), dp(12), dp(20));
        for (int start = 0; start < actions.length; start += COLUMNS) {
            LinearLayout row = new LinearLayout(context);
            row.setOrientation(HORIZONTAL);
            row.setGravity(Gravity.TOP);
            row.setBaselineAligned(false);
            for (int i = start; i < start + COLUMNS; i++) {
                // Empty slots keep a partial last row aligned, even at fractional densities.
                View cell = i < actions.length ? tile(actions[i]) : new android.widget.Space(context);
                LayoutParams params = new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1);
                params.setMargins(dp(6), 0, dp(6), 0);
                row.addView(cell, params);
            }
            LayoutParams params = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
            if (start > 0) params.topMargin = dp(14);
            addView(row, params);
        }
    }

    private View tile(Action action) {
        LinearLayout tile = new LinearLayout(getContext());
        tile.setTag(action);
        tile.setOrientation(VERTICAL);
        tile.setGravity(Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        tile.setMinimumWidth(dp(44));
        tile.setMinimumHeight(dp(60));
        tile.setContentDescription(title(action));
        tile.setFocusable(true);
        tile.setOnClickListener(view -> {
            if (view.isEnabled()) listener.accept(action);
        });
        FrameLayout iconBox = new FrameLayout(getContext()) {
            @Override protected void onMeasure(int widthSpec, int heightSpec) {
                int edge = Math.min(dp(64), View.MeasureSpec.getSize(widthSpec));
                super.onMeasure(View.MeasureSpec.makeMeasureSpec(edge, View.MeasureSpec.EXACTLY),
                    View.MeasureSpec.makeMeasureSpec(edge, View.MeasureSpec.EXACTLY));
            }
        };
        // Match the installed iOS IM grid: the square belongs to the tile,
        // not the icon's intrinsic aspect ratio; action callbacks stay unchanged.
        iconBox.setBackground(MaiChatTheme.rounded(MaiChatTheme.PANEL, 16, getContext()));
        iconBox.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        ImageView icon = new ImageView(getContext());
        icon.setImageResource(icon(action));
        icon.setColorFilter(MaiChatTheme.SECONDARY, PorterDuff.Mode.SRC_IN);
        icon.setScaleType(ImageView.ScaleType.FIT_CENTER);
        icon.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        iconBox.addView(icon, new FrameLayout.LayoutParams(dp(28), dp(28), Gravity.CENTER));
        tile.addView(iconBox, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
        TextView label = MaiChatTheme.text(getContext(), title(action), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        label.setTag("caption");
        label.setGravity(Gravity.CENTER);
        label.setSingleLine(true);
        label.setEllipsize(TextUtils.TruncateAt.END);
        label.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        LayoutParams caption = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        caption.topMargin = dp(8);
        tile.addView(label, caption);
        tiles.put(action, tile);
        return tile;
    }

    @Override public void setEnabled(boolean enabled) {
        super.setEnabled(enabled);
        if (tiles == null) return;
        for (View tile : tiles.values()) {
            tile.setEnabled(enabled);
            tile.setAlpha(enabled ? 1f : 0.5f);
        }
    }

    private static String title(Action action) {
        switch (action) {
            case ALBUM: return "相册";
            case CAMERA: return "拍摄";
            case FILE: return "文件";
            case MUSIC: return "音乐";
            case SCREEN: return "共享屏幕";
            case VOICE_INPUT: return "语音输入";
            default: throw new IllegalArgumentException("Unknown IM attachment action");
        }
    }

    private static int icon(Action action) {
        switch (action) {
            case ALBUM: return R.drawable.ic_attachment_album;
            case CAMERA: return R.drawable.ic_attachment_camera;
            case FILE: return R.drawable.ic_attachment_document;
            case MUSIC: return R.drawable.ic_attachment_music;
            case SCREEN: return R.drawable.ic_ai_screen;
            case VOICE_INPUT: return R.drawable.ic_im_attachment_voice;
            default: throw new IllegalArgumentException("Unknown IM attachment action");
        }
    }

    private int dp(float value) { return MaiChatTheme.dp(getContext(), value); }
}
