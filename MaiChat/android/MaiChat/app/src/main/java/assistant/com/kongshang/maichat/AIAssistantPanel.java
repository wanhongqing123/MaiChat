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
import android.graphics.drawable.ColorDrawable;
import android.media.MediaMetadataRetriever;
import android.media.MediaPlayer;
import android.net.Uri;
import android.os.Build;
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
import android.view.inputmethod.EditorInfo;
import android.widget.*;
import androidx.core.content.FileProvider;
import java.io.File;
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
    private final TextView videoCircleEntry;
    private boolean videoCircleAvailable;
    private String videoCircleAccount = "";
    private final LocalMusicPlayer localMusicPlayer;
    private final LinearLayout musicMiniBar;
    private final TextView musicMiniTitle;
    final EditText composer;
    final ImageButton send;
    private final ImageButton voiceModeButton, attachmentOrStopButton;
    private final Button voiceHoldButton;
    private final TextView error;
    private final TextView syncStatus;
    private final TextView contextUsage;
    private final ProgressBar contextUsageBar;
    private AlertDialog contextUsageDialog;
    private final LatestMessageList list;
    private final LinearLayout pending;
    private final LinearLayout attachmentSection, attachmentTray, attachmentPanel;
    private final LinearLayout quoteSection;
    private final TextView quoteText;
    private final TextView attachmentCount;
    private final MessageAdapter adapter = new MessageAdapter();
    private final AIAssistantArtifactThumbnail artifactThumbnails = new AIAssistantArtifactThumbnail();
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
    private static final AIAssistantToolJsonCache toolJson =
        new AIAssistantToolJsonCache(256 * 1024, JSONObject::new);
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
        ImageButton sessionsButton = headerIcon(R.drawable.ic_ai_sidebar, "打开对话列表", v -> sessions());
        MaiNavigationIcons.apply(sessionsButton);
        FrameLayout.LayoutParams sessionsParams = new FrameLayout.LayoutParams(dp(44), dp(44),
            Gravity.START | Gravity.CENTER_VERTICAL);
        sessionsParams.setMarginStart(dp(16));
        header.addView(sessionsButton, sessionsParams);
        // Keep the header for navigation controls; the chat itself supplies the context.
        // Accessible names remain on the session and more buttons after removing static copy.
        videoCircleEntry = text("视频圈", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.ACCENT);
        videoCircleEntry.setTypeface(MaiChatTypography.semibold());
        videoCircleEntry.setGravity(Gravity.CENTER);
        videoCircleEntry.setContentDescription("打开 AI 视频圈");
        videoCircleEntry.setOnClickListener(v ->
            new MaiVideoCircleDialog(activity, videoCircle).show());
        videoCircleEntry.setVisibility(GONE);
        FrameLayout.LayoutParams circleParams = new FrameLayout.LayoutParams(dp(58), dp(38),
            Gravity.END | Gravity.CENTER_VERTICAL);
        circleParams.setMarginEnd(dp(64));
        header.addView(videoCircleEntry, circleParams);
        ImageButton moreButton = headerIcon(R.drawable.ic_ai_more, "更多", null);
        MaiNavigationIcons.apply(moreButton);
        moreButton.setOnClickListener(v -> menu(v));
        FrameLayout.LayoutParams moreParams = new FrameLayout.LayoutParams(dp(44), dp(44),
            Gravity.END | Gravity.CENTER_VERTICAL);
        moreParams.setMarginEnd(dp(16));
        header.addView(moreButton, moreParams);
        addView(header, new LayoutParams(LayoutParams.MATCH_PARENT, dp(54)));
        View headerDivider = new View(activity);
        headerDivider.setBackgroundColor(MaiChatTheme.BORDER);
        addView(headerDivider, new LayoutParams(LayoutParams.MATCH_PARENT, dp(1)));
        browserHost = new LinearLayout(activity);
        browserHost.setOrientation(VERTICAL);
        browserHost.setVisibility(GONE);
        addView(browserHost, new LayoutParams(LayoutParams.MATCH_PARENT, dp(300)));
        list = new LatestMessageList();
        list.setStackFromBottom(false);
        list.setTranscriptMode(ListView.TRANSCRIPT_MODE_NORMAL);
        list.setDivider(null);
        list.setSelector(android.R.color.transparent);
        list.setDividerHeight(dp(24));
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
        ChatKeyboardDismissal messageSurface = new ChatKeyboardDismissal(activity, this::hideKeyboard);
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
        composerDivider.setBackgroundColor(MaiChatTheme.BORDER);
        addView(composerDivider, new LayoutParams(LayoutParams.MATCH_PARENT, dp(1)));
        // 紧邻输入框显示主请求窗口占用；点击展开真实来源与累计，避免把费用统计当上下文。
        contextUsage = text("服务端未提供上下文用量", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        contextUsage.setTag("ai-context-usage");
        contextUsage.setPadding(dp(16), dp(5), dp(16), dp(5));
        contextUsage.setMinHeight(dp(32));
        contextUsage.setGravity(Gravity.CENTER_VERTICAL);
        contextUsage.setVisibility(GONE);
        contextUsage.setOnClickListener(view -> {
            if (state == null || contextUsageDialog != null) return;
            contextUsageDialog = new AlertDialog.Builder(activity).setTitle("上下文与用量")
                .setMessage(state.contextUsage.detail).setPositiveButton("知道了", null).create();
            contextUsageDialog.setOnDismissListener(dialog -> contextUsageDialog = null);
            contextUsageDialog.show();
        });
        addView(contextUsage, matchWrap());
        contextUsageBar = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
        contextUsageBar.setTag("ai-context-usage-bar");
        contextUsageBar.setMax(100);
        contextUsageBar.setVisibility(GONE);
        addView(contextUsageBar, new LayoutParams(LayoutParams.MATCH_PARENT, dp(3)));
        LinearLayout composerArea = column();
        composerArea.setBackgroundColor(MaiChatTheme.PANEL);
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

        LinearLayout inputRow = row();
        inputRow.setGravity(Gravity.BOTTOM);
        inputRow.setPadding(dp(16), dp(12), dp(16), dp(10));
        voiceModeButton = circularIcon(R.drawable.ic_ai_voice, "切换到按住转文字", true,
            v -> setVoiceMode(!voiceMode));
        inputRow.addView(voiceModeButton, new LayoutParams(dp(44), dp(44)));

        FrameLayout inputSurface = new FrameLayout(activity);
        composer = new ComposerEditText(activity);
        composer.setTag("ai-composer");
        composer.setContentDescription("创作中心消息输入框");
        composer.setHint("可按住转文字");
        MaiChatTypography.apply(composer, MaiChatTypographyTokens.Role.BODY);
        composer.setMinLines(1);
        composer.setMaxLines(6);
        composer.setMinHeight(dp(44));
        composer.setPadding(dp(13), dp(9), dp(13), dp(9));
        composer.setBackground(MaiChatTheme.bordered(MaiChatTheme.GROUPED_PAGE,
            MaiChatTheme.ACCENT, 14, activity));
        composer.setInputType(android.text.InputType.TYPE_CLASS_TEXT
            | android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE
            | android.text.InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        composer.setImeOptions(EditorInfo.IME_ACTION_SEND);
        composer.setOnEditorActionListener((view, action, event) -> {
            boolean enter = event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER
                && event.getAction() == KeyEvent.ACTION_DOWN && !event.isShiftPressed();
            if (action != EditorInfo.IME_ACTION_SEND && !enter) return false;
            send();
            return true;
        });
        composer.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int st, int c, int a) {}
            @Override
            public void onTextChanged(CharSequence s, int st, int before, int count) {
                if (voiceResultGuard.edited() && transcriptionOverlay != null) invalidateVoiceTranscription();
                updateSend();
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
        voiceHoldButton.setBackground(MaiChatTheme.bordered(
            MaiChatTheme.GROUPED_PAGE, MaiChatTheme.ACCENT, 14, activity));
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
        inputParams.setMargins(dp(8), 0, dp(8), 0);
        inputRow.addView(inputSurface, inputParams);

        attachmentOrStopButton = circularIcon(R.drawable.ic_ai_add, "展开更多功能", false,
            v -> {
                if (state != null && state.busy()) {
                    voiceResultGuard.submitted();
                    if (transcriptionOverlay != null) invalidateVoiceTranscription();
                    controller.action("stop", value("session", selected), null);
                } else
                    setAttachmentPanelVisible(!attachmentPanelVisible);
            });
        inputRow.addView(attachmentOrStopButton, new LayoutParams(dp(44), dp(44)));
        send = circularIcon(R.drawable.ic_ai_send, "发送给 AI", false, v -> send());
        // Filled actions require inverse ink; the empty composer uses a separate outline control.
        send.setColorFilter(MaiChatTheme.ON_ACCENT);
        send.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT, 22, activity));
        send.setVisibility(GONE);
        LayoutParams sendParams = new LayoutParams(dp(44), dp(44));
        // 与加号/停止按钮互斥，输入区域的右边距已提供同一位置的间隔。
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

        attachmentPanel = row();
        attachmentPanel.setPadding(dp(16), dp(8), dp(16), dp(14));
        attachmentPanel.addView(attachmentAction(
            R.drawable.ic_ai_gallery, "相册", "选择图片或视频", v -> openMediaPicker()),
            new LayoutParams(0, dp(64), 1));
        attachmentPanel.addView(attachmentAction(
            R.drawable.ic_ai_camera, "拍照", "拍照", v -> {
                hideAttachmentPanel();
                requestCamera();
            }), new LayoutParams(0, dp(64), 1));
        attachmentPanel.addView(attachmentAction(
            R.drawable.ic_ai_file, "文件", "导入文本文件", v -> openTextFilePicker()),
            new LayoutParams(0, dp(64), 1));
        attachmentPanel.addView(attachmentAction(
            R.drawable.ic_ai_music, "音乐", "播放本地音乐", v -> showMusicSourceChooser()),
            new LayoutParams(0, dp(64), 1));
        attachmentPanel.addView(attachmentAction(
            R.drawable.ic_ai_screen, "共享屏幕", "开始或停止系统屏幕共享", v -> {
                hideAttachmentPanel();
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
            }), new LayoutParams(0, dp(64), 1));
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
            // send 按钮会同步改变 weighted 输入区域宽度；即使字数相同，也须重新量高。
            requestLayout();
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
        if (contextUsageDialog != null) contextUsageDialog.dismiss();
        setForeground(false);
        if (browser != null) browser.detach(browserHost);
        videoCircle.cancel();
        super.onDetachedFromWindow();
    }
    void setForeground(boolean value) {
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
        boolean changedSession = !messageOwner(state).equals(messageOwner(next));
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
        // 明细跟随同一会话的新计量，切页时关闭旧窗口，防止旧占用串到另一会话。
        if (contextUsageDialog != null) {
            if (changedSession) contextUsageDialog.dismiss();
            else contextUsageDialog.setMessage(next.contextUsage.detail);
        }
        contextUsage.setText(next.contextUsage.text);
        contextUsage.setContentDescription("上下文用量：" + next.contextUsage.text + "；点击查看明细");
        contextUsage.setVisibility(next.selected.isEmpty() || !next.contextUsage.visible ? GONE : VISIBLE);
        contextUsageBar.setVisibility(!next.selected.isEmpty() && next.contextUsage.usedPercent >= 0 ? VISIBLE : GONE);
        if (next.contextUsage.usedPercent >= 0) contextUsageBar.setProgress(next.contextUsage.usedPercent);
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
        updateSend();
        updateAttachments();
        updateQuote();
        updateMessages();
        // Retry-only snapshots keep the same message fingerprint, rows and
        // reading anchor. Update only mounted metadata, before another layout.
        updateVisibleMessageTimes();
        refreshVisibleRemoteImages();
        updatePending();
        refreshSessionDrawer();
        updateActionMenu();
    }
    private void updateVisibleMessageTimes() {
        for (int index = 0; index < list.getChildCount(); index++) {
            View row = list.getChildAt(index);
            if (row instanceof MessageRow) ((MessageRow) row).updateTime();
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
            state.data.optJSONArray("questionAnswerEchoes"), state.data.optJSONArray("messageDisplayUpdates"));
        int count = array.length();
        List<JSONObject> next = new ArrayList<>();
        for (int i = 0; i < count; i++) next.add(array.optJSONObject(i));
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
        list.setPadding(dp(welcome ? 16 : 24), dp(welcome ? 0 : 18),
            dp(welcome ? 16 : 24), dp(24));
        renderedMessagesSession = owner;
        renderedMessageHash = snapshot.messageHash;
        renderedMessageLength = snapshot.messageLength;
        adapter.notifyDataSetChanged();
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
        private String restoreId = "", restoreOwner = "";
        private int restoreTop;
        private long restoreScrollGeneration;
        private boolean restoringHistory;
        LatestMessageList() {
            super(activity);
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
    private void updateSend() {
        if (send == null) return;
        boolean busy = state != null && state.busy();
        boolean hasText = !composer.getText().toString().trim().isEmpty();
        boolean hasDraft = hasText || !currentAttachments().isEmpty();
        JSONArray pendingQuestions = state == null ? null : state.data.optJSONArray("questions");
        boolean answering = AIAssistantSubmission.questionToAnswer(pendingQuestions,
            state == null ? null : state.data.optJSONArray("questionAnswerEchoes")) != null;
        boolean remote = state != null && state.remoteSession != null;
        boolean canSubmit = state != null && state.ready
            && (state.remoteSession != null || answering || controller.modelSettingsReady())
            && !navigationPending && pendingMediaImports.getOrDefault(selected, 0) == 0 && hasDraft
            && (!answering || hasText)
            && (state.remoteSession == null || state.remoteSession.optBoolean("online"));
        // 发送和停止为独立动作；忙碌时有新稿仍可发送，键盘发送绝不借用 Stop。
        boolean showSend = !voiceMode && hasDraft;
        send.setVisibility(showSend ? VISIBLE : GONE);
        attachmentOrStopButton.setVisibility(showSend && !busy ? GONE : VISIBLE);
        send.setEnabled(canSubmit);
        attachmentOrStopButton.setImageResource(busy ? R.drawable.ic_ai_stop : R.drawable.ic_ai_add);
        attachmentOrStopButton.setContentDescription(busy ? "停止" :
            (attachmentPanelVisible ? "收起更多功能" : "展开更多功能"));
        attachmentOrStopButton.setColorFilter(busy ? MaiChatTheme.ON_ACCENT : MaiChatTheme.TEXT);
        attachmentOrStopButton.setBackground(busy
            ? MaiChatTheme.rounded(MaiChatTheme.ACCENT, 22, activity)
            : MaiChatTheme.bordered(MaiChatTheme.GROUPED_PAGE, MaiChatTheme.BORDER, 22, activity));
        attachmentOrStopButton.setEnabled(state != null && state.ready);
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
        attachmentPanel.animate().cancel();
        if (visible) {
            hideKeyboard();
            attachmentPanel.setVisibility(VISIBLE);
            attachmentPanel.setAlpha(0);
            attachmentPanel.setTranslationY(dp(8));
            attachmentPanel.animate().alpha(1).translationY(0).setDuration(160).start();
        } else {
            attachmentPanel.animate().alpha(0).translationY(dp(8)).setDuration(120)
                .withEndAction(() -> {
                    if (!attachmentPanelVisible) attachmentPanel.setVisibility(GONE);
                }).start();
        }
        updateSend();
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
            Toast.makeText(activity, state.model.startsWith("local:")
                ? "本地主模型当前仅支持文字和工具，请切换到云端模型后发送图片或视频。"
                : "当前主模型仅支持文字，请选择支持图片或视频的云端模型。",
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
        composer.setHint(currentAttachments().isEmpty() ? "可按住转文字" : "添加说明（可选）");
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
    void closeLocalMusic() { localMusicPlayer.close(); }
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
            Uri output = FileProvider.getUriForFile(activity,
                activity.getPackageName() + ".files", file);
            Intent intent = new Intent(MediaStore.ACTION_IMAGE_CAPTURE)
                .putExtra(MediaStore.EXTRA_OUTPUT, output)
                .addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION | Intent.FLAG_GRANT_READ_URI_PERMISSION);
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
            if (!sameOwner) continue;
            String phase = entry.optString("state");
            String label = phase.equals("unknown") ? "送达待确认，内容已保留" : phase.equals("failed")
                ? "未受理，内容已保留" : phase.equals("dispatching") ? "正在发送"
                : phase.equals("forwarded") ? "已发出，等待所属设备接收"
                : phase.equals("preparing") ? "正在准备附件" : "排队中";
            TextView retained = text(label + "\n" + payload.optString("text"), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            retained.setMaxLines(4); retained.setTextIsSelectable(true);
            retained.setPadding(0, dp(4), 0, dp(4));
            outgoingRows.addView(retained, matchWrap());
            if ((phase.equals("unknown") || phase.equals("failed")) && payload.optString("operation").equals("enqueue")) {
                outgoingRows.addView(button("重试确认", "使用原编号重试确认这条消息", view ->
                    controller.retryRemoteInput(entry.optString("id"))), matchWrap());
            } else if (phase.equals("failed")) {
                Button restore = button("恢复草稿", "恢复未受理的内容", view -> {
                    if (composer.length() > 0 || !currentAttachments().isEmpty()) {
                        Toast.makeText(activity, "请先处理当前草稿，原内容仍已保留", Toast.LENGTH_SHORT).show();
                        return;
                    }
                    controller.restoreOutgoing(entry.optString("id"));
                });
                outgoingRows.addView(restore, matchWrap());
            }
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
        sessionDrawer.setBackgroundColor(MaiChatTheme.PANEL);
        LinearLayout header = row();
        header.setPadding(dp(20), 0, dp(12), 0);
        header.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = text("对话", MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.TEXT);
        title.setTypeface(MaiChatTypography.semibold());
        header.addView(title, new LayoutParams(0, dp(60), 1));
        ImageButton create = headerIcon(R.drawable.ic_ai_add, "新对话", v -> {
            if (sessionActionsBlocked()) return;
            settleSessionDrawer(false);
            requestNewConversation();
        });
        sessionDrawerCreate = create;
        MaiNavigationIcons.apply(create);
        header.addView(create, new LayoutParams(dp(40), dp(40)));
        sessionDrawer.addView(header, matchWrap());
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
        addSessionDeviceHeader("这台设备", "local", local.size() + (blankDraft ? 1 : 0), null, false);
        if (!collapsedSessionDevices.contains("local")) {
            if (blankDraft) sessionDrawerList.addView(sessionDrawerRow("未发送草稿", "",
                selected.isEmpty() && state.remoteSession == null, v -> {
                    if (sessionActionsBlocked()) return;
                    settleSessionDrawer(false); requestConversation("");
                }), matchWrap());
            for (JSONObject session : local) addSessionDrawerConversation(session);
            if (local.isEmpty() && !blankDraft) addEmptySessionGroup("暂无本机对话");
        }
        for (Map.Entry<String, List<JSONObject>> entry : groups.entrySet()) {
            JSONObject device = owners.get(entry.getKey());
            String name = device.optString("device_name", "所属设备");
            addSessionDeviceHeader(name, entry.getKey(), entry.getValue().size(), device,
                displayPresence.getOrDefault(entry.getKey(), false));
            if (collapsedSessionDevices.contains(entry.getKey())) continue;
            for (JSONObject session : entry.getValue()) addSessionDrawerConversation(session);
            if (entry.getValue().isEmpty()) addEmptySessionGroup("暂无对话");
        }
        sessionDrawerScroll.post(() -> sessionDrawerScroll.scrollTo(0, scrollY));
    }
    private static String sessionDeviceKey(JSONObject device) {
        return new JSONArray().put(device.optString("device_slot")).put(device.optString("device_id")).toString();
    }
    private void addSessionDeviceHeader(String name, String key, int count, JSONObject device, boolean online) {
        boolean collapsed = collapsedSessionDevices.contains(key);
        LinearLayout header = row();
        header.setGravity(Gravity.CENTER_VERTICAL);
        LayoutParams params = matchWrap(); params.topMargin = sessionDrawerList.getChildCount() == 0 ? 0 : dp(16);
        TextView label = text((collapsed ? "▸  " : "▾  ") + name, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        label.setSingleLine(true); label.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        label.setGravity(Gravity.CENTER_VERTICAL); label.setPadding(dp(12), 0, dp(4), 0);
        label.setContentDescription(name + "，" + (device == null ? "本机" : online ? "在线" : "离线")
            + "，" + count + " 个对话");
        label.setOnClickListener(v -> {
            if (sessionActionsBlocked()) return;
            if (collapsedSessionDevices.contains(key)) collapsedSessionDevices.remove(key);
            else collapsedSessionDevices.add(key);
            refreshSessionDrawer();
        });
        header.addView(label, new LayoutParams(0, dp(34), 1));
        if (device != null) {
            // Presence uses a quiet geometric 4dp dot, independent of text scaling.
            // The name's accessibility description carries the status; counts stay neutral.
            View presence = new View(activity);
            android.graphics.drawable.GradientDrawable dot = new android.graphics.drawable.GradientDrawable();
            dot.setShape(android.graphics.drawable.GradientDrawable.OVAL);
            dot.setColor(online ? Color.rgb(52, 199, 89) : MaiChatTheme.SECONDARY);
            presence.setBackground(dot);
            presence.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
            LayoutParams presenceParams = new LayoutParams(dp(4), dp(4));
            presenceParams.setMarginStart(dp(4));
            presenceParams.setMarginEnd(dp(6));
            header.addView(presence, presenceParams);
        }
        TextView sessionCount = text(count > 0 ? String.valueOf(count) : "",
            MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        header.addView(sessionCount, new LayoutParams(-2, -2));
        if (device != null) {
            ImageButton create = headerIcon(R.drawable.ic_ai_add, "在" + name + "上新建对话", v -> {
                if (sessionActionsBlocked()) return;
                requestRemoteNewConversation(device);
            });
            create.setBackgroundColor(Color.TRANSPARENT);
            create.setColorFilter(MaiChatTheme.ACCENT);
            create.setEnabled(device.optBoolean("online") && !navigationPending);
            header.addView(create, new LayoutParams(dp(34), dp(34)));
        }
        sessionDrawerList.addView(header, params);
    }
    private void addEmptySessionGroup(String title) {
        TextView empty = text(title, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        empty.setPadding(dp(34), dp(12), dp(12), dp(12));
        sessionDrawerList.addView(empty, matchWrap());
    }
    private void addSessionDrawerConversation(JSONObject session) {
        String id = session.optString("id");
        String title = session.optString("title");
        if (title.isEmpty() || title.equals("New session")) title = "新对话";
        boolean remote = session.has("device_slot");
        boolean chosen = remote ? state.remoteSession != null
            && id.equals(state.remoteSession.optString("id"))
            && sessionDeviceKey(session).equals(sessionDeviceKey(state.remoteSession))
            && session.optString("login_session_id").equals(state.remoteSession.optString("login_session_id"))
            : state.remoteSession == null && id.equals(selected);
        String detail = session.optBoolean("busy") && (!remote || session.optBoolean("online")) ? "正在处理" : "";
        View row = sessionDrawerRow(title, detail, chosen, v -> {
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
        row.setAlpha(remote && !session.optBoolean("online") ? .8f : 1f);
        sessionDrawerList.addView(row, matchWrap());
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
        content.addView(actionMenu, matchWrap());
        // Bind the explicit entry to this owner snapshot; opening alone starts the first read.
        final AIAssistantController.State taskOwner = state;
        View taskEntry = actionPanelRow("定时任务", taskOwner.selected.isEmpty() ? "请先选择或新建会话" : "查看与管理",
            MaiChatTheme.TEXT, v -> {
                if (actionPopup != popup || !popup.isShowing() || !ownsActionMenu()) return;
                dismissActionMenu();
                dismissTaskDialog();
                taskDialogAccountGeneration = MaiChatAuthClient.shared(activity).accountSessionGeneration();
                taskDialog = new AIAssistantTaskDialog(activity, controller, taskOwner);
                taskDialog.show();
            });
        taskEntry.setEnabled(!taskOwner.selected.isEmpty());
        taskEntry.setContentDescription(taskOwner.selected.isEmpty()
            ? "定时任务，请先选择或新建会话" : "定时任务，查看与管理当前会话的定时任务");
        content.addView(taskEntry, matchWrap());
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
            && (!actionRemote || state.remoteSession.optBoolean("online")
                && AIAssistantModelSettings.supportedCloud(state.model))
            && !navigationPending && !settingsSavePending && !controller.changingModelSource();
    }
    private boolean canChangeActionModel() {
        // A failed local restore must still allow an explicit return to a usable cloud source.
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
        welcome.setPadding(0, dp(26), 0, dp(26));
        ImageView sparkles = new ImageView(activity);
        sparkles.setImageResource(R.drawable.ic_ai_sparkles);
        sparkles.setColorFilter(MaiChatTheme.ACCENT);
        sparkles.setPadding(dp(12), dp(12), dp(12), dp(12));
        sparkles.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 15, activity));
        sparkles.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        welcome.addView(sparkles, new LayoutParams(dp(48), dp(48)));
        TextView heading = text("从这里开始创作", MaiChatTypographyTokens.Role.DISPLAY, MaiChatTheme.TEXT);
        heading.setTypeface(MaiChatTypography.semibold());
        heading.setGravity(Gravity.CENTER);
        LayoutParams headingParams = matchWrap();
        headingParams.topMargin = dp(18);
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
        gridParams.topMargin = dp(28);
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
        card.setMinimumHeight(dp(54));
        card.setPadding(dp(10), dp(12), dp(10), dp(12));
        card.setBackground(MaiChatTheme.bordered(MaiChatTheme.PANEL, MaiChatTheme.CONTROL_BORDER, 13, activity));
        // 能力卡片仅介绍创作中心，不承担输入或导航操作。
        card.setContentDescription(feature.title);
        card.setClickable(false);
        card.setFocusable(false);
        ImageView icon = new ImageView(activity);
        icon.setImageResource(welcomeFeatureIcon(feature));
        icon.setColorFilter(MaiChatTheme.ACCENT);
        icon.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        card.addView(icon, new LayoutParams(dp(22), dp(22)));
        TextView label = text(feature.title, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        label.setTypeface(MaiChatTypography.semibold());
        // 保留完整标题，字体或窄屏导致空间不足时增加卡片高度，不省略能力名称。
        label.setSingleLine(false);
        label.setGravity(Gravity.CENTER_VERTICAL);
        LayoutParams labelParams = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
        labelParams.setMarginStart(dp(10));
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
    private final class MessageAdapter extends BaseAdapter {
        @Override
        public int getCount() {
            return messages.isEmpty() ? 1 : messages.size();
        }
        @Override
        public Object getItem(int position) {
            return messages.isEmpty() ? null : messages.get(position);
        }
        @Override
        public long getItemId(int position) {
            JSONObject m = (JSONObject) getItem(position);
            return m == null ? -1 : displayMessageId(m).hashCode();
        }
        @Override
        public boolean hasStableIds() {
            return false;
        }
        @Override
        public View getView(int position, View convert, ViewGroup parent) {
            MessageRow row = convert instanceof MessageRow ? (MessageRow) convert : new MessageRow();
            row.bind((JSONObject) getItem(position));
            return row;
        }
    }
    private final class MessageRow extends LinearLayout {
        JSONObject message;
        String owner = "";
        String key = "";
        final Map<String, TextView> parts = new HashMap<>();
        // 正文独立保留混排容器；用户气泡、工具摘要和展开详情继续使用既有 TextView 路径。
        final Map<String, MarkdownContentView> markdownParts = new HashMap<>();
        final Map<String, ImageView> imageParts = new HashMap<>();
        final Map<String, RemoteImageCard> remoteImageCards = new HashMap<>();
        final Map<String, LinearLayout> videoParts = new HashMap<>();
        final Map<String, Button> pdfCards = new HashMap<>();
        final Map<String, Button> fileCards = new HashMap<>();
        final Map<String, Button> diagnosticCards = new HashMap<>();
        final Map<String, LinearLayout> mediaCards = new HashMap<>();
        TextView status;
        final Map<String, TextView> toolSummaries = new HashMap<>();
        final Map<String, LinearLayout> toolGroups = new HashMap<>();
        final Set<String> toolCardIds = new HashSet<>();
        final Map<String, Button> toolDetailActions = new HashMap<>();
        final Map<String, Button> toolDetailRestarts = new HashMap<>();
        final Map<String, String> requestedToolDetails = new HashMap<>();
        MessageRow() {
            super(activity);
            setOrientation(VERTICAL);
            setPadding(0, dp(6), 0, dp(6));
        }
        void bind(JSONObject value) {
            message = value;
            owner = messageOwner(state);
            if (value == null) {
                if (!key.equals("empty")) {
                    key = "empty";
                    removeAllViews();
                    parts.clear();
                    markdownParts.clear();
                    imageParts.clear();
                    remoteImageCards.clear();
                    videoParts.clear();
                    pdfCards.clear();
                    fileCards.clear();
                    diagnosticCards.clear();
                    mediaCards.clear();
                    status = null;
                    toolSummaries.clear();
                    toolGroups.clear();
                    toolCardIds.clear();
                    toolDetailActions.clear(); toolDetailRestarts.clear(); requestedToolDetails.clear();
                    setGravity(Gravity.TOP | Gravity.CENTER_HORIZONTAL);
                    addView(welcomeContent(), matchWrap());
                }
                return;
            }
            setGravity(Gravity.NO_GRAVITY);
            setMinimumHeight(0);
            // question 工具沿原片段顺序投影成正常正文；视图切换或历史重载也走同一路径。
            JSONArray sourceParts = AIAssistantQuestionConversation.parts(value.optJSONArray("parts"),
                value.optJSONArray("questionAnswerEchoes"));
            JSONArray array = new JSONArray();
            JSONObject detailSnapshots = state == null ? null : state.data.optJSONObject("toolDetails");
            for (int i = 0; i < sourceParts.length(); i++) {
                JSONObject part = sourceParts.optJSONObject(i);
                JSONObject cached = part == null || detailSnapshots == null ? null : detailSnapshots.optJSONObject(
                    AIAssistantToolDetails.key(value.optString("id"), part.optString("id")));
                // The adopted read-only state owns both group and individual titles. A
                // Completed detail must not remain labeled Running until the next history frame.
                array.put(AIAssistantToolDetails.visiblePart(part, cached));
            }
            // Only adjacent tools share a disclosure. Text/media keep their original
            // positions, and a group's first stable part ID owns its expanded state.
            String[] kinds = new String[array.length()];
            for (int i = 0; i < array.length(); i++) {
                JSONObject part = array.optJSONObject(i);
                String kind = part == null ? "" : part.optString("kind");
                kinds[i] = kind.equals("tool") &&
                    (mediaFromToolOutput(part) != null || fileFromToolOutput(part) != null) ? "media" : kind;
            }
            int[] groupStarts = AIAssistantPartGroups.starts(kinds);
            String[] toolGroupIds = new String[array.length()];
            Map<String, JSONArray> groupParts = new LinkedHashMap<>();
            for (int i = 0; i < array.length(); i++) {
                if (groupStarts[i] < 0) continue;
                String groupId = "tools:" + value.optString("id") + ":"
                    + array.optJSONObject(groupStarts[i]).optString("id");
                toolGroupIds[i] = groupId;
                JSONArray grouped = groupParts.get(groupId);
                if (grouped == null) {
                    grouped = new JSONArray();
                    groupParts.put(groupId, grouped);
                }
                grouped.put(array.optJSONObject(i));
            }
            StringBuilder structure = new StringBuilder(displayMessageId(value));
            boolean waitingForAnswer = AIAssistantQuestionConversation.waiting(value,
                state == null ? null : state.data.optJSONArray("questions"));
            structure.append(videoCircleAvailable).append(value.optBoolean("questionProjection"))
                .append(value.optBoolean("fragmentContinues")).append(waitingForAnswer);
            for (String groupId : groupParts.keySet())
                structure.append(groupId).append(expanded.contains(groupId));
            for (int i = 0; i < array.length(); i++) {
                JSONObject part = array.optJSONObject(i);
                if (part == null || part.optString("kind").equals("reasoning")) continue;
                structure.append(part.optString("id")).append(part.optString("kind"))
                    .append(isRemoteImagePart(part))
                    .append(expanded.contains(part.optString("id")))
                    .append(mediaFromToolOutput(part) != null).append(fileFromToolOutput(part) != null);
            }
            JSONArray inlineMedia = value.optJSONArray("inline_media");
            if (inlineMedia != null)
                for (int i = 0; i < inlineMedia.length(); i++) {
                    JSONObject item = inlineMedia.optJSONObject(i);
                    if (item != null) structure.append(item.optString("path"))
                        .append(displayFile(item.optString("path")) != null);
                }
            boolean outgoing = value.optString("role").equals("user");
            if (!key.equals(structure.toString())) {
                key = structure.toString();
                removeAllViews();
                parts.clear();
                markdownParts.clear();
                imageParts.clear();
                remoteImageCards.clear();
                videoParts.clear();
                pdfCards.clear();
                fileCards.clear();
                diagnosticCards.clear();
                mediaCards.clear();
                status = null;
                toolSummaries.clear();
                toolGroups.clear();
                toolCardIds.clear();
                toolDetailActions.clear(); toolDetailRestarts.clear(); requestedToolDetails.clear();
                if (outgoing) {
                    LinearLayout bubble = column();
                    TextView body = MaiChatTypography.body(activity);
                    for (int i = 0; i < array.length(); i++) {
                        JSONObject part = array.optJSONObject(i);
                        if (part == null || !part.optString("kind").equals("quote")) continue;
                        TextView quote = text("↩  " + part.optString("preview", "已引用消息"), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
                        quote.setMaxLines(2);
                        quote.setEllipsize(android.text.TextUtils.TruncateAt.END);
                        bubble.addView(quote, matchWrap());
                    }
                    bubble.addView(body, matchWrap());
                    for (int i = 0; i < array.length(); i++) {
                        JSONObject part = array.optJSONObject(i);
                        if (isRemoteImagePart(part)) {
                            RemoteImageCard card = new RemoteImageCard();
                            bubble.addView(card, matchWrap());
                            remoteImageCards.put(part.optString("id"), card);
                            continue;
                        }
                        if (part == null || !part.optString("kind").equals("image") ||
                            !part.optString("attachment_id").isEmpty()) continue;
                        ImageView image = new ImageView(activity);
                        image.setScaleType(ImageView.ScaleType.CENTER_CROP);
                        bubble.addView(image, new LayoutParams(dp(220), dp(150)));
                        imageParts.put(part.optString("id"), image);
                    }
                    for (int i = 0; i < array.length(); i++) {
                        JSONObject part = array.optJSONObject(i);
                        if (part == null || !part.optString("kind").equals("video") ||
                            !part.optString("attachment_id").isEmpty()) continue;
                        LinearLayout video = column();
                        bubble.addView(video, matchWrap());
                        videoParts.put(part.optString("id"), video);
                    }
                    for (int i = 0; i < array.length(); i++) {
                        JSONObject part = array.optJSONObject(i);
                        if (part == null || part.optString("attachment_id").isEmpty()) continue;
                        String kind = part.optString("kind");
                        String name = part.optString("name","附件");
                        String label = "下载" + (kind.equals("image") ? "图片" :
                            kind.equals("video") ? "视频" :
                            kind.equals("audio") ? "音频" : "文件") + " · " + name;
                        Button download = button(label,label,null);
                        download.setOnClickListener(clicked -> {
                            download.setEnabled(false);
                            download.setText("正在下载 · " + name);
                            controller.downloadRemoteAttachment(part, received -> {
                                download.setEnabled(true);
                                download.setText(label);
                                if (received == null) return;
                                if ((kind.equals("image") || kind.equals("video")) &&
                                    activity instanceof MainActivity &&
                                    ((MainActivity) activity).openAgentMedia(
                                        received.file.getAbsolutePath(),kind.equals("video"),
                                        new ArrayList<>())) return;
                                try {
                                    Uri uri = FileProvider.getUriForFile(activity,
                                        activity.getPackageName() + ".files",received.file);
                                    Intent share = new Intent(Intent.ACTION_SEND);
                                    share.setType(received.contentType);
                                    share.putExtra(Intent.EXTRA_STREAM,uri);
                                    share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                                    activity.startActivity(Intent.createChooser(share,
                                        "打开或保存会话附件"));
                                } catch (Exception failure) {
                                    Toast.makeText(activity,"无法打开附件",Toast.LENGTH_SHORT).show();
                                }
                            });
                        });
                        bubble.addView(download,matchWrap());
                    }
                    bubble.setPadding(dp(12), dp(10), dp(12), dp(10));
                    bubble.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 16, activity));
                    LayoutParams lp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
                    lp.gravity = Gravity.END;
                    lp.leftMargin = dp(28);
                    addView(bubble, lp);
                    TextView quoteAction = text("↩  引用", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
                    quoteAction.setContentDescription("引用这条消息");
                    quoteAction.setOnClickListener(view -> beginQuote(value));
                    LayoutParams quoteLayout = matchWrap();
                    quoteLayout.gravity = Gravity.END;
                    quoteLayout.topMargin = dp(4);
                    addView(quoteAction, quoteLayout);
                    parts.put("user", body);
                } else {
                    for (int i = 0; i < array.length(); i++) {
                        JSONObject part = array.optJSONObject(i);
                        if (part == null) continue;
                        String id = part.optString("id"), kind = part.optString("kind");
                        if (isRemoteImagePart(part)) {
                            RemoteImageCard card = new RemoteImageCard();
                            remoteImageCards.put(id, card);
                            addView(card, matchWrap());
                            continue;
                        }
                        boolean deliveredMedia = kind.equals("tool") &&
                            (mediaFromToolOutput(part) != null || fileFromToolOutput(part) != null);
                        // 思考正文不创建视图；本行底部的状态文字已足够提示进度。
                        if (kind.equals("reasoning"))
                            continue;
                        String toolGroupId = toolGroupIds[i];
                        LinearLayout toolDetails = toolGroups.get(toolGroupId);
                        if (kind.equals("tool") && !deliveredMedia && !toolGroups.containsKey(toolGroupId)) {
                            TextView toolSummary = ToolCallPresentation.groupSummary(activity);
                            toolSummary.setContentDescription(toolGroupTitle(groupParts.get(toolGroupId)));
                            toolSummary.setOnClickListener(v -> {
                                if (!expanded.add(toolGroupId)) expanded.remove(toolGroupId);
                                adapter.notifyDataSetChanged();
                            });
                            addView(toolSummary, ToolCallPresentation.groupSummaryLayout(activity));
                            toolDetails = column();
                            toolDetails.setPadding(0, 0, 0, 0);
                            toolDetails.setVisibility(expanded.contains(toolGroupId) ? VISIBLE : GONE);
                            addView(toolDetails, matchWrap());
                            toolSummaries.put(toolGroupId, toolSummary);
                            toolGroups.put(toolGroupId, toolDetails);
                        }
                        if (kind.equals("question_answer")) {
                            TextView answer = MaiChatTypography.body(activity);
                            answer.setTextIsSelectable(true);
                            answer.setPadding(dp(12), dp(10), dp(12), dp(10));
                            answer.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 16, activity));
                            parts.put(id, answer);
                            LayoutParams answerLayout = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
                            answerLayout.gravity = Gravity.END;
                            answerLayout.leftMargin = dp(28);
                            answerLayout.bottomMargin = dp(12);
                            addView(answer, answerLayout);
                            continue;
                        }
                        if (kind.equals("text")) {
                            MarkdownContentView content = new MarkdownContentView(activity);
                            markdownParts.put(id, content);
                            LayoutParams contentLayout = matchWrap();
                            contentLayout.bottomMargin = dp(12);
                            addView(content, contentLayout);
                            continue;
                        }
                        // 每次工具调用保留原摘要/详情及监听器，只增加外层卡片；
                        // 交付媒体和普通消息不进入工具卡片样式。
                        LinearLayout toolCardHost = toolDetails;
                        boolean toolCard = kind.equals("tool") && !deliveredMedia;
                        if (toolCard) {
                            toolCardIds.add(id);
                            toolCardHost = column();
                            ToolCallPresentation.applyCard(toolCardHost);
                            toolDetails.addView(toolCardHost, ToolCallPresentation.cardLayout(activity));
                        }
                        TextView view = text("", toolCard ? MaiChatTypographyTokens.Role.DETAIL
                            : MaiChatTypographyTokens.Role.METADATA, toolCard ? MaiChatTheme.TEXT : MaiChatTheme.SECONDARY);
                        if (toolCard) ToolCallPresentation.applyTitle(view);
                        parts.put(id, view);
                        LayoutParams lp = toolCard ? ToolCallPresentation.contentLayout(activity) : matchWrap();
                        if (!toolCard) lp.bottomMargin = dp(12);
                        if (toolCard) toolCardHost.addView(view, lp);
                        else addView(view, lp);
                        if (!kind.equals("text"))
                            view.setOnClickListener(v -> {
                                if (!expanded.add(id))
                                    expanded.remove(id);
                                adapter.notifyDataSetChanged();
                            });
                        if (expanded.contains(id)) {
                            TextView detail = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
                            detail.setTextIsSelectable(true);
                            detail.setTypeface(android.graphics.Typeface.MONOSPACE);
                            if (toolCard) ToolCallPresentation.applyDetail(detail);
                            parts.put(id + ":detail", detail);
                            if (toolCard) toolCardHost.addView(detail, lp);
                            else addView(detail, lp);
                            if (kind.equals("tool") && part.optBoolean("detailsAvailable")
                                && !AIAssistantToolDetails.hasInlineDetails(part)) {
                                for (String field : AIAssistantToolDetails.FIELDS) {
                                    Button load = button("", "读取工具" + AIAssistantToolDetails.fieldTitle(field), clicked -> {
                                        JSONObject current = currentToolPart(id);
                                        if (current != null) controller.loadToolDetail(state, message.optString("id"), current, field, true, true);
                                    });
                                    toolDetailActions.put(id + ":" + field, load);
                                    if (!deliveredMedia) toolCardHost.addView(load, matchWrap());
                                    else addView(load, matchWrap());
                                    Button restart = button("从头读取" + AIAssistantToolDetails.fieldTitle(field),
                                        "从头读取工具" + AIAssistantToolDetails.fieldTitle(field), clicked -> {
                                            JSONObject current = currentToolPart(id);
                                            if (current != null) controller.loadToolDetail(state, message.optString("id"), current, field, false, true);
                                        });
                                    restart.setVisibility(GONE);
                                    toolDetailRestarts.put(id + ":" + field, restart);
                                    if (!deliveredMedia) toolCardHost.addView(restart, matchWrap());
                                    else addView(restart, matchWrap());
                                }
                            }
                        }
                        if (kind.equals("tool")) {
                            Button preview = button("预览 PDF", "预览生成的 PDF", clicked -> {
                                Object stored = clicked.getTag();
                                if (!(stored instanceof String)) return;
                                File pdf = controller.workspaceFile((String) stored);
                                PdfPreviewDialog.show(activity, pdf,
                                    controller.workspaceDirectoryForPreview());
                            });
                            preview.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
                            preview.setPadding(dp(12), 0, dp(12), 0);
                            preview.setBackground(MaiChatTheme.bordered(
                                MaiChatTheme.ACCENT_SOFT, MaiChatTheme.BORDER, 10, activity));
                            preview.setVisibility(GONE);
                            pdfCards.put(id, preview);
                            LayoutParams cardLayout = matchWrap();
                            cardLayout.bottomMargin = dp(12);
                            addView(preview, cardLayout);
                            Button diagnostic = button("分享排障日志", "分享导出的 TXT 日志", clicked -> {
                                Object stored = clicked.getTag();
                                if (!(stored instanceof String)) return;
                                File report = controller.workspaceFile((String) stored);
                                if (report != null && report.isFile()) shareDiagnosticFile(report);
                            });
                            diagnostic.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
                            diagnostic.setPadding(dp(12), 0, dp(12), 0);
                            diagnostic.setBackground(MaiChatTheme.bordered(
                                MaiChatTheme.ACCENT_SOFT, MaiChatTheme.BORDER, 10, activity));
                            diagnostic.setVisibility(GONE);
                            diagnosticCards.put(id, diagnostic);
                            LayoutParams diagnosticLayout = matchWrap();
                            diagnosticLayout.bottomMargin = dp(12);
                            addView(diagnostic, diagnosticLayout);
                            Button fileCard = button("文件", "查看或保存本轮文件", clicked -> {
                                Object stored = clicked.getTag();
                                if (!(stored instanceof JSONObject)) return;
                                JSONObject artifact = (JSONObject) stored;
                                File file = validatedAgentFile(artifact);
                                if (file == null) {
                                    Toast.makeText(activity, "文件已移动或不可用", Toast.LENGTH_SHORT).show();
                                    return;
                                }
                                if (artifact.optString("mime_type").equals("application/pdf")) {
                                    PdfPreviewDialog.show(activity, file, controller.workspaceDirectoryForPreview());
                                } else if (MarkdownPreviewDialog.isMarkdown(artifact.optString("mime_type"),
                                               artifact.optString("name"))) {
                                    MarkdownPreviewDialog.show(activity, file, controller.workspaceDirectoryForPreview(),
                                        artifact.optString("name"), artifact.optString("mime_type"));
                                } else {
                                    // 与普通附件一样显式选择打开/保存；交付卡片本身不执行或上传文件。
                                    try {
                                        Uri uri = FileProvider.getUriForFile(activity,
                                            activity.getPackageName() + ".files", file);
                                        Intent share = new Intent(Intent.ACTION_SEND);
                                        share.setType(artifact.optString("mime_type", "application/octet-stream"));
                                        share.putExtra(Intent.EXTRA_STREAM, uri);
                                        share.setClipData(ClipData.newUri(activity.getContentResolver(), file.getName(), uri));
                                        share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                                        activity.startActivity(Intent.createChooser(share, "打开或保存文件"));
                                    } catch (Exception failure) {
                                        Toast.makeText(activity, "无法打开文件", Toast.LENGTH_SHORT).show();
                                    }
                                }
                            });
                            fileCard.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
                            fileCard.setAllCaps(false);
                            fileCard.setPadding(dp(12), dp(10), dp(12), dp(10));
                            fileCard.setBackground(MaiChatTheme.bordered(
                                MaiChatTheme.ACCENT_SOFT, MaiChatTheme.BORDER, 10, activity));
                            fileCard.setVisibility(GONE);
                            fileCards.put(id, fileCard);
                            LayoutParams fileLayout = matchWrap();
                            fileLayout.bottomMargin = dp(12);
                            addView(fileCard, fileLayout);
                            LinearLayout media = column();
                            media.setVisibility(GONE);
                            mediaCards.put(id, media);
                            LayoutParams mediaLayout = matchWrap();
                            mediaLayout.bottomMargin = dp(12);
                            addView(media, mediaLayout);
                        }
                    }
                    status = text("", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
                    // Runtime progress occupies the existing metadata line; a
                    // long wait/count must not grow a historical row or displace
                    // its reading anchor on narrow screens or larger fonts.
                    status.setSingleLine(true);
                    status.setEllipsize(android.text.TextUtils.TruncateAt.END);
                    LinearLayout footer = row();
                    footer.setGravity(Gravity.CENTER_VERTICAL);
                    footer.addView(status, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
                    TextView quoteAction = text("↩  引用", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
                    quoteAction.setContentDescription("引用这条消息");
                    quoteAction.setOnClickListener(view -> beginQuote(value));
                    // 后代问题是父页的显示投影，其真实消息属于另一个会话，不能按父会话引用。
                    quoteAction.setVisibility(value.optBoolean("questionProjection") ? GONE : VISIBLE);
                    footer.addView(quoteAction, new LayoutParams(
                        LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
                    footer.setVisibility(value.optBoolean("fragmentContinues") || waitingForAnswer ? GONE : VISIBLE);
                    addView(footer, matchWrap());
                    status.setOnClickListener(v -> {
                        String text = AIAssistantQuestionConversation.copyText(message);
                        ((ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE))
                            .setPrimaryClip(ClipData.newPlainText("AI 回复", text));
                    });
                }
                addInlineMediaCards(inlineMedia);
            }
            for (Map.Entry<String, JSONArray> group : groupParts.entrySet()) {
                String toolGroupId = group.getKey();
                TextView toolSummary = toolSummaries.get(toolGroupId);
                if (toolSummary == null) continue;
                String title = toolGroupTitle(group.getValue());
                toolSummary.setText(toolDisclosureText("⌘  " + title + (expanded.contains(toolGroupId) ? "  ⌄" : "  ›")));
                toolSummary.setContentDescription(title);
            }
            if (outgoing) {
                StringBuilder body = new StringBuilder();
                for (int i = 0; i < array.length(); i++) {
                    JSONObject part = array.optJSONObject(i);
                    if (part.optString("kind").equals("text")) body.append(part.optString("text"));
                    if (part.optString("kind").equals("image")) {
                        ImageView image = imageParts.get(part.optString("id"));
                        File file = displayFile(part.optString("path"));
                        if (image != null && file != null) {
                            MessageImageLoader.load(file.getPath(), dp(220), dp(150), image,
                                () -> image.setContentDescription("图片无法显示"));
                            image.setOnClickListener(view -> {
                                if (activity instanceof MainActivity)
                                    ((MainActivity) activity).openAgentMedia(
                                        file.getAbsolutePath(), false, mediaPlaylist(), view);
                            });
                        }
                    }
                    if (part.optString("kind").equals("video")) {
                        LinearLayout card = videoParts.get(part.optString("id"));
                        File file = displayFile(part.optString("path"));
                        if (card != null) {
                            boolean playable = file != null;
                            if (playable && !file.getPath().equals(card.getTag())) {
                                card.setTag(file.getPath());
                                showAgentMediaCard(card, file, "video", "");
                            } else if (!playable && !"missing".equals(card.getTag())) {
                                card.setTag("missing");
                                card.removeAllViews();
                                card.addView(text("视频文件已丢失", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY), matchWrap());
                            }
                        }
                    }
                }
                TextView userText = parts.get("user");
                String visible = mediaDisplayText(body.toString(),
                    !imageParts.isEmpty() || !videoParts.isEmpty() || !remoteImageCards.isEmpty());
                userText.setText(visible);
                userText.setVisibility(visible.isEmpty() ? GONE : VISIBLE);
            } else
                for (int i = 0; i < array.length(); i++) {
                    JSONObject part = array.optJSONObject(i);
                    String id = part.optString("id"), kind = part.optString("kind");
                    if (kind.equals("question_answer")) {
                        TextView answer = parts.get(id);
                        if (answer != null) answer.setText(part.optString("text"));
                    } else if (kind.equals("text")) {
                        MarkdownContentView content = markdownParts.get(id);
                        if (content == null) continue;
                        String source = part.optString("text");
                        content.setVisibility(source.isEmpty() ? GONE : VISIBLE);
                        if (!source.equals(content.getContentDescription())) {
                            content.setContentDescription(source);
                            MarkdownRenderer.bindStreaming(content, source);
                        }
                    } else {
                        TextView view = parts.get(id);
                        if (view == null) continue;
                        String stage = seedanceToolStage(part);
                        String statusText = toolStatus(part.optString("state"));
                        String caption = statusText + " " + (stage == null ? part.optString("tool") : stage)
                            + (expanded.contains(id) ? "  ⌄" : "  ›");
                        view.setText(toolCardIds.contains(id)
                            ? toolCardText(caption, statusText, part.optString("state"))
                            : stage == null ? statusText + " " + part.optString("tool") + "  ›" : stage + "  ›");
                        TextView detail = parts.get(id + ":detail");
                        if (detail != null) {
                            JSONObject allDetails = state.data.optJSONObject("toolDetails");
                            JSONObject cached = allDetails == null ? null : allDetails.optJSONObject(
                                AIAssistantToolDetails.key(value.optString("id"), id));
                            detail.setText(AIAssistantToolDetails.displayText(part, cached));
                            for (String field : AIAssistantToolDetails.FIELDS) {
                                Button load = toolDetailActions.get(id + ":" + field);
                                if (load == null) continue;
                                JSONObject page = cached == null ? null : cached.optJSONObject(field);
                                boolean loading = page != null && page.optBoolean("loading");
                                load.setEnabled(!loading);
                                load.setText((page != null && page.optBoolean("hasMore") ? "继续加载" :
                                    page != null && page.has("error") ? "重试读取" : "重新读取")
                                    + AIAssistantToolDetails.fieldTitle(field));
                                Button restart = toolDetailRestarts.get(id + ":" + field);
                                if (restart != null) {
                                    restart.setVisibility(page != null && page.optBoolean("prefixOmitted")
                                        && page.optBoolean("hasMore") ? VISIBLE : GONE);
                                    restart.setEnabled(!loading);
                                }
                            }
                            if (part.optBoolean("detailsAvailable") && !AIAssistantToolDetails.hasInlineDetails(part)) {
                                String request = AIAssistantToolDetails.key(value.optString("id"), id);
                                String revision = part.optString("detailRevision");
                                if (!revision.equals(requestedToolDetails.put(request, revision)))
                                    controller.loadToolDetails(state, value.optString("id"), part);
                            }
                        }
                        Button pdfCard = pdfCards.get(id);
                        if (pdfCard != null) {
                            String path = pdfPathFromToolOutput(part);
                            pdfCard.setVisibility(path == null ? GONE : VISIBLE);
                            if (path != null) {
                                pdfCard.setTag(path);
                                pdfCard.setText("PDF  " + new File(path).getName() + "  ·  预览");
                            }
                        }
                        Button diagnosticCard = diagnosticCards.get(id);
                        if (diagnosticCard != null) {
                            String path = diagnosticPathFromToolOutput(part);
                            File report = path == null ? null : displayFile(path);
                            long bytes = path == null ? 0 : displayFileBytes(path);
                            boolean available = report != null && bytes > 0 && bytes <= 20L * 1024 * 1024;
                            diagnosticCard.setVisibility(available ? VISIBLE : GONE);
                            if (available) {
                                diagnosticCard.setTag(path);
                                diagnosticCard.setText("排障日志  " + report.getName() + "  ·  分享");
                            }
                        }
                        Button fileCard = fileCards.get(id);
                        if (fileCard != null) {
                            JSONObject artifact = fileFromToolOutput(part);
                            fileCard.setVisibility(artifact == null ? GONE : VISIBLE);
                            if (artifact != null) {
                                String name = artifact.optString("name");
                                setFileCardLabel(fileCard, artifact, true);
                                fileCard.setContentDescription("文件 " + name);
                                fileCard.setTag(artifact);
                                fileCard.setEnabled(true);
                                int generation = artifactPreviewGeneration;
                                long accountGeneration = MaiChatAuthClient.shared(activity).accountSessionGeneration();
                                String owner = messageOwner(state);
                                String thumbnailOwner = new JSONArray().put(accountGeneration).put(owner)
                                    .put(displayMessageId(message)).put(id).put(artifact.optString("path")).toString();
                                // Resolver/file access is deferred; a recycled row, changed account or
                                // away/back session transition cannot receive the previous document.
                                artifactThumbnails.bind(fileCard, thumbnailOwner, name,
                                    artifact.optString("mime_type"), artifact.optLong("bytes"),
                                    controller.workspaceDirectoryForPreview(), () -> validatedAgentFile(artifact),
                                    () -> generation == artifactPreviewGeneration && owner.equals(messageOwner(state))
                                        && accountGeneration == MaiChatAuthClient.shared(activity).accountSessionGeneration(),
                                    available -> {
                                        setFileCardLabel(fileCard, artifact, available);
                                        fileCard.setEnabled(available);
                                    });
                            } else {
                                artifactThumbnails.clear(fileCard);
                            }
                        }
                        LinearLayout mediaCard = mediaCards.get(id);
                        if (mediaCard != null) {
                            JSONObject artifact = mediaFromToolOutput(part);
                            String path = artifact == null ? "" : artifact.optString("path");
                            String type = artifact == null ? "" : artifact.optString("type");
                            File file = path.isEmpty() ? null : displayFile(path);
                            boolean available = file != null;
                            mediaCard.setVisibility(available ? VISIBLE : GONE);
                            if (available && !file.getPath().equals(mediaCard.getTag())) {
                                mediaCard.setTag(file.getPath());
                                showAgentMediaCard(mediaCard, file, type,
                                    artifact.optString("caption"), part);
                            }
                            if (available && part.optString("tool").equals("agent_send_media")) {
                                view.setVisibility(GONE);
                                if (detail != null) detail.setVisibility(GONE);
                            }
                        }
                    }
                }
            updateTime();
            bindRemoteImages();
            if (!outgoing) updateImagePartSpacing();
        }
        private boolean isImagePartView(View view) {
            if (view instanceof RemoteImageCard) return true;
            if (!(view instanceof ViewGroup)) return false;
            ViewGroup group = (ViewGroup) view;
            return group.getChildCount() > 0 && group.getChildAt(0) instanceof MaiImageMessageRow;
        }
        private void updateImagePartSpacing() {
            // AIMessageRow on iOS uses one 14pt outer gap. Keep that space
            // outside the fitted image, and fill only what a preceding text's
            // existing bottom margin does not already provide.
            int gap = dp(14);
            View previous = null;
            boolean previousImage = false;
            for (int index = 0; index < getChildCount(); index++) {
                View child = getChildAt(index);
                if (child.getVisibility() == GONE) continue;
                boolean image = isImagePartView(child);
                LayoutParams layout = (LayoutParams) child.getLayoutParams();
                if (image) {
                    int top = previous == null || previousImage ? 0
                        : Math.max(0, gap - ((LayoutParams) previous.getLayoutParams()).bottomMargin);
                    if (layout.topMargin != top) {
                        layout.topMargin = top;
                        child.setLayoutParams(layout);
                    }
                } else if (mediaCards.containsValue(child)
                        && (layout.topMargin != 0 || layout.bottomMargin != dp(12))) {
                    // Rebinding an image artifact as other media restores the
                    // ordinary media block margins rather than retaining a gap.
                    layout.topMargin = 0;
                    layout.bottomMargin = dp(12);
                    child.setLayoutParams(layout);
                }
                if (previousImage) {
                    LayoutParams before = (LayoutParams) previous.getLayoutParams();
                    int bottom = Math.max(0, gap - layout.topMargin);
                    if (before.bottomMargin != bottom) {
                        before.bottomMargin = bottom;
                        previous.setLayoutParams(before);
                    }
                }
                previous = child;
                previousImage = image;
            }
            if (previousImage) {
                LayoutParams last = (LayoutParams) previous.getLayoutParams();
                if (last.bottomMargin != 0) {
                    last.bottomMargin = 0;
                    previous.setLayoutParams(last);
                }
            }
        }
        private void bindRemoteImages() {
            JSONArray values = message == null ? null : message.optJSONArray("parts");
            if (values == null || state == null) return;
            for (int i = 0; i < values.length(); i++) {
                JSONObject part = values.optJSONObject(i);
                RemoteImageCard card = part == null ? null : remoteImageCards.get(part.optString("id"));
                if (card != null) bindRemoteImage(card, state, message.optString("id"), part);
            }
        }
        private JSONObject currentToolPart(String id) {
            JSONArray values = message == null ? null : message.optJSONArray("parts");
            if (values != null) for (int i = 0; i < values.length(); i++) {
                JSONObject part = values.optJSONObject(i);
                if (part != null && id.equals(part.optString("id"))) return part;
            }
            return null;
        }
        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            super.onMeasure(widthMeasureSpec, heightMeasureSpec);
            if (message == null) {
                int viewport = list.getHeight() - list.getPaddingTop() - list.getPaddingBottom();
                if (viewport > getMeasuredHeight())
                    setMeasuredDimension(getMeasuredWidth(), viewport);
            }
        }
        private void addInlineMediaCards(JSONArray items) {
            if (items == null) return;
            for (int i = 0; i < items.length(); i++) {
                JSONObject item = items.optJSONObject(i);
                if (item == null) continue;
                String path = item.optString("path");
                String kind = item.optString("kind");
                if (path.isEmpty()) continue;
                File file = displayFile(path);
                if (file == null) continue;
                if (kind.equals("audio")) {
                    LinearLayout audio = column();
                    audio.setTag(path);
                    showAgentMediaCard(audio, file, "audio", "");
                    LayoutParams layout = matchWrap();
                    layout.bottomMargin = dp(8);
                    addView(audio, layout);
                } else if (kind.equals("video")) {
                    LinearLayout video = column();
                    video.setTag(file.getPath());
                    showAgentMediaCard(video, file, "video", "");
                    LayoutParams layout = matchWrap();
                    layout.bottomMargin = dp(8);
                    addView(video, layout);
                }
            }
        }
        void updateTime() {
            if (status == null || message == null)
                return;
            long done = message.optLong("completed"), start = message.optLong("created");
            AIAssistantController.ModelRetry retry = controller.modelRetry(state);
            boolean showRetry = retry != null && owner.equals(messageOwner(state))
                && state.retryMessageId.equals(message.optString("id"))
                && message.optBoolean("active") && !message.optBoolean("questionProjection")
                && !message.optBoolean("fragmentContinues");
            String value = showRetry ? retry.text() : message.optBoolean("active")
                    ? "正在思考 · " + Math.max(0, (System.currentTimeMillis() - start) / 1000) + " 秒"
                    : done == 0 ? "已中断 · 复制"
                                : "用时 " + Math.max(0, (done - start) / 1000) + " 秒 · 复制";
            if (!value.contentEquals(status.getText())) status.setText(value);
            status.setContentDescription(value);
        }
    }
    // 只改变绘制样式；底层文字和可访问描述仍保留原状态/工具名，不影响复制或分组。
    private CharSequence toolDisclosureText(String value) {
        return ToolCallPresentation.disclosureText(value);
    }
    private CharSequence toolCardText(String value, String status, String state) {
        return ToolCallPresentation.cardText(activity, value, status, state);
    }
    private String toolStatus(String state) {
        return state.equals("completed") ? "已完成"
            : state.equals("canceled")   ? "已取消"
            : state.equals("error")      ? "失败"
            : state.equals("pending")    ? "等待授权"
                                         : "正在运行";
    }
    // 使用本次快照更新状态，不持有上一次 JSONObject；空正文也是后续流式正文的边界。
    static Map<String, JSONArray> adjacentToolRuns(JSONArray parts) {
        Map<String, JSONArray> result = new LinkedHashMap<>();
        JSONArray run = null;
        if (parts == null) return result;
        for (int index = 0; index < parts.length(); index++) {
            JSONObject part = parts.optJSONObject(index);
            if (part == null || !part.optString("kind").equals("tool") ||
                mediaFromToolOutput(part) != null || fileFromToolOutput(part) != null) {
                run = null;
                continue;
            }
            if (run == null) {
                run = new JSONArray();
                result.put(part.optString("id"), run);
            }
            run.put(part);
        }
        return result;
    }

    static String toolGroupTitle(JSONArray parts) {
        if (parts == null) return "";
        int count = 0;
        boolean running = false, pending = false, failed = false;
        boolean canceled = false, allCanceled = true;
        Map<String, Integer> names = new LinkedHashMap<>();
        for (int i = 0; i < parts.length(); i++) {
            JSONObject part = parts.optJSONObject(i);
            if (part == null || !part.optString("kind").equals("tool") ||
                mediaFromToolOutput(part) != null || fileFromToolOutput(part) != null) continue;
            count++;
            String name = part.optString("tool", "工具");
            names.put(name, names.getOrDefault(name, 0) + 1);
            String state = part.optString("state");
            running |= state.equals("running");
            pending |= state.equals("pending");
            failed |= state.equals("error");
            canceled |= state.equals("canceled");
            allCanceled &= state.equals("canceled");
        }
        if (count == 0) return "";
        String status = running ? "运行中" : pending ? "等待授权" : failed ? "有失败"
            : allCanceled ? "已取消" : canceled ? "部分取消" : "已完成";
        StringBuilder title = new StringBuilder("工具调用 ").append(count).append(" 次，").append(status);
        for (Map.Entry<String, Integer> name : names.entrySet())
            title.append(" · ").append(name.getKey()).append(" ×").append(name.getValue());
        return title.toString();
    }
    private String seedanceToolStage(JSONObject part) {
        if (!part.optString("tool").equals("seedance_video")) return null;
        JSONObject input;
        JSONObject output;
        try { input = toolJson.read(part.optString("input", "{}")); }
        catch (Exception ignored) { input = new JSONObject(); }
        try { output = toolJson.read(part.optString("output", "{}")); }
        catch (Exception ignored) { output = new JSONObject(); }
        if (part.optString("state").equals("error")) return "人物替换 · 当前阶段失败";
        String action = input.optString("action");
        if (action.equals("prepare")) {
            if (part.optString("state").equals("running"))
                return "人物替换 · 正在准备素材";
            if (output.optString("status").equals("processing"))
                return "人物替换 · 素材处理中";
            if (output.optString("status").equals("ready"))
                return "人物替换 · 素材已 Active";
        }
        if (action.equals("delegate") || action.equals("revise")) {
            if (part.optString("state").equals("pending"))
                return "人物替换 · 等待付费确认";
            String status = output.optString("status");
            if (status.equals("queued")) return "人物替换 · 云端排队中";
            if (status.equals("running")) return "人物替换 · 云端生成中";
            if (status.equals("succeeded")) return "人物替换 · 已完成";
            return "人物替换 · 正在提交";
        }
        if (action.equals("continue")) {
            String status = output.optString("status");
            if (status.equals("queued")) return "人物替换 · 云端排队中";
            if (status.equals("running")) return "人物替换 · 云端生成中";
            if (status.equals("succeeded")) return "人物替换 · 已完成";
        }
        return null;
    }
    static String pdfPathFromToolOutput(JSONObject part) {
        if (!part.optString("tool").equals("generate_pdf")
            || !part.optString("state").equals("completed")) return null;
        String output = part.optString("output");
        try {
            JSONObject artifact = toolJson.read(output);
            String path = artifact.optString("path");
            if (artifact.optString("mime_type").equals("application/pdf")
                && path.toLowerCase(Locale.ROOT).endsWith(".pdf")) return path;
        } catch (org.json.JSONException ignored) { }
        int end = output.lastIndexOf(" (");
        if (output.startsWith("Created ") && output.endsWith(" bytes).") && end > 8) {
            String path = output.substring(8, end);
            if (path.toLowerCase(Locale.ROOT).endsWith(".pdf")) return path;
        }
        return null;
    }
    static String diagnosticPathFromToolOutput(JSONObject part) {
        if (!part.optString("tool").equals("mobile_export_diagnostics")
            || !part.optString("state").equals("completed")) return null;
        try {
            JSONObject artifact = toolJson.read(part.optString("output"));
            String path = artifact.optString("path");
            if (artifact.optString("mime_type").equals("text/plain")
                && path.equals(new File(path).getName())
                && path.startsWith("maichat-diagnostics-")
                && path.toLowerCase(Locale.ROOT).endsWith(".txt")
                && artifact.optLong("bytes") > 0
                && artifact.optLong("bytes") <= 20L * 1024 * 1024) return path;
        } catch (org.json.JSONException ignored) { }
        return null;
    }
    private void shareDiagnosticFile(File file) {
        Uri uri = FileProvider.getUriForFile(activity,
            activity.getPackageName() + ".files", file);
        Intent share = new Intent(Intent.ACTION_SEND);
        share.setType("text/plain");
        share.putExtra(Intent.EXTRA_STREAM, uri);
        share.setClipData(ClipData.newUri(activity.getContentResolver(),
            "MaiChat diagnostic log", uri));
        share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        activity.startActivity(Intent.createChooser(share, "分享 MaiChat 排障日志"));
    }
    static JSONObject mediaFromToolOutput(JSONObject part) {
        if (!part.optString("tool").equals("agent_send_media")
            || !part.optString("state").equals("completed")) return null;
        try {
            JSONObject artifact = toolJson.read(part.optString("output"));
            String type = artifact.optString("type");
            if (artifact.optString("delivery").equals("current_ai_session")
                && !artifact.optString("path").isEmpty()
                && (type.equals("image") || type.equals("video") || type.equals("audio"))
                && artifact.optString("mime_type").startsWith(type + "/")) return artifact;
        } catch (org.json.JSONException ignored) { }
        return null;
    }

    static JSONObject fileFromToolOutput(JSONObject part) {
        if (!part.optString("tool").equals("agent_send_file") ||
            !part.optString("state").equals("completed")) return null;
        try {
            JSONObject artifact = toolJson.read(part.optString("output"));
            // 七个契约字段须保留原生类型，不能把畸形历史输出强转为文件路径或说明。
            // 附加字段不参与本地文件授权；实际访问仍在点击时重新解析当前工作区。
            for (String field : new String[]{"delivery", "type", "path", "name", "mime_type", "caption"})
                if (!(artifact.opt(field) instanceof String)) return null;
            String path = artifact.getString("path");
            Object rawBytes = artifact.opt("bytes");
            if (!artifact.optString("delivery").equals("current_ai_session") ||
                !artifact.optString("type").equals("file") || path.isEmpty() ||
                // Core 返回通用相对路径，检查不能依赖运行 JVM 的 Windows/Android 差异。
                path.startsWith("/") || path.indexOf('\\') >= 0 || path.matches("[A-Za-z]:/.*") ||
                new File(path).isAbsolute() || path.indexOf(0) >= 0 ||
                !new File(path).getName().equals(artifact.optString("name")) ||
                artifact.optString("mime_type").isEmpty() ||
                (!(rawBytes instanceof Integer) && !(rawBytes instanceof Long))) return null;
            for (String component : path.split("/")) if (component.equals("..")) return null;
            Number bytes = (Number) rawBytes;
            if (bytes.longValue() <= 0 || bytes.longValue() > 512L * 1024 * 1024) return null;
            return artifact;
        } catch (org.json.JSONException ignored) { return null; }
    }

    private File validatedAgentFile(JSONObject artifact) {
        try {
            File file = controller.workspaceMediaForHost(artifact.optString("path"));
            if (!file.getName().equals(artifact.optString("name")) ||
                file.length() != artifact.optLong("bytes")) return null;
            return file;
        } catch (Exception failure) { return null; }
    }
    private void setFileCardLabel(Button card, JSONObject artifact, boolean available) {
        String caption = artifact.optString("caption");
        String action = MarkdownPreviewDialog.isMarkdown(artifact.optString("mime_type"), artifact.optString("name"))
            ? " · 查看或分享" : " · 查看或保存";
        card.setText(artifact.optString("name") + "\n" + android.text.format.Formatter.formatFileSize(
            activity, artifact.optLong("bytes")) + (available ? action : " · 文件已移动或不可用")
            + (caption.isEmpty() ? "" : "\n" + caption));
    }
    private List<MainActivity.GalleryItem> mediaPlaylist() {
        List<MainActivity.GalleryItem> result = new ArrayList<>();
        if (state == null) return result;
        Set<String> seen = new HashSet<>();
        JSONArray all = state.data.optJSONArray("messages");
        if (all == null) return result;
        // 与会话里的气泡顺序一致：用户附件、正文媒体、Agent 交付的媒体。
        for (int i = 0; i < all.length(); i++) {
            JSONObject message = all.optJSONObject(i);
            if (message == null) continue;
            JSONArray parts = message.optJSONArray("parts");
            boolean outgoing = message.optString("role").equals("user");
            if (outgoing && parts != null) {
                for (int j = 0; j < parts.length(); j++) {
                    JSONObject part = parts.optJSONObject(j);
                    if (part != null && (part.optString("kind").equals("image")
                        || part.optString("kind").equals("video")))
                        addPlayableMedia(result, seen, part.optString("path"),
                            part.optString("kind").equals("video"));
                }
            }
            JSONArray inline = message.optJSONArray("inline_media");
            if (inline != null) {
                for (int j = 0; j < inline.length(); j++) {
                    JSONObject item = inline.optJSONObject(j);
                    if (item != null && (item.optString("kind").equals("image")
                        || item.optString("kind").equals("video")))
                        addPlayableMedia(result, seen, item.optString("path"),
                            item.optString("kind").equals("video"));
                }
            }
            if (!outgoing && parts != null) {
                for (int j = 0; j < parts.length(); j++) {
                    JSONObject part = parts.optJSONObject(j);
                    if (part == null) continue;
                    JSONObject artifact = mediaFromToolOutput(part);
                    if (artifact != null && (artifact.optString("type").equals("image")
                        || artifact.optString("type").equals("video")))
                        addPlayableMedia(result, seen, artifact.optString("path"),
                            artifact.optString("type").equals("video"));
                }
            }
        }
        return result;
    }

    private void addPlayableMedia(List<MainActivity.GalleryItem> result, Set<String> seen,
                                  String path, boolean video) {
        File file = controller.workspaceFile(path);
        if (file != null && file.isFile()
            && seen.add(video + "\0" + file.getAbsolutePath()))
            result.add(new MainActivity.GalleryItem(file.getAbsolutePath(), video));
    }

    private boolean isRemoteImagePart(JSONObject part) {
        return part != null && part.optString("kind").equals("image")
            && (part.has("remoteImage") || state != null && state.remoteSession != null
                && part.optString("attachment_id").isEmpty());
    }
    private void refreshVisibleRemoteImages() {
        // 在线状态和重新发布进度不一定改变消息指纹；仅刷新现有图片卡，不改列表位置或草稿。
        for (int i = 0; i < list.getChildCount(); i++) {
            View row = list.getChildAt(i);
            if (row instanceof MessageRow) ((MessageRow) row).bindRemoteImages();
        }
    }
    private final class RemoteImageCard extends LinearLayout {
        String signature = "", rendered = "";
        RemoteImageCard() { super(activity); setOrientation(VERTICAL); setContentDescription("会话图片"); }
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
    private void bindRemoteImage(RemoteImageCard card, AIAssistantController.State owner,
                                 String messageID, JSONObject part) {
        String scope = remoteImageScope(owner);
        String signature = new JSONArray().put(scope).put(messageID).put(part.optString("id"))
            .put(part.optJSONObject("remoteImage")).toString();
        String publicationKey = remoteImagePublicationKey(scope, messageID, part);
        card.signature = signature;
        String cached = controller.cachedRemoteImagePath(owner, messageID, part);
        if (cached != null && !cached.isEmpty() && !remoteImageDecodeFailures.contains(signature)) {
            showRemoteImageFile(card, owner, messageID, part, scope, signature, new File(cached));
            return;
        }
        String failure = remoteImagePublicationErrors.get(publicationKey);
        if (failure == null) failure = remoteImageErrors.get(signature);
        if (remoteImagePublications.contains(publicationKey) || failure != null) {
            showRemoteImagePublicationState(card, owner, messageID, part, scope, signature,
                failure == null ? "正在加载图片…" : failure);
            return;
        }
        JSONObject metadata = part.optJSONObject("remoteImage");
        String status = metadata == null ? "" : metadata.optString("state");
        boolean expired = status.equals("expired");
        String label = status.equals("pending") ? "图片同步中…" : expired ? "图片已过期，未保留本地副本"
            : status.equals("failed") ? "图片同步失败" : status.equals("ready") ? "正在加载图片…" : "图片尚未同步到这台设备";
        if (status.equals("ready")) showRemoteImageState(card, signature, label, null);
        else showRemoteImagePublicationState(card, owner, messageID, part, scope, signature, label);
        // 自动读取只查已有回执；非ready状态仅探测完整本地缓存，不下载/续期。
        if ((status.equals("ready") || expired || status.equals("pending") || status.equals("failed"))
                && requestedRemoteImages.add(signature))
            startRemoteImage(card, owner, messageID, part, scope, signature);
    }
    private void startRemoteImage(RemoteImageCard card, AIAssistantController.State owner,
                                  String messageID, JSONObject part, String scope, String signature) {
        if (!scope.equals(remoteImageScope(state)) || !signature.equals(card.signature)) return;
        remoteImageErrors.remove(signature);
        requestedRemoteImages.add(signature);
        boolean expired = part.optJSONObject("remoteImage") != null
            && part.optJSONObject("remoteImage").optString("state").equals("expired");
        if (part.optJSONObject("remoteImage") != null
                && part.optJSONObject("remoteImage").optString("state").equals("ready"))
            showRemoteImageState(card, signature, "正在加载图片…", null);
        controller.loadRemoteImage(owner, messageID, part, (file, error) -> {
            if (!scope.equals(remoteImageScope(state))) return;
            String failure = expired ? "图片已过期，未保留本地副本"
                : error == null || error.isEmpty() ? "图片加载失败，请重试" : error;
            if (file == null) remoteImageErrors.put(signature, failure);
            if (signature.equals(card.signature)) {
                if (file != null) showRemoteImageFile(card, owner, messageID, part, scope, signature, file);
                else showRemoteImagePublicationState(card, owner, messageID, part, scope, signature, failure);
            }
            refreshVisibleRemoteImages();
        });
    }
    private void showRemoteImagePublicationState(RemoteImageCard card, AIAssistantController.State owner,
            String messageID, JSONObject part, String scope, String signature, String label) {
        boolean online = owner.remoteSession != null && owner.remoteSession.optBoolean("online");
        boolean pending = remoteImagePublications.contains(remoteImagePublicationKey(scope, messageID, part));
        showRemoteImageState(card, signature, pending ? "正在加载图片…" : label,
            () -> requestRemoteImagePublication(card, owner, messageID, part, scope, signature),
            online && !pending, "");
    }
    private void requestRemoteImagePublication(RemoteImageCard card, AIAssistantController.State owner,
            String messageID, JSONObject part, String scope, String signature) {
        if (!scope.equals(remoteImageScope(state)) || !signature.equals(card.signature)
                || state.remoteSession == null || !state.remoteSession.optBoolean("online")) return;
        String key = remoteImagePublicationKey(scope, messageID, part);
        if (!remoteImagePublications.add(key)) return;
        remoteImageErrors.remove(signature); remoteImageDecodeFailures.remove(signature);
        remoteImagePublicationErrors.remove(key);
        showRemoteImagePublicationState(card, owner, messageID, part, scope, signature, "正在加载图片…");
        refreshVisibleRemoteImages();
        // 只交原消息/片段身份；不从文件名、路径或URL推断请求，也不启动模型或扫描历史。
        controller.requestRemoteImagePublication(owner, messageID, part, (file, error) -> {
            remoteImagePublications.remove(key);
            if (!scope.equals(remoteImageScope(state))) return;
            String failure = error == null || error.isEmpty() ? "图片加载失败，请重试" : error;
            if (file == null) remoteImagePublicationErrors.put(key, failure);
            if (signature.equals(card.signature)) {
                if (file != null) showRemoteImageFile(card, owner, messageID, part, scope, signature, file);
                else showRemoteImagePublicationState(card, owner, messageID, part, scope, signature, failure);
            }
            // 新回执可能已经发布并更换了签名；错误和在途状态按逻辑图片关联，缩略图沿当前回执绑定。
            refreshVisibleRemoteImages();
        });
    }
    private void showRemoteImageState(RemoteImageCard card, String signature, String label, Runnable retry) {
        showRemoteImageState(card, signature, label, retry, true, "");
    }
    private void showRemoteImageState(RemoteImageCard card, String signature, String label, Runnable retry,
                                      boolean requestEnabled, String disabledReason) {
        String rendered = signature + label + (retry != null) + requestEnabled + disabledReason;
        if (rendered.equals(card.rendered)) return;
        card.rendered = rendered;
        card.removeAllViews();
        TextView status = text(label, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        status.setPadding(0, dp(12), 0, dp(12));
        card.addView(status, matchWrap());
        if (!disabledReason.isEmpty()) card.addView(text(disabledReason,
            MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY), matchWrap());
        // Keep recovery on the image placeholder, without exposing the source
        // device/publication mechanism as another conversation button.
        card.setOnClickListener(retry != null && requestEnabled ? v -> retry.run() : null);
        card.setClickable(retry != null && requestEnabled);
    }
    private void showRemoteImageFile(RemoteImageCard card, AIAssistantController.State owner,
                                     String messageID, JSONObject part, String scope, String signature, File file) {
        String rendered = signature + "|file|" + file.getAbsolutePath();
        if (rendered.equals(card.rendered)) return;
        card.rendered = rendered;
        card.setOnClickListener(null);
        card.setClickable(false);
        showAgentMediaCard(card, file, "image", "", null, () -> {
            if (!scope.equals(remoteImageScope(state)) || !signature.equals(card.signature)) return;
            String failure = "图片无法显示，请重试";
            remoteImageDecodeFailures.add(signature);
            remoteImageErrors.put(signature, failure);
            showRemoteImagePublicationState(card, owner, messageID, part, scope, signature, failure);
        });
    }

    static int[] videoCardSize(int width, int height) {
        if (width <= 0 || height <= 0) return new int[] {280, 181};
        double scale = Math.min(280.0 / width, 320.0 / height);
        return new int[] {Math.max(1, (int) Math.round(width * scale)),
            Math.max(1, (int) Math.round(height * scale))};
    }

    // 根据文件类型在当前消息位置展示可点击的媒体卡片和实际缩略图。
    // 预览资源就绪后更新该卡片，不用文件名文本代替视频或图片内容。
    private void showAgentMediaCard(LinearLayout container, File file, String type,
                                    String caption) {
        showAgentMediaCard(container, file, type, caption, null);
    }
    private void showAgentMediaCard(LinearLayout container, File file, String type,
                                    String caption, JSONObject completedPart) {
        showAgentMediaCard(container, file, type, caption, completedPart, null);
    }
    private void showAgentMediaCard(LinearLayout container, File file, String type,
                                    String caption, JSONObject completedPart, Runnable imageFailure) {
        container.removeAllViews();
        if (type.equals("image") || type.equals("video")) {
            boolean video = type.equals("video");
            int[] initialSize = video ? videoCardSize(0, 0) : new int[] {220, 240};
            // Images share the existing bounds-aware thumbnail row with IM:
            // reserve the decoded aspect-ratio height, including narrow parents,
            // rather than centering a landscape image in a fixed 240dp frame.
            ViewGroup preview = video ? new FrameLayout(activity) : new MaiImageMessageRow(activity);
            if (video) {
                preview.setContentDescription("播放视频 " + file.getName());
                android.graphics.drawable.GradientDrawable background =
                    new android.graphics.drawable.GradientDrawable(
                        android.graphics.drawable.GradientDrawable.Orientation.TL_BR,
                        new int[] {Color.rgb(38, 38, 38), Color.rgb(82, 82, 82)});
                background.setCornerRadius(dp(10));
                preview.setBackground(background);
                preview.setClipToOutline(true);
            }
            ImageView cover = video ? new ImageView(activity)
                : new MaiImageThumbnailView(activity, initialSize[0], initialSize[1]);
            cover.setScaleType(ImageView.ScaleType.FIT_CENTER);
            cover.setClipToOutline(false);
            if (video) preview.addView(cover, new FrameLayout.LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
            else preview.addView(cover, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
            MessageImageLoader.load(file.getAbsolutePath(),
                video ? dp(280) : dp(220), video ? dp(320) : dp(240), cover,
                () -> {
                    cover.setContentDescription("媒体无法显示");
                    if (imageFailure != null) imageFailure.run();
                });
            if (video) {
                TextView play = text("▶", MaiChatTypographyTokens.Role.TITLE, Color.WHITE);
                play.setGravity(Gravity.CENTER);
                play.setBackground(MaiChatTheme.rounded(Color.argb(190, 0, 0, 0), 26, activity));
                FrameLayout.LayoutParams playLayout = new FrameLayout.LayoutParams(dp(52), dp(52));
                playLayout.gravity = Gravity.CENTER;
                preview.addView(play, playLayout);
                TextView name = text(file.getName(), MaiChatTypographyTokens.Role.METADATA, Color.WHITE);
                name.setSingleLine(true);
                name.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
                name.setTypeface(MaiChatTypography.semibold());
                name.setPadding(dp(7), dp(4), dp(7), dp(4));
                name.setBackground(MaiChatTheme.rounded(Color.argb(150, 0, 0, 0), 6, activity));
                FrameLayout.LayoutParams nameLayout = new FrameLayout.LayoutParams(
                    LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT, Gravity.LEFT | Gravity.TOP);
                nameLayout.setMargins(dp(8), dp(8), dp(8), 0);
                preview.addView(name, nameLayout);
                name.setMaxWidth(dp(Math.max(1, initialSize[0] - 16)));
                TextView duration = text("0:00", MaiChatTypographyTokens.Role.METADATA, Color.WHITE);
                duration.setPadding(dp(5), dp(2), dp(5), dp(2));
                duration.setBackground(MaiChatTheme.rounded(Color.argb(180, 0, 0, 0), 8, activity));
                FrameLayout.LayoutParams durationLayout =
                    new FrameLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
                durationLayout.gravity = Gravity.RIGHT | Gravity.BOTTOM;
                durationLayout.setMargins(0, 0, dp(8), dp(8));
                preview.addView(duration, durationLayout);
                new Thread(() -> {
                    MediaMetadataRetriever metadata = new MediaMetadataRetriever();
                    try {
                        metadata.setDataSource(file.getAbsolutePath());
                        long ms = Long.parseLong(metadata.extractMetadata(
                            MediaMetadataRetriever.METADATA_KEY_DURATION));
                        String widthText = metadata.extractMetadata(
                            MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH);
                        String heightText = metadata.extractMetadata(
                            MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT);
                        String rotationText = metadata.extractMetadata(
                            MediaMetadataRetriever.METADATA_KEY_VIDEO_ROTATION);
                        int width = widthText == null ? 0 : Integer.parseInt(widthText);
                        int height = heightText == null ? 0 : Integer.parseInt(heightText);
                        int rotation = rotationText == null ? 0 : Integer.parseInt(rotationText);
                        if (rotation == 90 || rotation == 270) {
                            int swap = width; width = height; height = swap;
                        }
                        int[] size = videoCardSize(width, height);
                        activity.runOnUiThread(() -> {
                            if (file.getPath().equals(container.getTag())) {
                                duration.setText(String.format(Locale.ROOT, "%d:%02d",
                                    ms / 60000, (ms / 1000) % 60));
                                preview.setLayoutParams(new LayoutParams(dp(size[0]), dp(size[1])));
                                name.setMaxWidth(dp(Math.max(1, size[0] - 16)));
                            }
                        });
                    } catch (Exception ignored) { }
                    finally { try { metadata.release(); } catch (Exception ignored) { } }
                }, "agent-video-metadata").start();
                preview.setOnClickListener(view -> {
                    if (!file.isFile()) {
                        Toast.makeText(activity, "文件已被移动或删除", Toast.LENGTH_SHORT).show();
                        return;
                    }
                    if (activity instanceof MainActivity)
                        ((MainActivity) activity).openAgentMedia(
                            file.getAbsolutePath(), true, mediaPlaylist());
                });
            } else {
                preview.setOnClickListener(view -> {
                    // 传实际图像层而非带标题/操作的卡片，供全屏浮层取得内容和来源坐标。
                    if (activity instanceof MainActivity)
                        ((MainActivity) activity).openAgentMedia(
                            file.getAbsolutePath(), false, mediaPlaylist(), cover);
                });
            }
            container.addView(preview, new LayoutParams(
                video ? dp(initialSize[0]) : LayoutParams.WRAP_CONTENT,
                video ? dp(initialSize[1]) : LayoutParams.WRAP_CONTENT));
            preview.setOnLongClickListener(view -> {
                showAgentMediaMenu(view, file, type); return true;
            });
        } else if (type.equals("audio")) {
            LinearLayout audio = row();
            audio.setGravity(Gravity.CENTER_VERTICAL);
            audio.setPadding(dp(10), dp(10), dp(10), dp(10));
            audio.setBackground(MaiChatTheme.rounded(MaiChatTheme.PAGE, 12, activity));
            audio.setContentDescription("播放音频");
            ImageButton play = new ImageButton(activity);
            play.setImageResource(android.R.drawable.ic_media_play);
            play.setImageTintList(android.content.res.ColorStateList.valueOf(MaiChatTheme.ACCENT));
            play.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 19, activity));
            play.setPadding(dp(10), dp(10), dp(10), dp(10));
            audio.addView(play, new LayoutParams(dp(38), dp(38)));
            LinearLayout labels = column();
            labels.setPadding(dp(12), 0, 0, 0);
            TextView name = text(file.getName(), MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
            name.setSingleLine(true);
            name.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
            labels.addView(name, matchWrap());
            TextView duration = text("0:00", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            labels.addView(duration, matchWrap());
            audio.addView(labels, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
            new Thread(() -> {
                MediaMetadataRetriever metadata = new MediaMetadataRetriever();
                try {
                    metadata.setDataSource(file.getAbsolutePath());
                    String value = metadata.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION);
                    long ms = value == null ? 0 : Long.parseLong(value);
                    activity.runOnUiThread(() -> {
                        if (audio.getParent() == container)
                            duration.setText(String.format(Locale.ROOT, "%d:%02d",
                                ms / 60000, (ms / 1000) % 60));
                    });
                } catch (Exception ignored) { }
                finally { try { metadata.release(); } catch (Exception ignored) { } }
            }, "agent-audio-metadata").start();
            final MediaPlayer[] playback = new MediaPlayer[1];
            final boolean[] ready = {false};
            audio.setOnClickListener(view -> {
                try {
                    if (playback[0] == null) {
                        MediaPlayer player = new MediaPlayer();
                        playback[0] = player;
                        player.setDataSource(file.getAbsolutePath());
                        player.setOnPreparedListener(prepared -> {
                            ready[0] = true;
                            prepared.start();
                            play.setImageResource(android.R.drawable.ic_media_pause);
                            audio.setContentDescription("暂停音频");
                        });
                        player.setOnCompletionListener(done -> {
                            play.setImageResource(android.R.drawable.ic_media_play);
                            audio.setContentDescription("播放音频");
                            done.seekTo(0);
                        });
                        player.prepareAsync();
                    } else if (!ready[0]) {
                        return;
                    } else if (playback[0].isPlaying()) {
                        playback[0].pause();
                        play.setImageResource(android.R.drawable.ic_media_play);
                        audio.setContentDescription("播放音频");
                    } else {
                        playback[0].start();
                        play.setImageResource(android.R.drawable.ic_media_pause);
                        audio.setContentDescription("暂停音频");
                    }
                } catch (Exception failure) {
                    duration.setText("音频无法播放");
                }
            });
            play.setOnClickListener(view -> audio.performClick());
            audio.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
                @Override public void onViewAttachedToWindow(View view) { }
                @Override public void onViewDetachedFromWindow(View view) {
                    if (playback[0] != null) {
                        playback[0].release(); playback[0] = null; ready[0] = false;
                    }
                }
            });
            audio.setOnLongClickListener(view -> {
                showAgentMediaMenu(view, file, type); return true;
            });
            container.addView(audio, new LayoutParams(dp(240), LayoutParams.WRAP_CONTENT));
        }
        if (!caption.isEmpty()) {
            TextView description = MaiChatTypography.body(activity);
            description.setText(caption);
            LayoutParams descriptionLayout = matchWrap();
            if (type.equals("image")) descriptionLayout.topMargin = dp(8);
            container.addView(description, descriptionLayout);
        }
        if (type.equals("video") && completedPart != null && videoCircleAvailable &&
            MaiVideoCircle.inspectCard(completedPart).ok()) {
            Button publish = button("发布到视频圈", "将这条 AI 生成视频提交审核",
                view -> MaiVideoCircleDialog.confirmPublish(activity, videoCircle,
                    completedPart, file));
            publish.setTextColor(MaiChatTheme.ACCENT);
            publish.setBackground(MaiChatTheme.bordered(
                MaiChatTheme.ACCENT_SOFT, MaiChatTheme.BORDER, 10, activity));
            LayoutParams publishLayout = new LayoutParams(
                LayoutParams.WRAP_CONTENT, dp(38));
            publishLayout.topMargin = dp(8);
            container.addView(publish, publishLayout);
        }
        if (type.equals("video") && completedPart != null && file != null &&
            activity instanceof MainActivity) {
            String cloudAccount = MaiChatAuthClient.shared(activity).accountId();
            Button saveCloud = button("保存到我的云盘", "将这段视频私密保存到自己的云盘",
                view -> ((MainActivity) activity).showCloudSave(file));
            saveCloud.setTextColor(MaiChatTheme.ACCENT);
            saveCloud.setBackground(MaiChatTheme.bordered(
                MaiChatTheme.ACCENT_SOFT, MaiChatTheme.BORDER, 10, activity));
            LayoutParams cloudLayout = new LayoutParams(LayoutParams.WRAP_CONTENT, dp(38));
            cloudLayout.topMargin = dp(8);
            container.addView(saveCloud, cloudLayout);
            int cloudState = MaiCloudDrive.availability(cloudAccount);
            saveCloud.setVisibility(cloudState == MaiCloudDrive.GATE_AVAILABLE ||
                cloudState == MaiCloudDrive.GATE_RETRY ? VISIBLE : GONE);
            MaiCloudDrive.probe(activity, available -> {
                if (!cloudAccount.equals(MaiChatAuthClient.shared(activity).accountId())) return;
                saveCloud.setVisibility(available == MaiCloudDrive.GATE_AVAILABLE ||
                    available == MaiCloudDrive.GATE_RETRY ? VISIBLE : GONE);
            });
        }
    }
    private void showAgentMediaMenu(View anchor, File file, String type) {
        PopupMenu menu = new PopupMenu(activity, anchor);
        if (!type.equals("audio")) menu.getMenu().add("保存到相册");
        menu.getMenu().add("转发或分享");
        menu.setOnMenuItemClickListener(item -> {
            if (item.getTitle().toString().equals("保存到相册")) saveAgentMedia(file, type);
            else shareAgentMedia(file, type);
            return true;
        });
        menu.show();
    }
    private void saveAgentMedia(File file, String type) {
        if (Build.VERSION.SDK_INT < 29) {
            Toast.makeText(activity, "请使用分享功能保存媒体", Toast.LENGTH_SHORT).show();
            return;
        }
        new Thread(() -> {
            Uri target = null;
            try {
                String mime = URLConnection.guessContentTypeFromName(file.getName());
                if (mime == null) mime = type + "/octet-stream";
                ContentValues values = new ContentValues();
                values.put(MediaStore.MediaColumns.DISPLAY_NAME, file.getName());
                values.put(MediaStore.MediaColumns.MIME_TYPE, mime);
                values.put(MediaStore.MediaColumns.RELATIVE_PATH,
                    (type.equals("image") ? Environment.DIRECTORY_PICTURES
                                          : Environment.DIRECTORY_MOVIES) + "/MaiChat");
                values.put(MediaStore.MediaColumns.IS_PENDING, 1);
                target = activity.getContentResolver().insert(type.equals("image")
                    ? MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
                    : MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), values);
                if (target == null) throw new IllegalStateException("Cannot create gallery entry");
                try (InputStream input = new FileInputStream(file);
                     OutputStream output = activity.getContentResolver().openOutputStream(target)) {
                    if (output == null) throw new IllegalStateException("Cannot write gallery entry");
                    byte[] buffer = new byte[64 * 1024];
                    int count;
                    while ((count = input.read(buffer)) != -1) output.write(buffer, 0, count);
                }
                values.clear(); values.put(MediaStore.MediaColumns.IS_PENDING, 0);
                activity.getContentResolver().update(target, values, null, null);
                activity.runOnUiThread(() -> Toast.makeText(activity, "已保存到相册",
                    Toast.LENGTH_SHORT).show());
            } catch (Exception failure) {
                if (target != null) activity.getContentResolver().delete(target, null, null);
                activity.runOnUiThread(() -> Toast.makeText(activity, "保存失败",
                    Toast.LENGTH_SHORT).show());
            }
        }, "agent-media-save").start();
    }
    private void shareAgentMedia(File file, String type) {
        new Thread(() -> {
            try {
                File shared = new File(activity.getCacheDir(),
                    UUID.randomUUID() + "-" + file.getName());
                Files.copy(file.toPath(), shared.toPath(), StandardCopyOption.REPLACE_EXISTING);
                Uri uri = FileProvider.getUriForFile(activity,
                    activity.getPackageName() + ".files", shared);
                String mime = URLConnection.guessContentTypeFromName(file.getName());
                Intent intent = new Intent(Intent.ACTION_SEND);
                intent.setType(mime == null ? type + "/*" : mime);
                intent.putExtra(Intent.EXTRA_STREAM, uri);
                intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                activity.runOnUiThread(() -> activity.startActivity(
                    Intent.createChooser(intent, "转发媒体")));
            } catch (Exception failure) {
                activity.runOnUiThread(() -> Toast.makeText(activity, "无法分享媒体",
                    Toast.LENGTH_SHORT).show());
            }
        }, "agent-media-share").start();
    }
    private int dp(int value) {
        return MaiChatTheme.dp(activity, value);
    }
    private ImageButton headerIcon(int drawable, String description, OnClickListener action) {
        ImageButton button = new ImageButton(activity);
        button.setImageResource(drawable);
        button.setColorFilter(MaiChatTheme.TEXT);
        button.setScaleType(ImageView.ScaleType.CENTER);
        button.setPadding(dp(10), dp(10), dp(10), dp(10));
        button.setBackground(MaiChatTheme.rounded(MaiChatTheme.GROUPED_PAGE, 12, activity));
        button.setContentDescription(description);
        button.setOnClickListener(action);
        return button;
    }
    private ImageButton circularIcon(int drawable, String description, boolean primary,
                                     OnClickListener action) {
        ImageButton button = new ImageButton(activity);
        button.setImageResource(drawable);
        button.setColorFilter(primary ? MaiChatTheme.ACCENT : MaiChatTheme.TEXT);
        button.setScaleType(ImageView.ScaleType.CENTER);
        button.setPadding(dp(10), dp(10), dp(10), dp(10));
        button.setBackground(primary
            ? MaiChatTheme.bordered(MaiChatTheme.ACCENT_SOFT, MaiChatTheme.BORDER, 22, activity)
            : MaiChatTheme.bordered(MaiChatTheme.PANEL, MaiChatTheme.BORDER, 22, activity));
        button.setContentDescription(description);
        button.setOnClickListener(action);
        return button;
    }
    private View attachmentAction(int drawable, String title, String description,
                                  OnClickListener action) {
        LinearLayout item = column();
        item.setGravity(Gravity.CENTER);
        item.setContentDescription(description);
        item.setBackground(MaiChatTheme.rounded(MaiChatTheme.PAGE, 12, activity));
        item.setOnClickListener(action);
        item.setClickable(true);
        item.setFocusable(true);
        ImageView icon = new ImageView(activity);
        icon.setImageResource(drawable);
        item.addView(icon, new LayoutParams(dp(24), dp(24)));
        TextView label = text(title, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.TEXT);
        label.setGravity(Gravity.CENTER);
        LayoutParams labelParams = matchWrap();
        labelParams.setMargins(0, dp(5), 0, 0);
        item.addView(label, labelParams);
        return item;
    }
    private View sessionDrawerRow(String title, String detail, boolean selected,
                                  OnClickListener action) {
        return sessionDrawerRow(title, detail, selected, action, null);
    }
    private View sessionDrawerRow(String title, String detail, boolean selected,
                                  OnClickListener action, OnClickListener delete) {
        LinearLayout row = column();
        row.setPadding(dp(14), dp(10), dp(14), dp(10));
        row.setBackground(MaiChatTheme.rounded(
            selected ? MaiChatTheme.ACCENT_SOFT : Color.TRANSPARENT, 10, activity));
        row.setOnClickListener(action);
        row.setClickable(true);
        row.setFocusable(true);
        LinearLayout top = row();
        // 会话名称与普通正文共用基准；选中状态由背景表达，避免另外覆盖字体字重。
        TextView heading = text(title, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        heading.setTypeface(MaiChatTypography.normal());
        heading.setSingleLine(true);
        heading.setEllipsize(android.text.TextUtils.TruncateAt.END);
        top.addView(heading, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
        if (delete != null) {
            ImageButton more = headerIcon(R.drawable.ic_ai_more, "删除“" + title + "”", delete);
            more.setBackgroundColor(Color.TRANSPARENT);
            top.addView(more, new LayoutParams(dp(36), dp(36)));
        }
        row.addView(top, matchWrap());
        if (!detail.isEmpty()) {
            TextView status = text(detail, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.ACCENT);
            LayoutParams statusParams = matchWrap();
            statusParams.setMargins(0, dp(3), 0, 0);
            row.addView(status, statusParams);
        }
        LayoutParams params = matchWrap();
        params.setMargins(0, dp(2), 0, dp(2));
        row.setLayoutParams(params);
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
        entryIcon.setImageResource("定时任务".equals(title) ? R.drawable.ic_ai_file : R.drawable.ic_ai_screen);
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
