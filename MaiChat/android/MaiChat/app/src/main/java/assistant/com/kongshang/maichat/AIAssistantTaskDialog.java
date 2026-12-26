// Native task management uses the ordinary controller API and the clicked owner session.
// It never invokes model tools, creates wake alarms, or fetches before explicitly opened.
package com.kongshang.maichat;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.DatePickerDialog;
import android.app.TimePickerDialog;
import android.graphics.Color;
import android.text.InputType;
import android.util.Base64;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.Switch;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.text.DateFormat;
import java.util.ArrayList;
import java.util.Calendar;
import java.util.Date;
import java.util.List;
import java.util.UUID;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

/** One bounded list/editor surface; callbacks can only update its original owner/context. */
final class AIAssistantTaskDialog {
    interface Gateway { void request(JSONObject request, Consumer<JSONObject> completion); }
    private static final long MAX_INTERVAL = 31622400;
    private static final int MAX_INSTRUCTION_BYTES = 16 * 1024;
    private final Activity activity;
    private final Gateway gateway;
    private final String session;
    private final android.app.Dialog dialog;
    private final LinearLayout listHeader, editorHeader;
    private final ScrollView scroll;
    private final String deviceName;
    private final TextView runtime, limits;
    private Button back;
    private boolean editorOpen;
    private final LinearLayout body;
    private final TextView notice, heading, refresh;
    private final List<JSONObject> tasks = new ArrayList<>();
    private final List<View> controls = new ArrayList<>();
    private int generation, nextOffset;
    private boolean closed, opened, busy, hasMore, listed;
    private EditText title, instruction, interval;
    private Spinner unit;
    private Switch repeating;
    private Button save, date, time;
    private long executeAt;
    private boolean fullInstruction, editable;
    private JSONObject editing, lastSave;
    private String lastSaveFields = "";
    private String loadedTitle = "", loadedInstruction = "";
    private long loadedExecuteAt, loadedInterval;

    AIAssistantTaskDialog(Activity activity, AIAssistantController controller, AIAssistantController.State clicked) {
        this(activity, ownerTitle(clicked), clicked.selected,
            (request, completion) -> controller.manageSessionTasks(clicked, request, completion));
    }
    // A fake gateway lets View tests own every receipt without initializing the Agent/account.
    AIAssistantTaskDialog(Activity activity, String ownerTitle, String session, Gateway gateway) {
        this.activity = activity;
        this.session = session;
        this.gateway = gateway;
        deviceName = ownerTitle;
        LinearLayout sheet = column();
        sheet.setBackground(MaiChatTheme.rounded(MaiChatTheme.PANEL, 18, activity));
        sheet.setClipToOutline(true);
        LinearLayout content = column();
        content.setPadding(dp(20), dp(8), dp(20), dp(12));
        content.setBackgroundColor(MaiChatTheme.PANEL);
        LinearLayout header = row();
        listHeader = header;
        header.setPadding(dp(20), dp(6), dp(16), dp(6));
        header.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout titles = column();
        heading = MaiChatTheme.label(activity, "定时任务", MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.TEXT);
        heading.setTextSize(18);
        titles.addView(heading);
        TextView owner = MaiChatTheme.text(activity, ownerTitle, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        owner.setSingleLine(true);
        owner.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        owner.setContentDescription("执行设备，" + ownerTitle);
        titles.addView(owner);
        header.addView(titles, new LinearLayout.LayoutParams(0, -2, 1));
        TextView help = headerAction("ⓘ", "任务说明", null);
        refresh = headerAction("↻", "刷新任务", v -> loadList(false));
        header.addView(help);
        header.addView(refresh);
        header.addView(headerAction("×", "关闭", v -> dismiss()));
        // Navigation stays fixed when the form scrolls or the IME opens.
        sheet.addView(header);
        editorHeader = row();
        editorHeader.setGravity(Gravity.CENTER_VERTICAL);
        editorHeader.setPadding(dp(16), dp(6), dp(16), dp(6));
        editorHeader.setVisibility(View.GONE);
        sheet.addView(editorHeader);
        separator(sheet, 0);
        // Keep execution conditions in the info disclosure and out of the list.
        runtime = text("需设备运行、唤醒且在线 · 可能消耗额度", true);
        runtime.setVisibility(View.GONE);
        content.addView(runtime);
        limits = text("执行沿用该会话的模型与审批策略，可能消耗模型额度。所属设备的 MaiChat 须保持运行、唤醒和联网；手机挂起、强制退出或关闭 App 后不保证执行。\n最多显示 200 条任务；这里只显示最近结果。运行中的任务请在聊天中使用停止控制。\n间隔为 60 秒至 366 天。执行结束后跳过已错过的时点，不重叠或补跑积压。", true);
        limits.setVisibility(View.GONE);
        help.setOnClickListener(ignored -> {
            boolean expanded = limits.getVisibility() != View.VISIBLE;
            limits.setVisibility(expanded ? View.VISIBLE : View.GONE);
            runtime.setVisibility(expanded ? View.VISIBLE : View.GONE);
            help.setSelected(expanded);
        });
        content.addView(limits);
        notice = text("", true);
        notice.setTextColor(MaiChatTheme.DANGER);
        notice.setVisibility(View.GONE);
        notice.addTextChangedListener(new android.text.TextWatcher() {
            @Override public void beforeTextChanged(CharSequence value, int start, int count, int after) { }
            @Override public void onTextChanged(CharSequence value, int start, int before, int count) {
                // Hidden empty notices must not reserve a blank paragraph above the editor.
                notice.setVisibility(value.length() == 0 ? View.GONE : View.VISIBLE);
            }
            @Override public void afterTextChanged(android.text.Editable value) { }
        });
        content.addView(notice);
        body = column();
        content.addView(body);
        scroll = new ScrollView(activity);
        scroll.setFillViewport(false);
        scroll.addView(content);
        sheet.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        dialog = new android.app.Dialog(activity, android.R.style.Theme_Material_Light_Dialog_NoActionBar) {
            @Override public void onBackPressed() {
                if (editorOpen) leaveEditor(); else super.onBackPressed();
            }
        };
        dialog.setContentView(sheet);
        dialog.setCanceledOnTouchOutside(false);
        dialog.setOnDismissListener(ignored -> { closed = true; generation++; });
    }
    private static String ownerTitle(AIAssistantController.State clicked) {
        return clicked.remoteSession == null ? "这台 Android"
            : clicked.remoteSession.optString("device_name", "所属设备");
    }
    void show() {
        if (opened || activity.isFinishing() || activity.isDestroyed()) return;
        opened = true;
        dialog.show();
        if (dialog.getWindow() != null) {
            android.view.Window window = dialog.getWindow();
            window.setGravity(Gravity.BOTTOM);
            window.setBackgroundDrawable(new android.graphics.drawable.ColorDrawable(Color.TRANSPARENT));
            window.setDimAmount(.25f);
            int height = activity.getWindow().getDecorView().getHeight();
            if (height <= 0) height = activity.getResources().getDisplayMetrics().heightPixels;
            window.setLayout(-1, Math.round(height * .92f));
            dialog.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
            dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
                | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
        }
        renderList();
        loadList(false);
    }
    private TextView headerAction(String glyph, String label, View.OnClickListener handler) {
        TextView item = MaiChatTheme.symbol(activity, glyph, 20, MaiChatTheme.TEXT);
        item.setGravity(Gravity.CENTER);
        item.setLayoutParams(new LinearLayout.LayoutParams(dp(44), dp(48)));
        item.setContentDescription(label);
        item.setTag(label);
        item.setFocusable(true);
        item.setOnClickListener(handler);
        return item;
    }
    private void separator(LinearLayout container, int start) {
        View rule = new View(activity);
        rule.setBackgroundColor(MaiChatTheme.BORDER);
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, Math.max(1, dp(.5f)));
        params.setMarginStart(dp(start));
        container.addView(rule, params);
    }
    void dismiss() { closed = true; generation++; dialog.dismiss(); }
    android.app.Dialog window() { return dialog; }
    private boolean active(int expected) {
        return !closed && generation == expected && dialog.isShowing()
            && !activity.isFinishing() && !activity.isDestroyed();
    }
    private JSONObject request(String action) {
        return put(put(new JSONObject(), "action", action), "requestId", UUID.randomUUID().toString());
    }
    private static JSONObject put(JSONObject object, String key, Object value) {
        try { return object.put(key, value); }
        catch (org.json.JSONException invalid) { throw new IllegalArgumentException(invalid); }
    }
    private void call(JSONObject request, Consumer<JSONObject> completion) {
        final int context = generation;
        busy = true; enableControls();
        notice.setTextColor(MaiChatTheme.SECONDARY);
        notice.setText(editorOpen ? (fullInstruction ? "正在保存…" : "正在读取任务…") : "正在读取任务…");
        gateway.request(request, response -> {
            if (!active(context)) return;
            busy = false; enableControls(); notice.setTextColor(MaiChatTheme.DANGER);
            if (response == null || !session.equals(response.optString("session_id"))
                    || !request.optString("requestId").equals(response.optString("requestId"))) {
                notice.setText("任务回执与原会话不匹配，请刷新后重试。草稿已保留。"); return;
            }
            if (!response.optBoolean("ok")) {
                String error = response.optString("error", "任务操作失败");
                notice.setText(editorOpen
                    ? error + "\n草稿已保留，可重试相同操作。" : error);
                if (refresh.getVisibility() == View.VISIBLE) renderList();
                return;
            }
            notice.setText("");
            completion.accept(response);
        });
    }
    private void renderList() {
        generation++; body.removeAllViews(); controls.clear(); editing = null;
        editorOpen = false;
        listHeader.setVisibility(View.VISIBLE);
        editorHeader.removeAllViews();
        editorHeader.setVisibility(View.GONE);
        save = null;
        scroll.scrollTo(0, 0);
        heading.setText("定时任务");
        listHeader.findViewWithTag("任务说明").setSelected(false);
        refresh.setVisibility(View.VISIBLE);
        controls.add(refresh);
        if (notice.getVisibility() == View.VISIBLE && !busy) {
            separator(body, 0);
            Button retry = button("重新读取", v -> loadList(false));
            retry.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            body.addView(retry);
            separator(body, 0);
        }
        Button create = button("新建任务", ignored -> renderEditor(null));
        create.setCompoundDrawablesRelativeWithIntrinsicBounds(R.drawable.ic_ai_add, 0, 0, 0);
        create.setCompoundDrawablePadding(dp(16));
        create.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        create.setPadding(0, 0, 0, 0);
        create.setMinHeight(dp(52));
        create.setTypeface(MaiChatTypography.semibold());
        body.addView(create);
        separator(body, 40);
        if (tasks.isEmpty() && listed && notice.length() == 0) body.addView(text("这个会话还没有定时任务", true));
        for (JSONObject task : tasks) {
            LinearLayout line = row();
            line.setGravity(Gravity.CENTER_VERTICAL);
            LinearLayout card = column();
            card.setPadding(0, dp(10), 0, dp(8));
            // Keep cancellation a separate target. The rest of the row
            // opens the existing task without exposing a second edit button.
            card.setMinimumHeight(dp(44));
            card.setOnClickListener(v -> renderEditor(task));
            card.setTag("task_row_" + task.optString("task_id"));
            controls.add(card);
            LinearLayout name = row();
            name.setGravity(Gravity.CENTER_VERTICAL);
            TextView taskTitle = text(task.optString("title", "未命名任务"), false);
            MaiChatTypography.apply(taskTitle, MaiChatTypographyTokens.Role.DETAIL);
            taskTitle.setTypeface(MaiChatTypography.semibold());
            taskTitle.setMaxLines(2);
            taskTitle.setEllipsize(android.text.TextUtils.TruncateAt.END);
            name.addView(taskTitle, weighted());
            TextView status = text(statusText(task.optString("status")), true);
            MaiChatTypography.apply(status, MaiChatTypographyTokens.Role.METADATA);
            name.addView(status);
            card.addView(name);
            String schedule = frequency(task.optLong("repeat_interval_seconds")) + " · "
                + ("scheduled".equals(task.optString("status")) ? "下次 " : "")
                + formatTime(task.optLong("execute_at_utc_ms"));
            card.addView(text(schedule, true));
            long finished = task.optLong("last_finished_at_utc_ms");
            if (finished > 0) card.addView(text("上次" + outcomeText(task.optString("last_outcome"))
                + " · " + formatTime(finished), true));
            if (!task.optString("error").isEmpty()) {
                TextView failure = text(task.optString("error") + (task.optBoolean("error_truncated") ? "（已截断）" : ""), true);
                failure.setTextColor(MaiChatTheme.DANGER);
                card.addView(failure);
            }
            line.addView(card, weighted());
            if ("scheduled".equals(task.optString("status"))) {
                // Keep this object across failures: retrying cancellation preserves its request id.
                JSONObject cancelRequest = put(request("session_task_cancel"), "task_id", task.optString("task_id"));
                Button cancel = button("取消", ignored -> confirmCancel(task, cancelRequest));
                cancel.setContentDescription("取消任务");
                cancel.setTextColor(MaiChatTheme.DANGER);
                line.addView(cancel, new LinearLayout.LayoutParams(dp(60), dp(44)));
            }
            body.addView(line);
            separator(body, 0);
        }
        if (hasMore && tasks.size() < 200) body.addView(button("继续读取", ignored -> loadList(true)));
        enableControls();
    }
    private void loadList(boolean more) {
        if (busy) return;
        JSONObject request = put(put(request("session_task_list"), "offset", more ? nextOffset : 0), "limit", 10);
        call(request, response -> {
            JSONArray incoming = response.optJSONArray("tasks");
            if (incoming == null) { notice.setText("任务列表格式无效，请重试。"); return; }
            listed = true;
            if (!more) tasks.clear();
            for (int i = 0; i < incoming.length() && tasks.size() < 200; i++) {
                JSONObject task = incoming.optJSONObject(i);
                if (task == null || task.optString("task_id").isEmpty()) continue;
                int existing = -1;
                for (int j = 0; j < tasks.size(); j++)
                    if (tasks.get(j).optString("task_id").equals(task.optString("task_id"))) { existing = j; break; }
                if (existing < 0) tasks.add(task); else tasks.set(existing, task);
            }
            nextOffset = response.optInt("next_offset", 0);
            hasMore = response.optBoolean("has_more") && nextOffset > request.optInt("offset");
            renderList();
        });
    }
    private void confirmCancel(JSONObject task, JSONObject request) {
        if (busy) return;
        final int context = generation;
        new AlertDialog.Builder(activity).setTitle("取消任务？")
            .setMessage(task.optString("title") + "\n取消后不再执行后续安排；不会停止已经运行的聊天任务。")
            .setNegativeButton("保留", null).setPositiveButton("取消任务", (ignored, which) -> {
                if (active(context) && !busy)
                    call(request, response -> loadList(false));
            }).show();
    }
    private void renderEditor(JSONObject task) {
        generation++; body.removeAllViews(); controls.clear(); notice.setText("");
        editing = task; fullInstruction = task == null;
        editorOpen = true;
        scroll.scrollTo(0, 0);
        listHeader.setVisibility(View.GONE);
        runtime.setVisibility(View.GONE);
        limits.setVisibility(View.GONE);
        editorHeader.removeAllViews();
        editorHeader.setVisibility(View.VISIBLE);
        refresh.setVisibility(View.GONE);
        editable = task == null || "scheduled".equals(task.optString("status"));
        lastSave = null; lastSaveFields = "";
        back = button("返回", ignored -> leaveEditor());
        editorHeader.addView(back, new LinearLayout.LayoutParams(dp(68), dp(44)));
        TextView pageTitle = MaiChatTheme.label(activity, task == null ? "新建定时任务" : "任务详情",
            MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.TEXT);
        pageTitle.setTextSize(18);
        pageTitle.setGravity(Gravity.CENTER);
        pageTitle.setSingleLine(true);
        editorHeader.addView(pageTitle, weighted());
        save = button(task == null ? "创建" : "保存", ignored -> save());
        primary(save);
        save.setVisibility(editable ? View.VISIBLE : View.INVISIBLE);
        editorHeader.addView(save, new LinearLayout.LayoutParams(dp(68), dp(36)));
        if (task != null) {
            TextView status = text(summary(task), true);
            MaiChatTypography.apply(status, MaiChatTypographyTokens.Role.METADATA);
            status.setTextIsSelectable(true);
            body.addView(status);
        }
        title = edit("任务名称", "task_title", false); body.addView(title);
        instruction = edit("任务内容", "task_instruction", true); body.addView(instruction);
        executeAt = task == null ? (System.currentTimeMillis() / 60000 + 5) * 60000 : task.optLong("execute_at_utc_ms");
        TextView sizes = text("", true);
        Runnable count = () -> sizes.setText("名称 " + title.getText().toString().getBytes(StandardCharsets.UTF_8).length
            + "/240 字节    内容 " + instruction.getText().toString().getBytes(StandardCharsets.UTF_8).length + "/16384 字节");
        android.text.TextWatcher counter = new android.text.TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int n, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int n) { count.run(); }
            @Override public void afterTextChanged(android.text.Editable s) {}
        };
        title.addTextChangedListener(counter);
        instruction.addTextChangedListener(counter);
        count.run();
        body.addView(sizes);
        body.addView(text("执行安排", true));
        LinearLayout when = row();
        when.setGravity(Gravity.CENTER_VERTICAL);
        when.addView(text("执行时间", false));
        date = button("", ignored -> pickDate()); time = button("", ignored -> pickTime());
        when.addView(date, weighted()); when.addView(time, weighted()); body.addView(when); updateTimeLabels();
        repeating = new Switch(activity);
        repeating.setMinHeight(dp(44));
        repeating.setText("按固定间隔重复"); repeating.setTextColor(MaiChatTheme.TEXT);
        MaiChatTypography.apply(repeating, MaiChatTypographyTokens.Role.DETAIL);
        controls.add(repeating); body.addView(repeating);
        LinearLayout frequency = row();
        interval = edit("间隔数值", "task_interval", false); interval.setInputType(InputType.TYPE_CLASS_NUMBER);
        unit = new Spinner(activity);
        unit.setAdapter(new ArrayAdapter<>(activity, android.R.layout.simple_spinner_dropdown_item, new String[]{"秒", "分钟", "小时", "天"}));
        controls.add(unit); frequency.addView(interval, weighted()); frequency.addView(unit, weighted()); body.addView(frequency);
        frequency.setVisibility(View.GONE);
        repeating.setOnCheckedChangeListener((view, checked) -> {
            frequency.setVisibility(checked ? View.VISIBLE : View.GONE);
            enableControls();
        });
        TextView details = text("执行设备  " + deviceName + "\n时区  " + java.util.TimeZone.getDefault().getID()
            + "\n执行时沿用当前会话的模型和权限。固定间隔不随日历或夏令时改变。", true);
        details.setVisibility(View.GONE);
        Button advanced = button("高级", v -> {
            boolean expanded = details.getVisibility() != View.VISIBLE;
            details.setVisibility(expanded ? View.VISIBLE : View.GONE);
            v.setSelected(expanded);
        });
        advanced.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        body.addView(advanced); body.addView(details);
        TextView note = text("需所属应用运行、设备唤醒且在线 · 可能消耗模型额度", true);
        MaiChatTypography.apply(note, MaiChatTypographyTokens.Role.METADATA);
        body.addView(note);
        if (task != null) {
            body.addView(button("重新读取原任务", ignored -> renderEditor(task)));
            title.setText(task.optString("title"));
            setInterval(task.optLong("repeat_interval_seconds"));
            if (!editable) notice.setText("此状态只可查看；运行中的任务请在聊天中停止。");
        } else setInterval(0);
        enableControls();
        if (task != null) loadInstruction(task, new ByteArrayOutputStream(), -1, -1);
    }
    private void loadInstruction(JSONObject task, ByteArrayOutputStream bytes, long revision, int total) {
        JSONObject request = put(put(put(request("session_task_get"), "task_id", task.optString("task_id")),
            "instruction_offset_bytes", bytes.size()), "instruction_limit_bytes", 4096);
        if (revision >= 0) put(request, "expected_revision", revision);
        call(request, response -> {
            try {
                JSONObject latest = response.getJSONObject("task");
                long actualRevision = latest.getLong("revision");
                int actualTotal = response.getInt("instruction_total_bytes");
                int next = response.getInt("next_offset_bytes");
                boolean complete = response.getBoolean("complete");
                byte[] chunk = Base64.decode(response.getString("instruction_base64"), Base64.DEFAULT);
                int received = bytes.size() + chunk.length;
                if (!task.optString("task_id").equals(latest.optString("task_id"))
                        || actualRevision <= 0 || (revision >= 0 && revision != actualRevision)
                        || actualTotal < 0 || actualTotal > MAX_INSTRUCTION_BYTES || (total >= 0 && total != actualTotal)
                        || chunk.length > 4096 || received > actualTotal
                        || (complete ? next != 0 : next != received))
                    throw new IllegalArgumentException("任务在读取期间改变，或内容不完整，请重新读取。");
                bytes.write(chunk, 0, chunk.length);
                if (complete) {
                    if (received != actualTotal) throw new IllegalArgumentException("任务内容不完整，请重新读取。");
                    String decoded = StandardCharsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                        .onUnmappableCharacter(CodingErrorAction.REPORT).decode(ByteBuffer.wrap(bytes.toByteArray())).toString();
                    editing = latest; editable = "scheduled".equals(latest.optString("status"));
                    save.setVisibility(editable ? View.VISIBLE : View.INVISIBLE);
                    title.setText(latest.optString("title")); instruction.setText(decoded);
                    executeAt = latest.optLong("execute_at_utc_ms"); updateTimeLabels();
                    setInterval(latest.optLong("repeat_interval_seconds")); fullInstruction = true;
                    // Compare the displayed complete body, including any platform newline
                    // normalization, so an untouched editor never rewrites the stored bytes.
                    loadedTitle = title.getText().toString();
                    loadedInstruction = instruction.getText().toString();
                    loadedExecuteAt = executeAt;
                    loadedInterval = latest.optLong("repeat_interval_seconds");
                    if (!editable) notice.setText("此状态只可查看；运行中的任务请在聊天中停止。");
                    enableControls();
                } else {
                    if (next >= actualTotal || chunk.length == 0) throw new IllegalArgumentException("任务内容分页无效，请重新读取。");
                    loadInstruction(task, bytes, actualRevision, actualTotal);
                }
            } catch (Exception invalid) {
                notice.setText(invalid instanceof IllegalArgumentException ? invalid.getMessage() : "任务内容无法完整读取，请重新读取。");
                fullInstruction = false; enableControls();
            }
        });
    }
    private void leaveEditor() {
        if (!editorOpen || busy && fullInstruction) return;
        android.view.inputmethod.InputMethodManager keyboard = (android.view.inputmethod.InputMethodManager)
            activity.getSystemService(Activity.INPUT_METHOD_SERVICE);
        keyboard.hideSoftInputFromWindow(body.getWindowToken(), 0);
        busy = false;
        notice.setText("");
        renderList();
    }

    private void save() {
        if (busy || !fullInstruction || !editable) return;
        try {
            String displayedTitle = title.getText().toString();
            String taskTitle = displayedTitle.trim();
            String taskInstruction = instruction.getText().toString();
            boolean creating = editing == null;
            boolean titleChanged = creating || !displayedTitle.equals(loadedTitle);
            boolean instructionChanged = creating || !taskInstruction.equals(loadedInstruction);
            boolean timeChanged = creating || executeAt != loadedExecuteAt;
            if ((titleChanged && taskTitle.isEmpty()) || (instructionChanged && taskInstruction.trim().isEmpty()))
                throw new IllegalArgumentException("请填写任务标题和内容。");
            if (titleChanged && taskTitle.getBytes(StandardCharsets.UTF_8).length > 240)
                throw new IllegalArgumentException("任务名称超过 240 字节，请缩短后保存。");
            if (instructionChanged && taskInstruction.getBytes(StandardCharsets.UTF_8).length > MAX_INSTRUCTION_BYTES)
                throw new IllegalArgumentException("任务内容超过 16 KiB，请缩短后保存。");
            if (timeChanged && executeAt <= System.currentTimeMillis()) throw new IllegalArgumentException("请选择未来的执行时间。");
            long seconds = intervalSeconds(repeating.isChecked(), interval.getText().toString(), unit.getSelectedItemPosition());
            boolean intervalChanged = creating || seconds != loadedInterval;
            if (!titleChanged && !instructionChanged && !timeChanged && !intervalChanged) {
                renderList(); loadList(false); return;
            }
            JSONObject fields = new JSONObject();
            if (titleChanged) put(fields, "title", taskTitle);
            if (instructionChanged) put(fields, "instruction", taskInstruction);
            if (timeChanged) put(fields, "execute_at_utc_ms", executeAt);
            if (intervalChanged) put(fields, "repeat_interval_seconds", seconds);
            if (!creating) { put(fields, "task_id", editing.optString("task_id")); put(fields, "expected_revision", editing.optLong("revision")); }
            String fingerprint = fields.toString();
            // Persist the exact request across identical retries. Any edited field gets a new id.
            if (lastSave == null || !fingerprint.equals(lastSaveFields)) {
                lastSave = fields; put(lastSave, "action", creating ? "session_task_create" : "session_task_update");
                put(lastSave, "requestId", UUID.randomUUID().toString()); lastSaveFields = fingerprint;
            }
            call(lastSave, response -> { renderList(); loadList(false); });
        } catch (IllegalArgumentException invalid) { notice.setText(invalid.getMessage()); }
    }
    static long intervalSeconds(boolean repeat, String value, int unit) {
        if (!repeat) return 0;
        long[] multiplier = {1, 60, 3600, 86400};
        try {
            if (unit < 0 || unit >= multiplier.length || !value.trim().matches("[0-9]+")) throw new NumberFormatException();
            long amount = Long.parseLong(value.trim());
            if (amount > MAX_INTERVAL / multiplier[unit]) throw new NumberFormatException();
            long seconds = amount * multiplier[unit];
            if (seconds < 60) throw new NumberFormatException();
            return seconds;
        } catch (NumberFormatException invalid) { throw new IllegalArgumentException("重复间隔须为 60 秒至 366 天的整数。"); }
    }
    private void setInterval(long seconds) {
        repeating.setChecked(seconds > 0);
        long[] factors = {1, 60, 3600, 86400}; int chosen = 1;
        if (seconds > 0) { chosen = 0; for (int i = 1; i < factors.length; i++) if (seconds % factors[i] == 0) chosen = i; }
        unit.setSelection(chosen); interval.setText(seconds > 0 ? Long.toString(seconds / factors[chosen]) : "1");
    }
    private void pickDate() {
        final int context = generation;
        Calendar selected = Calendar.getInstance(); selected.setTimeInMillis(executeAt);
        DatePickerDialog picker = new DatePickerDialog(activity, (view, year, month, day) -> {
            if (!active(context)) return;
            selected.set(Calendar.YEAR, year); selected.set(Calendar.MONTH, month); selected.set(Calendar.DAY_OF_MONTH, day);
            executeAt = selected.getTimeInMillis(); updateTimeLabels();
        }, selected.get(Calendar.YEAR), selected.get(Calendar.MONTH), selected.get(Calendar.DAY_OF_MONTH));
        picker.show();
    }
    private void pickTime() {
        final int context = generation;
        Calendar selected = Calendar.getInstance(); selected.setTimeInMillis(executeAt);
        new TimePickerDialog(activity, (view, hour, minute) -> {
            if (!active(context)) return;
            selected.set(Calendar.HOUR_OF_DAY, hour); selected.set(Calendar.MINUTE, minute);
            selected.set(Calendar.SECOND, 0); selected.set(Calendar.MILLISECOND, 0);
            executeAt = selected.getTimeInMillis(); updateTimeLabels();
        }, selected.get(Calendar.HOUR_OF_DAY), selected.get(Calendar.MINUTE), android.text.format.DateFormat.is24HourFormat(activity)).show();
    }
    private void updateTimeLabels() {
        date.setText(DateFormat.getDateInstance(DateFormat.MEDIUM).format(new Date(executeAt)));
        time.setText(DateFormat.getTimeInstance(DateFormat.SHORT).format(new Date(executeAt)));
    }
    private void enableControls() {
        for (View control : controls) control.setEnabled(!busy);
        if (editorOpen) {
            boolean canEdit = !busy && editable && fullInstruction;
            if (title != null) title.setEnabled(canEdit);
            if (instruction != null) instruction.setEnabled(canEdit);
            if (date != null) date.setEnabled(canEdit);
            if (time != null) time.setEnabled(canEdit);
            if (repeating != null) repeating.setEnabled(canEdit);
            if (unit != null) unit.setEnabled(canEdit && repeating.isChecked());
            if (interval != null) interval.setEnabled(canEdit && repeating.isChecked());
            if (save != null) save.setEnabled(canEdit);
            back.setEnabled(!busy || !fullInstruction);
        }
        for (View control : controls) control.setAlpha(control.isEnabled() ? 1f : .45f);
    }
    private static String statusText(String status) {
        String state;
        switch (status) {
            case "scheduled": state = "待执行"; break;
            case "running": case "started": state = "运行中"; break;
            case "completed": case "succeeded": state = "已完成"; break;
            case "failed": state = "失败"; break;
            case "canceled": case "cancelled": state = "已取消"; break;
            case "missed": state = "已错过"; break;
            case "uncertain": state = "执行情况待确认"; break;
            default: state = status.isEmpty() ? "未知" : status;
        }
        return state;
    }
    private static String frequency(long seconds) {
        String frequency = "仅一次";
        if (seconds > 0) {
            if (seconds % 3600 == 0) frequency = "每 " + seconds / 3600 + " 小时";
            else if (seconds % 60 == 0) frequency = "每 " + seconds / 60 + " 分钟";
            else frequency = "每 " + seconds + " 秒";
        }
        return frequency;
    }
    private String summary(JSONObject task) {
        String status = task.optString("status");
        String state = statusText(status);
        String frequency = frequency(task.optLong("repeat_interval_seconds"));
        long next = task.optLong("execute_at_utc_ms");
        String result = "状态：" + state + " · " + frequency
            + "\n" + ("scheduled".equals(status) ? "下次执行：" : "安排时间：") + formatTime(next);
        long finished = task.optLong("last_finished_at_utc_ms");
        String outcome = task.optString("last_outcome");
        if (finished > 0 || !outcome.isEmpty()) result += "\n最近结果：" + outcomeText(outcome) + (finished > 0 ? " · " + formatTime(finished) : "");
        if (!task.optString("error").isEmpty()) result += "\n错误：" + task.optString("error")
            + (task.optBoolean("error_truncated") ? "（错误内容已截短）" : "");
        if (!task.optString("message_id").isEmpty()) result += "\n关联消息：" + task.optString("message_id");
        return result;
    }
    private static String outcomeText(String outcome) {
        switch (outcome) {
            case "completed": case "success": case "succeeded": return "成功";
            case "failed": case "failure": return "失败";
            case "missed": return "已错过";
            case "canceled": case "cancelled": return "已取消";
            default: return outcome.isEmpty() ? "暂无" : outcome;
        }
    }
    private static String formatTime(long value) {
        return value > 0 ? DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(new Date(value)) : "暂无";
    }
    private LinearLayout column() { LinearLayout view = new LinearLayout(activity); view.setOrientation(LinearLayout.VERTICAL); return view; }
    private LinearLayout row() { LinearLayout view = new LinearLayout(activity); view.setOrientation(LinearLayout.HORIZONTAL); return view; }
    private LinearLayout.LayoutParams weighted() { return new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1); }
    private TextView text(String value, boolean detail) {
        TextView view = new TextView(activity); view.setText(value);
        MaiChatTypography.apply(view, detail ? MaiChatTypographyTokens.Role.DETAIL : MaiChatTypographyTokens.Role.BODY);
        view.setTextColor(detail ? MaiChatTheme.SECONDARY : MaiChatTheme.TEXT);
        view.setPadding(0, dp(5), 0, dp(5)); return view;
    }
    private Button button(String value, View.OnClickListener listener) {
        Button view = new Button(activity); view.setText(value); view.setAllCaps(false);
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.DETAIL);
        // Text actions stay plain; only create/save receive the small primary surface.
        view.setTextColor(MaiChatTheme.TEXT); view.setMinHeight(dp(44));
        view.setMinimumHeight(dp(44)); view.setPadding(dp(10), dp(6), dp(10), dp(6));
        view.setBackgroundColor(Color.TRANSPARENT); view.setStateListAnimator(null);
        view.setOnClickListener(listener); controls.add(view); return view;
    }
    private void primary(Button view) {
        view.setTextColor(MaiChatTheme.ON_ACCENT);
        view.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT, 10, activity));
        view.setTypeface(MaiChatTypography.semibold());
    }
    private EditText edit(String hint, String tag, boolean multiline) {
        EditText view = new EditText(activity); view.setHint(hint); view.setTag(tag);
        view.setTextColor(MaiChatTheme.TEXT); view.setHintTextColor(MaiChatTheme.SECONDARY);
        MaiChatTypography.apply(view, MaiChatTypographyTokens.Role.BODY);
        view.setInputType(InputType.TYPE_CLASS_TEXT | (multiline ? InputType.TYPE_TEXT_FLAG_MULTI_LINE : InputType.TYPE_TEXT_FLAG_CAP_SENTENCES));
        // Keep a stable editor height while original UTF-8 pages arrive; scroll long bodies.
        view.setMinLines(multiline ? 5 : 1); if (multiline) { view.setMaxLines(6); view.setMinHeight(dp(130)); }
        view.setGravity(Gravity.TOP | Gravity.START);
        view.setPadding(dp(10), dp(9), dp(10), dp(9));
        view.setBackground(MaiChatTheme.rounded(MaiChatTheme.GROUPED_PAGE, 10, activity));
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, -2); params.topMargin = dp(8); view.setLayoutParams(params);
        controls.add(view); return view;
    }
    private int dp(float value) { return MaiChatTheme.dp(activity, value); }
}
