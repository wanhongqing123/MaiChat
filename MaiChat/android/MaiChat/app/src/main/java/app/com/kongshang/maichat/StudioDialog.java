package com.kongshang.maichat;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.net.Uri;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.EditText;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import androidx.core.content.FileProvider;
import java.util.TreeSet;

// Phone-only presentation for the session-owned inbox. Keep draft and focus stable
// while SDK receipts arrive; a picker result is valid only for the originating room.
final class StudioDialog extends Dialog {
    static final int PICK_FILE = 1191, PICK_PHOTO = 1192, SAVE_FILE = 1193;
    private final Activity host;
    private final StudioChannel channel;
    private final LinearLayout rows, composer;
    private final TextView title, refresh, selected, send;
    private final EditText editor;
    private final ScrollView scroll;
    private StudioInbox.Device device;
    private boolean fromContacts;
    private StudioInbox.Room room, pickerRoom;
    private StudioFiles draft, exporting;
    private boolean picking;
    private final Runnable expire = this::refreshView;

    StudioDialog(Activity host, StudioChannel channel) {
        super(host, android.R.style.Theme_Material_Light_NoActionBar);
        this.host = host;
        this.channel = channel;
        LinearLayout page = column();
        page.setBackgroundColor(MaiChatTheme.PANEL);
        LinearLayout bar = new LinearLayout(host);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.addView(action("返回", this::onBackPressed), new LinearLayout.LayoutParams(dp(72), -1));
        title = label("", true);
        title.setSingleLine(true);
        title.setGravity(Gravity.CENTER);
        bar.addView(title, new LinearLayout.LayoutParams(0, -1, 1));
        refresh = action("刷新", () -> {
            if (device == null || !device.active()) { leaveRoom(); device = null; channel.refresh(); }
            else channel.list(device);
        });
        bar.addView(refresh, new LinearLayout.LayoutParams(dp(72), -1));
        page.addView(bar, -1, dp(54));
        separator(page);
        scroll = new ScrollView(host);
        rows = column();
        scroll.addView(rows, -1, -2);
        page.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        composer = column();
        separator(composer);
        selected = action("", () -> { clearFile(); refreshView(); });
        composer.addView(selected, -1, -2);
        LinearLayout controls = new LinearLayout(host);
        controls.setPadding(dp(10), dp(8), dp(10), dp(8));
        controls.setGravity(Gravity.CENTER_VERTICAL);
        ImageButton plus = new ImageButton(host);
        plus.setImageResource(R.drawable.ic_ui_plus);
        plus.setImageTintList(ColorStateList.valueOf(MaiChatTheme.TEXT));
        plus.setBackgroundColor(MaiChatTheme.PANEL);
        plus.setContentDescription("添加附件");
        plus.setOnClickListener(v -> new AlertDialog.Builder(host)
            .setItems(new String[]{"选择图片", "选择文件"}, (dialog,index) ->
                pick(index == 0 ? PICK_PHOTO : PICK_FILE, null)).show());
        controls.addView(plus, dp(44), dp(44));
        editor = MaiChatTypography.input(host);
        editor.setHint("输入任务");
        editor.setMaxLines(5);
        editor.setMinHeight(dp(44));
        editor.setTextColor(MaiChatTheme.TEXT);
        editor.setHintTextColor(MaiChatTheme.SECONDARY);
        editor.setPadding(dp(12), dp(8), dp(12), dp(8));
        editor.setBackground(MaiChatTheme.rounded(MaiChatTheme.GROUPED_PAGE, 12, host));
        controls.addView(editor, new LinearLayout.LayoutParams(0, -2, 1));
        send = action("发送", this::submit);
        controls.addView(send, dp(60), dp(44));
        composer.addView(controls, -1, -2);
        page.addView(composer, -1, -2);
        setContentView(page);
        Window window = getWindow();
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        window.setStatusBarColor(MaiChatTheme.PANEL);
        window.setNavigationBarColor(MaiChatTheme.PANEL);
        if (!MaiChatTheme.isDark()) window.getDecorView().setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
    }

    void showDevice(StudioInbox.Device selectedDevice) {
        if (!channel.current() || !channel.inbox.current(selectedDevice)) return;
        fromContacts = true;
        device = selectedDevice;
        show();
    }

    @Override public void show() {
        super.show();
        channel.changed = this::refreshView;
        if (fromContacts) channel.list(device);
        else channel.refresh();
        refreshView();
    }

    @Override public void dismiss() {
        channel.changed = null;
        rows.removeCallbacks(expire);
        leaveRoom();
        super.dismiss();
    }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (isShowing() && channel.current()) channel.inbox.reading(focused ? room : null);
    }

    private void clearFile() {
        if (draft != null) draft.remove();
        draft = null;
    }
    private void leaveRoom() {
        clearFile();
        editor.setText("");
        room = null;
        channel.inbox.reading(null);
    }
    @Override public void onBackPressed() {
        if (room != null) leaveRoom();
        else if (device != null && !fromContacts) device = null;
        else { dismiss(); return; }
        refreshView();
    }

    private void refreshView() {
        if (!isShowing()) return;
        if (!channel.current()) { dismiss(); return; }
        rows.removeCallbacks(expire);
        boolean follow = !scroll.canScrollVertically(1);
        rows.removeAllViews();
        boolean current = channel.inbox.current(device);
        refresh.setVisibility(room == null || !current ? View.VISIBLE : View.INVISIBLE);
        refresh.setEnabled(!channel.loading && (!current || device.listing == null));
        composer.setVisibility(room != null && current ? View.VISIBLE : View.GONE);
        selected.setVisibility(draft == null ? View.GONE : View.VISIBLE);
        if (draft != null) selected.setText(draft.info.name + "  ×");
        send.setEnabled(!picking && current && room != null && device.sessions.containsKey(room.id));
        if (device == null) {
            title.setText("MaiStudio");
            if (channel.loading) note("正在加载设备…");
            else if (channel.error != null) note(channel.error);
            else {
                for (StudioInbox.Device peer : channel.inbox.devices.values()) {
                    if (!peer.active()) continue;
                    int count = 0;
                    for (StudioInbox.Room item : peer.rooms.values()) count += item.unread;
                    entry(peer.name, peer.platform, count, () -> {
                        device = peer;
                        channel.list(peer);
                        refreshView();
                    });
                }
                if (rows.getChildCount() == 0) note("请用扫一扫登录电脑上的 MaiStudio，登录后刷新。");
            }
            return;
        }
        title.setText(device.name);
        if (!current) { note("设备授权已过期，请重新扫码。"); return; }
        rows.postDelayed(expire, Math.max(1L, device.expires - System.currentTimeMillis()));
        if (room == null) {
            if (device.listing != null) note("正在加载会话…");
            if (device.error != null) note(device.error);
            TreeSet<String> ids = new TreeSet<>(device.sessions.keySet());
            // A standalone share can arrive before the desktop returns its catalog.
            for (StudioInbox.Room existing : device.rooms.values())
                if (!existing.turns.isEmpty() || !existing.pendingFiles.isEmpty()) ids.add(existing.id);
            if (ids.isEmpty() && device.listing == null && device.error == null) note("请先在电脑上新建会话。");
            for (String id : ids) {
                StudioInbox.Room r = device.room(id);
                entry(device.sessions.getOrDefault(id, id), "", r.unread, () -> {
                    room = r;
                    channel.inbox.reading(r);
                    refreshView();
                    bottom();
                });
            }
            return;
        }
        title.setText(device.sessions.getOrDefault(room.id, room.id));
        for (StudioInbox.Turn turn : room.turns) {
            if (turn.input != null) {
                TextView body = label(turn.input.text, true);
                body.setGravity(Gravity.END);
                body.setTextIsSelectable(true);
                rows.addView(body, -1, -2);
                if (turn.upload != null) original(turn.upload);
            }
            note(turn.status);
            if (turn.response != null) {
                TextView answer = label(turn.response, true);
                answer.setTextIsSelectable(true);
                rows.addView(answer, -1, -2);
            }
            for (StudioInbox.Shared share : turn.files) {
                rows.addView(label(share.frame.text, true), -1, -2);
                if (share.local != null) original(share.local);
                else if (share.error != null)
                    rows.addView(action("重新下载 " + share.frame.file.name, () -> channel.fetch(device, share)), -1, -2);
                else note("正在下载 " + share.frame.file.name);
            }
            separator(rows);
        }
        for (String name : room.pendingFiles.values()) note("附件下载未完成，将自动重试：" + name);
        if (!device.sessions.containsKey(room.id)) note("当前目录未包含此会话，请返回刷新。");
        if (follow) bottom();
    }

    private void submit() {
        if (!send.isEnabled()) return;
        try {
            channel.submit(device, room, editor.getText().toString(), draft);
            draft = null;
            editor.setText("");
            refreshView();
            bottom();
        } catch (Exception error) { toast(error.getMessage()); }
    }
    private void bottom() { scroll.post(() -> scroll.fullScroll(View.FOCUS_DOWN)); }

    private void pick(int code, StudioFiles file) {
        if (room == null || picking || !channel.current() || !channel.inbox.current(device)) return;
        Intent intent = new Intent(file == null ? Intent.ACTION_OPEN_DOCUMENT : Intent.ACTION_CREATE_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType(code == PICK_PHOTO ? "image/*" :
                file == null ? "*/*" : "application/octet-stream");
        if (file != null) intent.putExtra(Intent.EXTRA_TITLE, file.info.name);
        pickerRoom = room;
        exporting = file;
        picking = true;
        try { host.startActivityForResult(intent, code); }
        catch (RuntimeException unavailable) { picking = false; toast("无法打开文件选择器"); }
        refreshView();
    }

    void picked(int code, Uri uri) {
        StudioInbox.Room origin = pickerRoom;
        StudioFiles file = exporting;
        exporting = null;
        pickerRoom = null;
        if (!picking || origin == null) return;
        if (uri == null || room != origin || !channel.current() || !channel.inbox.current(device)) {
            picking = false;
            refreshView();
            return;
        }
        channel.io.execute(() -> {
            StudioFiles imported = null;
            boolean ok = false;
            try {
                if (code == SAVE_FILE && file != null) file.export(host.getContentResolver(), uri);
                else if (code == PICK_FILE || code == PICK_PHOTO)
                    imported = StudioFiles.pick(channel.folder, host.getContentResolver(), uri, code == PICK_PHOTO);
                else throw new java.io.IOException("选择器类型不匹配");
                ok = true;
            } catch (Exception ignored) {}
            StudioFiles value = imported;
            boolean success = ok;
            host.runOnUiThread(() -> {
                picking = false;
                if (!isShowing() || room != origin || !channel.current() || !channel.inbox.current(device)) {
                    if (value != null) value.remove();
                    return;
                }
                if (!success) toast("附件处理失败，请检查格式和大小（最多 20 MiB）");
                else if (value != null) { clearFile(); draft = value; }
                else toast("已保存");
                refreshView();
            });
        });
    }

    private void original(StudioFiles file) {
        LinearLayout row = new LinearLayout(host);
        row.addView(action(file.info.name, () -> {
            if (!channel.current() || !channel.inbox.current(device)) return;
            try {
                Uri uri = FileProvider.getUriForFile(host, host.getPackageName() + ".files", file.original);
                host.startActivity(new Intent(Intent.ACTION_VIEW)
                    .setDataAndType(uri, host.getContentResolver().getType(uri))
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
            } catch (RuntimeException unavailable) { toast("无法预览，请先保存到文件"); }
        }), new LinearLayout.LayoutParams(0,-2,1));
        row.addView(action("保存", () -> pick(SAVE_FILE, file)), dp(64), -2);
        rows.addView(row, -1, -2);
    }

    private void entry(String name, String detail, int unread, Runnable tap) {
        LinearLayout row = column();
        row.addView(label(name + (unread > 0 ? "  (" + unread + ")" : ""), true));
        if (!detail.isEmpty()) row.addView(label(detail, false));
        row.setOnClickListener(v -> tap.run());
        rows.addView(row,-1,-2);
        separator(rows);
    }
    private LinearLayout column() {
        LinearLayout layout = new LinearLayout(host);
        layout.setOrientation(LinearLayout.VERTICAL);
        return layout;
    }
    private TextView label(String value, boolean primary) {
        TextView view = MaiChatTheme.text(host, value, primary ? MaiChatTypographyTokens.Role.BODY :
            MaiChatTypographyTokens.Role.DETAIL, primary ? MaiChatTheme.TEXT : MaiChatTheme.SECONDARY);
        view.setPadding(dp(14),dp(primary ? 12 : 6),dp(14),dp(primary ? 12 : 6));
        return view;
    }
    private TextView action(String value, Runnable handler) {
        TextView button = label(value, true);
        button.setTextColor(MaiChatTheme.ACCENT);
        button.setGravity(Gravity.CENTER);
        button.setMinHeight(dp(44));
        button.setOnClickListener(v -> handler.run());
        return button;
    }
    private void note(String message) { rows.addView(label(message,false), -1, -2); }
    private void separator(LinearLayout parent) {
        View line = new View(host);
        line.setBackgroundColor(MaiChatTheme.BORDER);
        parent.addView(line, -1, Math.max(1,dp(.5f)));
    }
    private int dp(float value) { return Math.round(value * host.getResources().getDisplayMetrics().density); }
    private void toast(String message) { Toast.makeText(host, message, Toast.LENGTH_SHORT).show(); }
}
