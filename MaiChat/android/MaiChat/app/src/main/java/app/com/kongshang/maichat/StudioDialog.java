package com.kongshang.maichat;

import android.app.Activity;
import android.app.Dialog;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.Uri;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import java.io.File;
import android.view.inputmethod.InputMethodManager;
import android.content.Context;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import androidx.core.content.FileProvider;
import java.util.TreeSet;

// Phone-only presentation for the session-owned inbox. Keep draft and focus stable
// while SDK receipts arrive; a picker result is valid only for the originating room.
final class StudioDialog extends Dialog {
    static final int PICK_FILE = 1191, PICK_PHOTO = 1192, SAVE_FILE = 1193, CAPTURE = 1194;
    private final Activity host;
    private final WorkstationChannel channel;
    private Runnable unsubscribe;
    // Details belong to this open card only, never to the persisted turn.
    StudioToolDetail detail;
    private final Runnable detailTimeout = () -> finishDetail(detail, StudioToolDetail.Result.retry());

    void forgetDetail() {
        rows.removeCallbacks(detailTimeout);
        if (detail != null) {
            detail.canceled = true;
            detail.result = null;
        }
        detail = null;
    }

    void requestDetail(StudioToolDetail request) {
        if (!live(request.room) || !request.visible(device, room)) return;
        forgetDetail();
        detail = request;
        refreshView();
        rows.postDelayed(detailTimeout, StudioToolDetail.TIMEOUT_MS);
        channel.detail(request, result -> finishDetail(request, result));
    }

    private void finishDetail(StudioToolDetail request, StudioToolDetail.Result result) {
        if (request == null || request != detail || request.result != null) return;
        rows.removeCallbacks(detailTimeout);
        if (!live(request.room) || !request.visible(device, room)) {
            forgetDetail();
            return;
        }
        request.result = result;
        refreshView();
    }

    private final LinearLayout rows, composer;
    private final TextView title, refresh, selected, send;
    private final GrowingMessageEditText editor;
    private final LinearLayout attachment, controls;
    private final ChatChrome chrome;
    private final View panel;
    private final VoiceHoldView hold;
    private boolean voiceMode, direct;
    private File camera;
    private String audio = "";
    private volatile long recordingId;
    private boolean recording;
    private VoiceTranscriptionOverlay overlay;
    private VoiceTranscriptionResult transcript;
    private final VoiceRecordingController recorder;
    private final VoicePlaybackController playback;
    private final ScrollView scroll;
    private StudioInbox.Device device;
    private boolean fromContacts;
    private volatile StudioInbox.Room room;
    private StudioInbox.Room pickerRoom;
    private StudioFiles draft, exporting;
    private boolean picking;
    private final Runnable expire = this::refreshView;
    private StudioInbox.Room displayedRoom;
    private long displayedRevision;
    private String displayedNotice;

    StudioDialog(Activity host, WorkstationChannel channel) {
        super(host, android.R.style.Theme_Material_Light_NoActionBar);
        this.host = host;
        this.channel = channel;
        LinearLayout page = column();
        page.setBackgroundColor(MaiChatTheme.PANEL);
        chrome = new ChatChrome(host);
        recorder = host instanceof MainActivity ? ((MainActivity)host).chatRecorder() : null;
        playback = host instanceof MainActivity ? ((MainActivity)host).chatPlayback() : null;
        title = chrome.chatTitle("");
        LinearLayout bar = chrome.chatHeader(title, this::onBackPressed);
        refresh = action("刷新", () -> {
            if (device == null || !device.active()) { leaveRoom(); device = null; channel.refresh(); }
            else channel.listSessions(device);
        });
        refresh.setPadding(0, 0, 0, 0);
        bar.addView(refresh, new LinearLayout.LayoutParams(dp(44), -1));
        page.addView(bar, -1, dp(54));
        scroll = new ScrollView(host);
        rows = column();
        scroll.addView(rows, -1, -2);
        page.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        composer = column();
        composer.setBackground(chrome.barSurface(true));
        composer.setPadding(dp(12), dp(10), dp(12), dp(14));
        selected = action("", () -> { clearFile(); refreshView(); });
        attachment = new LinearLayout(host);
        attachment.addView(selected, new LinearLayout.LayoutParams(0, -2, 1));
        send = action("发送", this::submit);
        attachment.addView(send, dp(64), dp(44));
        composer.addView(attachment, -1, -2);

        editor = chrome.chatEditor("");
        editor.setOnEditorActionListener((v, action, event) -> {
            if (!GrowingMessageEditText.isSendAction(editor, action, event)) return false;
            submit();
            return true;
        });
        editor.addTextChangedListener(new android.text.TextWatcher() {
            public void beforeTextChanged(CharSequence s, int start, int count, int after) { }
            public void onTextChanged(CharSequence s, int start, int before, int count) { }
            public void afterTextChanged(android.text.Editable text) {
                if (room != null) room.draft = text.toString();
                if (recording) cancelMic();
            }
        });
        controls = new LinearLayout(host);
        controls.setGravity(Gravity.BOTTOM);
        composer.addView(controls, -1, -2);
        panel = MaiIMAttachmentPanel.create(host, action -> {
            panelVisible(false);
            switch (action) {
                case ALBUM: pick(PICK_PHOTO, null); break;
                case CAMERA: camera(); break;
                case FILE: pick(PICK_FILE, null); break;
                case VOICE_INPUT: mode(true); break;
                default: break;
            }
        });
        panelVisible(false);
        composer.addView(panel, -1, -2);
        hold = new VoiceHoldView(host, new VoiceHoldView.Listener() {
            public boolean start(VoiceHoldView view) { return begin(false, 0, 0); }
            public void release(VoiceHoldView.Action action) {
                if (action == VoiceHoldView.Action.CANCEL) cancelMic();
                else releaseMic(action == VoiceHoldView.Action.DRAFT
                    ? VoiceTranscriptionOverlay.Action.EDIT : VoiceTranscriptionOverlay.Action.SEND);
            }
        });
        ComposerVoiceInput.attach(editor, new ComposerVoiceInput.Listener() {
            public void touched() { panelVisible(false); }
            public boolean start(float x, float y) { return begin(true, x, y); }
            public void move(float x, float y) { if (overlay != null) overlay.move(x, y); }
            public void finish(float x, float y, boolean cancel) {
                if (overlay != null) releaseMic(cancel ? VoiceTranscriptionOverlay.Action.CANCEL : overlay.move(x, y));
            }
            public void detached() { if (overlay != null) cancelMic(); }
        });
        mode(false);
        page.addView(composer, -1, -2);
        setContentView(page);
        Window window = getWindow();
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        window.setStatusBarColor(MaiChatTheme.PANEL);
        window.setNavigationBarColor(MaiChatTheme.PANEL);
        if (!MaiChatTheme.isDark()) window.getDecorView().setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
    }

    private void mode(boolean voice) {
        cancelMic();
        panelVisible(false);
        voiceMode = voice;
        controls.removeAllViews();
        View toggle = chrome.voiceModeButton(voice);
        toggle.setOnClickListener(v -> {
            mode(!voiceMode);
            if (!voiceMode) focusEditor();
        });
        controls.addView(toggle, dp(44), dp(44));
        LinearLayout.LayoutParams layout = new LinearLayout.LayoutParams(0, voice ? dp(44) : -2, 1);
        layout.setMargins(dp(4), 0, dp(4), 0);
        controls.addView(voice ? hold : editor, layout);
        View plus = chrome.attachmentToggle();
        plus.setOnClickListener(v -> panelVisible(panel.getVisibility() != View.VISIBLE));
        controls.addView(plus, dp(44), dp(44));
        if (voice) hideKeyboard();
    }

    private void hideKeyboard() {
        ((InputMethodManager)host.getSystemService(Context.INPUT_METHOD_SERVICE))
            .hideSoftInputFromWindow(editor.getWindowToken(), 0);
    }
    private void focusEditor() {
        editor.requestFocus();
        editor.setSelection(editor.length());
        editor.post(() -> {
            if (live(room) && editor.hasFocus()) ((InputMethodManager)host.getSystemService(Context.INPUT_METHOD_SERVICE))
                .showSoftInput(editor, InputMethodManager.SHOW_IMPLICIT);
        });
    }
    private void panelVisible(boolean visible) {
        if (visible) { cancelMic(); hideKeyboard(); }
        panel.setVisibility(visible ? View.VISIBLE : View.GONE);
    }

    void showRoom(StudioInbox.Device device, StudioInbox.Room selected) {
        if (!channel.readable(device) || device.rooms.get(selected.id) != selected) return;
        direct = true;
        this.device = device;
        fromContacts = true;
        enter(selected);
        show();
        bottom();
    }

    private void enter(StudioInbox.Room selected) {
        forgetDetail();
        room = selected;
        draft = selected.attachment;
        editor.setText(selected.draft);
        editor.setSelection(editor.length());
        channel.reading(selected);
    }

    void showDevice(StudioInbox.Device selectedDevice) {
        if (!channel.current() || !channel.readable(selectedDevice)) return;
        fromContacts = true;
        device = selectedDevice;
        show();
    }

    @Override public void show() {
        super.show();
        if (unsubscribe == null) unsubscribe = channel.subscribe(() -> refreshView(true));
        if (fromContacts) { if (channel.current(device)) channel.listSessions(device); }
        else channel.refresh();
        refreshView();
    }

    @Override public void dismiss() {
        if (unsubscribe != null) unsubscribe.run();
        unsubscribe = null;
        rows.removeCallbacks(expire);
        leaveRoom();
        super.dismiss();
    }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (isShowing() && channel.current()) channel.reading(focused ? room : null);
    }

    private void clearFile() {
        if (room != null) room.attachment = null;
        if (draft != null) draft.remove();
        draft = null;
    }
    private void leaveRoom() {
        forgetDetail();
        cancelMic();
        if (playback != null && !audio.isEmpty()) playback.stopOwner(audio);
        audio = "";
        hideKeyboard();
        room = null;
        displayedRoom = null;
        draft = null;
        editor.setText("");
        mode(false);
        channel.reading(null);
    }
    @Override public void onBackPressed() {
        if (panel.getVisibility() == View.VISIBLE) { panelVisible(false); return; }
        if (direct) { dismiss(); return; }
        if (room != null) leaveRoom();
        else if (device != null && !fromContacts) device = null;
        else { dismiss(); return; }
        refreshView();
    }

    void refreshView() { refreshView(false); }

    // A channel notification is global. Always recheck identity, expiry and send permission,
    // but retain the open conversation when only a directory or another room changed.
    private void refreshView(boolean fromChannel) {
        if (!isShowing()) return;
        if (!channel.current()) { dismiss(); return; }
        rows.removeCallbacks(expire);
        boolean follow = !scroll.canScrollVertically(1);
        boolean current = channel.current(device);
        if (detail != null && (!current || !detail.visible(device, room))) forgetDetail();
        refresh.setVisibility(room == null || !current ? View.VISIBLE : View.INVISIBLE);
        refresh.setEnabled(!channel.loading() && (!current || device.listing == null));
        composer.setVisibility(room != null && current ? View.VISIBLE : View.GONE);
        attachment.setVisibility(draft == null ? View.GONE : View.VISIBLE);
        String attachmentLabel = draft == null ? "" : draft.info.name + "  ×";
        if (!attachmentLabel.contentEquals(selected.getText())) selected.setText(attachmentLabel);
        send.setEnabled(!picking && current && room != null && device.sessions.containsKey(room.id));
        if (room == null || !channel.readable(device)) {
            rows.removeAllViews();
            rows.setPadding(0, 0, 0, 0);
            displayedRoom = null;
        }
        if (device == null) {
            title.setText("MaiStudio");
            if (channel.loading() && channel.devices().isEmpty()) note("正在加载设备…");
            else if (channel.error() != null && channel.devices().isEmpty()) note(channel.error());
            else {
                for (StudioInbox.Device peer : channel.devices()) {
                    if (!channel.readable(peer)) continue;
                    int count = 0;
                    for (StudioInbox.Room item : peer.rooms.values()) count += item.unread;
                    entry(peer.name, peer.platform, count, () -> {
                        device = peer;
                        channel.listSessions(peer);
                        refreshView();
                    });
                }
                if (rows.getChildCount() == 0) note("请用扫一扫登录电脑上的 MaiStudio，登录后刷新。");
            }
            return;
        }
        String label = room == null ? device.name : device.conversationTitle(room.id);
        if (!label.contentEquals(title.getText())) title.setText(label);
        if (!channel.readable(device)) { leaveRoom(); note("设备授权已过期，请重新扫码。"); return; }
        if (current) {
            long deadline = device.expires;
            if (room != null) for (StudioInbox.Turn turn : room.turns) {
                StudioApproval p = turn.approval;
                if (p != null && p.active()) deadline = Math.min(deadline, p.expires);
            }
            rows.postDelayed(expire, Math.max(1L, deadline - System.currentTimeMillis()));
        }
        if (room == null) {
            TreeSet<String> ids = new TreeSet<>(device.sessions.keySet());
            // A standalone share can arrive before the desktop returns its catalog.
            for (StudioInbox.Room existing : device.rooms.values())
                if (!existing.turns.isEmpty() || !existing.history.isEmpty() || !existing.pendingFiles.isEmpty()) ids.add(existing.id);
            if (ids.isEmpty()) note(device.listing != null ? "正在加载会话…"
                : device.error != null ? device.error : "请先在电脑上新建会话。");
            for (String id : ids) {
                StudioInbox.Room r = device.room(id);
                entry(device.displayTitle(id), "", r.unread, () -> {
                    enter(r);
                    refreshView();
                    bottom();
                });
            }
            String grant = channel.persistentGrant(device);
            if (grant != null) {
                StudioInbox.Device original = device;
                rows.addView(action("退出这台电脑的 MaiStudio", () -> new AlertDialog.Builder(host)
                    .setTitle("退出这台电脑的 MaiStudio？")
                    .setMessage("电脑需重新扫码登录。此授权下的云端回复将不再显示。")
                    .setNegativeButton("取消", null)
                    .setPositiveButton("退出登录", (dialog, which) -> channel.revoke(original,grant,ok -> {
                        if (!isShowing() || original != device) return;
                        if (ok) dismiss(); else toast("退出失败，请刷新后重试");
                    })).show()), -1, -2);
            }
            return;
        }
        String notice = !current ? "MaiStudio 离线，仅显示历史回复。"
            : device.sessions.containsKey(room.id) ? null
            : device.listing != null ? "正在加载会话…"
            : device.error != null ? device.error : "当前目录未包含此会话，请返回刷新。";
        if (fromChannel && displayedRoom == room && displayedRevision == room.timelineRevision
                && java.util.Objects.equals(displayedNotice, notice)) return;
        displayedRoom = room;
        displayedRevision = room.timelineRevision;
        displayedNotice = notice;
        rows.removeAllViews();
        rows.setPadding(dp(12), 0, dp(12), 0);
        for (StudioTimeline.Row row : StudioTimeline.rows(room)) {
            StudioInbox.Turn turn = row.turn;
            switch (row.kind) {
                case INPUT:
                    message(turn.input.id, StudioRecent.caption(turn.input), turn.upload, true,
                        turn.created, StudioRecent.seconds(turn.input), "发送失败".equals(turn.status));
                    break;
                case STEP:
                    StudioCommentary.Paragraph step = row.steps.get(0);
                    if (step.tool != null && step.tool.file != null) {
                        fileChange(turn, step);
                        break;
                    }
                    // File cards already have their own outline and spacing.
                    if (rows.getChildCount() > 0) separator(rows);
                    StudioMessages actions = new StudioMessages(this, room, turn.input.id, null, playback);
                    rows.addView(actions.renderSteps(device, row), -1, -2);
                    break;
                case RESPONSE:
                    message(turn.responseId, turn.visibleResponse(), null, false, turn.answered, 0, "失败".equals(turn.status));
                    break;
                case FILE:
                    StudioInbox.Shared share = row.file;
                    if (share.local != null)
                        message(share.frame.id, StudioRecent.caption(share.frame), share.local, false,
                            share.created, StudioRecent.seconds(share.frame), false);
                    else if (share.error != null)
                        rows.addView(action("重新下载 " + share.frame.file.name, () -> channel.download(device, share)), -1, -2);
                    else note("正在下载 " + share.frame.file.name);
                    break;
            }
        }
        // Live prompts belong to the original turn, not the merged history
        // projection. Keep long commands in the existing scrollable content.
        if (current) for (StudioInbox.Turn turn : room.turns) {
            StudioApproval p = turn.approval;
            if (p != null && p.active()) approval(room, p);
        }
        MessageActivityPresentation activity = current ? StudioMessages.activity(device, room) : null;
        if (activity != null) rows.addView(new ActivityBubbleView(host, activity), -1, -2);
        for (String name : room.pendingFiles.values()) note("附件下载未完成，将自动重试：" + name);
        // A title snapshot can precede the live list that authorizes sending.
        if (notice != null) note(notice);
        if (follow) bottom();
    }

    // Keep disclosure in the authorized room, independently of list rebuilds
    // and the separate single-command overlay. Never resolve a path locally.
    private void fileChange(StudioInbox.Turn turn, StudioCommentary.Paragraph step) {
        StudioInbox.Room target = room;
        String key = turn.turnId()+"/"+step.key;
        boolean expanded = target.openFiles.contains(key);
        boolean readable = live(target) && StudioToolDetail.allowed(device,step);
        LinearLayout.LayoutParams cardLayout = new LinearLayout.LayoutParams(-1,-2);
        cardLayout.setMargins(0,dp(5),0,dp(5));
        rows.addView(new StudioFileCard(host, step, expanded, readable, () -> {
            if (!readableRoom(target)) return;
            if (!target.openFiles.remove(key)) {
                target.openFiles.add(key);
                if (readable && !step.reading && step.received == null) {
                    step.reading = true;
                    StudioToolDetail request = new StudioToolDetail(device,target,turn,step,key);
                    channel.detail(request, result -> {
                        step.reading = false;
                        if (!live(target) || device != request.device) return;
                        if (result.available()) step.received = result;
                        refreshView();
                    });
                }
            }
            refreshView();
        }), cardLayout);
    }

    private void approval(StudioInbox.Room target, StudioApproval prompt) {
        LinearLayout card = column();
        card.setBackground(MaiChatTheme.rounded(MaiChatTheme.GROUPED_PAGE, 12, host));
        card.addView(label(prompt.feedback.isEmpty() ? "命令审批" : prompt.feedback, true));
        // Render literal selectable text, including whitespace and markup.
        TextView command = label(prompt.command, true);
        command.setTypeface(android.graphics.Typeface.MONOSPACE);
        command.setTextIsSelectable(true);
        command.setBackgroundColor(MaiChatTheme.PANEL);
        card.addView(command, -1, -2);
        if (!prompt.cwd.isEmpty()) card.addView(label(prompt.cwd, false));
        if (!prompt.reason.isEmpty()) card.addView(label(prompt.reason, false));
        separator(card);
        LinearLayout actions = new LinearLayout(host);
        for (boolean allow : new boolean[]{false, true}) {
            TextView button = action(allow ? "允许一次" : "拒绝", () -> {
                if (!live(target) || !prompt.active() || prompt.submitted || prompt.device != device) return;
                try { channel.decide(target, prompt, allow); }
                catch (Exception failure) { toast("审批未发送，请确认电脑在线后重试"); }
            });
            button.setEnabled(!prompt.submitted);
            if (!button.isEnabled()) button.setTextColor(MaiChatTheme.SECONDARY);
            actions.addView(button, new LinearLayout.LayoutParams(0, -2, 1));
        }
        card.addView(actions, -1, -2);
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, -2);
        params.setMargins(0, dp(10), 0, dp(10));
        rows.addView(card, params);
    }

    private void submit() {
        if (!send.isEnabled() || !live(room) || recording || draft == null && editor.getText().toString().trim().isEmpty()) return;
        try {
            channel.send(device, room, editor.getText().toString(), draft);
            room.attachment = null;
            draft = null;
            editor.setText("");
            refreshView();
            bottom();
        } catch (Exception error) { toast(error.getMessage()); }
    }
    private void bottom() { scroll.post(() -> scroll.fullScroll(View.FOCUS_DOWN)); }

    boolean live(StudioInbox.Room expected) {
        return expected != null && isShowing() && room == expected && channel.current(device)
            && device.rooms.get(expected.id) == expected;
    }
    // Read-only history may play an already verified original. Recording,
    // sending and new detail requests must still pass live().
    boolean readableRoom(StudioInbox.Room expected) {
        return expected != null && isShowing() && room == expected && channel.readable(device)
            && device.rooms.get(expected.id) == expected;
    }
    boolean audioCurrent(StudioInbox.Room expected) {
        return room == expected && channel.current() && device != null && (device.active() || device.expires == 0);
    }
    void play(String key, StudioFiles file, StudioInbox.Room expected) {
        audio = key;
        playback.toggle(key, file.original.getAbsolutePath(), () -> audioCurrent(expected),
            playing -> { if (readableRoom(expected)) refreshView(); },
            () -> { if (readableRoom(expected)) refreshView(); },
            error -> { if (readableRoom(expected)) toast(error); });
    }

    // Pin gesture, grant and draft to the original room before requesting
    // credentials. Never turn an empty/failed transcription into a voice send.
    private boolean begin(boolean realtime, float x, float y) {
        StudioInbox.Room target = room;
        if (!live(target) || !send.isEnabled() || recording || recorder == null || draft != null) return false;
        if (!((MainActivity)host).microphoneReady()) return false;
        if (playback != null) playback.stop();
        hideKeyboard();
        panelVisible(false);
        long token = ++recordingId;
        MaiChatAuthClient auth = MaiChatAuthClient.shared(host);
        transcript = new VoiceTranscriptionResult();
        if (realtime) overlay = new VoiceTranscriptionOverlay(host, false, x, y, this::releaseMic);
        recording = recorder.tryStart(new VoiceRecordingController.Completion() {
            private boolean current() { return token == recordingId && live(target); }
            @Override public void amplitude(int peak) { if (current()) hold.amplitude(peak); }
            @Override public void partial(String text) { if (current() && overlay != null) overlay.updateText(text); }
            @Override public void recognized(String text, File raw, int seconds) {
                raw.delete();
                if (!current()) return;
                VoiceTranscriptionOverlay.Action action = transcript.finalAction(text, true);
                finishUI();
                if (action == null) return;
                if (voiceMode) mode(false);
                String prefix = editor.getText().toString();
                editor.setText(prefix.isEmpty() ? text : prefix + "\n" + text);
                if (action == VoiceTranscriptionOverlay.Action.EDIT) focusEditor();
                else submit();
            }
            @Override public void finished(File raw, int seconds) {
                if (!current() || realtime || toDraft) {
                    raw.delete();
                    if (current()) failed();
                    return;
                }
                channel.prepareVoice(device, raw, seconds, voice -> {
                    if (!current()) { if (voice != null) voice.remove(); return; }
                    finishUI();
                    if (voice == null) { toast("录音处理失败"); return; }
                    try {
                        // The recording is the input. No transcription or reply instruction is implied.
                        channel.send(device, target, "", voice);
                        bottom();
                    } catch (Exception failure) {
                        voice.remove();
                        toast("语音发送失败");
                    }
                });
            }
            @Override public void failed() {
                if (!current()) return;
                finishUI();
                toast(realtime || toDraft ? "语音转文字失败，请重试" : "录音失败，请重试");
            }
        }, realtime ? auth::realtimeAsrTicket : null);
        if (!recording) { finishUI(); toast("麦克风正在使用"); return false; }
        toDraft = false;
        if (overlay != null) overlay.attachTo(getWindow().getDecorView());
        return true;
    }

    private boolean toDraft;
    private void releaseMic(VoiceTranscriptionOverlay.Action action) {
        if (!recording || transcript == null || !transcript.release(action)) return;
        if (action == VoiceTranscriptionOverlay.Action.CANCEL || !live(room)) { cancelMic(); return; }
        if (overlay != null) overlay.finishing(action);
        toDraft = overlay == null && action == VoiceTranscriptionOverlay.Action.EDIT;
        if (toDraft) {
            long token = recordingId;
            StudioInbox.Room target = room;
            recorder.finishAsDraft(MaiChatAuthClient.shared(host)::realtimeAsrTicket,
                () -> token == recordingId && audioCurrent(target));
        } else recorder.finish(false);
    }
    private void finishUI() {
        recording = false;
        if (transcript != null) transcript.invalidate();
        transcript = null;
        if (overlay != null) overlay.dismiss();
        overlay = null;
        hold.reset();
    }
    void cancelMic() {
        recordingId++;
        if (recording && recorder != null) recorder.finish(true);
        finishUI();
    }

    private StudioInbox.Room cameraRequest;
    void cameraPermission(boolean granted) {
        StudioInbox.Room target = cameraRequest;
        cameraRequest = null;
        if (granted && live(target)) camera();
    }
    private void camera() {
        if (!live(room) || picking) return;
        if (host.checkSelfPermission(android.Manifest.permission.CAMERA) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
            cameraRequest = room;
            host.requestPermissions(new String[]{android.Manifest.permission.CAMERA}, CAPTURE);
            return;
        }
        camera = new File(host.getCacheDir(), "studio-" + java.util.UUID.randomUUID() + ".jpg");
        pickerRoom = room;
        picking = true;
        try { host.startActivityForResult(ComposerCaptureActivity.intent(host, camera), CAPTURE); }
        catch (RuntimeException error) { captured(false, null); toast("无法启动拍摄"); }
        refreshView();
    }
    void captured(boolean ok, Intent intent) {
        if (camera == null) return;
        File captured = ComposerCaptureActivity.result(camera, intent);
        camera = null;
        if (!ok || !live(pickerRoom)) {
            captured.delete();
            picked(PICK_FILE, null);
            return;
        }
        try {
            Uri uri = FileProvider.getUriForFile(host, host.getPackageName() + ".files", captured);
            importAttachment(captured.getName().endsWith(".mp4") ? PICK_FILE : PICK_PHOTO, uri, captured);
        } catch (RuntimeException invalid) {
            captured.delete(); picked(PICK_FILE, null); toast("无法读取拍摄结果");
        }
    }

    private void pick(int code, StudioFiles file) {
        if (room == null || picking || !channel.current() || !channel.current(device)) return;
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

    void picked(int code, Uri uri) { importAttachment(code, uri, null); }

    private void importAttachment(int code, Uri uri, File captured) {
        StudioInbox.Room origin = pickerRoom;
        StudioFiles file = exporting;
        exporting = null;
        pickerRoom = null;
        if (!picking || origin == null) return;
        if (uri == null || room != origin || !channel.current() || !channel.current(device)) {
            picking = false;
            refreshView();
            return;
        }
        if ((code == SAVE_FILE && file == null) || (code != SAVE_FILE && code != PICK_FILE && code != PICK_PHOTO)) {
            picking = false;
            refreshView();
            return;
        }
        channel.transfer(device, host.getContentResolver(), uri, code == SAVE_FILE ? file : null,
            code == PICK_PHOTO, (success, value) -> {
                if (captured != null) captured.delete();
                picking = false;
                if (!isShowing() || room != origin || !channel.current(device)) {
                    if (value != null) value.remove();
                    return;
                }
                if (!success) toast("附件处理失败，请检查格式和大小（图片、语音上限 28 MB，文件、短视频上限 100 MB）");
                else if (value != null) { clearFile(); room.attachment = draft = value; }
                else toast("已保存");
                refreshView();
            });
    }

    private void message(String id, String text, StudioFiles file, boolean outgoing,
                         long time, int seconds, boolean failed) {
        if (file == null && (text == null || text.isEmpty())) return;
        if (rows.getChildCount() > 0) separator(rows);
        StudioMessages actions = new StudioMessages(this, room, id, file, playback);
        View bubble = actions.render(device, id, text, outgoing, time, seconds, failed);
        if (file != null) bubble.setOnLongClickListener(view -> { pick(SAVE_FILE, file); return true; });
        rows.addView(bubble, -1, -2);
    }
    void openFile(StudioFiles file) {
        if (!live(room)) return;
        StudioInbox.Room target = room;
        new AlertDialog.Builder(host).setItems(new String[]{"打开", "保存"}, (dialog, index) -> {
            if (!live(target)) return;
            if (index == 1) { pick(SAVE_FILE, file); return; }
            try {
                Uri uri = FileProvider.getUriForFile(host, host.getPackageName() + ".files", file.original);
                host.startActivity(new Intent(Intent.ACTION_VIEW)
                    .setDataAndType(uri, host.getContentResolver().getType(uri))
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
            } catch (RuntimeException unavailable) { toast("无法预览，请先保存到文件"); }
        }).show();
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
