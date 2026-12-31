// 文件作用：Android 创作中心的会话、消息和 Agent 交互。
// AIAssistantPanel 负责面板呈现、输入处理和状态反馈。
// 类型关系：AIAssistantPanel extends LinearLayout implements AIAssistantController.Listener。
// 主要入口：onScrollStateChanged、onTextChanged、onAttachedToWindow、onDetachedFromWindow。
package com.kongshang.maichat;

import com.kongshang.maichat.tools.MobileScreenCaptureService;
import com.kongshang.maichat.tools.MobileBrowserTools;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.ContentValues;
import android.content.ContentUris;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.ColorDrawable;
import android.media.MediaMetadataRetriever;
import android.media.MediaPlayer;
import android.net.Uri;
import android.os.Build;
import android.os.Looper;
import android.os.Environment;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.view.VelocityTracker;
import android.widget.*;
import androidx.core.content.FileProvider;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.URLConnection;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.*;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

/** Stable composer + recycled rows. Only bounded private intake commits precede editor clearing;
 * native calls, media I/O and delivery work stay on the controller worker. */
final class AIAssistantPanel extends LinearLayout implements AIAssistantController.Listener {
    private static final int MAX_MEDIA_ATTACHMENTS = 10;
    static final int REQUEST_FILE = 7107;
    static final int REQUEST_IMAGE = 7108;
    static final int REQUEST_CAMERA = 7109;
    static final int REQUEST_CAMERA_PERMISSION = 7110;
    static final int REQUEST_MUSIC = 7111;
    static final int REQUEST_MUSIC_PERMISSION = 7112;
    private final Activity activity;
    final AIAssistantController controller;
    private final MaiVideoCircle videoCircle;
    private final MobileBrowserTools browser;
    private final LinearLayout browserHost;
    private final ImageButton videoCircleEntry;
    private final ImageButton taskEntry;
    private boolean videoCircleAvailable;
    private String videoCircleAccount = "";
    private final LocalMusicPlayer localMusicPlayer;
    private final LinearLayout musicMiniBar;
    private final TextView musicMiniTitle;
    final EditText composer;
    final ImageButton send;
    private final ImageButton voiceModeButton, attachmentButton;
    private final Button voiceHoldButton;
    private final TextView error;
    private final TextView syncStatus;
    private final LatestMessageList list;
    private final LinearLayout pending;
    private final LinearLayout attachmentSection, attachmentTray;
    private final MaiIMAttachmentPanel attachmentPanel;
    private boolean keyboardVisible;
    private final LinearLayout inputRow;
    private final LinearLayout quoteSection;
    private final TextView quoteText;
    private final TextView attachmentCount;
    private final MessageAdapter adapter = new MessageAdapter();
    private final AIAssistantArtifactThumbnail artifactThumbnails;
    private int artifactPreviewGeneration;
    private AIAssistantController.State state;
    private AIAssistantTaskDialog taskDialog;
    private long taskDialogAccountGeneration;
    private String selected = "", pendingSignature = "";
    private String renderedMessagesSession = "", pendingLatestSession = "";
    private int renderedMessageHash, renderedMessageLength;
    private int lastRemoteRestoreGeneration;
    private final Map<String, String> drafts = new HashMap<>();
    private final Map<String, List<AIAssistantController.ImportedFile>> attachments = new HashMap<>();
    private final Map<String, Integer> pendingMediaImports = new HashMap<>();
    private List<AIAssistantController.ImportedFile> renderedAttachmentFiles = Collections.emptyList();
    private String renderedAttachmentOwner = "";
    private int renderedAttachmentPending = -1;
    private final Set<String> deletedSessions = new HashSet<>();
    private final Set<String> remoteAttachmentTargets = new HashSet<>();
    private final Set<String> expanded = new HashSet<>();
    // 图片请求按账号、会话读取代次和元数据去重；失败只由显式重试重新发起。
    private final Set<String> requestedRemoteImages = new HashSet<>();
    private final Map<String, String> remoteImageErrors = new HashMap<>();
    // 重新发布按逻辑图片去重，回执更新不能让同一在途请求重新开放点击。
    private final Set<String> remoteImagePublications = new HashSet<>(), remoteImageDecodeFailures = new HashSet<>();
    private final Map<String, String> remoteImagePublicationErrors = new HashMap<>();
    // 只供只读的卡片/阶段元数据使用；折叠工具的原始输入输出不会在 bind 时反复解 JSON。
    private List<JSONObject> messages = Collections.emptyList();
    private boolean following = true;
    private boolean historyScrolling, olderRequestPending, olderReadFinished, applyingMessages;
    private int previousHistoryFirst = -1, previousHistoryTop;
    private long historyDemandGeneration, historyScrollGeneration;
    private volatile long messagePreparation;
    private boolean preparingMessages;
    private String preparingOwner = "";
    private int preparingHash, preparingLength;
    private boolean visibleToUser = true;
    private File pendingCameraFile;
    private Consumer<String> pendingAgentCamera, pendingAgentMusic;
    private boolean agentCameraRequestActive, agentMusicRequestActive;
    private String pendingMediaSession, pendingFileSession, pendingCameraSession;
    private SessionDrawerHost sessionDrawerHost;
    private FrameLayout sessionConversationCard;
    private LinearLayout sessionConversation;
    private View bottomNavigation;
    private LinearLayout sessionDrawer;
    private View sessionDrawerReturn, sessionDrawerShade;
    private TextView sessionDrawerStatus;
    private ImageButton sessionDrawerCreate;
    private String sessionNavigationStatus = "";
    private float sessionDrawerDistance;
    private boolean sessionDrawerExpanded, sessionDrawerSettling;
    private android.animation.ValueAnimator sessionDrawerAnimator;
    private int sessionDrawerMotionGeneration;
    private final Set<String> collapsedSessionDevices = new HashSet<>();
    private PopupWindow actionPopup;
    private AIAssistantActionMenu actionMenu;
    private ScrollView actionScroll;
    private View actionAnchor;
    private View stopAction;
    private String stopTurn = "";
    private String actionOwner = "", actionRoomOwner = "", actionEffort = "high", actionPolicy = "on-request";
    private boolean actionRemote, settingsSavePending;
    private long actionAccountGeneration, actionOperationGeneration;
    private LinearLayout sessionDrawerList;
    private ScrollView sessionDrawerScroll;
    private String sessionDrawerSignature = "";
    private JSONObject quotedMessage;
    private String quoteSession = "";
    private boolean navigationPending;
    private int navigationGeneration;
    private final VoiceRecordingController voiceRecorder;
    private final SpeechRecognizer speechRecognizer;
    private boolean voiceMode, voiceRecording, cancelVoice, attachmentPanelVisible;
    private String voicePartialText = "";
    private int voiceGeneration;
    private String restoredOutgoingId = "";
    private final ComposerVoiceResultGuard voiceResultGuard = new ComposerVoiceResultGuard();
    private VoiceTranscriptionOverlay transcriptionOverlay;
    private VoiceTranscriptionResult transcription;
    private final Runnable elapsed = new Runnable() {
        @Override
        public void run() {
            if (!isAttachedToWindow() || !visibleToUser)
                return;
            updateVisibleMessageTimes();
            postDelayed(this, 1000);
        }
    };
    /** 外观重建只保留已完成的草稿数据，不持有旧 Activity/View 或在途导入、转写任务。 */
    static final class DraftSnapshot {
        private final String selected, quotedMessage, quoteSession;
        private final Map<String, String> drafts;
        private final Map<String, List<AIAssistantController.ImportedFile>> attachments;
        private final Set<String> remoteAttachmentTargets;
        private final int restoreGeneration;
        private DraftSnapshot(AIAssistantPanel panel) {
            selected = panel.selected;
            Map<String, String> text = new HashMap<>(panel.drafts);
            // 当前编辑器不依赖切会话才落入 drafts；空会话键同样是有效的新建草稿。
            text.put(selected, panel.composer.getText().toString());
            drafts = Collections.unmodifiableMap(text);
            Map<String, List<AIAssistantController.ImportedFile>> files = new HashMap<>();
            for (Map.Entry<String, List<AIAssistantController.ImportedFile>> entry : panel.attachments.entrySet())
                // ImportedFile 只有 final String/boolean 字段；冻结容器后不会共享可变 View 状态。
                files.put(entry.getKey(), Collections.unmodifiableList(new ArrayList<>(entry.getValue())));
            attachments = Collections.unmodifiableMap(files);
            remoteAttachmentTargets = Collections.unmodifiableSet(new HashSet<>(panel.remoteAttachmentTargets));
            quotedMessage = panel.quotedMessage == null ? "" : panel.quotedMessage.toString();
            quoteSession = panel.quoteSession;
            restoreGeneration = panel.lastRemoteRestoreGeneration;
        }
    }
    DraftSnapshot exportDrafts() {
        if (android.os.Looper.myLooper() != android.os.Looper.getMainLooper())
            throw new IllegalStateException("Draft snapshots must be captured on the main thread");
        return new DraftSnapshot(this);
    }
    /** 同账号的新面板构造后、加入 View 层级前调用，先恢复 selected 和 composer 再订阅状态。 */
    void restoreDrafts(DraftSnapshot snapshot) {
        if (android.os.Looper.myLooper() != android.os.Looper.getMainLooper())
            throw new IllegalStateException("Draft snapshots must be restored on the main thread");
        if (snapshot == null) return;
        drafts.clear(); drafts.putAll(snapshot.drafts);
        attachments.clear();
        for (Map.Entry<String, List<AIAssistantController.ImportedFile>> entry : snapshot.attachments.entrySet())
            attachments.put(entry.getKey(), new ArrayList<>(entry.getValue()));
        remoteAttachmentTargets.clear(); remoteAttachmentTargets.addAll(snapshot.remoteAttachmentTargets);
        lastRemoteRestoreGeneration = snapshot.restoreGeneration;
        // 若调用方已经收过状态，以当前控制器会话为准；首次状态到达时不能把旧空编辑器
        // 写回恢复的空会话键，也不能把当前文字误记到另一会话。
        selected = state == null ? snapshot.selected : state.selected;
        composer.setText(drafts.getOrDefault(selected, ""));
        composer.setSelection(composer.length());
        quoteSession = snapshot.quoteSession;
        try {
            quotedMessage = snapshot.quotedMessage.isEmpty() ? null : new JSONObject(snapshot.quotedMessage);
        } catch (org.json.JSONException invalid) {
            // 引用是附加状态；其损坏不能丢弃已经恢复的正文和附件。
            quotedMessage = null; quoteSession = "";
        }
        updateSend(); updateAttachments(); updateQuote();
    }
    AIAssistantPanel(Activity activity) {
        this(activity, AIAssistantController.shared(activity),
            activity instanceof MainActivity ? ((MainActivity) activity).voiceRecorderForAssistant() : null,
            activity instanceof MainActivity ? ((MainActivity) activity).speechRecognizerForAssistant() : null);
    }
    AIAssistantPanel(Activity activity, AIAssistantController controller) {
        this(activity, controller, null, null);
    }
    AIAssistantPanel(Activity activity, AIAssistantController controller,
                     VoiceRecordingController voiceRecorder, SpeechRecognizer speechRecognizer) {
        this(activity, controller, voiceRecorder, speechRecognizer,
            activity instanceof MainActivity
                ? ((MainActivity) activity).browserForAssistant() : null);
    }
    AIAssistantPanel(Activity activity, AIAssistantController controller,
                     VoiceRecordingController voiceRecorder, SpeechRecognizer speechRecognizer,
                     MobileBrowserTools browser) {
        super(activity);
        this.activity = activity;
        this.artifactThumbnails = activity instanceof MainActivity ? ((MainActivity) activity).messageArtifacts() : new AIAssistantArtifactThumbnail();
        this.controller = controller;
        this.videoCircle = new MaiVideoCircle(activity);
        this.browser = browser;
        this.localMusicPlayer = new LocalMusicPlayer(activity, this::refreshMusicMiniBar);
        this.voiceRecorder = voiceRecorder;
        this.speechRecognizer = speechRecognizer;
        setOrientation(VERTICAL);
        setFocusableInTouchMode(true);
        setBackgroundColor(MaiChatTheme.PANEL);
        MarkdownRenderer.initialize(activity);
        FrameLayout header = new FrameLayout(activity);
        header.setBackgroundColor(MaiChatTheme.PAGE);
        ImageButton sessionsButton = headerIcon(R.drawable.ic_ai_sidebar, "打开对话列表", v -> sessions());
        compactNavigationIcon(sessionsButton);
        FrameLayout.LayoutParams sessionsParams = new FrameLayout.LayoutParams(dp(44), dp(44),
            Gravity.START | Gravity.CENTER_VERTICAL);
        sessionsParams.setMarginStart(dp(16));
        header.addView(sessionsButton, sessionsParams);
        // Match the mobile conversation header. Resolve the owner on tap, never at popup creation.
        taskEntry = headerIcon(R.drawable.ic_feature_schedule, "定时任务", v -> {
            AIAssistantController.State owner = state;
            if (owner == null || owner.selected.isEmpty() || navigationPending) return;
            dismissTaskDialog();
            taskDialogAccountGeneration = MaiChatAuthClient.shared(activity).accountSessionGeneration();
            taskDialog = new AIAssistantTaskDialog(activity, controller, owner);
            taskDialog.show();
        });
        taskEntry.setTag("ai-session-tasks-entry");
        taskEntry.setVisibility(GONE);
        compactNavigationIcon(taskEntry);
        FrameLayout.LayoutParams taskParams = new FrameLayout.LayoutParams(dp(44), dp(44),
            Gravity.START | Gravity.CENTER_VERTICAL);
        taskParams.setMarginStart(dp(68));
        header.addView(taskEntry, taskParams);
        videoCircleEntry = headerIcon(R.drawable.ic_feature_video, "视频圈",
            v -> new MaiVideoCircleDialog(activity, videoCircle).show());
        compactNavigationIcon(videoCircleEntry);
        videoCircleEntry.setVisibility(GONE);
        FrameLayout.LayoutParams circleParams = new FrameLayout.LayoutParams(dp(44), dp(44),
            Gravity.END | Gravity.CENTER_VERTICAL);
        circleParams.setMarginEnd(dp(68));
        header.addView(videoCircleEntry, circleParams);
        ImageButton moreButton = headerIcon(R.drawable.ic_ai_more, "更多", null);
        compactNavigationIcon(moreButton);
        moreButton.setOnClickListener(v -> menu(v));
        FrameLayout.LayoutParams moreParams = new FrameLayout.LayoutParams(dp(44), dp(44),
            Gravity.END | Gravity.CENTER_VERTICAL);
        moreParams.setMarginEnd(dp(16));
        header.addView(moreButton, moreParams);
        addView(header, new LayoutParams(LayoutParams.MATCH_PARENT, dp(54)));
        View headerDivider = new View(activity);
        headerDivider.setBackgroundColor(androidx.core.graphics.ColorUtils.setAlphaComponent(MaiChatTheme.TEXT, 26));
        addView(headerDivider, new LayoutParams(LayoutParams.MATCH_PARENT, Math.max(1, Math.round(dp(10) / 20f))));
        browserHost = new LinearLayout(activity);
        browserHost.setOrientation(VERTICAL);
        browserHost.setVisibility(GONE);
        addView(browserHost, new LayoutParams(LayoutParams.MATCH_PARENT, dp(300)));
        list = new LatestMessageList();
        list.setStackFromBottom(false);
        list.setTranscriptMode(ListView.TRANSCRIPT_MODE_NORMAL);
        // The list paints the boundary itself so bottom-stacked rows have no leading rule.
        list.setDivider(null);
        // Only real message rows reserve a divider. ListView's global divider
        // would also insert an empty line above the transient execution status.
        list.setDividerHeight(0);
        list.setSelector(android.R.color.transparent);
        list.setPadding(dp(16), 0, dp(16), dp(24));
        // 内容保留留白，滚动指示条独立贴视图边缘，与 iOS 的全宽滚动区域一致。
        list.setScrollBarStyle(View.SCROLLBARS_OUTSIDE_OVERLAY);
        list.setClipToPadding(false);
        list.setAdapter(adapter);
        list.setOnScrollListener(new AbsListView.OnScrollListener() {
            @Override
            public void onScrollStateChanged(AbsListView view, int scrollState) {
                historyScrolling = scrollState != SCROLL_STATE_IDLE;
                if (scrollState == SCROLL_STATE_TOUCH_SCROLL) {
                    // The first user movement may precede an onScroll callback
                    // after a new/cleared page. Start from the actual viewport.
                    previousHistoryFirst = view.getFirstVisiblePosition();
                    previousHistoryTop = view.getChildCount() == 0 ? 0 : view.getChildAt(0).getTop();
                }
                if (scrollState != SCROLL_STATE_IDLE) {
                    following = false;
                    pendingLatestSession = "";
                    list.cancelHistoryRestore();
                } else if (atBottom())
                    following = true;
            }
            @Override
            public void onScroll(AbsListView view, int first, int count, int total) {
                int top = view.getChildCount() == 0 ? 0 : view.getChildAt(0).getTop();
                boolean upward = previousHistoryFirst >= 0 && (first < previousHistoryFirst
                    || first == previousHistoryFirst && top > previousHistoryTop);
                previousHistoryFirst = first; previousHistoryTop = top;
                if (historyScrolling && upward && first <= 2 && !applyingMessages && !list.restoringHistory)
                    requestOlderHistory();
            }
        });
        list.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            if (following && b - t != ob - ot)
                locateLatest();
        });
        ChatKeyboardDismissal messageSurface = new ChatKeyboardDismissal(activity, () -> {
            hideKeyboard();
            hideAttachmentPanel();
        });
        messageSurface.addView(list, new FrameLayout.LayoutParams(-1, -1));
        addView(messageSurface, new LayoutParams(LayoutParams.MATCH_PARENT, 0, 1));
        pending = column();
        pending.setPadding(dp(12), 0, dp(12), 0);
        addView(pending, matchWrap());
        syncStatus = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.ACCENT);
        syncStatus.setPadding(dp(16), dp(8), dp(16), dp(8));
        syncStatus.setBackgroundColor(MaiChatTheme.ACCENT_SOFT);
        syncStatus.setVisibility(GONE);
        addView(syncStatus, matchWrap());
        error = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.DANGER);
        error.setPadding(dp(14), dp(5), dp(14), dp(5));
        error.setTextIsSelectable(true);
        error.setOnClickListener(view -> controller.retryLastRemoteInput());
        error.setVisibility(GONE);
        addView(error, matchWrap());
        View composerDivider = new View(activity);
        composerDivider.setBackgroundColor(androidx.core.graphics.ColorUtils.setAlphaComponent(MaiChatTheme.TEXT, 26));
        addView(composerDivider, new LayoutParams(LayoutParams.MATCH_PARENT, Math.max(1, Math.round(dp(10) / 20f))));
        // 紧邻输入框显示主请求窗口占用；点击展开真实来源与累计，避免把费用统计当上下文。
        // Mobile keeps the composer next to the conversation. Usage data stays in the model.
        LinearLayout composerArea = column();
        composerArea.setBackgroundColor(MaiChatTheme.PAGE);
        quoteSection = row();
        quoteSection.setGravity(Gravity.CENTER_VERTICAL);
        quoteSection.setPadding(dp(16), dp(8), dp(16), dp(8));
        quoteSection.setBackgroundColor(MaiChatTheme.ACCENT_SOFT);
        TextView quoteIcon = text("↩", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.ACCENT);
        quoteSection.addView(quoteIcon, new LayoutParams(dp(28), LayoutParams.WRAP_CONTENT));
        quoteText = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.TEXT);
        quoteText.setMaxLines(2);
        quoteText.setEllipsize(android.text.TextUtils.TruncateAt.END);
        quoteSection.addView(quoteText, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
        TextView cancelQuote = text("×", MaiChatTypographyTokens.Role.HEADING1, MaiChatTheme.SECONDARY);
        cancelQuote.setGravity(Gravity.CENTER);
        cancelQuote.setContentDescription("取消引用");
        cancelQuote.setOnClickListener(view -> {
            quotedMessage = null;
            quoteSession = "";
            updateQuote();
        });
        quoteSection.addView(cancelQuote, new LayoutParams(dp(32), dp(32)));
        quoteSection.setVisibility(GONE);
        composerArea.addView(quoteSection, matchWrap());
        attachmentSection = column();
        attachmentSection.setPadding(dp(16), dp(10), dp(16), 0);
        attachmentCount = text("待发送附件", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        attachmentCount.setTypeface(MaiChatTypography.semibold());
        attachmentSection.addView(attachmentCount, matchWrap());
        HorizontalScrollView attachmentScroll = new HorizontalScrollView(activity);
        attachmentScroll.setHorizontalScrollBarEnabled(false);
        attachmentTray = row();
        attachmentScroll.addView(attachmentTray);
        attachmentSection.addView(attachmentScroll, matchWrap());
        attachmentSection.setVisibility(GONE);
        composerArea.addView(attachmentSection, matchWrap());

        inputRow = row();
        inputRow.setGravity(Gravity.BOTTOM);
        ChatComposerStyle.spacing(inputRow, true, false);
        voiceModeButton = circularIcon(R.drawable.ic_ai_voice, "切换到按住转文字", true,
            v -> setVoiceMode(!voiceMode));
        inputRow.addView(voiceModeButton, new LayoutParams(dp(44), dp(44)));

        FrameLayout inputSurface = new FrameLayout(activity);
        composer = new ComposerEditText(activity);
        composer.setTag("ai-composer");
        composer.setContentDescription("创作中心消息输入框");
        composer.setHint("可按住 转文字");
        MaiChatTypography.apply(composer, MaiChatTypographyTokens.Role.BODY);
        GrowingMessageEditText.configureSendInput(composer);
        composer.setMinLines(1);
        composer.setMaxLines(6);
        ChatComposerStyle.editor(composer);
        composer.setOnEditorActionListener((view, action, event) -> {
            if (!GrowingMessageEditText.isSendAction(composer, action, event)) return false;
            send();
            return true;
        });
        composer.addTextChangedListener(new TextWatcher() {
            private boolean hasText = android.text.TextUtils.getTrimmedLength(composer.getText()) > 0;
            @Override
            public void beforeTextChanged(CharSequence s, int st, int c, int a) {}
            @Override
            public void onTextChanged(CharSequence s, int st, int before, int count) {
                if (voiceResultGuard.edited() && transcriptionOverlay != null) invalidateVoiceTranscription();
                // While typing, only crossing the empty/nonempty boundary changes these controls.
                boolean next = android.text.TextUtils.getTrimmedLength(s) > 0;
                if (next != hasText) {
                    hasText = next;
                    updateSend();
                }
            }
            @Override
            public void afterTextChanged(Editable e) {}
        });
        composer.setOnFocusChangeListener((v, focused) -> {
            if (focused) {
                hideAttachmentPanel();
                following = true;
                locateLatest();
            }
        });
        inputSurface.addView(composer, new FrameLayout.LayoutParams(
            LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
        voiceHoldButton = button("按住转文字", "按住转文字", null);
        MaiChatTypography.apply(voiceHoldButton, MaiChatTypographyTokens.Role.BODY);
        voiceHoldButton.setTextColor(MaiChatTheme.TEXT);
        voiceHoldButton.setSingleLine(true);
        voiceHoldButton.setEllipsize(android.text.TextUtils.TruncateAt.END);
        voiceHoldButton.setBackground(ChatComposerStyle.field(activity, MaiChatTheme.GROUPED_PAGE));
        voiceHoldButton.setOnTouchListener((view, event) -> voiceTouch(event));
        voiceHoldButton.setVisibility(GONE);
        inputSurface.addView(voiceHoldButton, new FrameLayout.LayoutParams(
            LayoutParams.MATCH_PARENT, dp(44)));
        // 可见空编辑器与独立语音按钮复用同一录音器；短按和已有草稿保留系统编辑行为。
        ComposerVoiceInput.attach(composer, new ComposerVoiceInput.Listener() {
            @Override public boolean start(float rawX, float rawY) {
                if (voiceRecorder == null || state == null || !state.ready)
                    return false;
                if (activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                    != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                    activity.requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO},
                        REQUEST_AUDIO_PERMISSION);
                    return false;
                }
                hideKeyboard();
                return beginVoice(rawX, rawY);
            }
            @Override public void move(float rawX, float rawY) {
                if (transcriptionOverlay != null) transcriptionOverlay.move(rawX, rawY);
            }
            @Override public void finish(float rawX, float rawY, boolean cancelled) {
                if (transcriptionOverlay != null)
                    finishTranscription(transcription, cancelled ? VoiceTranscriptionOverlay.Action.CANCEL
                        : transcriptionOverlay.move(rawX, rawY));
            }
            @Override public void detached() { if (transcriptionOverlay != null) invalidateVoiceTranscription(); }
        });
        LayoutParams inputParams = new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1);
        inputParams.setMargins(dp(4), 0, dp(4), 0);
        inputRow.addView(inputSurface, inputParams);

        attachmentButton = circularIcon(R.drawable.ic_ai_add, "展开更多功能", false,
            v -> setAttachmentPanelVisible(!attachmentPanelVisible));
        inputRow.addView(attachmentButton, new LayoutParams(dp(44), dp(44)));
        // Running a turn must not change the width of the input. Stop is
        // bound to the active turn when the conversation menu opens.
        send = circularIcon(R.drawable.ic_ai_send, "发送给 AI", false, v -> send());
        send.setVisibility(GONE);
        LayoutParams sendParams = new LayoutParams(dp(44), dp(44));
        sendParams.leftMargin = dp(8);
        inputRow.addView(send, sendParams);
        musicMiniBar = row();
        musicMiniBar.setGravity(Gravity.CENTER_VERTICAL);
        musicMiniBar.setPadding(dp(12), 0, dp(6), 0);
        musicMiniBar.setBackground(MaiChatTheme.rounded(
            MaiChatTheme.ACCENT_SOFT, 11, activity));
        TextView note = text("♫", MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.ACCENT);
        musicMiniBar.addView(note, new LayoutParams(dp(28), dp(38)));
        musicMiniTitle = text("", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
        musicMiniTitle.setSingleLine(true);
        musicMiniTitle.setEllipsize(android.text.TextUtils.TruncateAt.END);
        musicMiniBar.addView(musicMiniTitle, new LayoutParams(0, dp(38), 1));
        Button reopenMusic = button("播放器", "打开音乐播放器",
            v -> localMusicPlayer.reopen());
        reopenMusic.setTextColor(MaiChatTheme.ACCENT);
        reopenMusic.setBackgroundColor(Color.TRANSPARENT);
        musicMiniBar.addView(reopenMusic, new LayoutParams(dp(74), dp(38)));
        Button stopMusic = button("×", "停止音乐", v -> localMusicPlayer.close());
        stopMusic.setTextColor(MaiChatTheme.SECONDARY);
        stopMusic.setBackgroundColor(Color.TRANSPARENT);
        musicMiniBar.addView(stopMusic, new LayoutParams(dp(34), dp(38)));
        musicMiniBar.setVisibility(GONE);
        LayoutParams musicBarSize = matchWrap();
        musicBarSize.setMargins(dp(16), dp(6), dp(16), 0);
        composerArea.addView(musicMiniBar, musicBarSize);
        composerArea.addView(inputRow, matchWrap());

        attachmentPanel = MaiIMAttachmentPanel.creator(activity, action -> {
            hideAttachmentPanel();
            switch (action) {
                case ALBUM: openMediaPicker(); break;
                case CAMERA: requestCamera(); break;
                case FILE: openTextFilePicker(); break;
                case MUSIC: showMusicSourceChooser(); break;
                case SCREEN: toggleScreenSharing(); break;
            }
        });
        // Pre-R decor views may consume IME insets before they reach the editor.
        // Read from the root after resize as well as observing normal inset dispatch.
        addOnLayoutChangeListener((v, l, t, r, b, oldL, oldT, oldR, oldB) -> {
            // Changing visibility inside layout leaves a stale weighted gap after refocus.
            if (b - t != oldB - oldT) v.post(() -> {
                androidx.core.view.WindowInsetsCompat insets = androidx.core.view.ViewCompat.getRootWindowInsets(v);
                if (insets != null) updateKeyboardVisibility(insets);
            });
        });
        androidx.core.view.ViewCompat.setOnApplyWindowInsetsListener(composerArea, (view, insets) -> {
            updateKeyboardVisibility(insets);
            return insets;
        });
        attachmentPanel.setVisibility(GONE);
        composerArea.addView(attachmentPanel, matchWrap());
        addView(composerArea, matchWrap());
        installSessionDrawer();
    }

    /** 按最终可用宽度测量草稿，连续 EDIT 不继承上次单行高度和内部滚动。 */
    static final class ComposerEditText extends EditText {
        ComposerEditText(Context context) { super(context); }

        @Override protected void onTextChanged(CharSequence text, int start, int before, int count) {
            super.onTextChanged(text, start, before, count);
            // 换行和发送按钮显隐由原生布局处理，单行连续输入不强制重测整页。
            if (text.length() == 0) scrollTo(0, 0);
        }

        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            super.onMeasure(widthSpec, heightSpec);
            int width = getMeasuredWidth() - getCompoundPaddingLeft() - getCompoundPaddingRight();
            if (width <= 0) return;
            android.text.Layout textLayout = getLayout();
            if (textLayout == null || textLayout.getWidth() != width) {
                textLayout = android.text.StaticLayout.Builder.obtain(getText(), 0, length(), getPaint(), width)
                    .setIncludePad(getIncludeFontPadding())
                    .setLineSpacing(getLineSpacingExtra(), getLineSpacingMultiplier())
                    .setBreakStrategy(getBreakStrategy()).setHyphenationFrequency(getHyphenationFrequency())
                    .build();
            }
            int lines = Math.min(textLayout.getLineCount(), Math.max(1, getMaxLines()));
            int desired = Math.max(getMinHeight(), textLayout.getLineTop(lines)
                + getCompoundPaddingTop() + getCompoundPaddingBottom());
            int height = resolveSize(desired, heightSpec);
            setMeasuredDimension(getMeasuredWidth(), height);
            // 超过六行仍保留原生光标滚动；能完整容纳的草稿不应被旧 viewport 裁顶。
            if (length() == 0 || textLayout.getLineCount() <= lines && height >= desired) scrollTo(0, 0);
        }
    }
    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (browser != null) browser.attach(browserHost);
        setForeground(true);
        probeVideoCircle();
    }
    @Override
    protected void onDetachedFromWindow() {
        ++artifactPreviewGeneration;
        setForeground(false);
        if (browser != null) browser.detach(browserHost);
        videoCircle.cancel();
        super.onDetachedFromWindow();
    }
    void setForeground(boolean value) {
        if (visibleToUser != value) controller.watchRemote(value);
        visibleToUser = value;
        if (!value) resetHistoryDemand();
        if (!value) dismissTaskDialog();
        if (browser != null) browser.setVisible(value);
        if (!value && sessionDrawerHost != null) {
            cancelSessionDrawerAnimation();
            sessionDrawerExpanded = false;
            sessionDrawerSettling = false;
            sessionDrawerHost.cancelTracking();
            applySessionDrawerDistance(0);
        }
        updateSessionDrawerGestureExclusion();
        if (!value) dismissActionMenu();
        if (!value && sharedMessageMenu != null) sharedMessageMenu.close();
        if (!value) {
            invalidateVoiceTranscription();
        }
        if (!value) updateHostVoiceOverlay(false, "");
        removeCallbacks(elapsed);
        if (value)
            controller.setListener(this);
        else
            controller.clearListener(this);
        if (value)
            post(elapsed);
    }
    @Override
    public void onState(AIAssistantController.State next) {
        if (browser != null) browser.sessionChanged(next.selected, next.remoteSession != null);
        if (next.remoteSession != null) remoteAttachmentTargets.add(next.selected);
        boolean changedSession = !messageOwner(state).equals(messageOwner(next))
            || state != null && state.data.optLong("remoteSelectionGeneration") != next.data.optLong("remoteSelectionGeneration");
        JSONArray nextRows = next.data.optJSONArray("messages");
        boolean cleared = !messages.isEmpty() && (nextRows == null || nextRows.length() == 0)
            || state != null && state.data.optLong("historyResetGeneration")
                != next.data.optLong("historyResetGeneration");
        if (changedSession || cleared) resetHistoryDemand();
        if (cleared && !changedSession) { following = true; pendingLatestSession = next.selected; }
        if (taskDialog != null && (changedSession
                || taskDialogAccountGeneration != MaiChatAuthClient.shared(activity).accountSessionGeneration()))
            dismissTaskDialog();
        if (actionPopup != null && (changedSession || actionRemote != (next.remoteSession != null)
                || actionAccountGeneration != MaiChatAuthClient.shared(activity).accountSessionGeneration()))
            dismissActionMenu();
        if (changedSession) {
            // An away/back transition also invalidates delayed file-thumbnail work.
            ++artifactPreviewGeneration;
            // 切走后即使又切回同一会话，也不能接收旧录音的迟到 final。
            invalidateVoiceTranscription();
            requestedRemoteImages.clear();
            remoteImageErrors.clear();
            remoteImagePublications.clear(); remoteImagePublicationErrors.clear(); remoteImageDecodeFailures.clear();
            String previous = selected;
            drafts.put(previous, composer.getText().toString());
            boolean firstSend = previous.isEmpty() && !next.selected.isEmpty()
                && next.selected.equals(next.data.optString("emptyDraftSession"));
            selected = next.selected;
            if (firstSend) {
                if (attachments.containsKey(previous))
                    attachments.put(selected, attachments.remove(previous));
                drafts.put(selected, drafts.remove(previous));
            }
            if (!firstSend)
                composer.setText(drafts.getOrDefault(selected, ""));
            if (!firstSend) {
                quotedMessage = null;
                quoteSession = "";
            }
            expanded.clear();
            following = true;
            pendingLatestSession = selected;
        }
        state = next;
        if (sharedMessageMenu != null) sharedMessageMenu.dismissIfStale();
        // Only a selected session can own scheduled tasks.
        taskEntry.setVisibility(next.selected.isEmpty() ? GONE : VISIBLE);
        applyOutgoingRecovery();
        String account = MaiChatAuthClient.shared(activity).accountId();
        if (!account.equals(videoCircleAccount)) probeVideoCircle();
        if (next.restoreGeneration != lastRemoteRestoreGeneration &&
            next.remoteSession != null && !next.restoreDraft.isEmpty() &&
            composer.getText().toString().isEmpty()) composer.setText(next.restoreDraft);
        if (next.restoreGeneration != lastRemoteRestoreGeneration) {
            for (Map.Entry<String,List<AIAssistantController.ImportedFile>> entry :
                    controller.consumeRemoteRestoredFiles().entrySet()) {
                List<AIAssistantController.ImportedFile> current = attachments
                    .computeIfAbsent(entry.getKey(),ignored -> new ArrayList<>());
                for (AIAssistantController.ImportedFile file : entry.getValue())
                    if (!current.contains(file)) current.add(file);
            }
        }
        lastRemoteRestoreGeneration = next.restoreGeneration;
        syncStatus.setText(next.syncStatus);
        syncStatus.setVisibility(next.syncStatus.isEmpty() ? GONE : VISIBLE);
        updateSessionDrawerStatus();
        error.setText(next.error);
        error.setVisibility(next.error.isEmpty() ? GONE : VISIBLE);
        updateAttachments();
        updateQuote();
        updateMessages();
        // Retry-only snapshots keep the same message fingerprint, rows and
        // reading anchor. Update only mounted metadata, before another layout.
        updateVisibleMessageTimes();
        updateSend();
        refreshVisibleRemoteImages();
        updatePending();
        refreshSessionDrawer();
        updateActionMenu();
    }
    private MessageActivityPresentation visibleActivity() {
        // Use the adapter's committed rows. The catalog can arrive a frame
        // earlier and must not make the execution footer the first bubble.
        return state != null && renderedMessagesSession.equals(messageOwner(state)) &&
            AIAssistantMessagePresentation.hasTurnPrompt(messages,
                state.runtime(state.selected).optString("turnId"))
            ? AIAssistantMessagePresentation.activity(state, controller.modelRetry(state)) : null;
    }
    private void updateVisibleMessageTimes() {
        MessageActivityPresentation next = visibleActivity();
        boolean changedCount = (activityTail == null) != (next == null);
        String anchor = ""; int top = 0;
        int first = list.getFirstVisiblePosition();
        if (changedCount && !following && first < messages.size() && list.getChildCount() > 0) {
            anchor = displayMessageId(messages.get(first)); top = list.getChildAt(0).getTop() - list.getPaddingTop();
        }
        activityTail = next;
        if (changedCount) {
            adapter.notifyDataSetChanged();
            if (!anchor.isEmpty()) list.restoreHistory(anchor, top, messageOwner(state));
            else if (following) locateLatest();
        }
        // Retry-only snapshots update one existing fixed-height tail. They do
        // not project/rebind history or notify its message adapter.
        for (int index = 0; index < list.getChildCount(); index++) {
            View row = list.getChildAt(index);
            if (row instanceof ActivityBubbleView && next != null) ((ActivityBubbleView) row).update(next);
        }
    }

    private void probeVideoCircle() {
        videoCircleAccount = MaiChatAuthClient.shared(activity).accountId();
        videoCircleAvailable = false;
        videoCircleEntry.setVisibility(GONE);
        if (videoCircleAccount.isEmpty()) return;
        String account = videoCircleAccount;
        videoCircle.request(MaiVideoCircle.FEED, new JSONObject(), result -> {
            if (!isAttachedToWindow() || !account.equals(videoCircleAccount)) return;
            videoCircleAvailable = result.ok();
            videoCircleEntry.setVisibility(videoCircleAvailable ? VISIBLE : GONE);
            adapter.notifyDataSetChanged();
        });
    }
    private void updateMessages() {
        if (state == null)
            return;
        if (renderedMessagesSession.equals(messageOwner(state))
            && renderedMessageHash == state.messageHash
            && renderedMessageLength == state.messageLength)
            return;
        if (preparingMessages && preparingOwner.equals(messageOwner(state))
            && preparingHash == state.messageHash && preparingLength == state.messageLength)
            return;
        JSONArray array = AIAssistantQuestionConversation.messages(state.data.optJSONArray("messages"),
            state.data.optJSONArray("questionMessages"), state.data.optJSONArray("questions"),
            state.data.optJSONArray("questionAnswerEchoes"), state.data.optJSONArray("messageDisplayUpdates"),
            state.data.optJSONArray("outgoingPrompts"));
        int count = array.length();
        List<JSONObject> next = new ArrayList<>();
        for (int i = 0; i < count; i++) {
            JSONObject row = array.optJSONObject(i);
            if (row != null && !AIAssistantMessagePresentation.emptyAssistant(row)) next.add(row);
        }
        AIAssistantController.State snapshot = state;
        String owner = messageOwner(snapshot);
        long preparation = ++messagePreparation;
        List<MarkdownRenderer.Presentation> sources = new ArrayList<>();
        if (olderRequestPending && !snapshot.data.optBoolean("loadingOlder")) {
            Set<String> known = new HashSet<>();
            for (JSONObject message : messages) known.add(displayMessageId(message));
            Set<String> needed = new LinkedHashSet<>();
            int first = Math.max(0, list.getFirstVisiblePosition());
            for (int index = first; index < Math.min(messages.size(), first + 24); index++)
                needed.add(displayMessageId(messages.get(index)));
            for (JSONObject message : next) {
                if (message.optString("role").equals("user")
                    || known.contains(displayMessageId(message)) && !needed.contains(displayMessageId(message))) continue;
                JSONArray parts = message.optJSONArray("parts");
                if (parts != null) for (int index = 0; index < parts.length(); index++) {
                    JSONObject part = parts.optJSONObject(index);
                    if (part != null && part.optString("kind").equals("text") && !part.optString("text").isEmpty())
                        sources.add(new MarkdownRenderer.Presentation(part.optString("text"), null));
                }
            }
        }
        preparingMessages = !sources.isEmpty();
        preparingOwner = owner; preparingHash = snapshot.messageHash; preparingLength = snapshot.messageLength;
        if (preparingMessages) {
            // SQL/remote reads already finish on the controller worker. Prepare
            // only this bounded added page and the current viewport before bind.
            MarkdownRenderer.preparePresentations(sources,
                () -> visibleToUser && preparation == messagePreparation,
                () -> {
                    if (preparation == messagePreparation && owner.equals(messageOwner(state))
                        && snapshot.messageHash == state.messageHash && snapshot.messageLength == state.messageLength)
                        applyPreparedMessages(next, snapshot);
                });
        } else applyPreparedMessages(next, snapshot);
    }
    private void applyPreparedMessages(List<JSONObject> next, AIAssistantController.State snapshot) {
        String owner = messageOwner(snapshot);
        if (!owner.equals(messageOwner(state))) return;
        // Capture at publication, after any scrolling performed while IO/parsing
        // was pending. A request-time anchor would replay an obsolete gesture.
        String anchor = "";
        int top = 0;
        int first = list.getFirstVisiblePosition();
        if (!following && renderedMessagesSession.equals(owner) && first < messages.size() && list.getChildCount() > 0) {
            anchor = displayMessageId(messages.get(first));
            top = list.getChildAt(0).getTop() - list.getPaddingTop();
        }
        preparingMessages = false;
        applyingMessages = true;
        messages = next;
        // 欢迎能力目录从顶部阅读，消息仍保留底部跟随；两者共用同一滚动容器。
        boolean welcome = next.isEmpty();
        list.setStackFromBottom(!welcome);
        list.setPadding(dp(welcome ? 16 : 12), dp(welcome ? 0 : 8),
            dp(welcome ? 16 : 12), dp(welcome ? 24 : 8));
        renderedMessagesSession = owner;
        renderedMessageHash = snapshot.messageHash;
        renderedMessageLength = snapshot.messageLength;
        // Markdown preparation can complete after the busy callback. Publish
        // the footer with the prepared rows in the same adapter transaction.
        activityTail = visibleActivity();
        adapter.notifyDataSetChanged();
        // Async Markdown preparation may finish after the original onState.
        updateSend();
        if (!anchor.isEmpty()) list.restoreHistory(anchor, top, owner);
        applyingMessages = false;
        finishOlderPresentation();
        if (following)
            locateLatest();
        if (!next.isEmpty() && selected.equals(pendingLatestSession)) {
            String target = selected;
            pendingLatestSession = "";
            list.post(() -> {
                if (!target.equals(selected) || !following) return;
                following = true;
                list.setSelection(list.getCount() - 1);
                locateLatest();
            });
        }
    }
    private void requestOlderHistory() {
        // Do not interpret a temporary adapter position as another gesture
        // while the current page still owes its normal-layout anchor restore.
        if (!visibleToUser || state == null || state.selected.isEmpty() || olderRequestPending
            || preparingMessages || list.hasPendingHistoryRestore() || state.data.optBoolean("loadingOlder")
            || !state.data.optBoolean("hasOlderMessages")) return;
        olderRequestPending = true; olderReadFinished = false;
        following = false; pendingLatestSession = "";
        long demand = ++historyDemandGeneration;
        String owner = messageOwner(state);
        controller.loadOlder(success -> {
            if (demand != historyDemandGeneration || !owner.equals(messageOwner(state))) return;
            olderReadFinished = true;
            if (!success) olderRequestPending = false;
            else finishOlderPresentation();
        });
    }
    private void finishOlderPresentation() {
        if (olderReadFinished && !preparingMessages && state != null && !state.data.optBoolean("loadingOlder")
            && renderedMessagesSession.equals(messageOwner(state)) && renderedMessageHash == state.messageHash
            && renderedMessageLength == state.messageLength) olderRequestPending = false;
    }
    private void resetHistoryDemand() {
        historyDemandGeneration++; messagePreparation++;
        olderRequestPending = false; olderReadFinished = false; preparingMessages = false;
        previousHistoryFirst = -1; historyScrollGeneration++;
        if (list != null) list.cancelHistoryRestore();
    }
    private static String displayMessageId(JSONObject message) {
        return message.optString("displayId", message.optString("id"));
    }
    private File displayFile(String path) {
        AIAssistantController.DisplayFile file = state == null ? null : state.displayFiles.get(path);
        return file != null && file.regular && !file.path.isEmpty() ? new File(file.path) : null;
    }
    private long displayFileBytes(String path) {
        AIAssistantController.DisplayFile file = state == null ? null : state.displayFiles.get(path);
        return file == null ? 0 : file.bytes;
    }
    private static String messageOwner(AIAssistantController.State value) {
        if (value == null) return "";
        String owner = value.remoteSession == null ? "local:" + value.selected
            : new JSONArray().put(value.remoteSession.optString("device_slot"))
                .put(value.remoteSession.optString("login_session_id")).put(value.selected).toString();
        return owner + "\0" + value.data.optString("remoteImageAccountId") + "\0"
            + value.data.optLong("remoteImageAccountGeneration");
    }
    private boolean atBottom() {
        if (list.getCount() == 0)
            return true;
        View last = list.getChildAt(list.getChildCount() - 1);
        return list.getLastVisiblePosition() == list.getCount() - 1 && last != null
            && last.getBottom() <= list.getHeight() - list.getPaddingBottom() + dp(30);
    }
    private void locateLatest() {
        list.showLatestContent();
    }
    private final class LatestMessageList extends ListView {
        private final ColorDrawable boundary = new ColorDrawable(MaiChatTheme.BORDER);
        private String restoreId = "", restoreOwner = "";
        private int restoreTop;
        private long restoreScrollGeneration;
        private boolean restoringHistory;
        LatestMessageList() {
            super(activity);
            boundary.setAlpha(204);
        }
        @Override protected void dispatchDraw(android.graphics.Canvas canvas) {
            super.dispatchDraw(canvas);
            // The activity indicator follows the previous body without a separator.
            int height = Math.max(1, Math.round(.5f * getResources().getDisplayMetrics().density));
            for (int i = 0; i < getChildCount(); i++) {
                View child = getChildAt(i);
                if (getFirstVisiblePosition() + i == 0 || !(child instanceof MessageRowView)) continue;
                int top = child.getTop() + child.getPaddingTop() / 2;
                boundary.setBounds(getPaddingLeft(), top, getWidth() - getPaddingRight(), top + height);
                boundary.draw(canvas);
            }
        }
        void restoreHistory(String id, int top, String owner) {
            restoreId = id; restoreTop = top; restoreOwner = owner;
            restoreScrollGeneration = historyScrollGeneration;
            requestLayout();
        }
        boolean hasPendingHistoryRestore() { return !restoreId.isEmpty(); }
        void cancelHistoryRestore() { restoreId = ""; historyScrollGeneration++; }
        @Override public boolean onTouchEvent(MotionEvent event) {
            if (event.getActionMasked() == MotionEvent.ACTION_DOWN
                || event.getActionMasked() == MotionEvent.ACTION_MOVE && !restoreId.isEmpty()) cancelHistoryRestore();
            return super.onTouchEvent(event);
        }
        @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
            super.onLayout(changed, l, t, r, b);
            if (restoreId.isEmpty()) return;
            String id = restoreId; restoreId = "";
            if (!restoreOwner.equals(messageOwner(state)) || restoreScrollGeneration != historyScrollGeneration) return;
            for (int index = 0; index < messages.size(); index++) if (id.equals(displayMessageId(messages.get(index)))) {
                restoringHistory = true;
                try { setSelectionFromTop(index, restoreTop); layoutChildren(); }
                finally { restoringHistory = false; }
                break;
            }
        }
        // 短消息使用系统的底部堆叠；当最后一条消息本身高于视口时，必须等真实行高
        // 可用后设置负偏移，才能看到该消息末尾，不能按字符数估算高度。
        void showLatestContent() {
            // 空态不是聊天消息，不能把高于视口的能力目录自动定位到最后一行。
            if (messages.isEmpty()) return;
            post(() -> {
                if (!following || messages.isEmpty() || getCount() == 0) return;
                int target = getCount() - 1;
                setSelection(target);
                postOnAnimation(() -> {
                    if (!following || messages.isEmpty() || target != getCount() - 1) return;
                    View last = getChildAt(target - getFirstVisiblePosition());
                    if (last == null) return;
                    int viewportHeight = getHeight() - getPaddingTop() - getPaddingBottom();
                    if (last.getHeight() > viewportHeight) {
                        int top = getPaddingTop() + viewportHeight - last.getHeight();
                        setSelectionFromTop(target, top);
                    }
                });
            });
        }
    }
    // Menu actions must still target the committed owner and turn on click.
    boolean canStopCurrentTurn() {
        return activityTail != null && state != null && state.ready && state.busy()
            && !navigationPending && renderedMessagesSession.equals(messageOwner(state))
            && !activityTail.turnId.isEmpty()
            && activityTail.turnId.equals(state.runtime(state.selected).optString("turnId"));
    }

    private void updateSend() {
        if (send == null) return;
        boolean hasText = !composer.getText().toString().trim().isEmpty();
        boolean hasDraft = hasText || !currentAttachments().isEmpty();
        ChatComposerStyle.draft(composer, hasDraft);
        JSONArray pendingQuestions = state == null ? null : state.data.optJSONArray("questions");
        boolean answering = AIAssistantSubmission.questionToAnswer(pendingQuestions,
            state == null ? null : state.data.optJSONArray("questionAnswerEchoes")) != null;
        boolean remote = state != null && state.remoteSession != null;
        boolean canSubmit = state != null && state.ready
            && (state.remoteSession != null || answering || controller.modelSettingsReady())
            && !navigationPending && pendingMediaImports.getOrDefault(selected, 0) == 0 && hasDraft
            && (!answering || hasText)
            && (state.remoteSession == null || state.remoteSession.optBoolean("online"));
        boolean showSend = !voiceMode && hasDraft && GrowingMessageEditText.needsSendButton(activity, !hasText);
        send.setVisibility(showSend ? VISIBLE : GONE);
        send.setEnabled(canSubmit);
        attachmentButton.setContentDescription(attachmentPanelVisible ? "收起更多功能" : "展开更多功能");
        attachmentButton.setEnabled(state != null && state.ready);
        voiceModeButton.setEnabled(state != null && state.ready);
        voiceHoldButton.setEnabled(state != null && state.ready);
        // 提交期间保持原生编辑器焦点；禁用控件会让输入法意外收起。
    }
    private void setVoiceMode(boolean enabled) {
        if (voiceRecording || voiceMode == enabled) return;
        voiceMode = enabled;
        hideAttachmentPanel();
        voiceModeButton.setImageResource(enabled ? R.drawable.ic_ai_keyboard : R.drawable.ic_ai_voice);
        voiceModeButton.setContentDescription(enabled ? "切换到键盘输入" : "切换到按住转文字");
        composer.setVisibility(enabled ? GONE : VISIBLE);
        voiceHoldButton.setVisibility(enabled ? VISIBLE : GONE);
        if (enabled) hideKeyboard();
        updateSend();
    }
    private void setAttachmentPanelVisible(boolean visible) {
        if (attachmentPanelVisible == visible) return;
        if (visible && voiceMode) setVoiceMode(false);
        attachmentPanelVisible = visible;
        ChatComposerStyle.spacing(inputRow, true, keyboardVisible || visible);
        attachmentPanel.animate().cancel();
        if (visible) {
            hideKeyboard();
            // Wait for IME dismissal so the two-row grid never stacks over the keyboard.
            if (!keyboardVisible) showAttachmentGrid();
        } else {
            attachmentPanel.animate().alpha(0).translationY(dp(8)).setDuration(120)
                .withEndAction(() -> {
                    if (!attachmentPanelVisible) attachmentPanel.setVisibility(GONE);
                }).start();
        }
        updateSend();
    }
    private void updateKeyboardVisibility(androidx.core.view.WindowInsetsCompat insets) {
        boolean visible = insets.isVisible(androidx.core.view.WindowInsetsCompat.Type.ime());
        if (keyboardVisible == visible) return;
        keyboardVisible = visible;
        ChatComposerStyle.spacing(inputRow, true, visible || attachmentPanelVisible);
        if (attachmentPanelVisible && !visible) showAttachmentGrid();
        updateSend();
    }
    private void showAttachmentGrid() {
        attachmentPanel.setScreenSharing(MobileScreenCaptureService.isCapturing());
        attachmentPanel.setVisibility(VISIBLE);
        attachmentPanel.setAlpha(0);
        attachmentPanel.setTranslationY(dp(8));
        attachmentPanel.animate().alpha(1).translationY(0).setDuration(160).start();
    }
    private void hideAttachmentPanel() {
        if (attachmentPanelVisible) setAttachmentPanelVisible(false);
    }
    private void hideKeyboard() {
        ((android.view.inputmethod.InputMethodManager) activity.getSystemService(
             Context.INPUT_METHOD_SERVICE)).hideSoftInputFromWindow(getWindowToken(), 0);
        composer.clearFocus();
        requestFocus();
    }
    private void send() {
        if (state == null || !state.ready || navigationPending)
            return;
        // 手动发送或停止属于新操作；较早录音的 final 不得覆盖草稿或进入 busy 的 stop 分支。
        voiceResultGuard.submitted();
        if (transcriptionOverlay != null) invalidateVoiceTranscription();
        JSONArray questions = state.data.optJSONArray("questions");
        boolean answering = AIAssistantSubmission.questionToAnswer(questions,
            state.data.optJSONArray("questionAnswerEchoes")) != null;
        // 已存在的问题只交付原 gate，不需要重新配置模型；新 prompt/steer 才依赖主模型配置。
        if (!answering && state.remoteSession == null && !controller.modelSettingsReady()) return;
        if (pendingMediaImports.getOrDefault(selected, 0) > 0) return;
        if (!answering && AIAssistantModelSettings.retired(state.model)) {
            Toast.makeText(activity, AIAssistantModelSettings.RETIRED_MESSAGE, Toast.LENGTH_LONG).show();
            return;
        }
        if (!answering && state.remoteSession == null && !state.data.optBoolean("configured")) {
            retryMainModelConnection();
            return;
        }
        String source = composer.getText().toString(), origin = selected;
        // 普通输入回答问题只消费文字，附件与引用继续留在同一个输入栏供下一次发送。
        List<AIAssistantController.ImportedFile> sending = answering ? new ArrayList<>() : new ArrayList<>(currentAttachments());
        if (source.trim().isEmpty() && sending.isEmpty()) return;
        if (state.remoteSession == null && sending.stream().anyMatch(file ->
                file.image || file.mimeType.startsWith("video/")) &&
            !AIAssistantMediaPolicy.supportsImages(state.model)) {
            Toast.makeText(activity, "当前主模型仅支持文字，请选择支持图片或视频的云端模型。",
                Toast.LENGTH_LONG).show();
            return;
        }
        String quotedMessageId = !answering && quotedMessage != null && quoteSession.equals(origin)
            ? quotedMessage.optString("id") : "";
        // 私有队列的同步收据先于清稿；之后的上传、native 和远端确认不占用编辑器。
        if (!controller.enqueue(state, origin, source, sending, quotedMessageId)) return;
        composer.setText("");
        drafts.put(origin, "");
        List<AIAssistantController.ImportedFile> current = attachments.get(origin);
        if (current != null) {
            current.removeAll(sending);
            if (current.isEmpty()) attachments.remove(origin);
        }
        if (!answering) { quotedMessage = null; quoteSession = ""; }
        following = true;
        updateAttachments(); updateQuote(); updateSend();
    }

    void importFile(Uri uri) {
        importFile(uri, selected);
    }
    private void importFile(Uri uri, String origin) {
        Consumer<AIAssistantController.ImportedFile> received = file -> {
            if (file == null)
                return;
            acceptImportedFile(file, origin);
        };
        if (isRemoteAttachmentTarget(origin)) controller.importSessionFile(uri, received);
        else controller.importFile(uri, received);
    }

    private boolean isRemoteAttachmentTarget(String target) {
        return remoteAttachmentTargets.contains(target) ||
            state != null && state.remoteSession != null &&
                target.equals(state.remoteSession.optString("id"));
    }
    private List<AIAssistantController.ImportedFile> currentAttachments() {
        return attachments.getOrDefault(selected, Collections.emptyList());
    }
    private void beginQuote(JSONObject message) {
        if (message == null || message.optString("id").isEmpty()) return;
        quotedMessage = message;
        quoteSession = selected;
        updateQuote();
        composer.requestFocus();
        android.view.inputmethod.InputMethodManager keyboard =
            (android.view.inputmethod.InputMethodManager) activity.getSystemService(Context.INPUT_METHOD_SERVICE);
        if (keyboard != null) keyboard.showSoftInput(composer,
            android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT);
    }
    static String quotePreview(JSONObject message) {
        if (message == null) return "消息";
        JSONArray parts = message.optJSONArray("parts");
        StringBuilder content = new StringBuilder();
        List<String> media = new ArrayList<>();
        if (parts != null)
            for (int i = 0; i < parts.length(); i++) {
                JSONObject part = parts.optJSONObject(i);
                if (part == null) continue;
                String kind = part.optString("kind");
                if (kind.equals("text")) content.append(part.optString("text"));
                else if (kind.equals("image")) media.add("图片");
                else if (kind.equals("video")) media.add("视频");
                else if (kind.equals("tool")) {
                    JSONObject artifact = mediaFromToolOutput(part);
                    if (artifact != null) {
                        String type = artifact.optString("type");
                        media.add(type.equals("video") ? "视频" : type.equals("image") ? "图片" : "音频");
                    }
                }
            }
        String excerpt = content.toString().trim();
        if (excerpt.isEmpty()) excerpt = "消息";
        if (excerpt.codePointCount(0, excerpt.length()) > 80)
            excerpt = excerpt.substring(0, excerpt.offsetByCodePoints(0, 80));
        return (media.isEmpty() ? "" : "[" + String.join("、", media) + "] ") + excerpt;
    }
    private void updateQuote() {
        boolean visible = quotedMessage != null && quoteSession.equals(selected);
        quoteSection.setVisibility(visible ? VISIBLE : GONE);
        if (visible)
            quoteText.setText((quotedMessage.optString("role").equals("user")
                ? "引用你的消息\n" : "引用 AI 消息\n") + quotePreview(quotedMessage));
    }
    private void acceptImportedFile(AIAssistantController.ImportedFile file, String target) {
        if (deletedSessions.contains(target)) {
            controller.discardComposerMedia(file);
            return;
        }
        if (!isRemoteAttachmentTarget(target) &&
            !file.image && !file.mimeType.startsWith("video/")) {
            String reference = "\n请查看工作区文件：" + file.relativePath + "\n";
            if (target.equals(selected)) composer.append(reference);
            else drafts.put(target, drafts.getOrDefault(target, "") + reference);
            return;
        }
        attachments.computeIfAbsent(target, ignored -> new ArrayList<>()).add(file);
        if (target.equals(selected)) { updateAttachments(); updateSend(); }
    }
    // 只重绘当前会话的横向草稿托盘；缩略图、序号和移除操作都绑定同一份附件列表。
    private void updateAttachments() {
        if (attachmentTray == null) return;
        List<AIAssistantController.ImportedFile> files = currentAttachments();
        int pendingCount = pendingMediaImports.getOrDefault(selected, 0);
        String owner = messageOwner(state);
        // A history-only state change must not re-resolve the same unsent media
        // or replace its mounted thumbnail. Import/removal/owner changes rebind.
        if (!voiceMode && owner.equals(renderedAttachmentOwner) && files.equals(renderedAttachmentFiles)
            && pendingCount == renderedAttachmentPending) return;
        renderedAttachmentOwner = owner;
        renderedAttachmentFiles = new ArrayList<>(files);
        renderedAttachmentPending = pendingCount;
        attachmentTray.removeAllViews();
        if (!currentAttachments().isEmpty() && voiceMode) setVoiceMode(false);
        composer.setHint(currentAttachments().isEmpty() ? "可按住 转文字" : "添加说明（可选）");
        Map<String,Integer> ordinals = new HashMap<>();
        for (AIAssistantController.ImportedFile file : currentAttachments()) {
            String type = file.image ? "图片" : file.mimeType.startsWith("video/") ? "视频" :
                file.mimeType.startsWith("audio/") ? "音频" : "文件";
            int ordinal = ordinals.getOrDefault(type,0) + 1;
            ordinals.put(type,ordinal);
            LinearLayout chip = column();
            chip.setPadding(dp(5), dp(5), dp(5), dp(5));
            chip.setBackground(MaiChatTheme.bordered(MaiChatTheme.ACCENT_SOFT,
                MaiChatTheme.BORDER, 9, activity));
            LinearLayout top = row();
            File source = controller.workspaceFile(file.relativePath);
            if (file.image) {
                ImageView preview = new ImageView(activity);
                preview.setScaleType(ImageView.ScaleType.CENTER_CROP);
                preview.setContentDescription("预览图片");
                if (source != null)
                    MessageImageLoader.load(source.getPath(), dp(82), dp(58), preview, null);
                preview.setOnClickListener(view -> previewAttachment(file, view));
                top.addView(preview, new LayoutParams(dp(82), dp(58)));
            } else if (type.equals("视频")) {
                FrameLayout preview = new FrameLayout(activity);
                preview.setBackgroundColor(MaiChatTheme.ACCENT_SOFT);
                preview.setContentDescription("预览视频 " + ordinal);
                ImageView cover = new ImageView(activity);
                cover.setScaleType(ImageView.ScaleType.CENTER_CROP);
                preview.addView(cover, new FrameLayout.LayoutParams(
                    LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
                if (source != null)
                    MessageImageLoader.load(source.getPath(), dp(82), dp(58), cover, null);
                TextView play = text("▶", MaiChatTypographyTokens.Role.TITLE, Color.WHITE);
                play.setGravity(Gravity.CENTER);
                play.setBackground(MaiChatTheme.rounded(Color.argb(180, 0, 0, 0), 18, activity));
                FrameLayout.LayoutParams playParams = new FrameLayout.LayoutParams(dp(36), dp(36));
                playParams.gravity = Gravity.CENTER;
                preview.addView(play, playParams);
                preview.setOnClickListener(view -> previewAttachment(file));
                top.addView(preview, new LayoutParams(dp(82), dp(58)));
            } else {
                Button preview = button(type.equals("音频") ? "♫" : "▤",
                    "预览" + type + " " + file.displayName,
                    view -> previewAttachment(file));
                MaiChatTypography.apply(preview, MaiChatTypographyTokens.Role.DISPLAY);
                preview.setTextColor(MaiChatTheme.ACCENT);
                top.addView(preview,new LayoutParams(dp(82),dp(58)));
            }
            Button remove = button("×", "移除" + type, view -> {
                List<AIAssistantController.ImportedFile> values = attachments.get(selected);
                if (values != null) {
                    values.remove(file);
                    if (values.isEmpty()) attachments.remove(selected);
                    controller.discardComposerMedia(file);
                }
                updateAttachments(); updateSend();
            });
            top.addView(remove, new LayoutParams(dp(48), dp(58)));
            chip.addView(top, matchWrap());
            TextView name = text(type + " " + ordinal
                + " · " + file.displayName, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.TEXT);
            name.setSingleLine(true);
            name.setEllipsize(android.text.TextUtils.TruncateAt.END);
            name.setContentDescription(type + " " + ordinal
                + "，" + file.displayName);
            chip.addView(name, matchWrap());
            LayoutParams params = matchWrap();
            params.width = dp(140);
            params.setMargins(0, dp(4), dp(6), dp(4));
            attachmentTray.addView(chip, params);
        }
        if (pendingCount > 0) {
            TextView loading = text("正在添加媒体（" + pendingCount + "）…", MaiChatTypographyTokens.Role.METADATA,
                MaiChatTheme.SECONDARY);
            loading.setGravity(Gravity.CENTER);
            loading.setPadding(dp(12), dp(5), dp(12), dp(5));
            attachmentTray.addView(loading, new LayoutParams(dp(126), dp(82)));
        }
        int attachmentCountValue = currentAttachments().size();
        attachmentCount.setText(attachmentCountValue == 0 ? "待发送附件"
            : "待发送附件  " + attachmentCountValue);
        attachmentSection.setVisibility(
            attachmentCountValue > 0 || pendingCount > 0 ? VISIBLE : GONE);
    }
    private void previewAttachment(AIAssistantController.ImportedFile file) {
        previewAttachment(file, null);
    }
    private void previewAttachment(AIAssistantController.ImportedFile file, View sourceView) {
        File source = controller.workspaceFile(file.relativePath);
        if (source != null && source.isFile() && !file.image &&
            !file.mimeType.startsWith("video/")) {
            try {
                Uri uri = FileProvider.getUriForFile(activity,
                    activity.getPackageName() + ".files",source);
                Intent share = new Intent(Intent.ACTION_SEND);
                share.setType(file.mimeType);
                share.putExtra(Intent.EXTRA_STREAM,uri);
                share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                activity.startActivity(Intent.createChooser(share,"打开或保存附件"));
            } catch (Exception failure) {
                Toast.makeText(activity,"附件无法打开",Toast.LENGTH_SHORT).show();
            }
            return;
        }
        if (source == null || !source.isFile() || !(activity instanceof MainActivity)
            || !((MainActivity) activity).openAgentMedia(
                source.getAbsolutePath(), !file.image, draftMediaPlaylist(), sourceView))
            Toast.makeText(activity, "媒体文件无法预览", Toast.LENGTH_SHORT).show();
    }
    private List<MainActivity.GalleryItem> draftMediaPlaylist() {
        List<MainActivity.GalleryItem> result = new ArrayList<>();
        for (AIAssistantController.ImportedFile file : currentAttachments()) {
            File source = controller.workspaceFile(file.relativePath);
            if (source != null && source.isFile() &&
                (file.image || file.mimeType.startsWith("video/")))
                result.add(new MainActivity.GalleryItem(source.getAbsolutePath(), !file.image));
        }
        return result;
    }
    private void openMediaPicker() {
        hideAttachmentPanel();
        pendingMediaSession = selected;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .setType("*/*")
            .putExtra(Intent.EXTRA_MIME_TYPES, new String[] {"image/*", "video/*"})
            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
            .addCategory(Intent.CATEGORY_OPENABLE);
        activity.startActivityForResult(intent, REQUEST_IMAGE);
    }
    private void openTextFilePicker() {
        hideAttachmentPanel();
        pendingFileSession = selected;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .setType(isRemoteAttachmentTarget(selected) ? "*/*" : "text/*")
            .addCategory(Intent.CATEGORY_OPENABLE);
        activity.startActivityForResult(intent, REQUEST_FILE);
    }
    private void openMusicPicker() {
        hideAttachmentPanel();
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .setType("audio/*").addCategory(Intent.CATEGORY_OPENABLE);
        activity.startActivityForResult(intent, REQUEST_MUSIC);
    }
    private void showMusicSourceChooser() {
        hideAttachmentPanel();
        new AlertDialog.Builder(activity).setTitle("选择音乐来源")
            .setItems(new String[] {"系统音乐库", "选择文件"}, (dialog, choice) -> {
                if (choice == 0) openSystemMusicLibrary();
                else openMusicPicker();
            })
            .setOnCancelListener(dialog -> {
                finishAgentMusic(null);
            }).show();
    }
    void selectMusicForAgent(Consumer<String> completed) {
        if (agentMusicRequestActive || pendingAgentMusic != null || completed == null) {
            if (completed != null) completed.accept(null);
            return;
        }
        pendingAgentMusic = completed;
        agentMusicRequestActive = true;
        showMusicSourceChooser();
    }
    void takePhotoForAgent(Consumer<String> completed) {
        if (agentCameraRequestActive || pendingCameraFile != null || completed == null) {
            if (completed != null) completed.accept(null);
            return;
        }
        pendingAgentCamera = completed;
        agentCameraRequestActive = true;
        if (activity.checkSelfPermission(Manifest.permission.CAMERA)
            == android.content.pm.PackageManager.PERMISSION_GRANTED) openCamera();
        else activity.requestPermissions(new String[] {Manifest.permission.CAMERA},
            REQUEST_CAMERA_PERMISSION);
    }
    private String musicName(Uri uri) {
        try (android.database.Cursor cursor = activity.getContentResolver().query(uri,
                 new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                String name = cursor.getString(0);
                if (name != null && !name.trim().isEmpty()) return name.trim();
            }
        } catch (Exception ignored) { /* keep a safe fallback name */ }
        String segment = uri.getLastPathSegment();
        return segment == null || segment.isEmpty() ? "本地音乐" : segment;
    }
    private static final class MusicEntry {
        final Uri uri;
        final String title, artist;
        MusicEntry(Uri uri, String title, String artist) {
            this.uri = uri; this.title = title; this.artist = artist;
        }
    }
    private void openSystemMusicLibrary() {
        String permission = Build.VERSION.SDK_INT >= 33 ? Manifest.permission.READ_MEDIA_AUDIO
            : Manifest.permission.READ_EXTERNAL_STORAGE;
        if (activity.checkSelfPermission(permission)
            != android.content.pm.PackageManager.PERMISSION_GRANTED) {
            activity.requestPermissions(new String[] {permission}, REQUEST_MUSIC_PERMISSION);
            return;
        }
        queryMusicLibrary();
    }
    void handleMusicPermission(boolean granted) {
        if (granted) queryMusicLibrary();
        else {
            Toast.makeText(activity, "没有音乐库权限", Toast.LENGTH_LONG).show();
            finishAgentMusic(null);
        }
    }
    private void queryMusicLibrary() {
        new Thread(() -> {
            List<MusicEntry> songs = new ArrayList<>();
            String[] columns = {MediaStore.Audio.Media._ID, MediaStore.Audio.Media.TITLE,
                MediaStore.Audio.Media.ARTIST};
            try (Cursor cursor = activity.getContentResolver().query(
                     MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, columns,
                     MediaStore.Audio.Media.IS_MUSIC + " != 0", null,
                     MediaStore.Audio.Media.TITLE + " COLLATE NOCASE ASC")) {
                if (cursor != null) while (cursor.moveToNext() && songs.size() < 3000) {
                    long id = cursor.getLong(0);
                    String title = cursor.getString(1);
                    String artist = cursor.getString(2);
                    songs.add(new MusicEntry(ContentUris.withAppendedId(
                        MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, id),
                        title == null || title.isEmpty() ? "未命名歌曲" : title,
                        artist == null || MediaStore.UNKNOWN_STRING.equals(artist) ? "" : artist));
                }
            } catch (Exception ignored) { songs.clear(); }
            activity.runOnUiThread(() -> showMusicLibrary(songs));
        }, "MaiChatMusicLibrary").start();
    }
    private void showMusicLibrary(List<MusicEntry> songs) {
        if (activity.isFinishing()) { finishAgentMusic(null); return; }
        if (agentMusicRequestActive && pendingAgentMusic == null) {
            agentMusicRequestActive = false;
            return;
        }
        if (songs.isEmpty()) {
            Toast.makeText(activity, "音乐库暂无可访问的本地歌曲", Toast.LENGTH_LONG).show();
            finishAgentMusic(null);
            return;
        }
        LinearLayout content = new LinearLayout(activity);
        content.setOrientation(VERTICAL);
        content.setPadding(dp(18), dp(4), dp(18), dp(12));
        EditText search = MaiChatTypography.input(activity);
        search.setSingleLine(true);
        search.setHint("搜索歌曲或歌手");
        content.addView(search, new LayoutParams(-1, dp(52)));
        ListView list = new ListView(activity);
        ArrayAdapter<String> adapter = new ArrayAdapter<>(activity,
            android.R.layout.simple_list_item_1, new ArrayList<>());
        list.setAdapter(adapter);
        content.addView(list, new LayoutParams(-1,
            dp(Math.min(340, Math.max(80, songs.size() * 56)))));
        List<MusicEntry> visible = new ArrayList<>();
        Consumer<String> filter = term -> {
            String needle = term.trim().toLowerCase(Locale.ROOT);
            visible.clear();
            adapter.clear();
            for (MusicEntry song : songs) {
                if (!needle.isEmpty() && !song.title.toLowerCase(Locale.ROOT).contains(needle)
                    && !song.artist.toLowerCase(Locale.ROOT).contains(needle)) continue;
                visible.add(song);
                adapter.add(song.artist.isEmpty() ? song.title : song.title + " · " + song.artist);
            }
            adapter.notifyDataSetChanged();
        };
        filter.accept("");
        search.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {
                filter.accept(s.toString());
            }
            @Override public void afterTextChanged(Editable s) {}
        });
        AlertDialog dialog = new AlertDialog.Builder(activity).setTitle("系统音乐库")
            .setView(content).setNegativeButton("取消", (d, which) -> finishAgentMusic(null))
            .create();
        dialog.setOnCancelListener(d -> finishAgentMusic(null));
        list.setOnItemClickListener((parent, row, position, id) -> {
            MusicEntry song = visible.get(position);
            dialog.dismiss();
            if (!agentMusicRequestActive || pendingAgentMusic != null)
                playChosenMusic(song.uri, song.title, "系统音乐库", agentMusicRequestActive);
            else agentMusicRequestActive = false;
        });
        dialog.show();
    }
    private void playChosenMusic(Uri uri, String name, String origin, boolean forAgent) {
        localMusicPlayer.open(uri, name, origin, opened -> {
            if (!opened) Toast.makeText(activity, "所选音乐无法播放", Toast.LENGTH_LONG).show();
            if (forAgent) finishAgentMusic(opened ? name : null);
        });
    }
    private void finishAgentMusic(String name) {
        Consumer<String> completed = pendingAgentMusic;
        pendingAgentMusic = null;
        agentMusicRequestActive = false;
        if (completed != null) completed.accept(name);
    }
    void cancelAgentPhotoRequest() { pendingAgentCamera = null; }
    void cancelAgentMusicRequest() {
        pendingAgentMusic = null;
        if (agentMusicRequestActive) localMusicPlayer.close();
    }
    boolean playLocalMusic(File file) { return localMusicPlayer.open(file); }
    void closeLocalMusic() {
        localMusicPlayer.close();
        if (messageAudio != null) { messageAudio.close(); messageAudio = null; }
    }
    private void refreshMusicMiniBar() {
        if (musicMiniBar == null) return;
        boolean visible = localMusicPlayer.isActive();
        musicMiniBar.setVisibility(visible ? VISIBLE : GONE);
        if (visible) musicMiniTitle.setText(localMusicPlayer.displayName());
    }
    void cancelPendingAgentLocalMedia() {
        Consumer<String> photo = pendingAgentCamera;
        Consumer<String> music = pendingAgentMusic;
        pendingAgentCamera = null;
        pendingAgentMusic = null;
        agentCameraRequestActive = false;
        agentMusicRequestActive = false;
        if (photo != null) photo.accept(null);
        if (music != null) music.accept(null);
        if (pendingCameraFile != null) pendingCameraFile.delete();
        pendingCameraFile = null;
    }
    // 系统选择器返回后按启动时的会话归档，避免导入期间切换对话造成错发。
    boolean handleActivityResult(int requestCode, Intent data) {
        if (requestCode == REQUEST_MUSIC) {
            boolean forAgent = agentMusicRequestActive;
            Uri uri = data == null ? null : data.getData();
            String name = uri == null ? null : musicName(uri);
            if (uri != null && (!forAgent || pendingAgentMusic != null))
                playChosenMusic(uri, name, "本地文件", forAgent);
            else if (forAgent && pendingAgentMusic == null) agentMusicRequestActive = false;
            return true;
        }
        if (requestCode == REQUEST_FILE) {
            String target = pendingFileSession == null ? selected : pendingFileSession;
            pendingFileSession = null;
            if (data != null && data.getData() != null) importFile(data.getData(), target);
            return true;
        }
        if (requestCode == REQUEST_IMAGE) {
            String target = pendingMediaSession == null ? selected : pendingMediaSession;
            pendingMediaSession = null;
            LinkedHashSet<Uri> chosen = new LinkedHashSet<>();
            if (data != null && data.getClipData() != null)
                for (int i = 0; i < data.getClipData().getItemCount(); i++)
                    chosen.add(data.getClipData().getItemAt(i).getUri());
            else if (data != null && data.getData() != null)
                chosen.add(data.getData());
            int existing = attachments.getOrDefault(target, Collections.emptyList()).size();
            int available = Math.max(0, MAX_MEDIA_ATTACHMENTS - existing
                - pendingMediaImports.getOrDefault(target, 0));
            if (chosen.size() > available)
                Toast.makeText(activity, "每条消息最多添加 10 个图片或视频", Toast.LENGTH_LONG).show();
            for (Uri uri : chosen) {
                if (available-- <= 0) break;
                beginMediaImport(target);
                Consumer<AIAssistantController.ImportedFile> received = imported -> {
                    finishMediaImport(target);
                    if (imported != null) acceptImportedFile(imported, target);
                };
                if (isRemoteAttachmentTarget(target))
                    controller.importSessionFile(uri, received);
                else controller.importComposerMedia(uri, received);
            }
            return true;
        }
        if (requestCode == REQUEST_CAMERA) {
            File file = pendingCameraFile;
            if (!agentCameraRequestActive && file != null)
                file = ComposerCaptureActivity.result(file, data);
            String target = pendingCameraSession == null ? selected : pendingCameraSession;
            pendingCameraFile = null;
            pendingCameraSession = null;
            if (agentCameraRequestActive) {
                agentCameraRequestActive = false;
                Consumer<String> agentResult = pendingAgentCamera;
                pendingAgentCamera = null;
                if (agentResult == null) { if (file != null) file.delete(); return true; }
                if (file != null)
                    controller.importCameraFile(file, imported ->
                        agentResult.accept(imported == null ? null : imported.relativePath));
                else agentResult.accept(null);
                return true;
            }
            if (file != null) {
                beginMediaImport(target);
                controller.importCameraFile(file, imported -> {
                    finishMediaImport(target);
                    if (imported != null) acceptImportedFile(imported, target);
                });
            }
            return true;
        }
        return false;
    }
    void handleActivityCancelled(int requestCode) {
        if (requestCode == REQUEST_MUSIC) agentMusicRequestActive = false;
        if (requestCode == REQUEST_MUSIC && pendingAgentMusic != null) {
            Consumer<String> completed = pendingAgentMusic;
            pendingAgentMusic = null;
            completed.accept(null);
        }
        if (requestCode == REQUEST_FILE) pendingFileSession = null;
        if (requestCode == REQUEST_IMAGE) pendingMediaSession = null;
        if (requestCode == REQUEST_CAMERA && pendingCameraFile != null) {
            pendingCameraFile.delete();
            pendingCameraFile = null;
        }
        if (requestCode == REQUEST_CAMERA) pendingCameraSession = null;
        if (requestCode == REQUEST_CAMERA) agentCameraRequestActive = false;
        if (requestCode == REQUEST_CAMERA && pendingAgentCamera != null) {
            Consumer<String> completed = pendingAgentCamera;
            pendingAgentCamera = null;
            completed.accept(null);
        }
    }
    private void beginMediaImport(String target) {
        pendingMediaImports.put(target, pendingMediaImports.getOrDefault(target, 0) + 1);
        if (target.equals(selected)) { updateAttachments(); updateSend(); }
    }
    private void finishMediaImport(String target) {
        int remaining = pendingMediaImports.getOrDefault(target, 0) - 1;
        if (remaining > 0) pendingMediaImports.put(target, remaining);
        else pendingMediaImports.remove(target);
        if (target.equals(selected)) { updateAttachments(); updateSend(); }
    }
    void onCameraPermission(boolean granted) {
        if (granted) openCamera();
        else {
            pendingCameraSession = null;
            agentCameraRequestActive = false;
            if (pendingAgentCamera != null) {
                Consumer<String> completed = pendingAgentCamera;
                pendingAgentCamera = null;
                completed.accept(null);
            }
            Toast.makeText(activity, "没有相机权限，无法拍照", Toast.LENGTH_LONG).show();
        }
    }
    void onAudioPermission(boolean granted) {
        Toast.makeText(activity, granted ? "麦克风已启用，请按住语音按钮"
            : "没有麦克风权限，无法语音转文字", Toast.LENGTH_LONG).show();
    }
    private void requestCamera() {
        if (currentAttachments().size() + pendingMediaImports.getOrDefault(selected, 0)
            >= MAX_MEDIA_ATTACHMENTS) {
            Toast.makeText(activity, "每条消息最多添加 10 个图片或视频", Toast.LENGTH_LONG).show();
            return;
        }
        pendingCameraSession = selected;
        if (activity.checkSelfPermission(Manifest.permission.CAMERA)
            == android.content.pm.PackageManager.PERMISSION_GRANTED) openCamera();
        else activity.requestPermissions(new String[] {Manifest.permission.CAMERA},
            REQUEST_CAMERA_PERMISSION);
    }
    private void openCamera() {
        final boolean forAgent = agentCameraRequestActive;
        controller.prepareCameraFile(file -> {
            if (forAgent && (!agentCameraRequestActive || pendingAgentCamera == null)) {
                if (file != null) file.delete();
                return;
            }
            if (file == null) {
                pendingCameraSession = null;
                agentCameraRequestActive = false;
                if (pendingAgentCamera != null) {
                    Consumer<String> completed = pendingAgentCamera;
                    pendingAgentCamera = null;
                    completed.accept(null);
                }
                return;
            }
            pendingCameraFile = file;
            // The agent tool explicitly requests a JPEG. Only the user-operated
            // composer offers a movie, which remains a draft until submission.
            Intent intent = ComposerCaptureActivity.intent(activity, file);
            if (forAgent) {
                Uri output = FileProvider.getUriForFile(activity, activity.getPackageName() + ".files", file);
                intent = new Intent(MediaStore.ACTION_IMAGE_CAPTURE).putExtra(MediaStore.EXTRA_OUTPUT, output)
                    .addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION | Intent.FLAG_GRANT_READ_URI_PERMISSION);
            }
            try { activity.startActivityForResult(intent, REQUEST_CAMERA); }
            catch (android.content.ActivityNotFoundException missing) {
                file.delete();
                pendingCameraFile = null;
                pendingCameraSession = null;
                agentCameraRequestActive = false;
                if (pendingAgentCamera != null) {
                    Consumer<String> completed = pendingAgentCamera;
                    pendingAgentCamera = null;
                    completed.accept(null);
                }
                Toast.makeText(activity, "没有可用的拍照应用", Toast.LENGTH_LONG).show();
            }
        });
    }
    private boolean voiceTouch(MotionEvent event) {
        if (voiceRecorder == null || state == null || !state.ready
            || (!voiceRecording && !composer.getText().toString().trim().isEmpty())) return false;
        if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
            if (activity.checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                activity.requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO},
                    REQUEST_AUDIO_PERMISSION);
                return true;
            }
            hideKeyboard();
            beginVoice(event.getRawX(), event.getRawY()); return true;
        }
        if (!voiceRecording) return false;
        if (event.getActionMasked() == MotionEvent.ACTION_MOVE) {
            if (transcriptionOverlay != null) transcriptionOverlay.move(event.getRawX(), event.getRawY());
            return true;
        }
        if (event.getActionMasked() == MotionEvent.ACTION_UP
            || event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
            if (transcriptionOverlay != null)
                finishTranscription(transcription, event.getActionMasked() == MotionEvent.ACTION_CANCEL
                    ? VoiceTranscriptionOverlay.Action.CANCEL
                    : transcriptionOverlay.move(event.getRawX(), event.getRawY()));
            return true;
        }
        return true;
    }
    static final int REQUEST_AUDIO_PERMISSION = 7111;
    private boolean beginVoice(float rawX, float rawY) {
        if (transcriptionOverlay != null) invalidateVoiceTranscription();
        int generation = ++voiceGeneration;
        long draftRevision = voiceResultGuard.snapshot();
        String voiceSession = selected;
        String voiceAccount = MaiChatAuthClient.shared(activity).accountId();
        VoiceTranscriptionResult capture = new VoiceTranscriptionResult();
        VoiceTranscriptionOverlay overlay = new VoiceTranscriptionOverlay(activity, true, rawX, rawY,
            action -> finishTranscription(capture, action));
        VoiceRecordingController.AsrTicketProvider ticketProvider =
            activity instanceof MainActivity ?
                () -> MaiChatAuthClient.shared(activity).realtimeAsrTicket() : null;
        boolean started = voiceRecorder.tryStart(new VoiceRecordingController.Completion() {
            @Override public void partial(String text) {
                if (voiceRecording && canApplyVoiceResult(generation, voiceSession, voiceAccount, draftRevision)) {
                    voicePartialText = text == null ? "" : text.trim();
                    overlay.updateText(voicePartialText);
                }
            }
            @Override public void recognized(String text, File file, int seconds) {
                file.delete();
                deliverTranscription(capture, overlay, generation, voiceSession, voiceAccount, draftRevision, text);
            }
            @Override public void finished(File file, int seconds) {
                file.delete();
                closeTranscription(capture);
                if (canApplyVoiceResult(generation, voiceSession, voiceAccount, draftRevision))
                    Toast.makeText(activity, "没有识别到文字", Toast.LENGTH_LONG).show();
            }
            @Override public void failed() {
                if (!currentVoiceResult(generation, voiceSession, voiceAccount)) return;
                closeTranscription(capture);
                voiceRecording = false; cancelVoice = false; voicePartialText = "";
                voiceHoldButton.setText("按住转文字");
                voiceHoldButton.setVisibility(voiceMode ? VISIBLE : GONE);
                updateHostVoiceOverlay(false, "");
                if (voiceResultGuard.accepts(draftRevision, true))
                    Toast.makeText(activity, "语音转文字失败", Toast.LENGTH_LONG).show();
            }
        }, ticketProvider);
        if (!started) {
            Toast.makeText(activity, "麦克风正在被其他录音使用", Toast.LENGTH_LONG).show();
            return false;
        }
        voiceRecording = true; cancelVoice = false; voicePartialText = "";
        voiceHoldButton.setText("按住转文字");
        transcription = capture; transcriptionOverlay = overlay;
        // 编辑器保持挂载，唯一转写反馈附在 decor，底部不再显示第二条实时文字。
        overlay.show();
        updateHostVoiceOverlay(false, "");
        return true;
    }
    // 回调属于录音开始时的账号和创作会话，不能覆盖切换后的草稿或主动发送。
    private boolean currentVoiceResult(int generation, String voiceSession, String voiceAccount) {
        return generation == voiceGeneration && visibleToUser && selected.equals(voiceSession)
            && voiceAccount.equals(MaiChatAuthClient.shared(activity).accountId());
    }
    private boolean canApplyVoiceResult(int generation, String voiceSession, String voiceAccount, long revision) {
        return currentVoiceResult(generation, voiceSession, voiceAccount)
            && voiceResultGuard.accepts(revision, state != null && state.ready && !navigationPending);
    }
    private void finishTranscription(VoiceTranscriptionResult capture, VoiceTranscriptionOverlay.Action action) {
        if (capture == null || capture != transcription || !capture.release(action)) return;
        if (action == VoiceTranscriptionOverlay.Action.CANCEL) { invalidateVoiceTranscription(); return; }
        voiceRecording = false;
        transcriptionOverlay.finishing(action);
        voiceRecorder.finish(false);
    }
    private void deliverTranscription(VoiceTranscriptionResult capture, VoiceTranscriptionOverlay overlay,
                                      int generation, String voiceSession, String voiceAccount,
                                      long revision, String text) {
        boolean current = capture == transcription && canApplyVoiceResult(generation, voiceSession, voiceAccount, revision);
        VoiceTranscriptionOverlay.Action action = capture.finalAction(text, current);
        if (action == null) { closeTranscription(capture); return; }
        String finalText = text.trim();
        overlay.updateText(finalText);
        postDelayed(() -> {
            if (capture != transcription || !canApplyVoiceResult(generation, voiceSession, voiceAccount, revision)) {
                closeTranscription(capture); return;
            }
            closeTranscription(capture);
            voiceResultGuard.writeTranscript(() -> composer.setText(finalText));
            if (action == VoiceTranscriptionOverlay.Action.EDIT) {
                if (voiceMode) setVoiceMode(false);
                composer.requestFocus(); composer.setSelection(composer.length());
                ((android.view.inputmethod.InputMethodManager) activity.getSystemService(Context.INPUT_METHOD_SERVICE))
                    .showSoftInput(composer, android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT);
            } else send();
        }, 240);
    }
    private void closeTranscription(VoiceTranscriptionResult capture) {
        if (capture != transcription) return;
        if (transcriptionOverlay != null) transcriptionOverlay.dismiss();
        transcriptionOverlay = null; transcription = null;
        voicePartialText = "";
        voiceHoldButton.setText("按住转文字");
        voiceHoldButton.setVisibility(voiceMode ? VISIBLE : GONE);
        updateHostVoiceOverlay(false, "");
    }
    private void invalidateVoiceTranscription() {
        voiceGeneration++;
        if (transcription != null) {
            transcription.invalidate(); closeTranscription(transcription);
        }
        if (voiceRecording && voiceRecorder != null) voiceRecorder.finish(true);
        voiceRecording = false; cancelVoice = false; voicePartialText = "";
    }
    private void updateHostVoiceOverlay(boolean active, String text) {
        if (activity instanceof MainActivity)
            ((MainActivity) activity).setAssistantVoiceTranscript(active, text);
    }
    private JSONObject value(String... pairs) {
        JSONObject value = new JSONObject();
        try {
            for (int i = 0; i < pairs.length; i += 2) value.put(pairs[i], pairs[i + 1]);
        } catch (Exception e) {
            throw new IllegalArgumentException(e);
        }
        return value;
    }
    private boolean isPaidGeneration(String tool) {
        return tool.equals("wan_video") || tool.equals("wan_image")
            || tool.equals("seedance_video") || tool.equals("seedream_image")
            || tool.equals("glm_image")
            || tool.equals("kling_bailian_video") || tool.equals("kling_bailian_image")
            || tool.equals("minimax_video") || tool.equals("minimax_image");
    }
    private String paidApprovalTitle(String tool, JSONObject input) {
        boolean video = tool.equals("wan_video")
            || tool.equals("seedance_video")
            || tool.equals("kling_bailian_video") || tool.equals("minimax_video");
        return "确认" + (isPaidRevision(tool, input) ? "编辑" : "生成")
            + (video ? "视频" : "图片");
    }
    private boolean isPaidRevision(String tool, JSONObject input) {
        return input.optString("action").equals("revise")
            || input.optString("mode").equals("edit")
            || input.optString("mode").equals("extend")
            || input.optString("task_mode").equals("edit");
    }
    private String paidProvider(String tool) {
        if (tool.equals("wan_video") || tool.equals("wan_image")) return "万相";
        if (tool.equals("glm_image")) return "GLM";
        if (tool.equals("kling_bailian_video") || tool.equals("kling_bailian_image")) return "可灵 · 百炼";
        if (tool.equals("minimax_video") || tool.equals("minimax_image")) return "海螺 / MiniMax";
        return tool.equals("seedance_video") ? "Seedance" : "Seedream";
    }
    // 作用：依据工具名称和输入整理付费媒体任务的规格提示。
    private String paidSpecs(String tool, JSONObject input) {
        JSONObject production = input.optJSONObject("production");
        if (production == null) production = new JSONObject();
        java.util.List<String> values = new java.util.ArrayList<>();
        String model = input.optString("model");
        if (tool.equals("seedance_video")) {
            if (model.equals("doubao-seedance-2-0-fast-260128")) values.add("Seedance 2.0 Fast");
            else if (model.equals("doubao-seedance-2-0-mini-260615")) values.add("Seedance 2.0 Mini");
            else if (model.equals("doubao-seedance-2-0-260128")) values.add("Seedance 2.0");
            else if (model.equals("doubao-seedance-2-5-260628")) values.add("Seedance 2.5");
            else values.add(model.isEmpty() && input.optString("action").equals("revise")
                ? "沿用上一任务型号" : (model.isEmpty() ? "Seedance 2.0 Mini" : model));
        }
        if (model.equals("MiniMax-H3") || model.equals("MiniMax-H3-Max"))
            values.add(model.equals("MiniMax-H3-Max") ? "H3 Max" : "H3");
        if (tool.equals("minimax_image"))
            values.add(model.equals("image-01-live") ? "Image-01 Live" : "Image-01");
        if (tool.equals("kling_bailian_video") || tool.equals("kling_bailian_image"))
            values.add(model.contains("omni") ? "可灵 V3 Omni"
                : model.contains("turbo") ||
                    (model.isEmpty() && tool.equals("kling_bailian_video"))
                    ? "可灵 V3 Turbo" : "可灵 V3");
        int duration = input.optInt("duration", production.optInt("duration", 0));
        if (duration > 0) values.add(duration + " 秒");
        if (input.has("source_duration_seconds"))
            values.add(String.format(java.util.Locale.ROOT, "源片 %.1f 秒",
                input.optDouble("source_duration_seconds")));
        String resolution = input.optString("resolution", production.optString("resolution"));
        String ratio = input.optString("ratio", production.optString("ratio"));
        if (!resolution.isEmpty()) values.add(resolution);
        if (!ratio.isEmpty()) values.add(ratio.equals("adaptive") ? "按素材比例" : ratio);
        if (!input.optString("virtual_avatar_asset_id").isEmpty())
            values.add("平台虚拟人像");
        if (!input.optString("authorized_portrait_asset_id").isEmpty())
            values.add("已授权真人形象");
        JSONArray registeredAssets = input.optJSONArray("reference_asset_ids");
        if (registeredAssets != null && registeredAssets.length() > 0)
            values.add("已登记参考素材 " + registeredAssets.length() + " 张");
        int strictFrameAssets = !input.optString("first_frame_asset_id").isEmpty() ? 1 : 0;
        if (!input.optString("last_frame_asset_id").isEmpty()) strictFrameAssets++;
        if (strictFrameAssets > 0) values.add("已登记严格帧 " + strictFrameAssets + " 张");
        if (!input.optString("video_asset_id").isEmpty()) values.add("已登记视频素材");
        if (!input.optString("asset_group_type").isEmpty())
            values.add(input.optString("asset_group_type").equals("LivenessFace")
                ? "真人授权素材组" : "虚拟素材组");
        if (!input.optString("size").isEmpty()) values.add(input.optString("size"));
        JSONArray images = input.optJSONArray("local_image_paths");
        if (images == null) images = input.optJSONArray("image_paths");
        int imageCount = images == null ? 0 : images.length();
        if (!input.optString("image_path").isEmpty()
            || !input.optString("image_url").isEmpty()
            || !input.optString("first_frame").isEmpty()) imageCount++;
        if (!input.optString("last_frame_path").isEmpty()
            || !input.optString("last_frame").isEmpty()) imageCount++;
        JSONArray content = input.optJSONArray("content");
        int videoCount = !input.optString("video_path").isEmpty()
            || !input.optString("reference_video_path").isEmpty()
            || !input.optString("reference_video").isEmpty()
            || !input.optString("video_url").isEmpty()
            || !input.optString("video_asset_id").isEmpty()
            || !input.optString("video_task_id").isEmpty() ? 1 : 0;
        int audioCount = !input.optString("reference_audio_path").isEmpty()
            || !input.optString("reference_audio").isEmpty() ? 1 : 0;
        if (content != null) {
            for (int index = 0; index < content.length(); index++) {
                JSONObject item = content.optJSONObject(index);
                if (item == null) continue;
                switch (item.optString("type")) {
                    case "image_url": imageCount++; break;
                    case "video_url": videoCount++; break;
                    case "audio_url": audioCount++; break;
                    default: break;
                }
            }
        }
        if (imageCount > 0) values.add("参考图片 " + imageCount + " 张");
        if (videoCount > 0) values.add("参考视频 " + videoCount + " 个");
        if (audioCount > 0) values.add("参考音频 " + audioCount + " 个");
        return android.text.TextUtils.join(" · ", values);
    }
    private String mediaDisplayText(String text, boolean hasMedia) {
        if (!hasMedia) return text;
        String visible = text.trim();
        String[] automatic = {"请查看这张图片。", "请查看这些图片。",
            "请查看这个视频。", "请查看这些视频。", "请查看这些媒体。"};
        boolean changed;
        do {
            changed = false;
            for (String phrase : automatic) {
                if (visible.equals(phrase)) {
                    visible = "";
                    changed = true;
                    break;
                }
                if (visible.endsWith("\n" + phrase)) {
                    visible = visible.substring(0, visible.length() - phrase.length()).trim();
                    changed = true;
                    break;
                }
            }
        } while (changed);
        return visible;
    }
    // One recovery policy for timeline rows and standalone answers. Always
    // operate on the durable original ID and never overwrite a newer draft.
    private void bindRecovery(TextView dot, JSONObject entry) {
        JSONObject payload = entry.optJSONObject("payload");
        if (payload == null) return;
        String phase = entry.optString("state");
        if (payload.optString("operation").equals("enqueue")) {
            dot.setContentDescription("使用原编号重试确认这条消息");
            dot.setOnClickListener(v -> controller.retryRemoteInput(entry.optString("id")));
        } else if (phase.equals("failed")) {
            dot.setContentDescription("恢复未受理的内容");
            dot.setOnClickListener(v -> {
                if (composer.length() > 0 || !currentAttachments().isEmpty()) {
                    Toast.makeText(activity, "请先处理当前草稿，原内容仍已保留", Toast.LENGTH_SHORT).show();
                    return;
                }
                controller.restoreOutgoing(entry.optString("id"));
            });
        } else dot.setContentDescription("送达待确认");
    }

    private void bindOutgoingRecovery(MessageRowView row, JSONObject item) {
        if (!item.optBoolean("outgoingPreview")) return;
        JSONArray entries = state.data.optJSONArray("outgoing");
        String owner = AIAssistantController.outgoingOwner(selected, state.remoteSession);
        for (int i = 0; entries != null && i < entries.length(); i++) {
            JSONObject entry = entries.optJSONObject(i);
            if (entry != null && owner.equals(entry.optString("owner")) &&
                    item.optString("id").equals(entry.optString("id")) &&
                    ("failed".equals(entry.optString("state")) || "unknown".equals(entry.optString("state")))) {
                bindRecovery(row.deliveryControl(), entry);
                return;
            }
        }
    }

    // 作用：同步创作中心待发卡片与权限批准；问题和回答只在正常消息流显示。
    // 页面状态变化和用户操作在这里衔接；退出或失败时维持已显示内容。
    private void updatePending() {
        JSONArray permissions = state.data.optJSONArray("permissions");
        String signature = selected + String.valueOf(state.remoteSession) + String.valueOf(permissions)
            + String.valueOf(state.data.optJSONArray("outgoing"));
        if (signature.equals(pendingSignature))
            return;
        pendingSignature = signature;
        pending.removeAllViews();
        LinearLayout outgoingRows = column();
        JSONArray outgoing = state.data.optJSONArray("outgoing");
        if (outgoing != null) for (int i = 0; i < outgoing.length(); i++) {
            JSONObject entry = outgoing.optJSONObject(i);
            if (entry == null) continue;
            JSONObject payload = entry.optJSONObject("payload");
            if (payload == null) continue;
            JSONObject owner = payload.optJSONObject("remote");
            boolean sameOwner = state.remoteSession == null ? owner == null
                && (selected.equals(payload.optString("session")) || payload.optString("session").isEmpty()
                    && selected.equals(state.data.optString("emptyDraftSession")))
                : owner != null && owner.optString("id").equals(state.remoteSession.optString("id"))
                    && owner.optString("device_slot").equals(state.remoteSession.optString("device_slot"))
                    && owner.optString("login_session_id").equals(state.remoteSession.optString("login_session_id"));
            if (!sameOwner || AIAssistantOutgoingRows.preview(entry)) continue;
            String phase = entry.optString("state");
            // Recovery remains available through the dot. Accessibility labels
            // describe it without inserting delivery prose in the conversation.
            boolean unresolved = phase.equals("unknown") || phase.equals("failed");
            TextView retained = text(payload.optString("text"), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            retained.setMaxLines(4); retained.setTextIsSelectable(true);
            LinearLayout line = new LinearLayout(activity);
            line.setGravity(Gravity.CENTER_VERTICAL);
            line.addView(retained, new LinearLayout.LayoutParams(0, -2, 1));
            if (unresolved) {
                TextView dot = text("●", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.DANGER);
                dot.setGravity(Gravity.CENTER);
                bindRecovery(dot, entry);
                line.addView(dot, dp(44), dp(44));
            }
            outgoingRows.addView(line, matchWrap());
        }
        if (outgoingRows.getChildCount() > 0) {
            // 队列容量不等于页面高度；连续发送也必须始终留出消息视口和可编辑输入栏。
            ScrollView retainedMessages = new ScrollView(activity);
            retainedMessages.setFillViewport(false);
            retainedMessages.addView(outgoingRows);
            pending.addView(retainedMessages, new LayoutParams(LayoutParams.MATCH_PARENT,
                dp(Math.min(132, outgoingRows.getChildCount() * 44))));
        }
        if (permissions != null)
            for (int i = 0; i < permissions.length(); i++) {
                JSONObject permission = permissions.optJSONObject(i);
                if (permission == null)
                    continue;
                String id = permission.optString("id");
                String tool = permission.optString("tool");
                boolean paid = isPaidGeneration(tool);
                JSONObject input;
                try { input = new JSONObject(permission.optString("input", "{}")); }
                catch (Exception ignored) { input = new JSONObject(); }
                boolean providerCanCancel = tool.equals("wan_video") ||
                    tool.equals("seedance_video") || tool.equals("kling_bailian_video");
                boolean taskManagement = ((providerCanCancel ||
                    tool.equals("minimax_video")) &&
                    input.optString("action").equals("delete")) ||
                    (providerCanCancel && input.optString("action").equals("cancel"));
                boolean taskDelete = input.optString("action").equals("delete");
                paid = paid && !taskManagement;
                boolean portraitValidation = tool.equals("ark_assets") &&
                    input.optString("action").equals("begin_real_validation");
                if (taskManagement) {
                    pending.addView(text(taskDelete ? "删除视频任务记录" : "取消视频任务", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT), matchWrap());
                    pending.addView(text(taskDelete
                        ? (tool.equals("seedance_video")
                           ? "删除方舟中的已结束任务记录及本地索引；已保存的视频保留。"
                           : "只删除本地已交付记录；云端任务和已保存的视频保留。")
                        : "仅排队中的任务可以取消；运行中任务会被平台拒绝。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY), matchWrap());
                    pending.addView(text("任务：" + input.optString("conversation_id"), MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY), matchWrap());
                } else if (paid) {
                    pending.addView(text(paidApprovalTitle(tool, input), MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT), matchWrap());
                    JSONArray registeredAssets = input.optJSONArray("reference_asset_ids");
                    boolean usesRegisteredAsset =
                        registeredAssets != null && registeredAssets.length() > 0
                        || !input.optString("first_frame_asset_id").isEmpty()
                        || !input.optString("last_frame_asset_id").isEmpty()
                        || !input.optString("video_asset_id").isEmpty();
                    String note = usesRegisteredAsset
                        ? "将使用已登记的参考素材；平台仍会审核。确认后提交给"
                            + paidProvider(tool) + "，可能消耗模型额度。"
                        : !input.optString("virtual_avatar_asset_id").isEmpty()
                        ? "将使用平台虚拟人像，不保留真实人物长相。确认后提交给"
                            + paidProvider(tool) + "，可能消耗模型额度。"
                        : !input.optString("authorized_portrait_asset_id").isEmpty()
                            ? "将使用已授权真人形象。确认后提交给" + paidProvider(tool)
                                + "，可能消耗模型额度。"
                            : "确认后将提交给" + paidProvider(tool) + "，可能消耗模型额度。";
                    pending.addView(text(note, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY), matchWrap());
                    String request = input.optString("message", input.optString("prompt"));
                    if (!request.isEmpty()) {
                        TextView summary = text(request, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
                        summary.setMaxLines(5);
                        summary.setOnClickListener(v -> details("任务内容", request));
                        pending.addView(summary, matchWrap());
                    }
                    String specs = paidSpecs(tool, input);
                    if (!specs.isEmpty())
                        pending.addView(text(specs, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY), matchWrap());
                    TextView more = text("查看完整请求", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
                    more.setOnClickListener(v -> details("完整请求", permission.optString("input")));
                    pending.addView(more, matchWrap());
                } else if (portraitValidation) {
                    pending.addView(text("创建真人验证链接", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT), matchWrap());
                    pending.addView(text("将创建一次性 H5 链接，"
                        + "请由照片中的本人打开并完成验证。"
                        + "认证凭证有效期为 30 分钟。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY), matchWrap());
                } else {
                    TextView heading = text(
                        "允许执行 " + tool + "？ 点击查看参数", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
                    heading.setOnClickListener(v -> details("操作参数", permission.optString("input")));
                    pending.addView(heading, matchWrap());
                }
                LinearLayout choices = row();
                java.util.List<String[]> availableChoices = new java.util.ArrayList<>();
                availableChoices.add(new String[] {
                    taskManagement ? "返回" : paid || portraitValidation ? "取消" : "拒绝", "denied"});
                availableChoices.add(new String[] {
                    taskManagement ? (taskDelete ? "确认删除" : "确认取消任务")
                    : paid ? (isPaidRevision(tool, input) ? "确认编辑" : "确认生成")
                    : portraitValidation ? "生成验证链接"
                    : permission.optBoolean("rememberOnApproval")
                        ? (permission.optInt("fileCount", 0) > 1
                            ? "允许并记住这些文件" : "允许并记住此文件")
                        : "允许一次", "approved"});
                if (!portraitValidation && !taskManagement && permission.optBoolean("allowForSession", true)
                    && !permission.optBoolean("rememberOnApproval"))
                    availableChoices.add(new String[] {"本会话允许", "approved_for_session"});
                for (String[] choice : availableChoices)
                    choices.addView(
                        button(choice[0], choice[0],
                            v
                            -> controller.action("permission", value("id", id, "decision", choice[1]), null)),
                        new LayoutParams(0, dp(42), 1));
                pending.addView(choices, matchWrap());
            }

    }
    private void applyOutgoingRecovery() {
        JSONObject recovery = state.data.optJSONObject("outgoingRecovery");
        if (recovery == null || recovery.optString("id").isEmpty()
            || recovery.optString("id").equals(restoredOutgoingId)
            || !recovery.optString("owner").equals(AIAssistantController.outgoingOwner(selected, state.remoteSession))
            || composer.length() > 0 || !currentAttachments().isEmpty()) return;
        JSONObject payload = recovery.optJSONObject("payload");
        if (payload == null) return;
        restoredOutgoingId = recovery.optString("id");
        composer.setText(payload.optString("text")); drafts.put(selected, payload.optString("text"));
        JSONArray files = payload.optJSONArray("files");
        if (files != null) for (int i = 0; i < files.length(); i++) {
            JSONObject file = files.optJSONObject(i);
            if (file != null) attachments.computeIfAbsent(selected, ignored -> new ArrayList<>()).add(
                new AIAssistantController.ImportedFile(file.optString("path"), file.optString("mimeType"),
                    file.optBoolean("image"), file.optString("name")));
        }
        String quote = payload.optString("quoteMessageId");
        if (!quote.isEmpty()) {
            quotedMessage = value("id", quote); quoteSession = selected;
            for (JSONObject message : messages) if (quote.equals(message.optString("id"))) quotedMessage = message;
        }
    }
    /** 目录与会话留在同一容器；拖动不重建消息、输入和滚动位置。 */
    private void installSessionDrawer() {
        LinearLayout conversation = column();
        sessionConversation = conversation;
        while (getChildCount() > 0) {
            View child = getChildAt(0);
            ViewGroup.LayoutParams params = child.getLayoutParams();
            removeViewAt(0);
            conversation.addView(child, params);
        }
        sessionDrawerHost = new SessionDrawerHost();
        sessionDrawer = column();
        sessionDrawer.setContentDescription("对话列表");
        sessionDrawer.setBackgroundColor(MaiChatTheme.PAGE);
        LinearLayout header = row();
        header.setPadding(dp(20), 0, dp(12), 0);
        header.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = text("对话", MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.TEXT);
        title.setTypeface(MaiChatTypography.semibold());
        header.addView(title, new LayoutParams(0, dp(54), 1));
        ImageButton create = headerIcon(R.drawable.ic_ai_compose, "新对话", v -> {
            if (sessionActionsBlocked()) return;
            settleSessionDrawer(false);
            requestNewConversation();
        });
        sessionDrawerCreate = create;
        MaiNavigationIcons.apply(create);
        header.addView(create, new LayoutParams(dp(40), dp(40)));
        sessionDrawer.addView(header, matchWrap());
        View separator = new View(activity);
        separator.setBackgroundColor(androidx.core.graphics.ColorUtils.setAlphaComponent(MaiChatTheme.TEXT, 26));
        sessionDrawer.addView(separator, new LayoutParams(-1, Math.max(1, Math.round(dp(10) / 20f))));
        sessionDrawerStatus = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.ACCENT);
        sessionDrawerStatus.setPadding(dp(16), dp(8), dp(16), dp(8));
        sessionDrawerStatus.setVisibility(GONE);
        sessionDrawer.addView(sessionDrawerStatus, matchWrap());
        sessionDrawerScroll = new ScrollView(activity);
        sessionDrawerList = column();
        sessionDrawerList.setPadding(dp(12), dp(16), dp(12), dp(16));
        sessionDrawerScroll.addView(sessionDrawerList);
        sessionDrawer.addView(sessionDrawerScroll, new LayoutParams(-1, 0, 1));
        sessionDrawerHost.addView(sessionDrawer, new FrameLayout.LayoutParams(0, -1, Gravity.START));
        sessionDrawerShade = new View(activity);
        sessionDrawerShade.setBackgroundColor(Color.BLACK);
        sessionDrawerHost.addView(sessionDrawerShade, new FrameLayout.LayoutParams(0, -1, Gravity.START));
        sessionConversationCard = new FrameLayout(activity);
        sessionConversationCard.setContentDescription("创作中心会话页面");
        sessionConversationCard.setBackgroundColor(MaiChatTheme.PANEL);
        sessionConversationCard.setOutlineProvider(new android.view.ViewOutlineProvider() {
            @Override public void getOutline(View view, android.graphics.Outline outline) {
                outline.setRoundRect(0, 0, view.getWidth(), view.getHeight(),
                    dp(50) * Math.min(1, sessionDrawerDistance / Math.max(1, dp(12))));
            }
        });
        sessionConversationCard.setClipToOutline(true);
        sessionConversationCard.addView(conversation, new FrameLayout.LayoutParams(-1, -1));
        sessionDrawerReturn = new View(activity);
        sessionDrawerReturn.setContentDescription("收起对话列表");
        sessionDrawerReturn.setOnClickListener(v -> {
            if (!sessionActionsBlocked()) settleSessionDrawer(false);
        });
        sessionConversationCard.addView(sessionDrawerReturn, new FrameLayout.LayoutParams(-1, -1));
        sessionDrawerHost.addView(sessionConversationCard, new FrameLayout.LayoutParams(-1, -1));
        addView(sessionDrawerHost, new LayoutParams(-1, -1));
        applySessionDrawerDistance(0);
    }
    /** 主导航与消息、输入同属移动页；目录展开时共用同一返回遮罩和无障碍互锁。 */
    void setBottomNavigation(View navigation) {
        if (bottomNavigation == navigation) return;
        if (bottomNavigation != null) sessionConversation.removeView(bottomNavigation);
        bottomNavigation = navigation;
        if (navigation == null) return;
        if (navigation.getParent() instanceof ViewGroup)
            ((ViewGroup) navigation.getParent()).removeView(navigation);
        sessionConversation.addView(navigation, new LayoutParams(-1, dp(66)));
    }
    private int sessionDrawerWidth() {
        return Math.min(dp(360), Math.round(sessionDrawerHost.getWidth() * .78f));
    }
    private boolean sessionActionsBlocked() {
        return sessionDrawerSettling || sessionDrawerHost.tracking || navigationPending;
    }
    private void sessions() {
        if (state == null || sessionActionsBlocked()) return;
        prepareSessionDrawer();
        settleSessionDrawer(true);
    }
    private void prepareSessionDrawer() {
        hideKeyboard();
        hideAttachmentPanel();
        dismissActionMenu();
        refreshSessionDrawer();
    }
    private void applySessionDrawerDistance(float distance) {
        int width = sessionDrawerWidth();
        sessionDrawerDistance = Math.max(0, Math.min(width, distance));
        float progress = width == 0 ? 0 : sessionDrawerDistance / width;
        sessionDrawer.setTranslationX(sessionDrawerDistance - width);
        sessionDrawerShade.setTranslationX(sessionDrawerDistance - width);
        sessionDrawerShade.setAlpha(.22f * (1 - progress));
        sessionConversationCard.setTranslationX(sessionDrawerDistance);
        sessionConversationCard.setPivotX(0);
        sessionConversationCard.setPivotY(sessionConversationCard.getHeight() / 2f);
        sessionConversationCard.setScaleX(1 - .05f * progress);
        sessionConversationCard.setScaleY(1 - .05f * progress);
        sessionConversationCard.setElevation(dp(18) * progress);
        sessionConversationCard.invalidateOutline();
        boolean blocksConversation = sessionDrawerDistance > 0 || sessionDrawerSettling || sessionDrawerHost.tracking;
        sessionDrawerReturn.setVisibility(blocksConversation ? VISIBLE : GONE);
        sessionDrawer.setVisibility(sessionDrawerDistance > 0 ? VISIBLE : INVISIBLE);
        sessionDrawerShade.setVisibility(sessionDrawerDistance > 0 ? VISIBLE : INVISIBLE);
        sessionDrawer.setImportantForAccessibility(sessionDrawerExpanded
            ? IMPORTANT_FOR_ACCESSIBILITY_AUTO : IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
        sessionConversationCard.getChildAt(0).setImportantForAccessibility(blocksConversation
            ? IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS : IMPORTANT_FOR_ACCESSIBILITY_AUTO);
    }
    private void settleSessionDrawer(boolean expanded) {
        cancelSessionDrawerAnimation();
        sessionDrawerExpanded = expanded;
        int generation = sessionDrawerMotionGeneration;
        float destination = expanded ? sessionDrawerWidth() : 0;
        sessionDrawerSettling = true;
        android.animation.ValueAnimator animation = android.animation.ValueAnimator.ofFloat(sessionDrawerDistance, destination);
        sessionDrawerAnimator = animation;
        animation.setDuration(Math.max(100, Math.round(240 * Math.abs(destination - sessionDrawerDistance)
            / Math.max(1, sessionDrawerWidth()))));
        animation.setInterpolator(new android.view.animation.DecelerateInterpolator());
        animation.addUpdateListener(value -> applySessionDrawerDistance((Float) value.getAnimatedValue()));
        animation.addListener(new android.animation.AnimatorListenerAdapter() {
            @Override public void onAnimationEnd(android.animation.Animator value) {
                if (sessionDrawerAnimator != animation) return;
                sessionDrawerAnimator = null;
                // 互锁保留至本次抬手结束，防止点击穿透到会话内容。
                post(() -> { if (sessionDrawerAnimator == null && generation == sessionDrawerMotionGeneration) {
                    sessionDrawerSettling = false;
                    applySessionDrawerDistance(destination);
                }});
            }
        });
        animation.start();
    }
    private void cancelSessionDrawerAnimation() {
        android.animation.ValueAnimator previous = sessionDrawerAnimator;
        // 先移交代次；被取消动画的完成回调不能在新拖动中套用旧端点。
        sessionDrawerAnimator = null;
        sessionDrawerMotionGeneration++;
        if (previous != null) previous.cancel();
    }
    private void updateSessionDrawerGestureExclusion() {
        if (Build.VERSION.SDK_INT < 29) return;
        // 系统仅允许每侧200dp的手势排除区；只保留左侧居中的目录入口，其他边缘仍可返回。
        int height = visibleToUser ? Math.min(getHeight(), dp(200)) : 0;
        int top = (getHeight() - height) / 2;
        setSystemGestureExclusionRects(height <= 0 ? Collections.emptyList()
            : Collections.singletonList(new android.graphics.Rect(0, top, dp(32), top + height)));
    }
    boolean closeSessionDrawerOnBack() {
        if (!sessionDrawerExpanded && !sessionDrawerSettling && !sessionDrawerHost.tracking) return false;
        sessionDrawerHost.cancelTracking();
        settleSessionDrawer(false);
        return true;
    }
    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getKeyCode() == KeyEvent.KEYCODE_BACK && (sessionDrawerExpanded || sessionDrawerSettling)) {
            if (event.getAction() == KeyEvent.ACTION_UP) closeSessionDrawerOnBack();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }
    /** 开始12dp锁定方向；闭合态仅左32dp开目录，正文与媒体内部横滑保留原语义。 */
    private final class SessionDrawerHost extends FrameLayout {
        private float downX, downY, origin;
        private boolean candidate, directionLocked, tracking, originalExpanded;
        private VelocityTracker velocity;
        SessionDrawerHost() { super(activity); setClipChildren(true); }
        void cancelTracking() {
            candidate = false; directionLocked = false; tracking = false;
            if (velocity != null) { velocity.recycle(); velocity = null; }
        }
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            // onSizeChanged发生在子视图测量之后，目录宽度必须先于本轮measure提交。
            int width = Math.min(dp(360), Math.round(MeasureSpec.getSize(widthSpec) * .78f));
            sessionDrawer.getLayoutParams().width = width;
            sessionDrawerShade.getLayoutParams().width = width;
            super.onMeasure(widthSpec, heightSpec);
        }
        @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
            super.onSizeChanged(w, h, oldw, oldh);
            int width = Math.min(dp(360), Math.round(w * .78f));
            // 收键盘只改变高度，当前横拖仍须跟手；仅旋转等宽度变化重新采用开合端点。
            if (w != oldw) {
                cancelSessionDrawerAnimation();
                sessionDrawerSettling = false;
                cancelTracking();
                applySessionDrawerDistance(sessionDrawerExpanded ? width : 0);
            } else applySessionDrawerDistance(sessionDrawerDistance);
            sessionConversationCard.setPivotY(h / 2f);
            updateSessionDrawerGestureExclusion();
        }
        @Override public boolean onInterceptTouchEvent(MotionEvent event) {
            if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
                downX = event.getX(); downY = event.getY();
                candidate = sessionDrawerExpanded || downX <= dp(32);
                directionLocked = false; tracking = false;
                origin = sessionDrawerDistance; originalExpanded = sessionDrawerExpanded;
                if (velocity != null) velocity.recycle();
                velocity = VelocityTracker.obtain(); velocity.addMovement(event);
            } else if (event.getActionMasked() == MotionEvent.ACTION_MOVE && candidate && !directionLocked) {
                float dx = event.getX() - downX, dy = event.getY() - downY;
                if (Math.max(Math.abs(dx), Math.abs(dy)) >= dp(12)) {
                    directionLocked = true;
                    tracking = Math.abs(dx) > Math.abs(dy) && (sessionDrawerExpanded || dx > 0);
                    if (tracking) {
                        cancelSessionDrawerAnimation();
                        sessionDrawerSettling = false;
                        prepareSessionDrawer();
                        getParent().requestDisallowInterceptTouchEvent(true);
                        // 首个被截获的 MOVE 会转换为子视图 CANCEL；这里先同步这一帧位移。
                        velocity.addMovement(event);
                        applySessionDrawerDistance(origin + dx);
                    }
                }
            }
            return tracking;
        }
        @Override public boolean onTouchEvent(MotionEvent event) {
            if (velocity != null) velocity.addMovement(event);
            if (!tracking) return candidate;
            if (event.getActionMasked() == MotionEvent.ACTION_MOVE) {
                applySessionDrawerDistance(origin + event.getX() - downX);
            } else if (event.getActionMasked() == MotionEvent.ACTION_UP
                    || event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
                boolean expanded = originalExpanded;
                if (event.getActionMasked() == MotionEvent.ACTION_UP) {
                    applySessionDrawerDistance(origin + event.getX() - downX);
                    velocity.computeCurrentVelocity(1000);
                    expanded = sessionDrawerDistance + velocity.getXVelocity() * .2f > sessionDrawerWidth() * .5f;
                }
                tracking = false;
                velocity.recycle(); velocity = null;
                settleSessionDrawer(expanded);
            }
            return true;
        }
    }

    private void refreshSessionDrawer() {
        if (sessionDrawerList == null || state == null) return;
        JSONArray items = state.data.optJSONArray("sessions");
        if (items == null) items = new JSONArray();
        boolean blankDraft = !attachments.getOrDefault("", Collections.emptyList()).isEmpty()
            || pendingMediaImports.getOrDefault("", 0) > 0
            || !(selected.isEmpty() ? composer.getText().toString()
                : drafts.getOrDefault("", "")).trim().isEmpty();
        JSONArray devices = state.data.optJSONArray("devices");
        String signature = blankDraft + "|" + messageOwner(state) + "|" + items + "|" + devices
            + "|" + collapsedSessionDevices + "|" + navigationPending;
        if (signature.equals(sessionDrawerSignature)) return;
        sessionDrawerCreate.setEnabled(!navigationPending);
        sessionDrawerSignature = signature;
        int scrollY = sessionDrawerScroll.getScrollY();
        sessionDrawerList.removeAllViews();
        List<JSONObject> local = new ArrayList<>();
        Map<String, JSONObject> owners = new LinkedHashMap<>();
        Map<String, List<JSONObject>> groups = new LinkedHashMap<>();
        Map<String, Boolean> displayPresence = new LinkedHashMap<>();
        if (devices != null) for (int i = 0; i < devices.length(); i++) {
            JSONObject device = devices.optJSONObject(i);
            if (device == null) continue;
            String key = sessionDeviceKey(device);
            owners.put(key, device); groups.put(key, new ArrayList<>());
            displayPresence.put(key, device.optBoolean("online"));
        }
        for (int i = 0; i < items.length(); i++) {
            JSONObject session = items.optJSONObject(i);
            if (session == null) continue;
            if (!session.has("device_slot")) { local.add(session); continue; }
            String key = sessionDeviceKey(session);
            owners.putIfAbsent(key, session);
            groups.computeIfAbsent(key, ignored -> new ArrayList<>()).add(session);
            // The catalog's two display projections can arrive at different moments.
            // Match iOS's header aggregation without changing the command-owner lease.
            displayPresence.put(key, displayPresence.getOrDefault(key, false) || session.optBoolean("online"));
        }
        addSessionDeviceHeader(sessionDrawerList, "Android", "local", local.size() + (blankDraft ? 1 : 0), null, false, false, false);
        if (!collapsedSessionDevices.contains("local")) {
            if (blankDraft) sessionDrawerList.addView(sessionDrawerRow("未发送草稿", "",
                selected.isEmpty() && state.remoteSession == null, v -> {
                    if (sessionActionsBlocked()) return;
                    settleSessionDrawer(false); requestConversation("");
                }), matchWrap());
            for (JSONObject session : local) addSessionDrawerConversation(sessionDrawerList, session);
            if (local.isEmpty() && !blankDraft) addEmptySessionGroup("暂无本机对话");
        }
        for (Map.Entry<String, List<JSONObject>> entry : groups.entrySet()) {
            JSONObject device = owners.get(entry.getKey());
            String name = device.optString("device_name", "所属设备");
            boolean online = displayPresence.getOrDefault(entry.getKey(), false);
            boolean desktop = "mac".equals(device.optString("device_slot")) || "windows".equals(device.optString("device_slot"));
            List<JSONObject> agent = new ArrayList<>(), connector = new ArrayList<>();
            for (JSONObject session : entry.getValue()) {
                if (session.optString("id").startsWith("hcx_")) connector.add(session);
                else agent.add(session);
            }
            boolean sections = desktop || !connector.isEmpty();
            addSessionDeviceHeader(sessionDrawerList, name, entry.getKey(), entry.getValue().size(), device,
                online, false, !sections);
            if (collapsedSessionDevices.contains(entry.getKey())) continue;
            if (sections) {
                // Only group the presentation. The original device, session id and
                // login still own every selection, menu and create operation.
                FrameLayout branch = new FrameLayout(activity);
                View rail = new View(activity);
                rail.setBackgroundColor(MaiChatTheme.BORDER);
                FrameLayout.LayoutParams line = new FrameLayout.LayoutParams(dp(1), -1);
                line.setMarginStart(dp(6));
                branch.addView(rail, line);
                LinearLayout children = column();
                children.setPadding(dp(14), dp(2), 0, 0);
                branch.addView(children, new FrameLayout.LayoutParams(-1, -2));
                addSessionSection(children, device, entry.getKey(), online, agent, false);
                if (!connector.isEmpty()) addSessionSection(children, device, entry.getKey(), online, connector, true);
                sessionDrawerList.addView(branch, matchWrap());
            } else {
                for (JSONObject session : agent) addSessionDrawerConversation(sessionDrawerList, session);
                if (agent.isEmpty()) addEmptySessionGroup("暂无对话");
            }
        }
        sessionDrawerScroll.post(() -> sessionDrawerScroll.scrollTo(0, scrollY));
    }
    private static String sessionDeviceKey(JSONObject device) {
        return new JSONArray().put(device.optString("device_slot")).put(device.optString("device_id")).toString();
    }
    private void addSessionSection(LinearLayout list, JSONObject device, String deviceKey, boolean online,
                                   List<JSONObject> sessions, boolean connector) {
        String key = deviceKey + (connector ? "/connector" : "/agent");
        addSessionDeviceHeader(list, connector ? "Codex" : "MaiChat Agent", key, sessions.size(),
            device, online, true, !connector);
        if (!collapsedSessionDevices.contains(key))
            for (JSONObject session : sessions) addSessionDrawerConversation(list, session);
    }

    private void addSessionDeviceHeader(LinearLayout list, String name, String key, int count,
                                        JSONObject device, boolean online, boolean section, boolean createAllowed) {
        boolean collapsed = collapsedSessionDevices.contains(key);
        LinearLayout header = row();
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(10), 0, createAllowed ? 0 : dp(12), 0);
        header.setBackground(MaiChatTheme.rounded(androidx.core.graphics.ColorUtils.setAlphaComponent(
            MaiChatTheme.SECONDARY, section ? 13 : 22), 10, activity));
        LayoutParams params = matchWrap();
        params.topMargin = list.getChildCount() == 0 ? 0 : dp(section ? 2 : 16);
        LinearLayout toggle = row();
        toggle.setGravity(Gravity.CENTER_VERTICAL);
        toggle.setMinimumHeight(dp(44));
        ImageView arrow = new ImageView(activity);
        arrow.setImageResource(R.drawable.ic_ui_chevron_right);
        arrow.setRotation(collapsed ? 0 : 90);
        arrow.setColorFilter(MaiChatTheme.SECONDARY);
        toggle.addView(arrow, new LayoutParams(dp(14), dp(14)));
        if (section) {
            ImageView symbol = new ImageView(activity);
            symbol.setImageResource("Codex".equals(name) ? R.drawable.ic_ai_screen : R.drawable.ic_ai_menu_sparkles);
            symbol.setColorFilter(MaiChatTheme.TEXT);
            LayoutParams image = new LayoutParams(dp(16), dp(16));
            image.setMarginStart(dp(7));
            toggle.addView(symbol, image);
        }
        TextView label = text(name, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
        label.setTypeface(MaiChatTypography.semibold());
        label.setSingleLine(true);
        label.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        label.setPadding(dp(7), 0, dp(4), 0);
        toggle.addView(label, new LayoutParams(-1, -2));
        String owner = device == null ? "本机" : device.optString("device_name", "所属设备");
        toggle.setContentDescription((section ? owner + " 的 " + name : name + "，" +
            (device == null ? "本机" : online ? "在线" : "离线")) + "，" + count + " 个对话");
        header.setOnClickListener(v -> {
            if (sessionActionsBlocked()) return;
            if (!collapsedSessionDevices.remove(key)) collapsedSessionDevices.add(key);
            refreshSessionDrawer();
        });
        toggle.setOnClickListener(v -> header.performClick());
        header.addView(toggle, new LayoutParams(0, -2, 1));
        if (device != null && !section) {
            View presence = new View(activity);
            GradientDrawable circle = new GradientDrawable();
            circle.setShape(GradientDrawable.OVAL);
            circle.setColor(online ? Color.rgb(52, 199, 89) : MaiChatTheme.SECONDARY);
            presence.setBackground(circle);
            presence.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
            LayoutParams dot = new LayoutParams(dp(6), dp(6));
            dot.setMarginEnd(dp(7));
            header.addView(presence, dot);
        }
        if (count > 0) header.addView(countBadge(count, false), new LayoutParams(-2, -2));
        if (createAllowed && device != null) {
            ImageButton create = headerIcon(R.drawable.ic_ai_add, "在" + owner + "上新建对话", v -> {
                if (!sessionActionsBlocked()) requestRemoteNewConversation(device);
            });
            MaiNavigationIcons.apply(create);
            create.setEnabled(device.optBoolean("online") && !navigationPending);
            create.setAlpha(create.isEnabled() ? 1f : .45f);
            header.addView(create, new LayoutParams(dp(44), dp(44)));
        }
        list.addView(header, params);
    }

    private TextView countBadge(int count, boolean unread) {
        TextView label = text(unread && count > 99 ? "99+" : String.valueOf(count),
            MaiChatTypographyTokens.Role.METADATA, unread ? Color.WHITE : MaiChatTheme.SECONDARY);
        label.setGravity(Gravity.CENTER);
        label.setMinimumHeight(dp(unread ? 20 : 22));
        label.setMinWidth(dp(unread ? 20 : 22));
        label.setPadding(dp(6), 0, dp(6), 0);
        label.setBackground(MaiChatTheme.rounded(unread ? MaiChatTheme.DANGER :
            androidx.core.graphics.ColorUtils.setAlphaComponent(MaiChatTheme.SECONDARY, 26), 12, activity));
        if (unread) label.setContentDescription(count + " 条未读");
        return label;
    }
    private void addEmptySessionGroup(String title) {
        TextView empty = text(title, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        empty.setPadding(dp(34), dp(12), dp(12), dp(12));
        sessionDrawerList.addView(empty, matchWrap());
    }
    private void addSessionDrawerConversation(LinearLayout list, JSONObject session) {
        String id = session.optString("id");
        String title = session.optString("title");
        if (title.isEmpty() || title.equals("New session")) title = "新对话";
        boolean remote = session.has("device_slot");
        boolean chosen = remote ? state.remoteSession != null
            && id.equals(state.remoteSession.optString("id"))
            && sessionDeviceKey(session).equals(sessionDeviceKey(state.remoteSession))
            && session.optString("login_session_id").equals(state.remoteSession.optString("login_session_id"))
            : state.remoteSession == null && id.equals(selected);
        boolean busy = session.optBoolean("busy") && (!remote || session.optBoolean("online"));
        long updated = remote ? session.optLong("updated_at") : 0;
        String detail = updated <= 0 ? "" : new java.text.SimpleDateFormat(
            android.text.format.DateUtils.isToday(updated) ? "HH:mm" : "M月d日", java.util.Locale.CHINA)
            .format(new java.util.Date(updated));
        int unread = remote ? session.optInt("unread_count") : 0;
        boolean online = !remote || session.optBoolean("online");
        View row = sessionDrawerRow(title, detail, chosen, busy, unread,
            remote ? session.optString("device_slot") : null, online, v -> {
            if (sessionActionsBlocked()) return;
            settleSessionDrawer(false);
            if (remote) requestRemoteConversation(session); else requestConversation(id);
        }, v -> {
            if (sessionActionsBlocked()) return;
            if (remote && !session.optBoolean("online")) {
                Toast.makeText(activity, "所属设备离线，暂时无法删除", Toast.LENGTH_SHORT).show(); return;
            }
            confirmDeleteConversation(session);
        });
        row.setAlpha(online ? 1f : .8f);
        LayoutParams rowParams = matchWrap();
        rowParams.topMargin = dp(2);
        list.addView(row, rowParams);
    }
    private void requestNewConversation() {
        if (navigationPending) return;
        following = true;
        navigationPending = true;
        int generation = ++navigationGeneration;
        updateSend();
        controller.create(success -> finishNavigation(generation));
    }
    private void requestRemoteNewConversation(JSONObject device) {
        if (navigationPending) return;
        navigationPending = true;
        int generation = ++navigationGeneration;
        sessionNavigationStatus = "正在" + device.optString("device_name", "所属设备") + "上新建对话…";
        updateSessionDrawerStatus();
        refreshSessionDrawer();
        updateSend();
        controller.createOnDevice(device, "", success -> {
            finishNavigation(generation);
            if (success) settleSessionDrawer(false);
            else {
                String failure = controller.state == null ? "" : controller.state.error;
                sessionNavigationStatus = failure.isEmpty() ? "新建对话失败，请重试" : failure;
                updateSessionDrawerStatus();
            }
        });
    }
    private void confirmDeleteConversation(JSONObject session) {
        if (navigationPending) return;
        if (session.optBoolean("busy")) {
            Toast.makeText(activity, "对话仍在执行，请先停止", Toast.LENGTH_SHORT).show();
            return;
        }
        String id = session.optString("id");
        String title = session.optString("title", "新对话");
        String owner = session.has("device_slot")
            ? session.optString("device_name", "所属设备") : "这台设备";
        new AlertDialog.Builder(activity).setTitle("删除对话")
            .setMessage("删除“" + title + "”及其中的聊天记录？\n所属设备：" + owner + "\n此操作无法撤销。")
            .setNegativeButton("取消", null)
            .setPositiveButton("删除", (dialog, which) ->
                controller.deleteSession(session, success -> {
                    if (success) discardDeletedSession(id);
                    else Toast.makeText(activity, controller.state.error,
                        Toast.LENGTH_LONG).show();
                }))
            .show();
    }
    private void requestConversation(String target) {
        if (navigationPending) return;
        following = true;
        navigationPending = true;
        int generation = ++navigationGeneration;
        updateSend();
        controller.select(target, success -> finishNavigation(generation));
    }
    private void requestRemoteConversation(JSONObject remote) {
        if (navigationPending) return;
        following = true;
        navigationPending = true;
        int generation = ++navigationGeneration;
        updateSend();
        controller.selectRemote(remote, success -> finishNavigation(generation));
    }
    private void finishNavigation(int generation) {
        if (navigationGeneration != generation) return;
        navigationPending = false;
        sessionNavigationStatus = "";
        updateSessionDrawerStatus();
        refreshSessionDrawer();
        updateSend();
    }
    private void updateSessionDrawerStatus() {
        if (sessionDrawerStatus == null) return;
        String status = !sessionNavigationStatus.isEmpty() ? sessionNavigationStatus
            : state == null ? "" : !state.error.isEmpty() ? state.error : state.syncStatus;
        sessionDrawerStatus.setText(status);
        sessionDrawerStatus.setVisibility(status.isEmpty() ? GONE : VISIBLE);
    }
    private void menu(View anchor) {
        if (navigationPending) return;
        if (state == null) return;
        if (actionPopup != null && actionPopup.isShowing()) {
            dismissActionMenu();
            return;
        }
        hideKeyboard();
        hideAttachmentPanel();
        actionOwner = selected;
        actionRemote = state.remoteSession != null;
        actionRoomOwner = AIAssistantController.outgoingOwner(selected, state.remoteSession);
        actionAccountGeneration = MaiChatAuthClient.shared(activity).accountSessionGeneration();
        actionAnchor = anchor;
        ScrollView scroll = new ScrollView(activity);
        scroll.setFillViewport(false);
        scroll.setClipToPadding(false);
        PopupWindow popup = new PopupWindow(scroll, dp(264), LayoutParams.WRAP_CONTENT, true);
        // One neutral shell supplies the contour and modest shadow; inline expansion stays
        // inside this same popup so keyboard, owner and outside-dismiss behavior is unchanged.
        popup.setBackgroundDrawable(AIAssistantMenuBackdrop.capture(activity, anchor,
            dp(264), dp(2), dp(6)));
        popup.setOutsideTouchable(true);
        popup.setInputMethodMode(PopupWindow.INPUT_METHOD_NOT_NEEDED);
        popup.setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING);
        popup.setElevation(dp(8));
        actionPopup = popup;
        actionScroll = scroll;
        popup.setOnDismissListener(() -> {
            if (actionPopup != popup) return;
            actionPopup = null;
            actionMenu = null;
            actionScroll = null;
            actionAnchor = null;
            stopAction = null;
            stopTurn = "";
            settingsSavePending = false;
            actionOperationGeneration++;
        });
        LinearLayout content = column();
        actionMenu = new AIAssistantActionMenu(activity, new AIAssistantActionMenu.Listener() {
            @Override public void selectModel(String model) {
                if (actionPopup != popup || !popup.isShowing()) return;
                saveActionModel(model);
            }
            @Override public void selectEffort(String effort) {
                if (actionPopup != popup || !popup.isShowing()) return;
                saveActionSettings(effort, state == null ? "" : state.policy);
            }
            @Override public void selectPolicy(String policy) {
                if (actionPopup != popup || !popup.isShowing()) return;
                saveActionSettings(state == null ? "" : state.reasoningEffort, policy);
            }
            @Override public void clearConversation() {
                if (actionPopup != popup || !popup.isShowing()) return;
                if (!canClearFromActionMenu()) return;
                dismissActionMenu();
                confirmClearConversation();
            }
        }, this::resizeActionMenu, actionRemote);
        if (canStopCurrentTurn()) {
            stopTurn = activityTail.turnId;
            stopAction = actionPanelRow("停止当前任务", "", MaiChatTheme.DANGER, v -> {
                if (actionPopup != popup || !ownsActionMenu() || !canStopCurrentTurn()
                        || !stopTurn.equals(activityTail.turnId)) return;
                dismissActionMenu();
                voiceResultGuard.submitted();
                if (transcriptionOverlay != null) invalidateVoiceTranscription();
                controller.action("stop", value("session", selected), null);
            });
            stopAction.setContentDescription("停止当前任务");
            content.addView(stopAction, matchWrap());
        }
        content.addView(actionMenu, matchWrap());
        if (actionRemote) content.addView(actionPanelRow("所属设备",
            state.remoteSession.optString("device_name"), MaiChatTheme.TEXT,
            v -> popup.dismiss()), matchWrap());
        scroll.addView(content, new ScrollView.LayoutParams(-1, -2));
        updateActionMenu();
        popup.setHeight(actionMenuHeight(scroll, anchor));
        popup.showAsDropDown(anchor, anchor.getWidth() - dp(264) + dp(2), dp(6));
        if (scroll.getParent() instanceof View) {
            // Scrolling a tall landscape menu must also respect the outer material's corners.
            ((View) scroll.getParent()).setClipToOutline(true);
        }
        // Layout changes include rotation and IME dismissal. Recompute this same popup's height
        // instead of clipping its expanded choices or replacing it with a second window.
        scroll.addOnLayoutChangeListener((view, l, t, r, b, oldL, oldT, oldR, oldB) -> {
            if (r - l != oldR - oldL || b - t != oldB - oldT) resizeActionMenu();
        });
    }
    private int actionMenuHeight(ScrollView scroll, View anchor) {
        android.graphics.Rect visible = new android.graphics.Rect();
        anchor.getWindowVisibleDisplayFrame(visible);
        int[] location = new int[2];
        anchor.getLocationOnScreen(location);
        int available = Math.max(dp(44), visible.bottom - location[1] - anchor.getHeight() - dp(12));
        View content = scroll.getChildAt(0);
        content.measure(MeasureSpec.makeMeasureSpec(dp(264), MeasureSpec.EXACTLY),
            MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
        return Math.min(available, content.getMeasuredHeight());
    }
    private void resizeActionMenu() {
        PopupWindow popup = actionPopup;
        ScrollView scroll = actionScroll;
        View anchor = actionAnchor;
        if (popup == null || scroll == null || anchor == null || !popup.isShowing()) return;
        int height = actionMenuHeight(scroll, anchor);
        if (popup.getHeight() != height)
            popup.update(anchor, anchor.getWidth() - dp(264) + dp(2), dp(6), dp(264), height);
    }
    private boolean ownsActionMenu() {
        return actionPopup != null && visibleToUser && state != null
            && actionRemote == (state.remoteSession != null) && actionOwner.equals(selected)
            && actionRoomOwner.equals(AIAssistantController.outgoingOwner(selected, state.remoteSession))
            && actionAccountGeneration == MaiChatAuthClient.shared(activity).accountSessionGeneration();
    }
    private boolean canChangeActionSettings() {
        return ownsActionMenu() && state.ready && !state.busy()
            && !AIAssistantModelSettings.retired(state.model)
            && (!actionRemote || state.remoteSession.optBoolean("online")
                && AIAssistantModelSettings.supportedCloud(state.model))
            && !navigationPending && !settingsSavePending && !controller.changingModelSource();
    }
    private boolean canChangeActionModel() {
        // Archived sessions remain readable and can explicitly choose a supported model.
        return ownsActionMenu() && (actionRemote ? state.remoteSession.optBoolean("online")
            : controller.modelSettingsReady()) && !state.busy()
            && !navigationPending && !settingsSavePending && !controller.changingModelSource();
    }
    private boolean canClearFromActionMenu() {
        return ownsActionMenu() && !actionRemote && !selected.isEmpty() && !state.busy()
            && !navigationPending && !settingsSavePending && !controller.changingModelSource();
    }
    private void updateActionMenu() {
        if (actionMenu == null || state == null) return;
        if (stopAction != null && (!canStopCurrentTurn() || !stopTurn.equals(activityTail.turnId)))
            stopAction.setVisibility(GONE);
        // Controller's worker updates reasoningEffort while configuring. Keep the last committed
        // labels until its completion; unrelated state publication must not enable a second save.
        if (!settingsSavePending) {
            actionEffort = state.reasoningEffort;
            actionPolicy = state.policy;
        }
        actionMenu.update(state.model, controller.changingModelSource(), actionEffort,
            actionPolicy, canChangeActionSettings(), canChangeActionModel(), canClearFromActionMenu());
    }
    private void saveActionModel(String model) {
        if (!canChangeActionModel() || model.equals(state.model) && state.ready) return;
        final long ownerGeneration = actionAccountGeneration;
        final String owner = actionOwner;
        final String room = actionRoomOwner;
        final long operation = ++actionOperationGeneration;
        settingsSavePending = true;
        updateActionMenu();
        controller.switchModel(state, model, success -> finishActionSettingsSave(owner, room,
            ownerGeneration, operation, success));
    }
    private void saveActionSettings(String effort, String policy) {
        if (!canChangeActionSettings()) return;
        if (effort.equals(state.reasoningEffort) && policy.equals(state.policy)) return;
        final long ownerGeneration = actionAccountGeneration;
        final String owner = actionOwner;
        final String room = actionRoomOwner;
        final long operation = ++actionOperationGeneration;
        settingsSavePending = true;
        updateActionMenu();
        controller.save(state, state.model, policy, effort, success -> {
            finishActionSettingsSave(owner, room, ownerGeneration, operation, success);
        });
    }
    private void finishActionSettingsSave(String owner, String room, long ownerGeneration,
                                          long operation, boolean success) {
        if (operation != actionOperationGeneration) return;
        settingsSavePending = false;
        updateActionMenu();
        if (!success && visibleToUser && isAttachedToWindow() && owner.equals(selected)
                && room.equals(AIAssistantController.outgoingOwner(selected, state.remoteSession))
                && ownerGeneration == MaiChatAuthClient.shared(activity).accountSessionGeneration())
            Toast.makeText(activity, controller.state.error, Toast.LENGTH_LONG).show();
    }
    private void dismissActionMenu() {
        if (actionPopup != null) actionPopup.dismiss();
    }
    private void dismissTaskDialog() {
        if (taskDialog != null) taskDialog.dismiss();
        taskDialog = null;
    }
    private void confirmClearConversation() {
        if (state == null || state.busy() || selected.isEmpty()) return;
        String target = selected;
        new AlertDialog.Builder(activity)
            .setMessage("清空当前对话的所有消息？")
            .setNegativeButton("取消", null)
            .setPositiveButton("确定",
                (dialog, which) -> controller.action("clear", value("session", target), null))
            .show();
    }
    private void discardDeletedSession(String target) {
        deletedSessions.add(target);
        List<AIAssistantController.ImportedFile> removed = attachments.remove(target);
        if (removed != null)
            for (AIAssistantController.ImportedFile file : removed)
                controller.discardComposerMedia(file);
        pendingMediaImports.remove(target);
        drafts.remove(target);
        if (selected.equals(target)) {
            composer.setText("");
            updateAttachments();
            updateSend();
        }
    }
    // 作用：在账号会话建立后重新领取所选模型凭据，不改变当前会话和输入草稿。
    private void retryMainModelConnection() {
        if (state == null || !state.ready) return;
        controller.save(state.model, state.policy, success -> {
            if (!success) Toast.makeText(activity, controller.state.error,
                Toast.LENGTH_LONG).show();
        });
    }
    // 欢迎目录不重复展示普通聊天，也不宣传已禁用的图片/视频生成；其他工具卡保留原顺序。
    private LinearLayout welcomeContent() {
        LinearLayout welcome = column();
        welcome.setTag("ai-welcome");
        welcome.setGravity(Gravity.CENTER_HORIZONTAL);
        welcome.setPadding(0, dp(22), 0, dp(22));
        ImageView sparkles = new ImageView(activity);
        sparkles.setImageResource(R.drawable.ic_ai_sparkles);
        sparkles.setColorFilter(MaiChatTheme.ACCENT);
        sparkles.setPadding(dp(12), dp(12), dp(12), dp(12));
        sparkles.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 15, activity));
        sparkles.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        welcome.addView(sparkles, new LayoutParams(dp(48), dp(48)));
        TextView heading = text("从这里开始创作", MaiChatTypographyTokens.Role.DISPLAY, MaiChatTheme.TEXT);
        heading.setTextSize(22);
        heading.setTypeface(MaiChatTypography.semibold());
        heading.setGravity(Gravity.CENTER);
        LayoutParams headingParams = matchWrap();
        headingParams.topMargin = dp(15);
        welcome.addView(heading, headingParams);

        LinearLayout grid = column();
        AIAssistantWelcomeFeature[] features = AIAssistantWelcomeFeature.values();
        for (int index = 0; index < features.length; index += 2) {
            LinearLayout line = row();
            line.setGravity(Gravity.CENTER_VERTICAL);
            line.setBaselineAligned(false);
            line.addView(welcomeFeature(features[index]),
                new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
            View gap = new View(activity);
            line.addView(gap, new LayoutParams(dp(10), 1));
            View right = index + 1 < features.length
                ? welcomeFeature(features[index + 1]) : new View(activity);
            line.addView(right, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
            LayoutParams lineParams = matchWrap();
            if (index > 0) lineParams.topMargin = dp(10);
            grid.addView(line, lineParams);
        }
        LayoutParams gridParams = matchWrap();
        gridParams.topMargin = dp(23);
        welcome.addView(grid, gridParams);
        if (state != null && !state.data.optBoolean("configured")) {
            TextView accountHint = text("登录后会自动连接主聊天模型", MaiChatTypographyTokens.Role.DETAIL,
                MaiChatTheme.SECONDARY);
            accountHint.setGravity(Gravity.CENTER);
            LayoutParams hintParams = matchWrap();
            hintParams.topMargin = dp(18);
            welcome.addView(accountHint, hintParams);
            Button retry = button("重试连接", "重试连接", v -> retryMainModelConnection());
            retry.setTextColor(MaiChatTheme.ON_ACCENT);
            MaiChatTypography.apply(retry, MaiChatTypographyTokens.Role.DETAIL);
            retry.setTypeface(MaiChatTypography.semibold());
            retry.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT, 10, activity));
            LayoutParams retryParams = new LayoutParams(dp(104), dp(38));
            retryParams.topMargin = dp(10);
            welcome.addView(retry, retryParams);
        }
        return welcome;
    }
    private View welcomeFeature(AIAssistantWelcomeFeature feature) {
        LinearLayout card = row();
        card.setTag("ai-welcome-" + feature.name().toLowerCase(Locale.ROOT));
        card.setGravity(Gravity.CENTER);
        // A light single-pixel rule keeps the read-only catalog distinct
        // from the editable composer without reducing text accessibility.
        card.setMinimumHeight(dp(49));
        card.setPadding(dp(8), dp(9), dp(8), dp(9));
        GradientDrawable border = MaiChatTheme.rounded(MaiChatTheme.PANEL, 13, activity);
        border.setStroke(Math.max(1, dp(1) / 2),
            androidx.core.graphics.ColorUtils.setAlphaComponent(MaiChatTheme.TEXT, 22));
        card.setBackground(border);
        // 能力卡片仅介绍创作中心，不承担输入或导航操作。
        card.setContentDescription(feature.title);
        card.setClickable(false);
        card.setFocusable(false);
        ImageView icon = new ImageView(activity);
        icon.setImageResource(welcomeFeatureIcon(feature));
        icon.setColorFilter(MaiChatTheme.ACCENT);
        icon.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        card.addView(icon, new LayoutParams(dp(19), dp(19)));
        TextView label = text(feature.title, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
        label.setTextSize(13);
        label.setTypeface(MaiChatTypography.semibold());
        // 保留完整标题，字体或窄屏导致空间不足时增加卡片高度，不省略能力名称。
        label.setSingleLine(false);
        label.setGravity(Gravity.CENTER_VERTICAL);
        LayoutParams labelParams = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
        labelParams.setMarginStart(dp(8));
        card.addView(label, labelParams);
        return card;
    }
    private int welcomeFeatureIcon(AIAssistantWelcomeFeature feature) {
        switch (feature) {
            case FILE: return R.drawable.ic_feature_file;
            case SCREEN: return R.drawable.ic_feature_screen;
            case BROWSER: return R.drawable.ic_feature_browser;
            case SCHEDULE: return R.drawable.ic_feature_schedule;
            case CALENDAR: return R.drawable.ic_feature_calendar;
            case QR: return R.drawable.ic_feature_qr;
            case LOCATION: return R.drawable.ic_feature_location;
            case MEDIA: return R.drawable.ic_feature_media;
            case CAMERA: return R.drawable.ic_feature_camera;
            case MUSIC: return R.drawable.ic_feature_music;
            case GALLERY: return R.drawable.ic_feature_gallery;
            case DRIVE: return R.drawable.ic_feature_drive;
            case MESSAGES: return R.drawable.ic_feature_messages;
            case CONTACTS: return R.drawable.ic_feature_contacts;
            case PHONE: return R.drawable.ic_feature_phone;
            case DEVICES: return R.drawable.ic_feature_devices;
            default: throw new IllegalArgumentException("Unknown welcome capability");
        }
    }
    private void details(String title, String source) {
        TextView view = text(source, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.TEXT);
        view.setTextIsSelectable(true);
        view.setTypeface(android.graphics.Typeface.MONOSPACE);
        view.setPadding(dp(16), dp(12), dp(16), dp(12));
        ScrollView scroller = new ScrollView(activity);
        scroller.addView(view);
        new AlertDialog.Builder(activity)
            .setTitle(title)
            .setView(scroller)
            .setPositiveButton("完成", null)
            .show();
    }
    private MessageActionMenu sharedMessageMenu;
    private MessageActivityPresentation activityTail;
    private VoicePlaybackController messageAudio;
    private MessageActionMenu messageMenu() {
        if (sharedMessageMenu == null) sharedMessageMenu = new MessageActionMenu(activity);
        return sharedMessageMenu;
    }
    private VoicePlaybackController messageAudio() {
        if (activity instanceof MainActivity) return ((MainActivity) activity).messageAudio();
        if (messageAudio == null) messageAudio = new VoicePlaybackController();
        return messageAudio;
    }
    private JSONObject displayedMessage(String displayId) {
        for (JSONObject message : messages) if (displayMessageId(message).equals(displayId)) return message;
        return null;
    }
    private JSONObject sourcePart(MessagePresentation.Source source) {
        if (source.messageId.isEmpty()) return null;
        for (String field : new String[]{"messages", "questionMessages", "messageDisplayUpdates"}) {
            JSONArray rows = state == null ? null : state.data.optJSONArray(field);
            if (rows == null) continue;
            for (int index = 0; index < rows.length(); index++) {
                JSONObject message = rows.optJSONObject(index);
                if (message == null || !source.messageId.equals(message.optString("id"))) continue;
                String session = message.optString("sessionId", selected);
                if (!session.isEmpty() && !session.equals(source.scope.conversationId)) continue;
                JSONArray parts = message.optJSONArray("parts");
                if (parts != null) for (int partIndex = 0; partIndex < parts.length(); partIndex++) {
                    JSONObject part = parts.optJSONObject(partIndex);
                    if (part != null && source.partId.equals(part.optString("id"))) return part;
                }
            }
        }
        return null;
    }
    private final AIAssistantMessagePresentation.MediaLookup presentationMedia = new AIAssistantMessagePresentation.MediaLookup() {
        @Override public MessagePresentation.Media remote(MessagePresentation.Source source, String key, JSONObject part) {
            return remoteMedia(source, key, part);
        }
        @Override public boolean videoCircle(JSONObject part) { return videoCircleAvailable && MaiVideoCircle.inspectCard(part).ok(); }
        @Override public boolean cloudSave() {
            if (!(activity instanceof MainActivity)) return false;
            int gate = MaiCloudDrive.availability(MaiChatAuthClient.shared(activity).accountId());
            return gate == MaiCloudDrive.GATE_AVAILABLE || gate == MaiCloudDrive.GATE_RETRY;
        }
    };
    private MessagePresentation present(JSONObject message) {
        return AIAssistantMessagePresentation.project(state, message, expanded, presentationMedia);
    }
    private MessagePresentation.Media remoteMedia(MessagePresentation.Source source, String key, JSONObject part) {
        String scope = remoteImageScope(state);
        String signature = new JSONArray().put(scope).put(source.messageId).put(part.optString("id")).put(part.optJSONObject("remoteImage")).toString();
        String publication = remoteImagePublicationKey(scope, source.messageId, part);
        String cached = controller.cachedRemoteImagePath(state, source.messageId, part);
        JSONObject receipt = part.optJSONObject("remoteImage");
        long revision = part.toString().hashCode(), generation = receipt == null ? 0 : receipt.optLong("generation");
        boolean ready = cached != null && !cached.isEmpty() && !remoteImageDecodeFailures.contains(signature);
        String error = remoteImagePublicationErrors.get(publication);
        if (error == null) error = remoteImageErrors.get(signature);
        String phase = receipt == null ? "" : receipt.optString("state");
        boolean pending = remoteImagePublications.contains(publication);
        String label = error != null ? error : pending ? "正在加载图片…" : phase.equals("pending") ? "图片同步中…"
            : phase.equals("expired") ? "图片已过期，未保留本地副本" : phase.equals("failed") ? "图片同步失败"
            : phase.equals("ready") ? "正在加载图片…" : "图片尚未同步到这台设备";
        List<MessagePresentation.MediaAction> actions = new ArrayList<>();
        if (ready) { actions.add(MessagePresentation.MediaAction.PREVIEW); actions.add(MessagePresentation.MediaAction.SAVE); actions.add(MessagePresentation.MediaAction.SHARE); }
        else if (!pending && state.remoteSession != null && state.remoteSession.optBoolean("online")) actions.add(MessagePresentation.MediaAction.PUBLISH_REMOTE_IMAGE);
        return new MessagePresentation.Media(key, source, revision, MessagePresentation.MediaKind.IMAGE,
            ready ? MessagePresentation.MediaState.READY : pending ? MessagePresentation.MediaState.LOADING : MessagePresentation.MediaState.REMOTE_PUBLICATION_REQUIRED,
            "", "", "会话图片", "image/*", ready ? new MessagePresentation.LocalDisplay(cached, true, 0) : null,
            0, 0, 0, generation, ready ? "" : label, actions);
    }

    private final class CreatorRowActions implements MessageRowActions {
        final MessagePresentation.Scope scope;
        final AIAssistantController.State owner;
        final long selection, reset;
        MessagePresentation.Binding ownedBinding;
        java.util.function.BooleanSupplier currentView = () -> false;
        final Map<String, java.util.function.Consumer<MessagePresentation.Media>> mediaUpdates = new HashMap<>();
        final Set<String> metadataObserved = new HashSet<>(), cloudObserved = new HashSet<>();
        CreatorRowActions() {
            owner = state;
            scope = AIAssistantMessagePresentation.scope(state);
            selection = state.data.optLong("remoteSelectionGeneration"); reset = state.data.optLong("historyResetGeneration");
        }
        boolean ownerCurrent() {
            return state != null && controller.ownsPresentationState(state) && scope.equals(AIAssistantMessagePresentation.scope(state))
                && selection == state.data.optLong("remoteSelectionGeneration") && reset == state.data.optLong("historyResetGeneration");
        }
        @Override public void lifetime(MessagePresentation.Binding binding, java.util.function.BooleanSupplier current) {
            ownedBinding = binding; currentView = current;
        }
        @Override public boolean current(MessagePresentation.Binding binding) {
            return binding == ownedBinding && currentView.getAsBoolean() && ownerCurrent()
                && displayedMessage(binding.displayRowId) != null;
        }
        @Override public boolean ownerCurrentForWorker(MessagePresentation.Binding binding) {
            return scope.equals(binding.visibleScope) && controller.ownsPresentationState(owner);
        }
        @Override public void perform(MessagePresentation.Action action, MessagePresentation value,
                MessagePresentation.Binding binding, String blockKey) {
            if (!current(binding) || !value.enabled(action)) return;
            switch (action) {
                case COPY_BODY: copyPresentation(value.copyBody); break;
                case COPY_INFO: copyPresentation(value.copyInfo); break;
                case QUOTE:
                    JSONObject message = displayedMessage(binding.displayRowId);
                    if (message != null && !message.optBoolean("questionProjection") && binding.source.scope.equals(scope)) beginQuote(message);
                    break;
                case FORWARD:
                    if (activity instanceof MainActivity) {
                        AIAssistantController.State clicked = state;
                        ((MainActivity) activity).showForwardContentDialog(value.forward, () -> controller.ownsPresentationState(clicked));
                    } else Toast.makeText(activity, "当前窗口无法选择联系人", Toast.LENGTH_SHORT).show();
                    break;
                default:
                    for (MessagePresentation.Block block : value.blocks) if (block instanceof MessagePresentation.Media && block.key.equals(blockKey))
                        mediaAction(binding, (MessagePresentation.Media) block, action == MessagePresentation.Action.SAVE_MEDIA
                            ? MessagePresentation.MediaAction.SAVE : MessagePresentation.MediaAction.SHARE);
            }
        }
        @Override public void jumpToQuote(MessagePresentation.Binding binding, MessagePresentation.Source target) {
            if (!current(binding) || !target.scope.equals(scope)) return;
            // A quote jump is an explicit new reading intent; a queued page must
            // not restore its earlier request-time position after this jump.
            resetHistoryDemand(); following = false;
            for (int index = 0; index < messages.size(); index++) if (target.messageId.equals(messages.get(index).optString("id"))) {
                list.setSelection(index); return;
            }
            Toast.makeText(activity, "原消息不在已加载的历史窗口中", Toast.LENGTH_SHORT).show();
        }
        @Override public void preview(MessagePresentation.Binding binding, MessagePresentation.Media media, View thumbnail) {
            readMedia(binding, media, (file, error) -> {
                if (!current(binding) || thumbnail != null && !thumbnail.isAttachedToWindow()) return;
                if (file == null) { mediaFailure(error); return; }
                if (activity instanceof MainActivity) ((MainActivity) activity).openPreparedMessageMedia(file.getPath(),
                    media.kind == MessagePresentation.MediaKind.VIDEO, presentationPlaylist(), thumbnail, () -> current(binding));
                else mediaFailure("当前窗口不支持全屏媒体预览");
            });
        }
        @Override public void mediaAction(MessagePresentation.Binding binding, MessagePresentation.Media media, MessagePresentation.MediaAction action) {
            if (!current(binding)) return;
            if (action == MessagePresentation.MediaAction.PUBLISH_REMOTE_IMAGE) { publishRemoteImage(binding, media); return; }
            if (action == MessagePresentation.MediaAction.DOWNLOAD) {
                JSONObject part = sourcePart(media.source); if (part == null) return;
                controller.downloadRemoteAttachment(part, received -> {
                    if (!current(binding) || received == null) return;
                    if (activity instanceof MainActivity && (media.kind == MessagePresentation.MediaKind.IMAGE || media.kind == MessagePresentation.MediaKind.VIDEO))
                        ((MainActivity) activity).openPreparedMessageMedia(received.file.getPath(), media.kind == MessagePresentation.MediaKind.VIDEO,
                            new ArrayList<>(), null, () -> current(binding));
                    else {
                        AIAssistantController.State owner = state;
                        sharePresentationFile(received.file, received.contentType, () -> controller.ownsPresentationState(owner), () -> current(binding));
                    }
                });
                return;
            }
            if (action == MessagePresentation.MediaAction.PREVIEW) { preview(binding, media, null); return; }
            readMedia(binding, media, (file, error) -> {
                if (!current(binding)) return;
                if (file == null) { mediaFailure(error); return; }
                AIAssistantController.State operationOwner = state;
                java.util.function.BooleanSupplier ownerCurrent = () -> controller.ownsPresentationState(operationOwner);
                switch (action) {
                    case PLAY:
                        messageAudio().toggle(MainActivity.audioOwner(binding, media), file.getPath(),
                            ownerCurrent, playing -> {
                                if (!current(binding)) return;
                                java.util.function.Consumer<MessagePresentation.Media> changed = mediaUpdates.get(media.key);
                                if (changed != null) changed.accept(media.withPlaying(playing));
                            }, AIAssistantPanel.this::refreshPresentationAudio, failure -> { if (current(binding)) mediaFailure(failure); });
                        break;
                    case OPEN:
                        if (media.kind == MessagePresentation.MediaKind.IMAGE || media.kind == MessagePresentation.MediaKind.VIDEO) preview(binding, media, null);
                        else if (media.kind == MessagePresentation.MediaKind.PDF || media.mimeType.equals("application/pdf"))
                            PdfPreviewDialog.show(activity, file, controller.workspaceDirectoryForPreview(), media.displayName);
                        else if (MarkdownPreviewDialog.isMarkdown(media.mimeType, media.displayName))
                            MarkdownPreviewDialog.show(activity, file, controller.workspaceDirectoryForPreview(), media.displayName, media.mimeType);
                        else sharePresentationFile(file, media.mimeType, ownerCurrent, () -> current(binding));
                        break;
                    case SAVE: savePresentationMedia(file, media.kind == MessagePresentation.MediaKind.VIDEO ? "video" : "image", media.mimeType, ownerCurrent, () -> current(binding)); break;
                    case SHARE: sharePresentationFile(file, media.mimeType, ownerCurrent, () -> current(binding)); break;
                    case SHARE_DIAGNOSTIC: sharePresentationFile(file, "text/plain", ownerCurrent, () -> current(binding)); break;
                    case PUBLISH_VIDEO_CIRCLE:
                        JSONObject part = sourcePart(media.source);
                        if (part != null && MaiVideoCircle.inspectCard(part).ok()) MaiVideoCircleDialog.confirmPublish(activity, videoCircle, part, file);
                        break;
                    case SAVE_CLOUD: if (activity instanceof MainActivity) ((MainActivity) activity).showCloudSave(file); break;
                    default: break;
                }
            });
        }
        private void readMedia(MessagePresentation.Binding binding, MessagePresentation.Media media,
                java.util.function.BiConsumer<File, String> completed) {
            if (!current(binding)) return;
            AIAssistantController.State clicked = state;
            if (clicked.remoteSession != null) {
                JSONObject part = sourcePart(media.source);
                if (part != null && media.kind == MessagePresentation.MediaKind.IMAGE && part.has("remoteImage")) {
                    controller.loadRemoteImage(clicked, media.source.messageId, part, (file, error) -> {
                        if (current(binding)) completed.accept(file, error);
                    });
                } else if (part != null && !part.optString("attachment_id").isEmpty()) {
                    controller.downloadRemoteAttachment(part, received -> { if (current(binding)) completed.accept(received == null ? null : received.file,
                        received == null ? "附件下载失败" : ""); });
                } else completed.accept(null, "文件保存在所属设备，尚无可用的附件回执");
                return;
            }
            controller.readPresentationFile(clicked, media.originalPath, (prepared, error) -> {
                if (!current(binding)) return;
                if (prepared == null) { completed.accept(null, error); return; }
                if (media.expectedBytes > 0 && (prepared.bytes != media.expectedBytes || !prepared.file.getName().equals(media.displayName))
                    || media.actions.contains(MessagePresentation.MediaAction.SHARE_DIAGNOSTIC) && prepared.bytes > 20L * 1024 * 1024) {
                    completed.accept(null, "文件已移动或不可用"); return;
                }
                completed.accept(prepared.file, "");
            });
        }
        @Override public File resolveMediaForWorker(MessagePresentation.Binding binding, MessagePresentation.Media media) throws Exception {
            if (Looper.myLooper() == Looper.getMainLooper()) throw new IllegalStateException("File authority check on UI thread");
            if (!ownerCurrentForWorker(binding) || owner.remoteSession != null) throw new IOException("附件所属会话已改变");
            File file = controller.workspaceMediaForHost(media.originalPath);
            if (media.expectedBytes > 0 && (file.length() != media.expectedBytes || !file.getName().equals(media.displayName))) throw new IOException("文件已移动或不可用");
            return file;
        }
        @Override public File previewRoot(MessagePresentation.Binding binding) { return controller.workspaceDirectoryForPreview(); }
        @Override public void observeMedia(MessagePresentation.Binding binding, MessagePresentation.Media media,
                java.util.function.Consumer<MessagePresentation.Media> updated) {
            if (!current(binding)) return;
            mediaUpdates.put(media.key, updated);
            if (media.kind == MessagePresentation.MediaKind.AUDIO || media.kind == MessagePresentation.MediaKind.VOICE) {
                VoicePlaybackController audio = activity instanceof MainActivity ? ((MainActivity) activity).messageAudio() : messageAudio;
                boolean playing = audio != null && audio.isPlaying(MainActivity.audioOwner(binding, media));
                if (playing != media.playing) updated.accept(media.withPlaying(playing));
            }
            JSONObject part = sourcePart(media.source);
            if (state.remoteSession == null && (media.kind == MessagePresentation.MediaKind.AUDIO || media.kind == MessagePresentation.MediaKind.VIDEO)
                && media.local != null && metadataObserved.add(media.key)) {
                AIAssistantController.State clicked = state;
                controller.readPresentationMediaMetadata(clicked, media.originalPath, media.kind == MessagePresentation.MediaKind.VIDEO, (metadata, error) -> {
                    if (current(binding) && metadata != null) {
                        java.util.function.Consumer<MessagePresentation.Media> changed = mediaUpdates.get(media.key);
                        if (changed != null) changed.accept(media.withMetadata(metadata.width, metadata.height, metadata.durationMs));
                    }
                });
            }
            if (state.remoteSession == null && media.kind == MessagePresentation.MediaKind.VIDEO && part != null
                && part.optString("kind").equals("tool") && cloudObserved.add(media.key)) {
                String account = MaiChatAuthClient.shared(activity).accountId();
                MaiCloudDrive.probe(activity, gate -> {
                    if (!current(binding) || !account.equals(MaiChatAuthClient.shared(activity).accountId())) return;
                    List<MessagePresentation.MediaAction> controls = new ArrayList<>(media.actions);
                    controls.remove(MessagePresentation.MediaAction.SAVE_CLOUD);
                    if (gate == MaiCloudDrive.GATE_AVAILABLE || gate == MaiCloudDrive.GATE_RETRY) controls.add(MessagePresentation.MediaAction.SAVE_CLOUD);
                    java.util.function.Consumer<MessagePresentation.Media> changed = mediaUpdates.get(media.key);
                    if (changed != null) changed.accept(media.withActions(controls));
                });
            }
            if (part == null || media.kind != MessagePresentation.MediaKind.IMAGE || state.remoteSession == null) return;
            String owner = remoteImageScope(state), signature = imageSignature(owner, media.source.messageId, part);
            MessagePresentation.Media observed = remoteMedia(media.source, media.key, part);
            if (observed.state != media.state || !observed.note.equals(media.note)
                || !Objects.equals(observed.local == null ? null : observed.local.resolvedPath, media.local == null ? null : media.local.resolvedPath)) updated.accept(observed);
            // Explicit publication owns its following download. A room delta
            // must not launch a second load while that transfer is in flight.
            if (remoteImagePublications.contains(remoteImagePublicationKey(owner, media.source.messageId, part))
                || (observed.state == MessagePresentation.MediaState.READY && observed.local != null)) return;
            JSONObject receipt = part.optJSONObject("remoteImage"); String phase = receipt == null ? "" : receipt.optString("state");
            if ((phase.equals("ready") || phase.equals("expired") || phase.equals("pending") || phase.equals("failed")) && requestedRemoteImages.add(signature)) {
                AIAssistantController.State clicked = state;
                controller.loadRemoteImage(clicked, media.source.messageId, part, (file, error) -> {
                    if (!current(binding) || !owner.equals(remoteImageScope(state))) return;
                    if (file == null) remoteImageErrors.put(signature, phase.equals("expired") ? "图片已过期，未保留本地副本"
                        : error == null || error.isEmpty() ? "图片加载失败，请重试" : error);
                    notifyMedia(binding, media);
                });
            }
        }
        private void notifyMedia(MessagePresentation.Binding binding, MessagePresentation.Media media) {
            if (!current(binding)) return;
            JSONObject part = sourcePart(media.source); java.util.function.Consumer<MessagePresentation.Media> updated = mediaUpdates.get(media.key);
            if (part != null && updated != null) updated.accept(remoteMedia(media.source, media.key, part));
        }
        @Override public void mediaDecodeFailed(MessagePresentation.Binding binding, MessagePresentation.Media media) {
            if (!current(binding) || state.remoteSession == null) return;
            JSONObject part = sourcePart(media.source); if (part == null) return;
            String signature = imageSignature(remoteImageScope(state), media.source.messageId, part);
            remoteImageDecodeFailures.add(signature); remoteImageErrors.put(signature, "图片无法显示，请重试"); notifyMedia(binding, media);
        }
        private void publishRemoteImage(MessagePresentation.Binding binding, MessagePresentation.Media media) {
            if (!current(binding) || state.remoteSession == null || !state.remoteSession.optBoolean("online")) return;
            JSONObject part = sourcePart(media.source); if (part == null) return;
            String owner = remoteImageScope(state), signature = imageSignature(owner, media.source.messageId, part);
            String key = remoteImagePublicationKey(owner, media.source.messageId, part);
            if (!remoteImagePublications.add(key)) return;
            remoteImageErrors.remove(signature); remoteImageDecodeFailures.remove(signature); remoteImagePublicationErrors.remove(key);
            notifyMedia(binding, media); AIAssistantController.State clicked = state;
            controller.requestRemoteImagePublication(clicked, media.source.messageId, part, (file, error) -> {
                remoteImagePublications.remove(key);
                if (!current(binding) || !owner.equals(remoteImageScope(state))) return;
                if (file == null) remoteImagePublicationErrors.put(key, error == null || error.isEmpty() ? "图片加载失败，请重试" : error);
                notifyMedia(binding, media);
            });
        }
        @Override public void releaseMedia(MessagePresentation.Binding binding, MessagePresentation.Media media) {
            mediaUpdates.remove(media.key);
            metadataObserved.remove(media.key); cloudObserved.remove(media.key);
            VoicePlaybackController audio = activity instanceof MainActivity ? ((MainActivity) activity).messageAudio() : messageAudio;
            if (media.kind == MessagePresentation.MediaKind.AUDIO && audio != null) audio.stopOwner(MainActivity.audioOwner(binding, media));
        }
        @Override public void requestToolField(MessagePresentation.Binding binding, MessagePresentation.ToolField field) {
            loadField(binding, field, false, false);
        }
        @Override public void requestToolField(MessagePresentation.Binding binding, MessagePresentation.ToolField field, boolean restart) {
            loadField(binding, field, !restart, true);
        }
        private void loadField(MessagePresentation.Binding binding, MessagePresentation.ToolField field, boolean more, boolean retry) {
            if (!current(binding)) return;
            if (!field.source.scope.conversationId.equals(state.selected)) {
                mediaFailure("原工具属于另一会话，当前页面只显示已有详情"); return;
            }
            JSONObject part = sourcePart(field.source);
            if (part != null) controller.loadToolDetail(state, field.source.messageId, part, field.name, more, retry);
        }
        @Override public void disclosure(MessagePresentation.Binding binding, String key, boolean value,
                java.util.function.Consumer<MessagePresentation> updated) {
            if (!current(binding)) return;
            if (value) expanded.add(key); else expanded.remove(key);
            JSONObject message = displayedMessage(binding.displayRowId); if (message != null) updated.accept(present(message));
        }
        @Override public void decide(MessagePresentation.Binding binding, MessagePresentation.DecisionBlock block, MessagePresentation.DecisionOption option) {
            if (!current(binding) || block.kind != MessagePresentation.DecisionKind.AGENT_PERMISSION) return;
            JSONArray permissions = state.data.optJSONArray("permissions");
            if (permissions != null) for (int index = 0; index < permissions.length(); index++) {
                JSONObject permission = permissions.optJSONObject(index);
                if (permission != null && block.targetId.equals(permission.optString("id"))) {
                    controller.action("permission", value("id", block.targetId, "decision", option.actionId), null); return;
                }
            }
        }
    }
    private static String imageSignature(String scope, String messageId, JSONObject part) {
        return new JSONArray().put(scope).put(messageId).put(part.optString("id")).put(part.optJSONObject("remoteImage")).toString();
    }
    private void refreshPresentationAudio() {
        for (int index = 0; index < list.getChildCount(); index++) {
            View row = list.getChildAt(index); if (row instanceof MessageRowView) ((MessageRowView) row).refreshAudio();
        }
    }
    private void copyPresentation(String source) {
        ((ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE)).setPrimaryClip(ClipData.newPlainText("MaiChat message", source));
    }
    private void mediaFailure(String error) { Toast.makeText(activity, error == null || error.isEmpty() ? "媒体暂不可用" : error, Toast.LENGTH_SHORT).show(); }
    private List<MainActivity.GalleryItem> presentationPlaylist() {
        List<MainActivity.GalleryItem> result = new ArrayList<>(); Set<String> seen = new HashSet<>();
        for (JSONObject message : messages) for (MessagePresentation.Block block : present(message).blocks)
            if (block instanceof MessagePresentation.Media) {
                MessagePresentation.Media media = (MessagePresentation.Media) block;
                if (media.local != null && media.state == MessagePresentation.MediaState.READY
                    && (media.kind == MessagePresentation.MediaKind.IMAGE || media.kind == MessagePresentation.MediaKind.VIDEO)
                    && seen.add(media.local.resolvedPath)) result.add(new MainActivity.GalleryItem(media.local.resolvedPath, media.kind == MessagePresentation.MediaKind.VIDEO));
            }
        return result;
    }

    private final class MessageAdapter extends BaseAdapter {
        @Override public int getCount() { return messages.isEmpty() ? 1 : messages.size() + (activityTail == null ? 0 : 1); }
        @Override public Object getItem(int position) { return position < messages.size() ? messages.get(position) : activityTail; }
        @Override public long getItemId(int position) {
            Object item = getItem(position); return item instanceof JSONObject ? displayMessageId((JSONObject) item).hashCode() : -1;
        }
        @Override public boolean hasStableIds() { return false; }
        @Override public int getViewTypeCount() { return 3; }
        @Override public int getItemViewType(int position) { return position < messages.size() ? 0 : activityTail != null ? 1 : 2; }
        @Override public View getView(int position, View convert, ViewGroup parent) {
            Object item = getItem(position);
            if (item instanceof JSONObject) {
                MessagePresentation value = present((JSONObject) item);
                MessageRowView row = convert instanceof MessageRowView && ((MessageRowView) convert).matches(value.visibleScope, value.displayRowId)
                    && ((MessageRowView) convert).actions() instanceof CreatorRowActions
                    && ((CreatorRowActions) ((MessageRowView) convert).actions()).ownerCurrent()
                    ? (MessageRowView) convert : new MessageRowView(activity, new CreatorRowActions(), messageMenu(), artifactThumbnails);
                row.setPadding(0, position == 0 ? 0 : dp(14) * 2, 0, 0);
                row.bind(value);
                bindOutgoingRecovery(row, (JSONObject) item);
                return row;
            }
            if (activityTail != null) {
                ActivityBubbleView row = convert instanceof ActivityBubbleView ? (ActivityBubbleView) convert : new ActivityBubbleView(activity, activityTail);
                row.update(activityTail); return row;
            }
            return convert instanceof WelcomeRow ? convert : new WelcomeRow();
        }
    }
    private final class WelcomeRow extends LinearLayout {
        WelcomeRow() { super(activity); setOrientation(VERTICAL); addView(welcomeContent(), matchWrap()); }
        @Override protected void onMeasure(int width, int height) {
            super.onMeasure(width, height);
            int viewport = list.getHeight() - list.getPaddingTop() - list.getPaddingBottom();
            if (viewport > getMeasuredHeight()) setMeasuredDimension(getMeasuredWidth(), viewport);
        }
    }

    static Map<String, JSONArray> adjacentToolRuns(JSONArray parts) { return AIAssistantMessagePresentation.adjacentToolRuns(parts); }
    static String toolGroupTitle(JSONArray parts) { return AIAssistantMessagePresentation.toolGroupTitle(parts); }
    static String pdfPathFromToolOutput(JSONObject part) { return AIAssistantMessagePresentation.pdfPathFromToolOutput(part); }
    static String diagnosticPathFromToolOutput(JSONObject part) { return AIAssistantMessagePresentation.diagnosticPathFromToolOutput(part); }
    static JSONObject mediaFromToolOutput(JSONObject part) { return AIAssistantMessagePresentation.mediaFromToolOutput(part); }
    static JSONObject fileFromToolOutput(JSONObject part) { return AIAssistantMessagePresentation.fileFromToolOutput(part); }
    private void refreshVisibleRemoteImages() {
        for (int index = 0; index < list.getChildCount(); index++) {
            View row = list.getChildAt(index);
            if (row instanceof MessageRowView) ((MessageRowView) row).refreshRemoteMedia();
        }
    }
    private String remoteImageScope(AIAssistantController.State owner) {
        return owner == null ? "" : new JSONArray()
            .put(MaiChatAuthClient.shared(activity).accountSessionGeneration())
            .put(messageOwner(owner)).put(owner.remoteSession == null ? "" : owner.remoteSession.optString("device_id"))
            .put(owner.data.optInt("remoteSelectionGeneration")).toString();
    }
    private String remoteImagePublicationKey(String scope, String messageID, JSONObject part) {
        return new JSONArray().put(scope).put(messageID).put(part.optString("id")).toString();
    }
    static int[] videoCardSize(int width, int height) {
        if (width <= 0 || height <= 0) return new int[] {280, 181};
        double scale = Math.min(280.0 / width, 320.0 / height);
        return new int[] {Math.max(1, (int) Math.round(width * scale)),
            Math.max(1, (int) Math.round(height * scale))};
    }

    // 根据文件类型在当前消息位置展示可点击的媒体卡片和实际缩略图。
    // 预览资源就绪后更新该卡片，不用文件名文本代替视频或图片内容。
    // Existing explicit platform exports stay background operations. The shared
    // row supplies typed capability/source identity, never performs disk work.
    private void savePresentationMedia(File file, String type, String declaredMime, java.util.function.BooleanSupplier owner,
                                       java.util.function.BooleanSupplier visible) {
        if (Build.VERSION.SDK_INT < 29) { mediaFailure("请使用分享功能保存媒体"); return; }
        new Thread(() -> {
            Uri target = null; boolean published = false;
            try {
                if (!owner.getAsBoolean()) return;
                // Typed source metadata survives extensionless cache names. Only
                // a concrete matching media type may override the old fallback.
                String mime = declaredMime == null ? "" : declaredMime.trim().toLowerCase(java.util.Locale.ROOT);
                if (!mime.startsWith(type + "/") || !mime.matches("[a-z0-9!#$%&'+.^_`|~-]+/[a-z0-9!#$%&'+.^_`|~-]+"))
                    mime = URLConnection.guessContentTypeFromName(file.getName());
                if (mime == null) mime = type + "/octet-stream";
                ContentValues values = new ContentValues();
                values.put(MediaStore.MediaColumns.DISPLAY_NAME, file.getName()); values.put(MediaStore.MediaColumns.MIME_TYPE, mime);
                values.put(MediaStore.MediaColumns.RELATIVE_PATH, (type.equals("image") ? Environment.DIRECTORY_PICTURES
                    : Environment.DIRECTORY_MOVIES) + "/MaiChat");
                values.put(MediaStore.MediaColumns.IS_PENDING, 1);
                target = activity.getContentResolver().insert(type.equals("image")
                    ? MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
                    : MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), values);
                if (target == null) throw new IOException("Cannot create gallery entry");
                try (InputStream input = new FileInputStream(file); OutputStream output = activity.getContentResolver().openOutputStream(target)) {
                    if (output == null) throw new IOException("Cannot write gallery entry");
                    byte[] buffer = new byte[64 * 1024];
                    for (int count; (count = input.read(buffer)) != -1;) {
                        if (!owner.getAsBoolean()) throw new java.util.concurrent.CancellationException();
                        output.write(buffer, 0, count);
                    }
                }
                if (!owner.getAsBoolean()) throw new java.util.concurrent.CancellationException();
                values.clear(); values.put(MediaStore.MediaColumns.IS_PENDING, 0);
                activity.getContentResolver().update(target, values, null, null); published = true;
                activity.runOnUiThread(() -> { if (visible.getAsBoolean()) mediaFailure("已保存到相册"); });
            } catch (Exception failure) {
                if (!published && target != null) activity.getContentResolver().delete(target, null, null);
                activity.runOnUiThread(() -> { if (visible.getAsBoolean()) mediaFailure("保存未完成，原文件仍已保留"); });
            }
        }, "agent-media-save").start();
    }
    private void sharePresentationFile(File file, String declaredMime, java.util.function.BooleanSupplier owner,
                                       java.util.function.BooleanSupplier visible) {
        new Thread(() -> {
            File shared = null;
            try {
                if (!owner.getAsBoolean()) return;
                shared = new File(activity.getCacheDir(), UUID.randomUUID() + "-" + file.getName());
                try (InputStream input = new FileInputStream(file); OutputStream output = new FileOutputStream(shared)) {
                    byte[] buffer = new byte[64 * 1024];
                    for (int count; (count = input.read(buffer)) != -1;) {
                        if (!owner.getAsBoolean()) throw new java.util.concurrent.CancellationException();
                        output.write(buffer, 0, count);
                    }
                }
                if (!owner.getAsBoolean()) throw new java.util.concurrent.CancellationException();
                // URI canonical-path work also stays on this existing export worker.
                Uri uri = FileProvider.getUriForFile(activity, activity.getPackageName() + ".files", shared);
                String mime = declaredMime.isEmpty() ? URLConnection.guessContentTypeFromName(file.getName()) : declaredMime;
                Intent intent = new Intent(Intent.ACTION_SEND);
                intent.setType(mime == null || mime.isEmpty() ? "application/octet-stream" : mime);
                intent.putExtra(Intent.EXTRA_STREAM, uri);
                intent.setClipData(ClipData.newUri(activity.getContentResolver(), file.getName(), uri));
                intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                File staged = shared;
                java.util.concurrent.CountDownLatch dispatched = new java.util.concurrent.CountDownLatch(1);
                java.util.concurrent.atomic.AtomicBoolean claimed = new java.util.concurrent.atomic.AtomicBoolean();
                java.util.concurrent.atomic.AtomicBoolean launched = new java.util.concurrent.atomic.AtomicBoolean();
                activity.runOnUiThread(() -> {
                    try {
                        if (claimed.compareAndSet(false, true) && visible.getAsBoolean() && owner.getAsBoolean()) {
                            launched.set(true);
                            try { activity.startActivity(Intent.createChooser(intent, "分享文件")); }
                            catch (Exception unavailable) { launched.set(false); if (visible.getAsBoolean()) mediaFailure("无法打开分享窗口"); }
                        }
                    } finally { dispatched.countDown(); }
                });
                if (!dispatched.await(5, java.util.concurrent.TimeUnit.SECONDS)) claimed.compareAndSet(false, true);
                if (!launched.get()) staged.delete(); // same existing export worker, never the UI thread
            } catch (Exception failure) {
                if (shared != null) shared.delete();
                activity.runOnUiThread(() -> { if (visible.getAsBoolean()) mediaFailure("无法分享文件，原文件仍已保留"); });
            }
        }, "agent-media-share").start();
    }

    private int dp(int value) {
        return MaiChatTheme.dp(activity, value);
    }
    // Drawer actions keep their own metrics. Only scale the conversation toolbar.
    private void compactNavigationIcon(ImageButton button) {
        button.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        button.setPadding(dp(12), dp(12), dp(12), dp(12));
        MaiNavigationIcons.apply(button);
    }
    private ImageButton headerIcon(int drawable, String description, OnClickListener action) {
        ImageButton button = new ImageButton(activity);
        button.setImageResource(drawable);
        button.setColorFilter(MaiChatTheme.TEXT);
        button.setScaleType(ImageView.ScaleType.CENTER);
        button.setPadding(dp(10), dp(10), dp(10), dp(10));
        button.setBackgroundColor(Color.TRANSPARENT);
        button.setContentDescription(description);
        button.setOnClickListener(action);
        return button;
    }
    private ImageButton circularIcon(int drawable, String description, boolean primary,
                                     OnClickListener action) {
        ImageButton button = new ImageButton(activity);
        button.setImageResource(drawable);
        boolean filled = drawable == R.drawable.ic_ai_send;
        int fill = filled ? MaiChatTheme.ACCENT : primary ? MaiChatTheme.ACCENT_SOFT : MaiChatTheme.PANEL;
        button.setBackground(ChatComposerStyle.circle(activity, fill, !filled));
        button.setColorFilter(filled ? MaiChatTheme.ON_ACCENT : MaiChatTheme.TEXT);
        button.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        int padding = dp(12);
        button.setPadding(padding, padding, padding, padding);
        button.setContentDescription(description);
        button.setOnClickListener(action);
        return button;
    }
    private void toggleScreenSharing() {
        if (MobileScreenCaptureService.isCapturing()) {
            MobileScreenCaptureService.stop(activity);
            Toast.makeText(activity, "已停止屏幕共享", Toast.LENGTH_SHORT).show();
            return;
        }
        if (!(activity instanceof MainActivity)) return;
        ((MainActivity) activity).startScreenShareForAgent(approved ->
            Toast.makeText(activity, approved
                ? "已开始共享。切到目标 App，返回后让 Agent 截图。"
                : "已取消屏幕共享", Toast.LENGTH_LONG).show());
    }
    private View sessionDrawerRow(String title, String detail, boolean selected,
                                  OnClickListener action) {
        return sessionDrawerRow(title, detail, selected, false, 0, null, true, action, null);
    }
    private View sessionDrawerRow(String title, String detail, boolean selected, boolean busy, int unread,
                                  String deviceSlot, boolean online, OnClickListener action, OnClickListener delete) {
        LinearLayout row = row();
        row.setMinimumHeight(dp(48));
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPaddingRelative(dp(10), 0, dp(4), 0);
        row.setBackground(MaiChatTheme.rounded(
            selected ? MaiChatTheme.ACCENT_SOFT : Color.TRANSPARENT, 10, activity));
        row.setOnClickListener(action);
        row.setFocusable(true);
        // Fit the source into the existing 34dp indent. Select after adding the icon so it inherits the state.
        LayoutParams origin = new LayoutParams(dp(16), dp(16));
        origin.setMarginEnd(dp(8));
        row.addView(new SessionOriginIcon(activity, deviceSlot, online), origin);
        row.setSelected(selected);
        TextView heading = text(title, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        heading.setTypeface(MaiChatTypography.normal());
        heading.setSingleLine(true);
        heading.setEllipsize(android.text.TextUtils.TruncateAt.END);
        heading.setPadding(0,0,dp(8),0);
        row.addView(heading, new LayoutParams(0, -2, 1));
        if (unread > 0) row.addView(countBadge(unread, true), new LayoutParams(-2, -2));
        if (!detail.isEmpty()) {
            TextView time = text(detail, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            time.setPadding(dp(6), 0, 0, 0);
            time.setSingleLine(true);
            row.addView(time, new LayoutParams(-2, -2));
        }
        if (busy) {
            android.widget.ProgressBar progress = new android.widget.ProgressBar(activity, null, android.R.attr.progressBarStyleSmall);
            progress.setContentDescription("正在处理");
            row.addView(progress, new LayoutParams(dp(16), dp(16)));
        } else if (selected) {
            ImageView check = new ImageView(activity);
            check.setImageResource(R.drawable.ic_ai_menu_check);
            check.setColorFilter(MaiChatTheme.TEXT);
            row.addView(check, new LayoutParams(dp(16), dp(16)));
        }
        if (delete != null) {
            ImageButton more = headerIcon(R.drawable.ic_ai_more, "删除“" + title + "”", delete);
            more.setColorFilter(MaiChatTheme.SECONDARY);
            row.addView(more, new LayoutParams(dp(36), dp(44)));
        }
        return row;
    }
    private View actionPanelRow(String title, String value, int titleColor,
                                OnClickListener action) {
        LinearLayout row = row();
        row.setPadding(dp(14), dp(6), dp(14), dp(6));
        row.setMinimumHeight(dp(44));
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setOnClickListener(action);
        row.setClickable(true);
        row.setFocusable(true);
        // These trailing menu entries share the same icon and label columns as settings.
        ImageView entryIcon = new ImageView(activity);
        entryIcon.setImageResource("停止当前任务".equals(title) ? R.drawable.ic_ai_stop
            : "定时任务".equals(title) ? R.drawable.ic_ai_file : R.drawable.ic_ai_screen);
        entryIcon.setColorFilter(titleColor);
        entryIcon.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        LayoutParams iconParams = new LayoutParams(dp(18), dp(18));
        iconParams.rightMargin = dp(10);
        row.addView(entryIcon, iconParams);
        TextView heading = text(title, MaiChatTypographyTokens.Role.DETAIL, titleColor);
        heading.setTypeface(MaiChatTypography.semibold());
        row.addView(heading, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
        if (!value.isEmpty()) {
            TextView detail = text(value, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            detail.setSingleLine(true);
            detail.setEllipsize(android.text.TextUtils.TruncateAt.END);
            detail.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
            LayoutParams params = new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1);
            params.leftMargin = dp(12);
            row.addView(detail, params);
        }
        return row;
    }
    private View actionPanelDivider() {
        View divider = new View(activity);
        divider.setBackgroundColor(MaiChatTheme.BORDER);
        return divider;
    }
    private TextView text(String source, MaiChatTypographyTokens.Role role, int color) {
        return MaiChatTheme.text(activity, source, role, color);
    }
    private Button button(String title, String description, OnClickListener action) {
        Button button = MaiChatTypography.button(activity);
        button.setAllCaps(false);
        button.setText(title);
        MaiChatTypography.apply(button, MaiChatTypographyTokens.Role.DETAIL);
        button.setTextColor(MaiChatTheme.ACCENT);
        button.setPadding(dp(3), 0, dp(3), 0);
        button.setMinWidth(0);
        button.setMinimumWidth(0);
        button.setBackgroundColor(Color.TRANSPARENT);
        button.setContentDescription(description);
        button.setOnClickListener(action);
        return button;
    }
    private LinearLayout row() {
        LinearLayout view = new LinearLayout(activity);
        view.setGravity(Gravity.CENTER_VERTICAL);
        return view;
    }
    private LinearLayout column() {
        LinearLayout view = new LinearLayout(activity);
        view.setOrientation(VERTICAL);
        return view;
    }
    private LayoutParams matchWrap() {
        return new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
    }
}
