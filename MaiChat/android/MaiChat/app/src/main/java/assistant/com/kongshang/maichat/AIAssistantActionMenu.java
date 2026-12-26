// Inline contents of the existing top-right action popup; the controller owns persistence.
package com.kongshang.maichat;

import android.content.Context;
import com.kongshang.maichat.AIAssistantModelSettings.Provider;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Build;
import android.transition.AutoTransition;
import android.transition.TransitionManager;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.List;

final class AIAssistantActionMenu extends LinearLayout {
    // Menu rows share the app palette in both light and dark appearances.
    private static final int MODEL_SECTION = 1, EFFORT_SECTION = 2, POLICY_SECTION = 3, PROVIDER_SECTION = 4;
    interface Listener {
        void selectModel(String model);
        void selectEffort(String effort);
        void selectPolicy(String policy);
        void clearConversation();
    }

    private final Listener listener;
    private final Runnable sizeChanged;
    private final boolean remote;
    private final String[] models;
    private final LinearLayout providerGroup;
    private final View providerHeading;
    private final TextView providerValue;
    private final ImageView providerChevron;
    private final List<View> providerChoices = new ArrayList<>();
    private final List<ImageView> providerChecks = new ArrayList<>();
    private Provider browsing;
    private final LinearLayout modelGroup, effortGroup, policyGroup;
    private final View modelHeading, effortHeading, policyHeading, clear;
    private final TextView modelValue, effortValue, policyValue;
    private final ImageView modelChevron, effortChevron, policyChevron;
    private final View effortDivider, policyDivider;
    private final List<View> modelChoices = new ArrayList<>();
    private final List<ImageView> modelChecks = new ArrayList<>();
    private final List<View> effortChoices = new ArrayList<>(), policyChoices = new ArrayList<>();
    private final List<ImageView> effortChecks = new ArrayList<>(), policyChecks = new ArrayList<>();
    private static final String[] EFFORTS = {"low", "medium", "high", "xhigh", "max"};
    private static final String[] POLICIES = {"on-request", "unless-trusted", "never"};
    private static String[] availableModels() {
        List<String> choices = new ArrayList<>();
        for (Provider provider : Provider.values()) choices.addAll(provider.models);
        return choices.toArray(new String[0]);
    }
    private String model = "deepseek-flash";
    private String effort = "high", policy = "on-request";
    private boolean changingModelSource, changeModelAllowed, changeAllowed, clearAllowed;
    private int expandedSection;

    AIAssistantActionMenu(Context context, Listener listener, Runnable sizeChanged) {
        this(context, listener, sizeChanged, false);
    }

    AIAssistantActionMenu(Context context, Listener listener, Runnable sizeChanged, boolean remote) {
        super(context);
        this.listener = listener;
        this.sizeChanged = sizeChanged;
        this.remote = remote;
        // Both owner and viewer choose only cloud models. The owner still confirms each edit.
        this.models = availableModels();
        setOrientation(VERTICAL);
        // The PopupWindow owns the single neutral background and outline so expanded groups
        // remain inside the same shell without hiding its contour.
        setContentDescription("创作中心操作菜单");

        providerValue = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        providerChevron = icon(R.drawable.ic_ai_menu_chevron, MaiChatTheme.TEXT);
        providerHeading = heading("模型提供商", R.drawable.ic_ai_menu_provider, providerValue, providerChevron,
            ignored -> toggle(PROVIDER_SECTION));
        addView(providerHeading, match(dp(44)));
        String[] providers = new String[Provider.values().length];
        for (Provider provider : Provider.values()) providers[provider.ordinal()] = provider.title;
        providerGroup = options(providers, providers, providerChoices, providerChecks, PROVIDER_SECTION);
        addView(providerGroup, match(LayoutParams.WRAP_CONTENT));
        addDivider();

        modelValue = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        modelChevron = icon(R.drawable.ic_ai_menu_chevron, MaiChatTheme.TEXT);
        modelHeading = heading("主模型", R.drawable.ic_ai_menu_cpu, modelValue, modelChevron,
            ignored -> toggle(MODEL_SECTION));
        addView(modelHeading, match(dp(44)));
        String[] titles = new String[models.length];
        for (int i = 0; i < models.length; i++) titles[i] = AIAssistantModelSettings.title(models[i]);
        modelGroup = options(titles, models,
            modelChoices, modelChecks, MODEL_SECTION);
        addView(modelGroup, match(LayoutParams.WRAP_CONTENT));
        addDivider();

        effortValue = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        effortChevron = icon(R.drawable.ic_ai_menu_chevron, MaiChatTheme.TEXT);
        effortHeading = heading("思考强度", R.drawable.ic_ai_menu_sparkles, effortValue, effortChevron,
            ignored -> toggle(EFFORT_SECTION));
        addView(effortHeading, match(dp(44)));
        effortGroup = options(new String[]{"低", "中", "高", "超高", "最高"}, EFFORTS,
            effortChoices, effortChecks, EFFORT_SECTION);
        addView(effortGroup, match(LayoutParams.WRAP_CONTENT));
        effortDivider = addDivider();

        policyValue = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        policyChevron = icon(R.drawable.ic_ai_menu_chevron, MaiChatTheme.TEXT);
        policyHeading = heading("操作权限", R.drawable.ic_ai_menu_shield, policyValue, policyChevron,
            ignored -> toggle(POLICY_SECTION));
        addView(policyHeading, match(dp(44)));
        policyGroup = options(new String[]{"请求批准", "帮我批准", "完全访问"}, POLICIES,
            policyChoices, policyChecks, POLICY_SECTION);
        TextView explanation = text("完全访问下，向他人发送消息和付费任务仍需逐次确认。", MaiChatTypographyTokens.Role.METADATA,
            MaiChatTheme.SECONDARY);
        explanation.setPadding(dp(14), 0, dp(14), dp(6));
        policyGroup.addView(explanation, match(LayoutParams.WRAP_CONTENT));
        addView(policyGroup, match(LayoutParams.WRAP_CONTENT));
        policyDivider = addDivider();

        clear = heading("清空当前对话", R.drawable.ic_ai_menu_trash, null, null, ignored -> {
            if (clearAllowed) listener.clearConversation();
        });
        addView(clear, match(dp(44)));
        render();
    }

    void update(String model, boolean changingModelSource, String effort, String policy,
                boolean changeAllowed, boolean changeModelAllowed, boolean clearAllowed) {
        // Browsing is transient. The controller remains the sole authority for a committed switch.
        if (!this.model.equals(model) || (this.changingModelSource && !changingModelSource)) browsing = null;
        this.model = model;
        this.changingModelSource = changingModelSource;
        this.effort = AIAssistantModelSettings.normalizeEffortForModel(model, effort);
        this.policy = policy;
        this.changeAllowed = changeAllowed;
        this.changeModelAllowed = changeModelAllowed;
        this.clearAllowed = clearAllowed;
        render();
    }

    private void toggle(int section) {
        if (section == PROVIDER_SECTION || section == MODEL_SECTION) {
            if (!changeModelAllowed) return;
        } else if (!changeAllowed || (section == EFFORT_SECTION && browsing != null)) return;
        // Match the iOS panel's small inline expansion; keep this content and PopupWindow alive.
        if (isLaidOut()) {
            AutoTransition transition = new AutoTransition();
            transition.setDuration(140);
            transition.setInterpolator(new DecelerateInterpolator());
            TransitionManager.beginDelayedTransition(this, transition);
        }
        expandedSection = expandedSection == section ? 0 : section;
        render();
        sizeChanged.run();
    }

    private void render() {
        // Preserve the committed source/check until the controller finishes preparing and saving.
        Provider active = Provider.of(model);
        Provider provider = browsing == null ? active : browsing;
        boolean canEditEffort = changeAllowed && browsing == null;
        providerValue.setText(provider != null ? provider.title :
            AIAssistantModelSettings.retired(model) ? "请选择" : "未提供");
        providerHeading.setEnabled(changeModelAllowed);
        providerHeading.setAlpha(changeModelAllowed ? 1f : .5f);
        providerChevron.setRotation(expandedSection == PROVIDER_SECTION ? 90f : 0f);
        providerGroup.setVisibility(expandedSection == PROVIDER_SECTION ? VISIBLE : GONE);
        for (Provider choice : Provider.values()) {
            View row = providerChoices.get(choice.ordinal());
            // Desktop threads cannot move their credential binding to another provider.
            boolean allowed = !remote || active == null || choice == active;
            row.setVisibility(allowed ? VISIBLE : GONE);
            row.setEnabled(allowed && changeModelAllowed);
            row.setSelected(choice == active);
            providerChecks.get(choice.ordinal()).setVisibility(choice == active ? VISIBLE : INVISIBLE);
        }
        modelValue.setText(changingModelSource ? remote ? "等待所属设备确认…" : "正在切换…"
            : browsing != null ? "请选择型号"
            : model.isEmpty() ? "未读取模型"
            : "deepseek-flash".equals(model) ? "DeepSeek Flash"
            : AIAssistantModelSettings.title(model));
        effortValue.setText(browsing != null ? "选择型号后设置" : remote && model.isEmpty() ? "未读取" : effort.isEmpty() ? "跟随默认"
            : effort.equals("low") ? "低" : effort.equals("medium") ? "中"
            : effort.equals("xhigh") ? "超高" : effort.equals("max") ? "最高" : "高");
        policyValue.setText(policy.equals("never") ? "完全访问"
            : policy.equals("unless-trusted") ? "帮我批准" : "请求批准");
        modelHeading.setEnabled(changeModelAllowed && provider != null);
        modelHeading.setAlpha(modelHeading.isEnabled() ? 1f : .5f);
        effortHeading.setEnabled(canEditEffort);
        policyHeading.setEnabled(changeAllowed);
        effortHeading.setAlpha(canEditEffort ? 1f : .5f);
        policyHeading.setAlpha(changeAllowed ? 1f : .5f);
        modelChevron.setRotation(expandedSection == MODEL_SECTION ? 90f : 0f);
        effortChevron.setRotation(expandedSection == EFFORT_SECTION ? 90f : 0f);
        policyChevron.setRotation(expandedSection == POLICY_SECTION ? 90f : 0f);
        modelGroup.setVisibility(expandedSection == MODEL_SECTION ? VISIBLE : GONE);
        effortGroup.setVisibility(expandedSection == EFFORT_SECTION ? VISIBLE : GONE);
        policyGroup.setVisibility(!remote && expandedSection == POLICY_SECTION ? VISIBLE : GONE);
        policyHeading.setVisibility(remote ? GONE : VISIBLE);
        effortDivider.setVisibility(remote ? GONE : VISIBLE);
        policyDivider.setVisibility(remote ? GONE : VISIBLE);
        clear.setVisibility(remote ? GONE : VISIBLE);
        refreshChoices(modelChoices, modelChecks, models, model,
            changeModelAllowed);
        for (int i = 0; i < models.length; ++i) {
            boolean visible = provider != null && provider.models.contains(models[i]);
            modelChoices.get(i).setVisibility(visible ? VISIBLE : GONE);
            modelChoices.get(i).setEnabled(visible && changeModelAllowed);
        }
        refreshChoices(effortChoices, effortChecks, EFFORTS, effort, canEditEffort);
        // Keep the same popup and rows alive while a correlated owner ACK changes models.
        for (int index = 0; index < EFFORTS.length; index++)
            effortChoices.get(index).setVisibility(
                AIAssistantModelSettings.supportedEffortForModel(model, EFFORTS[index]) ? VISIBLE : GONE);
        refreshChoices(policyChoices, policyChecks, POLICIES, policy, changeAllowed);
        clear.setEnabled(clearAllowed);
        clear.setAlpha(clearAllowed ? 1f : .5f);
    }

    private void refreshChoices(List<View> choices, List<ImageView> checks, String[] values,
                                String selected, boolean allowed) {
        for (int i = 0; i < values.length; i++) {
            choices.get(i).setEnabled(allowed);
            choices.get(i).setSelected(values[i].equals(selected));
            choices.get(i).setAlpha(allowed ? 1f : .5f);
            checks.get(i).setVisibility(values[i].equals(selected) ? VISIBLE : INVISIBLE);
        }
    }

    private LinearLayout options(String[] titles, String[] values, List<View> choices,
                                 List<ImageView> checks, int section) {
        LinearLayout group = new LinearLayout(getContext());
        group.setOrientation(VERTICAL);
        group.setPadding(0, dp(4), 0, dp(4));
        // Checks distinguish the selected choice; a transparent group preserves the outer
        // contour during expansion instead of painting over its vertical edges.
        group.setBackgroundColor(Color.TRANSPARENT);
        for (int i = 0; i < values.length; i++) {
            String value = values[i];
            LinearLayout row = new LinearLayout(getContext());
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(42), 0, dp(18), 0);
            row.setContentDescription(titles[i]);
            row.setFocusable(true);
            TextView title = text(titles[i], MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
            row.addView(title, new LayoutParams(0, -2, 1));
            ImageView check = icon(R.drawable.ic_ai_menu_check, MaiChatTheme.ACCENT);
            row.addView(check, new LayoutParams(dp(12), dp(12)));
            row.setOnClickListener(ignored -> {
                if (!row.isEnabled() || row.getVisibility() != VISIBLE || expandedSection != section) return;
                if (section == PROVIDER_SECTION) {
                    Provider chosen = Provider.values()[choices.indexOf(row)];
                    browsing = chosen == Provider.of(model) ? null : chosen;
                    toggle(MODEL_SECTION);
                    return;
                }
                if (section == MODEL_SECTION) {
                    if (changeModelAllowed && !value.equals(model)) listener.selectModel(value);
                    return;
                }
                if (!changeAllowed) return;
                if (section == EFFORT_SECTION) {
                    if (!AIAssistantModelSettings.supportedEffortForModel(model, value)) return;
                    if (!value.equals(effort)) listener.selectEffort(value);
                } else if (!value.equals(policy)) listener.selectPolicy(value);
            });
            choices.add(row);
            checks.add(check);
            group.addView(row, match(dp(44)));
        }
        return group;
    }

    private View heading(String title, int drawable, TextView value, ImageView chevron,
                         OnClickListener clicked) {
        LinearLayout row = new LinearLayout(getContext());
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(14), 0, dp(14), 0);
        row.setContentDescription(title);
        row.setFocusable(true);
        row.setOnClickListener(clicked);
        int color = value == null ? MaiChatTheme.DANGER : MaiChatTheme.TEXT;
        // Keep a consistent icon column without changing the vectors' visible proportions.
        int iconHeight = drawable == R.drawable.ic_ai_menu_sparkles ? 22
            : drawable == R.drawable.ic_ai_menu_trash ? 20 : 18;
        row.addView(icon(drawable, color), new LayoutParams(dp(18), dp(iconHeight)));
        TextView caption = text(title, MaiChatTypographyTokens.Role.DETAIL, color);
        caption.setTypeface(medium());
        LayoutParams captionParams = new LayoutParams(value == null ? 0 : LayoutParams.WRAP_CONTENT,
            LayoutParams.WRAP_CONTENT, value == null ? 1 : 0);
        captionParams.leftMargin = dp(10);
        row.addView(caption, captionParams);
        if (value != null) {
            // A non-scrolling single line keeps the current selection right-aligned even
            // while the popup changes height and the weighted column is remeasured.
            value.setMaxLines(1);
            value.setEllipsize(android.text.TextUtils.TruncateAt.END);
            value.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
            LayoutParams detail = new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1);
            detail.leftMargin = dp(8);
            detail.rightMargin = dp(8);
            row.addView(value, detail);
        }
        if (chevron != null) row.addView(chevron, new LayoutParams(dp(11), dp(11)));
        return row;
    }

    private ImageView icon(int drawable, int tint) {
        ImageView icon = new ImageView(getContext());
        icon.setImageResource(drawable);
        icon.setColorFilter(tint);
        icon.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        return icon;
    }

    private View addDivider() {
        View divider = new View(getContext());
        divider.setBackgroundColor(MaiChatTheme.BORDER);
        LayoutParams params = match(1);
        params.leftMargin = dp(42);
        addView(divider, params);
        return divider;
    }

    private TextView text(String text, MaiChatTypographyTokens.Role size, int color) {
        return MaiChatTheme.text(getContext(), text, size, color);
    }

    private static Typeface medium() {
        return MaiChatTypography.semibold();
    }

    private LayoutParams match(int height) { return new LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, height); }
    private int dp(float value) { return Math.round(value * getResources().getDisplayMetrics().density); }
}
