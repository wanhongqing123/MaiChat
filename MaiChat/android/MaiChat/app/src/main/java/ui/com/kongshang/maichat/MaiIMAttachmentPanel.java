// 文件作用：IM 编辑器下方的两行附件动作；仅呈现和分派，不读取媒体或启动录音。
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

/** Mirrors the iOS IM attachment grid; the host owns dismissal, permissions and account checks. */
public final class MaiIMAttachmentPanel extends LinearLayout {
    public enum Action { ALBUM, CAMERA, FILE, VOICE_INPUT, SESSION_BINDING }

    private final EnumMap<Action, View> tiles = new EnumMap<>(Action.class);
    private final Consumer<Action> listener;

    public static View create(Context context, Consumer<Action> listener) {
        return new MaiIMAttachmentPanel(context, listener);
    }

    private MaiIMAttachmentPanel(Context context, Consumer<Action> listener) {
        super(context);
        this.listener = Objects.requireNonNull(listener);
        setTag("im-attachment-panel");
        setOrientation(VERTICAL);
        setBackgroundColor(MaiChatTheme.GROUPED_PAGE);
        // Cell margins complete the iOS 18dp outer inset and 12dp column spacing.
        setPadding(dp(12), dp(18), dp(12), dp(20));
        addView(row(Action.ALBUM, Action.CAMERA, Action.FILE, Action.VOICE_INPUT),
            new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
        LayoutParams second = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        second.topMargin = dp(14);
        addView(row(Action.SESSION_BINDING), second);
    }

    private LinearLayout row(Action... actions) {
        LinearLayout row = new LinearLayout(getContext());
        row.setOrientation(HORIZONTAL);
        row.setGravity(Gravity.TOP);
        row.setBaselineAligned(false);
        for (int column = 0; column < 4; column++) {
            View cell;
            if (column < actions.length) {
                cell = tile(actions[column]);
            } else {
                cell = new View(getContext());
                cell.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
            }
            // A plain spacer View uses the full AT_MOST height by default;
            // keep empty cells at zero height so the panel cannot consume the
            // conversation viewport when measured by its weighted parent.
            LayoutParams params = new LayoutParams(0,
                column < actions.length ? LayoutParams.WRAP_CONTENT : 0, 1);
            params.setMargins(dp(6), 0, dp(6), 0);
            row.addView(cell, params);
        }
        return row;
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
            case VOICE_INPUT: return "语音输入";
            case SESSION_BINDING: return "绑定会话";
            default: throw new IllegalArgumentException("Unknown IM attachment action");
        }
    }

    private static int icon(Action action) {
        switch (action) {
            case ALBUM: return R.drawable.ic_ui_photo;
            case CAMERA: return R.drawable.ic_feature_camera;
            case FILE: return R.drawable.ic_ai_file;
            case VOICE_INPUT: return R.drawable.ic_im_attachment_voice;
            case SESSION_BINDING: return R.drawable.ic_ai_sparkles;
            default: throw new IllegalArgumentException("Unknown IM attachment action");
        }
    }

    private int dp(float value) { return MaiChatTheme.dp(getContext(), value); }
}
