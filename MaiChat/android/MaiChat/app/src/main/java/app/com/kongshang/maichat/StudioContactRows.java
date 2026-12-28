package com.kongshang.maichat;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.function.Consumer;

/** One flat contact per live installation. All navigation uses the verified device, never its title. */
final class StudioContactRows extends LinearLayout {
    private final WorkstationChannel channel;
    private Runnable unsubscribe;
    private final String owner;
    private final Consumer<StudioInbox.Device> open;
    private final Runnable friendsChanged;
    private final Runnable update = this::render;
    private final List<String> knownPeers = new ArrayList<>();

    StudioContactRows(Context context, WorkstationChannel channel, String owner,
                      Consumer<StudioInbox.Device> open, Runnable friendsChanged) {
        super(context);
        this.channel = channel;
        this.owner = owner;
        this.open = open;
        this.friendsChanged = friendsChanged;
        setOrientation(VERTICAL);
        setBackgroundColor(MaiChatTheme.PANEL);
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        unsubscribe = channel.subscribe(update);
        render();
        if (!channel.rosterRequested()) channel.refresh();
    }

    @Override protected void onDetachedFromWindow() {
        if (unsubscribe != null) unsubscribe.run();
        unsubscribe = null;
        removeCallbacks(update);
        super.onDetachedFromWindow();
    }

    private void render() {
        removeCallbacks(update);
        removeAllViews();
        if (!channel.current()) return;
        List<StudioInbox.Device> active = new ArrayList<>();
        for (StudioInbox.Device d : channel.devices()) if (channel.readable(d)) active.add(d);
        active.sort(Comparator.comparing((StudioInbox.Device d) -> d.platform).thenComparing(d -> d.id));
        List<String> peers = new ArrayList<>();
        long expires = Long.MAX_VALUE;
        for (StudioInbox.Device device : active) {
            peers.add(device.peer);
            if (device.active()) expires = Math.min(expires, device.expires);
            int samePlatform = 0, number = 1, sameName = 0, suffix = 1;
            for (StudioInbox.Device other : active) {
                if (other.platform.equals(device.platform)) {
                    samePlatform++;
                    if (other.id.compareTo(device.id) < 0) number++;
                }
                if (other.name.equals(device.name)) {
                    sameName++;
                    if (other.id.compareTo(device.id) < 0) suffix++;
                }
            }
            String label = owner + " · " + device.name.trim() + (sameName > 1 ? " (" + suffix + ")" : "");
            addDevice(device, label, samePlatform > 1 ? number : 0);
        }
        if (expires != Long.MAX_VALUE) postDelayed(update, Math.max(1, expires - System.currentTimeMillis()));
        if (!peers.equals(knownPeers)) {
            knownPeers.clear();
            knownPeers.addAll(peers);
            friendsChanged.run();
        }
        if (channel.error() != null) {
            TextView retry = MaiChatTheme.text(getContext(), "重新加载设备", MaiChatTypographyTokens.Role.DETAIL,
                MaiChatTheme.SECONDARY);
            retry.setGravity(Gravity.CENTER);
            retry.setOnClickListener(v -> channel.refresh());
            addView(retry, -1, dp(44));
        }
    }

    private void addDevice(StudioInbox.Device device, String label, int number) {
        LinearLayout row = new LinearLayout(getContext());
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(16), 0, dp(16), 0);
        row.setOnClickListener(v -> {
            if (channel.error() != null) channel.refresh();
            else if (channel.current() && channel.readable(device)) open.accept(device);
        });
        row.addView(avatar(device.platform, number), dp(40), dp(40));
        TextView title = MaiChatTheme.text(getContext(), label, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        title.setPadding(dp(12), 0, dp(12), 0);
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        row.addView(title, new LayoutParams(0, -2, 1));
        int unread = 0;
        for (StudioInbox.Room room : device.rooms.values()) unread += room.unread;
        if (unread > 0) {
            TextView badge = MaiChatTheme.label(getContext(), String.valueOf(unread),
                MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            badge.setPadding(0, 0, dp(8), 0);
            row.addView(badge);
        }
        ImageView arrow = new ImageView(getContext());
        arrow.setImageResource(R.drawable.ic_ai_menu_chevron);
        arrow.setColorFilter(MaiChatTheme.SECONDARY);
        arrow.setAlpha(.45f);
        row.addView(arrow, dp(14), dp(14));
        addView(row, -1, dp(60));
        View rule = new View(getContext());
        rule.setBackgroundColor(MaiChatTheme.BORDER);
        rule.setAlpha(.65f);
        LayoutParams line = new LayoutParams(-1, Math.max(1, dp(.5f)));
        line.setMargins(dp(68), -line.height, dp(38), 0);
        addView(rule, line);
    }

    private View avatar(String platform, int number) {
        int[] colors = "windows".equals(platform) ? new int[]{0xff17abff, 0xff054fdb}
            : "mac".equals(platform) ? new int[]{0xff666e82, 0xff1a1f2b} : new int[]{0xff1aad96, 0xff055959};
        FrameLayout box = new FrameLayout(getContext());
        GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.TL_BR, colors);
        bg.setCornerRadius(dp(10));
        box.setBackground(bg);
        ImageView glyph = new ImageView(getContext());
        glyph.setImageResource(R.drawable.ic_nav_remote);
        glyph.setColorFilter(Color.WHITE);
        glyph.setContentDescription(platform);
        box.addView(glyph, new FrameLayout.LayoutParams(dp(24), dp(24), Gravity.CENTER));
        if (number > 0) {
            TextView index = MaiChatTheme.label(getContext(), String.valueOf(number),
                MaiChatTypographyTokens.Role.METADATA, colors[1]);
            index.setGravity(Gravity.CENTER);
            index.setBackground(MaiChatTheme.bordered(Color.WHITE, colors[0], 8, getContext()));
            box.addView(index, new FrameLayout.LayoutParams(dp(16), dp(16), Gravity.BOTTOM | Gravity.END));
        }
        return box;
    }

    private int dp(float value) { return MaiChatTheme.dp(getContext(), value); }
}
