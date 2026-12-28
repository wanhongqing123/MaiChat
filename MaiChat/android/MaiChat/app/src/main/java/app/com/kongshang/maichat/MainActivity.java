// 文件作用：Android 应用启动、账户与主导航；MainActivity 负责页面生命周期、事件分发和界面呈现，本文件给出其实现。
// 类型关系：MainActivity extends MaiChatBaseActivity implements RemoteIMSessionController.Listener；审阅时可据此追踪父类、接口或回调契约。
// 主要入口：GalleryItem、onCreate、onResume、onPause。
// 直接依赖：com.kongshang.maichat.tools.MaiChatHostTools；实现与这些接口协作。
package com.kongshang.maichat;

import com.kongshang.maichat.tools.MaiChatHostTools;
import com.kongshang.maichat.tools.MobileBrowserTools;
import com.kongshang.maichat.tools.MobileScreenCaptureService;
import com.google.zxing.BarcodeFormat;
import com.google.zxing.qrcode.QRCodeWriter;
import com.google.zxing.common.BitMatrix;

import android.annotation.SuppressLint;
import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentUris;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.content.res.ColorStateList;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.InsetDrawable;
import android.graphics.drawable.RippleDrawable;
import android.media.MediaScannerConnection;
import android.media.projection.MediaProjectionManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.MediaStore;
import android.text.Editable;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.Log;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.webkit.WebView;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.PopupWindow;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Space;
import android.widget.TextView;
import android.widget.Toast;

import androidx.core.content.FileProvider;
import androidx.core.app.NotificationCompat;
import androidx.core.app.NotificationManagerCompat;


import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.Date;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import java.util.function.Consumer;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

public final class MainActivity extends MaiChatBaseActivity implements RemoteIMSessionController.Listener {
    public interface SocialCredentialCallback {
        void onCredential(String provider, String credential);
        void onCancelled(String provider);
        void onFailure(String provider, String message);
    }

    public static final class GalleryItem {
        public final String path;
        public final boolean video;
        public GalleryItem(String path, boolean video) {
            this.path = path;
            this.video = video;
        }
    }
    private static final int REQUEST_PICK_IMAGE = 1001;
    private static final int REQUEST_RECORD_AUDIO = 1002;
    private static final int REQUEST_CAMERA_PERMISSION = 1003;
    private static final int REQUEST_TAKE_PHOTO = 1004;
    private static final int REQUEST_PICK_FILE = 1005;
    private static final int REQUEST_POST_NOTIFICATIONS = 1006;
    private static final int REQUEST_GALLERY_ACCESS = 1008;
    private static final int REQUEST_SAVE_VIDEO_PERMISSION = 1009;
    private static final int REQUEST_SAVE_IMAGE_PERMISSION = 1010;
    private static final int REQUEST_FRIEND_SCAN = 1011;
    private static final int REQUEST_SCREEN_SHARE = 1012;
    private static final int REQUEST_CLOUD_DRIVE_MEDIA = 1013;
    private static final int REQUEST_PICK_AVATAR = 1014;
    private final ChatChrome chatChrome = new ChatChrome(this);
    private StudioDialog studioDialog;
    private static final String TAG = "MaiChat.notify";
    private static final String MESSAGE_CHANNEL_ID = "maichat-new-messages";
    private static final String MESSAGE_GROUP_KEY = "maichat-private-messages";
    private static final String EXTRA_NOTIFICATION_GROUP = "notification-group-id";
    private static final String EXTRA_NOTIFICATION_OWNER = "notification-owner";
    private static final int PICK_GROUP_MEDIA = 1652;
    private String pickedGroup;
    private ChatRooms pickedRoute;
    private static final String EXTRA_NOTIFICATION_PEER = "notification-peer-user-id";

    private RemoteIMSessionController session;
    // 与普通设置共用表单；这里只保存无凭据请求状态，密码不进入 Agent 桥或持久化草稿。
    private final MaiAccountPasswordRequests passwordRequests = new MaiAccountPasswordRequests();
    private AlertDialog passwordDialog;
    private String passwordRequestId;
    private String passwordRequestIdentity;
    private Button pdfAcceptanceButton;
    private MaiChatHostTools maiChatHostTools;
    private Consumer<Boolean> pendingScreenShare;
    private RemoteIMMediaStore mediaStore;
    private AIAssistantPanel aiAssistant;
    private Dialog videoDialog;
    private final Map<Dialog, MaiCloudVod.Session> cloudPlayerStreams = new HashMap<>();
    private String cloudPlayerOwner = "";
    private final Map<Dialog, File> cloudImageFiles = new HashMap<>();
    private String cloudImageOwner = "";
    private MaiCloudDriveDialog cloudDriveDialog;
    private final MaiCloudDriveDirectory cloudDirectoryState = new MaiCloudDriveDirectory();
    private enum MePage { HOME, PROFILE, PREFERENCES, STORAGE, ABOUT, SETTINGS, ACCOUNT_DELETION, REPORTS }
    private MePage mePage = MePage.HOME;
    private MePage renderedMePage;
    private RemoteIMTab renderedPrimaryTab;
    private ScrollView conversationScroll;
    private TextView selfNameLabel, selfAccountLabel, selfConnectionLabel;
    private FrameLayout selfAvatarContainer;
    private View selfConnectionDot;
    private View selfAvatarRow;
    private ProgressBar selfAvatarProgress;
    private String pendingAvatarIdentity, avatarCropIdentity, avatarUploadIdentity;
    private Dialog avatarCropDialog;
    private File avatarUploadFile;
    private int selfAvatarSize = 64;
    private String renderedSelfAvatar = "";
    private View renderedTabBar;
    private MaiChatAccountDeletionPanel accountDeletionPanel;
    private MaiChatSafetyReportsPanel safetyReportsPanel;
    private String settingsPanelIdentity = "";
    private TextView speechProviderValue, notificationPreferenceValue;
    private MaiChatStoragePanel storagePanel;
    private RetainedAppearanceState retainedAppearance;
    private AIAssistantPanel.DraftSnapshot retainedAssistantDrafts;
    /** 不持有 View/Activity，外观重建也不能丢失尚未发送的会话草稿。 */
    private static final class RetainedAppearanceState {
        final Map<String, String> direct, groups;
        final String owner;
        final MePage page;
        final RemoteIMTab tab;
        final AIAssistantPanel.DraftSnapshot assistantDrafts;
        RetainedAppearanceState(MainActivity activity) {
            direct = new HashMap<>(activity.draftsByPeer); groups = new HashMap<>(activity.groupDrafts);
            owner = activity.displayedOwner; page = activity.mePage; tab = activity.activeTab;
            assistantDrafts = activity.aiAssistant == null ? activity.retainedAssistantDrafts : activity.aiAssistant.exportDrafts();
        }
    }
    @Override public Object onRetainCustomNonConfigurationInstance() {
        rememberDraft(); return new RetainedAppearanceState(this);
    }

    private TextView videoTranscriptOverlay;
    private Dialog imageDialog;
    private MaiGraphicsImageView galleryImageView;
    private String galleryImagePath;
    private MaiImagePreviewOrigin galleryImageOrigin;
    private MaiImagePreviewTransition galleryImageTransition;
    private boolean galleryHandoff;
    private String imagePreviewIdentity = "";
    private int imagePreviewRotation;
    private FrameLayout imagePreviewCoveredHost;
    private String pendingVideoSavePath;
    private Runnable pendingVideoSaveCompletion;
    private String pendingImageSavePath;
    private Runnable pendingGalleryAction;
    private RemoteIMTab activeTab = RemoteIMTab.MESSAGES;
    private LinearLayout root;
    private LinearLayout content;
    private LinearLayout landscapeConversationPane;
    private View landscapeConversationDivider;
    private boolean renderedLandscapeIm;
    private View chatBackdrop;
    private RemoteIMTab returnTab = RemoteIMTab.MESSAGES;
    private ChatSwipeBack swipeBack;
    private FrameLayout insetsHost;
    private boolean imeAnimating;
    private androidx.core.view.WindowInsetsCompat latestInsets;
    private MainThreadMonitor diagnostics;
    private boolean pendingStateRefresh;
    private GrowingMessageEditText messageInput;
    private View attachmentButton;
    private View imAttachmentPanel;
    private boolean imAttachmentPanelRequested;
    private TextView sendButton;
    private final Map<String, String> draftsByPeer = new HashMap<>();
    private String displayedOwner = "";
    private String activeChatUserId;
    private String activeGroupId;
    private String renderedGroupId;
    private HistoryScrollView groupScroll;
    private LinearLayout groupRows;
    private EditText groupDraftInput;
    private final Map<String, String> groupDrafts = new HashMap<>();
    private boolean groupStickToLatest;
    private int groupWindowSize = 20;
    private String groupWindowStartId;
    private boolean groupHistoryPending, restoringGroupScroll;
    private long groupRenderGeneration, groupScrollGeneration, groupHistoryDemand;
    private View.OnLayoutChangeListener groupAnchorLayout;
    private String activeFriendProfileUserId;
    private String draftText = "";
    private RemoteIMQuote pendingQuote;
    private String messageSearchTargetId;
    private boolean stickToLatestMessage = true;
    private ChatMessageList currentMessageList;
    private ImageButton chatRemoteButton;
    private ProgressBar chatRemoteProgress;
    private String renderedChatUserId;
    private View chatEmptyState;
    private View chatComposer;
    private boolean renderedVoiceMode;
    private RemoteIMQuote renderedQuote;
    private boolean keyboardVisible;
    private boolean allowKeyboardLocation = true;
    private boolean browsingHistory;
    private boolean waitingForChatEntry;
    private Map<String, RemoteIMApprovalDisplayPolicy.State> visibleApprovalStates = Collections.emptyMap();
    private volatile long presentationRequest;
    private int messageWindowSize = 20;
    private String messageWindowStartId;
    // A page remains in flight until its prepared rows are applied, not merely
    // until SQL returns. Cached-window expansion uses the same gate.
    private boolean earlierPresentationPending;
    private String chatHistoryOwner = "";
    private int chatHistoryEpoch;

    private boolean voiceMode;
    private boolean holdingVoice;
    private volatile long voiceUiGeneration;
    private VoiceHoldView heldButton;
    private boolean voiceToDraft;
    private VoiceTranscriptionOverlay imTranscriptionOverlay;
    private VoiceTranscriptionResult imTranscription;
    private final ComposerVoiceResultGuard imVoiceResultGuard = new ComposerVoiceResultGuard();
    private String speechText = "";
    private TextView speechPreview;
    private boolean assistantVoiceActive;
    private String assistantVoiceText = "";
    private VoiceRecordingController voiceRecorder;
    private final ExecutorService mediaExecutor = Executors.newSingleThreadExecutor();
    private SendTarget pendingAttachmentTarget;
    private SpeechRecognizer speechRecognizer;
    private VoicePlaybackController voicePlayback;
    private String playingMessageId;
    private File pendingCameraFile;
    private volatile boolean destroyed;
    private boolean showInitialLogin;
    private boolean loginSubmitting;
    private String loginError = "";
    private String loginUserDraft = "";
    private String loginCodeDraft = "";
    private String loginPasswordDraft = "";
    private String loginChallengeId = "";
    private long loginChallengeExpiry;
    private boolean loginUsesPassword;
    private boolean loginAcceptedTerms;
    private boolean loginConfirmedAge;
    private boolean socialAuthInFlight;
    private boolean socialBindingVisible;
    private boolean socialSubmitting;
    private String socialProvider = "";
    private String socialBindingToken = "";
    private String socialPhoneDraft = "";
    private String socialCodeDraft = "";
    private String socialChallengeId = "";
    private String socialBindingError = "";
    private long socialBindingExpiresAt;
    private TextView socialBindingCountdown;
    private final Handler socialUiHandler = new Handler(Looper.getMainLooper());
    private final Runnable socialBindingTick = new Runnable() {
        @Override public void run() {
            if (destroyed || !socialBindingVisible) return;
            long seconds = Math.max(0,
                (socialBindingExpiresAt - SystemClock.elapsedRealtime() + 999) / 1000);
            if (seconds == 0) {
                socialBindingError = "授权已过期，请返回重新授权";
                render();
                return;
            }
            if (socialBindingCountdown != null)
                socialBindingCountdown.setText(String.format(Locale.ROOT,
                    "授权剩余 %02d:%02d", seconds / 60, seconds % 60));
            socialUiHandler.postDelayed(this, 1000);
        }
    };
    private static final String EXTRA_LOCAL_SOCIAL_PROVIDER = "maichat.local.social_provider";
    private static final String EXTRA_LOCAL_SOCIAL_CREDENTIAL = "maichat.local.social_credential";
    private final SocialCredentialCallback socialCredentialCallback = new SocialCredentialCallback() {
        @Override public void onCredential(String provider, String credential) {
            runOnUiThread(() -> beginSocialLogin(provider, credential));
        }

        @Override public void onCancelled(String provider) {
            runOnUiThread(() -> {
                loginError = "已取消" + socialProviderName(provider) + "授权";
                render();
            });
        }

        @Override public void onFailure(String provider, String message) {
            runOnUiThread(() -> {
                loginError = message == null || message.isEmpty()
                    ? socialProviderName(provider) + "授权失败，请重试" : message;
                render();
            });
        }
    };
    private static final String TERMS_URL = "https://ichat.life/legal/terms.html";
    private static final String PRIVACY_URL = "https://ichat.life/legal/privacy.html";
    private static final String CHILDREN_URL = "https://ichat.life/legal/children.html";
    private LinearLayout currentConversationRows;
    private long renderedConversationFingerprint;
    private String pendingNotificationPeerUserId = "";
    private String pendingNotificationOwner;
    private boolean pendingNotificationGroup;
    private volatile boolean activityInForeground;
    private int sessionUnread;
    private SessionAlerts.Tap pendingSessionTap;
    private MaiAndroidNetworkRouter networkRouter;
    private final Set<String> collapsedContactGroups = new HashSet<>();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Object retained = getLastCustomNonConfigurationInstance();
        if (retained instanceof RetainedAppearanceState) retainedAppearance = (RetainedAppearanceState) retained;
        MarkdownRenderer.initialize(getApplicationContext());
        // 只发布逐请求路由事实，不绑定整个进程；网络回调随宿主销毁而注销。
        networkRouter = MaiAndroidNetworkRouter.start(this);
        diagnostics = new MainThreadMonitor(getWindow(), new File(getFilesDir(), "diagnostics"));
        updateWindowAppearance();
        androidx.core.view.WindowCompat.setDecorFitsSystemWindows(getWindow(), false);
        new androidx.core.view.WindowInsetsControllerCompat(getWindow(), getWindow().getDecorView())
                .setAppearanceLightNavigationBars(!MaiChatTheme.isDark());
        // 发出的媒体同样落持久目录，不放缓存：路径会进聊天记录并被长期引用。
        mediaStore = new RemoteIMMediaStore(RemoteIMMediaPaths.forApp(this));
        voiceRecorder = new VoiceRecordingController(mediaStore, diagnostics::record);
        MaiChatAuthClient speechAuth = MaiChatAuthClient.shared(this);
        speechAuth.setSpeechRecognitionProvider(SpeechRecognitionProvider.fromId(
            getSharedPreferences("maichat.speech", MODE_PRIVATE)
                .getString("maichat.speech.provider", "tencent")));
        voiceRecorder.configureTranscription(speechAuth::speechRecognitionProvider, speechAuth::aliyunAsrCredential);
        voicePlayback = new VoicePlaybackController();
        // 两个空编辑器均使用账号签发的实时 ASR；独立语音模式直接发语音。
        speechRecognizer = null;
        session = new RemoteIMSessionController(this, this);
        MaiAndroidAccountTools.bind(this, session);
        AIAssistantController.configureAccount(session.requiresLogin() ? "" : session.settings().loginUserId());
        maiChatHostTools = new MaiChatHostTools(this, session);
        AIAssistantController.shared(this).setHostToolHandler(maiChatHostTools::execute);
        AIAssistantController.shared(this).setSessionBadgeHandler(this::updateSessionBadge);
        createMessageNotificationChannel();
        if (MaiChatPreferences.doNotDisturb(this)) cancelNewMessageNotifications();
        showInitialLogin = session.requiresLogin();
        if (showInitialLogin && savedInstanceState != null)
            restoreSmsForm(savedInstanceState.getBundle("smsForm"));
        render();
        // 仅显式 Debug Intent 验收普通 PDF API；默认无入口，不影响真实会话或账号密码。
        pdfAcceptanceButton = com.kongshang.maichat.tools.MobilePdfSecurityAcceptance.installIfRequested(
            this, maiChatHostTools.pdfPasswords(), mediaExecutor);
        handleNotificationIntent(getIntent());
        handleLocalSocialIntent(getIntent());
        if (!session.requiresLogin()) requestNotificationPermissionIfNeeded();
    }

    // Keep the current SMS step across task recreation. Never save a password, OTP or
    // in-flight submission. The server still verifies the challenge and its lifetime.
    @Override
    protected void onSaveInstanceState(Bundle outState) {
        super.onSaveInstanceState(outState);
        if (showInitialLogin && session.requiresLogin() && !socialBindingVisible && !loginUsesPassword)
            outState.putBundle("smsForm", saveSmsForm());
    }

    private Bundle saveSmsForm() {
        Bundle state = new Bundle();
        state.putString("phone", loginUserDraft);
        state.putBoolean("terms", loginAcceptedTerms);
        state.putBoolean("age", loginConfirmedAge);
        state.putString("challenge", loginChallengeId);
        state.putLong("expiry", loginChallengeExpiry);
        return state;
    }

    private void restoreSmsForm(Bundle state) {
        if (state == null) return;
        loginUserDraft = state.getString("phone", "");
        loginAcceptedTerms = state.getBoolean("terms");
        loginConfirmedAge = state.getBoolean("age");
        loginChallengeExpiry = state.getLong("expiry");
        loginChallengeId = state.getString("challenge", "");
        expireSmsChallenge();
    }

    private boolean expireSmsChallenge() {
        if (loginChallengeId.isEmpty() || loginSubmitting
            || SystemClock.elapsedRealtime() < loginChallengeExpiry) return false;
        loginChallengeId = loginCodeDraft = "";
        loginError = "验证码已过期，请重新获取";
        return true;
    }

    // Dialogs (including Studio) can cover chat without pausing this Activity.
    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (session != null) session.setConversationFocused(hasFocus);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (networkRouter != null) networkRouter.setForeground(true);
        MobileScreenCaptureService.setAppForeground(true);
        activityInForeground = true;
        if (session != null) {
            session.setConversationFocused(hasWindowFocus());
            session.setAppForeground(true);
        }
        if (showInitialLogin && expireSmsChallenge()) render();
        if (socialBindingVisible && socialBindingExpired()) {
            socialBindingError = "授权已过期，请返回重新授权";
            render();
        } else if (socialBindingVisible) {
            socialUiHandler.removeCallbacks(socialBindingTick);
            socialUiHandler.post(socialBindingTick);
        }
        if (aiAssistant != null && aiAssistant.isAttachedToWindow()) aiAssistant.setForeground(true);
        if (diagnostics != null) diagnostics.foreground(true);
        if (pendingStateRefresh) { pendingStateRefresh = false; onStateChanged(); }
        openSessionTapIfReady();
        if (notificationPreferenceValue != null) notificationPreferenceValue.setText(notificationState());
    }

    private void updateWindowAppearance() {
        getWindow().setStatusBarColor(MaiChatTheme.PAGE);
        getWindow().setNavigationBarColor(MaiChatTheme.PAGE);
        getWindow().getDecorView().setSystemUiVisibility(MaiChatTheme.isDark() ? 0 : View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR);
        new androidx.core.view.WindowInsetsControllerCompat(getWindow(), getWindow().getDecorView())
            .setAppearanceLightNavigationBars(!MaiChatTheme.isDark());
    }

    @Override
    public void onConfigurationChanged(Configuration configuration) {
        super.onConfigurationChanged(configuration);
        updateWindowAppearance();
        if (galleryImageOrigin != null) galleryImageOrigin.configurationChanged();
        if (session != null && !destroyed) {
            ChatMessageList previous = currentMessageList;
            String anchor = previous == null ? null : previous.firstVisibleMessageId();
            int offset = previous == null ? 0 : previous.firstVisibleOffset();
            rememberDraft();
            renderedPrimaryTab = null; renderedMePage = null;
            render();
            if (previous != currentMessageList && currentMessageList != null && anchor != null)
                currentMessageList.restoreMessage(anchor, offset);
        }
        if (insetsHost != null) insetsHost.post(this::updateLandscapeConversationLayout);
    }

    @Override
    protected void onPause() {
        if (networkRouter != null) networkRouter.setForeground(false);
        MobileScreenCaptureService.setAppForeground(false);
        activityInForeground = false;
        if (pendingSessionTap != null && pendingSessionTap.submitted) cancelSessionTap();
        if (maiChatHostTools != null) maiChatHostTools.cancelLocationReads();
        socialUiHandler.removeCallbacks(socialBindingTick);
        if (session != null) session.setAppForeground(false);
        if (aiAssistant != null) aiAssistant.setForeground(false);
        allowKeyboardLocation = false;
        if (diagnostics != null) diagnostics.foreground(false);
        if (session != null) session.stopHumanTyping();
        if (studioDialog != null) studioDialog.cancelMic();
        cancelVoiceRecording();
        super.onPause();
    }

    public boolean isHostToolForeground() {
        return activityInForeground && !destroyed;
    }

    public boolean playLocalMusicFileForAgent(File file) {
        return isHostToolForeground() && activeTab == RemoteIMTab.ASSISTANT &&
            aiAssistant != null && aiAssistant.playLocalMusic(file);
    }

    public void selectLocalMusicForAgent(Consumer<String> completed) {
        if (!isHostToolForeground() || activeTab != RemoteIMTab.ASSISTANT || aiAssistant == null) {
            completed.accept(null); return;
        }
        aiAssistant.selectMusicForAgent(completed);
    }

    public void takePhotoForAgent(Consumer<String> completed) {
        if (!isHostToolForeground() || activeTab != RemoteIMTab.ASSISTANT || aiAssistant == null) {
            completed.accept(null); return;
        }
        aiAssistant.takePhotoForAgent(completed);
    }

    public void cancelAgentPhotoRequest() {
        if (aiAssistant != null) aiAssistant.cancelAgentPhotoRequest();
    }

    public void cancelAgentMusicRequest() {
        if (aiAssistant != null) aiAssistant.cancelAgentMusicRequest();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        handleNotificationIntent(intent);
        handleLocalSocialIntent(intent);
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        cancelSessionTap();
        if (studioDialog != null) studioDialog.dismiss();
        if (networkRouter != null) networkRouter.close();
        clearAvatarSelection();
        closeSettingsSubpages();
        passwordRequests.cancelActive("identity_changed");
        if (passwordDialog != null) passwordDialog.dismiss();
        if (cloudDriveDialog != null && cloudDriveDialog.isShowing()) cloudDriveDialog.dismiss();
        socialUiHandler.removeCallbacks(socialBindingTick);
        pendingGalleryAction = null;
        if (videoDialog != null) videoDialog.dismiss();
        if (imageDialog != null) imageDialog.dismiss();
        if (aiAssistant != null) aiAssistant.cancelPendingAgentLocalMedia();
        if (aiAssistant != null) aiAssistant.closeLocalMusic();
        if (maiChatHostTools != null) maiChatHostTools.onDestroy();
        MaiAndroidAccountTools.unbind(session);
        AIAssistantController.shared(this).setSessionBadgeHandler(null);
        AIAssistantController.shared(this).setHostToolHandler(null);
        if (swipeBack != null) swipeBack.dispose();
        if (diagnostics != null) diagnostics.close();
        stopAudioPlayback();
        cancelVoiceRecording();
        mediaExecutor.shutdown();
        if (voiceRecorder != null) voiceRecorder.close();
        if (voicePlayback != null) voicePlayback.close();
        if (speechRecognizer != null) speechRecognizer.close();
        if (session != null) session.destroy();
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        if (videoDialog != null) {
            videoDialog.dismiss();
            return;
        }
        if (imAttachmentPanelRequested) {
            closeIMAttachmentPanel();
            return;
        }
        if (socialBindingVisible) {
            clearSocialBinding();
            render();
            return;
        }
        if (activeTab == RemoteIMTab.ME && mePage != MePage.HOME) {
            leaveMeSubpage();
            return;
        }
        if (activeTab == RemoteIMTab.CLOUD && cloudDriveDialog != null
                && cloudDriveDialog.navigateBack()) return;
        if (activeFriendProfileUserId != null) {
            activeFriendProfileUserId = null;
            render();
            return;
        }
        if (activeChatUserId != null) {
            if (renderedLandscapeIm) finishChatBack();
            else if (swipeBack != null) swipeBack.goBack();
            return;
        }
        if (activeGroupId != null) {
            finishGroupBack();
            return;
        }
        if (activeTab == RemoteIMTab.REMOTE && session.remoteDesktop() != null && session.remoteDesktop().isActive()) {
            session.remoteDesktop().stop();
            render();
            return;
        }
        // 创作目录优先收起；闭合时继续使用原有的返回消息页行为。
        if (activeTab == RemoteIMTab.ASSISTANT && aiAssistant != null
                && aiAssistant.closeSessionDrawerOnBack()) return;
        if (activeTab != RemoteIMTab.MESSAGES && !session.requiresLogin()) {
            activeTab = RemoteIMTab.MESSAGES;
            render();
            return;
        }
        super.onBackPressed();
    }

    @Override public boolean dispatchTouchEvent(MotionEvent event) {
        return swipeBack == null ? super.dispatchTouchEvent(event)
            : swipeBack.dispatch(event, value -> super.dispatchTouchEvent(value));
    }

    private void finishChatBack() {
        if (activeChatUserId == null) return;
        messageSelectionGeneration.incrementAndGet();
        rememberDraft();
        session.setConversationVisible(activeChatUserId, false);
        activeChatUserId = null; messageSearchTargetId = null; pendingQuote = null;
        activeTab = returnTab; chatBackdrop = null; presentationRequest++;
        render();
    }

    private void finishGroupBack() {
        if (activeGroupId == null) return;
        messageSelectionGeneration.incrementAndGet();
        if (groupDraftInput != null)
            groupDrafts.put(displayedOwner + "\0" + activeGroupId, groupDraftInput.getText().toString());
        session.setGroupConversationVisible(activeGroupId, false);
        activeGroupId = null;
        renderedGroupId = null;
        groupScroll = null; groupRows = null; groupDraftInput = null;
        activeTab = returnTab; chatBackdrop = null;
        render();
    }

    @Override
    public void onStateChanged() {
        if (destroyed) return;
        if (!activityInForeground) { pendingStateRefresh = true; return; }
        runOnUiThread(() -> {
            if (loginSubmitting) {
                if (session.connectionState() == RemoteIMClient.ConnectionState.CONNECTED) {
                    loginSubmitting = false;
                    showInitialLogin = false;
                    loginError = "";
                    requestNotificationPermissionIfNeeded();
                    openPendingNotificationConversationIfPossible();
                } else if (session.connectionState() == RemoteIMClient.ConnectionState.FAILED) {
                    loginSubmitting = false;
                    showInitialLogin = true;
                    loginError = session.connectionDetail();
                }
            }
            if (!session.isRestoringAccount() && session.requiresLogin()) {
                if (!showInitialLogin) {
                    loginAcceptedTerms = false;
                    loginConfirmedAge = false;
                }
                showInitialLogin = true;
            } else if (!session.isRestoringAccount() && !loginSubmitting) {
                showInitialLogin = false;
                // A group notification can be tapped before the roster arrives.
                openPendingNotificationConversationIfPossible();
            }
            renderPreservingInput();
            openSessionTapIfReady();
        });
    }

    @Override
    public void onError(String message) {
        if (destroyed) return;
        runOnUiThread(() -> {
            if (session.requiresLogin() && message != null
                && (message.contains("设备替换") || message.equals("请更新 App 后重新登录"))) {
                loginError = message;
                showInitialLogin = true;
                activeTab = RemoteIMTab.MESSAGES;
            }
            Toast.makeText(this,
                message == null || message.trim().isEmpty() ? "操作失败" : message,
                Toast.LENGTH_LONG).show();
        });
    }

    @Override
    public void onNewIncomingMessage(
        RemoteIMMessage message,
        boolean conversationVisible
    ) {
        if (destroyed || message == null || session.roomFlags(false,message.fromUserId()).muted) return;
        MaiChatPreferences.MessageNotificationState queued = MaiChatPreferences.messageNotificationState(this);
        runOnUiThread(() -> showNewMessageNotification(message, queued, ""));
    }

    @Override public void onGroupArrival(RemoteIMGroupMessage group) {
        if (destroyed || session.roomFlags(true,group.groupId()).muted) return;
        RemoteIMMessage row = new RemoteIMMessage(group.id(), group.remoteId(), group.senderId(),
            session.chatState().ownerUserId(), group.text(), RemoteIMMessage.Direction.INCOMING,
            RemoteIMMessage.Status.RECEIVED, group.createdAtMillis(),null,null,null,null,RemoteIMOrigin.HUMAN);
        showNewMessageNotification(row, MaiChatPreferences.messageNotificationState(this), group.groupId());
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == PICK_GROUP_MEDIA) {
            ChatRooms route = pickedRoute;
            String id = pickedGroup;
            pickedRoute = null; pickedGroup = null;
            if (resultCode == RESULT_OK && data != null && data.getData() != null && route != null
                    && route == session.rooms() && id.equals(activeGroupId))
                confirm("发送附件", "将所选文件发送到当前群聊？", "发送", () -> sendGroupFile(route,id,data.getData()));
            return;
        }
        if (requestCode == StudioDialog.CAPTURE) {
            if (studioDialog != null) studioDialog.captured(resultCode == RESULT_OK, data);
            return;
        }
        if (requestCode == StudioDialog.PICK_FILE || requestCode == StudioDialog.PICK_PHOTO
                || requestCode == StudioDialog.SAVE_FILE) {
            if (studioDialog != null && studioDialog.isShowing())
                studioDialog.picked(requestCode, resultCode == RESULT_OK && data != null ? data.getData() : null);
            return;
        }
        if (requestCode == REQUEST_PICK_AVATAR) {
            String identity = pendingAvatarIdentity;
            pendingAvatarIdentity = null;
            if (resultCode != RESULT_OK || data == null || data.getData() == null) return;
            if (destroyed || identity == null || !session.isAvatarChangeIdentityCurrent(identity)) return;
            avatarCropIdentity = identity;
            avatarCropDialog = AvatarCropDialog.show(this, data.getData(), file -> {
                avatarCropDialog = null; avatarCropIdentity = null;
                uploadSelectedAvatar(file, identity);
            }, () -> { avatarCropDialog = null; avatarCropIdentity = null; });
            return;
        }
        if (requestCode == REQUEST_SCREEN_SHARE) {
            Consumer<Boolean> completion = pendingScreenShare;
            pendingScreenShare = null;
            boolean approved = resultCode == RESULT_OK && data != null;
            if (approved)
                MobileScreenCaptureService.start(this, resultCode, data);
            if (completion != null) completion.accept(approved);
            return;
        }
        if (requestCode == REQUEST_CLOUD_DRIVE_MEDIA) {
            if (cloudDriveDialog == null || !cloudDriveDialog.isShowing()) return;
            if (resultCode != RESULT_OK || data == null || data.getData() == null) {
                cloudDriveDialog.onPickCanceled();
                return;
            }
            Uri uri = data.getData();
            try {
                getContentResolver().takePersistableUriPermission(uri,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException unavailable) {
                cloudDriveDialog.onPickPermissionFailure();
                return;
            }
            cloudDriveDialog.onPicked(uri);
            return;
        }
        if (resultCode != RESULT_OK) {
            if (requestCode == REQUEST_TAKE_PHOTO && pendingCameraFile != null) {
                pendingCameraFile.delete();
                pendingCameraFile = null;
            }
            if (aiAssistant != null) aiAssistant.handleActivityCancelled(requestCode);
            return;
        }
        if (requestCode == REQUEST_FRIEND_SCAN) {
            String userId = data == null ? "" : data.getStringExtra("friend_user_id");
            if (userId != null && !userId.isEmpty()) showAddContactDialog(userId);
            return;
        }
        if (aiAssistant != null && aiAssistant.handleActivityResult(requestCode, data)) return;
        if (requestCode == REQUEST_PICK_IMAGE && data != null && data.getData() != null) {
            sendPickedImage(data.getData());
        } else if (requestCode == REQUEST_PICK_FILE && data != null && data.getData() != null) {
            sendPickedFile(data.getData());
        } else if (requestCode == REQUEST_TAKE_PHOTO && pendingCameraFile != null) {
            File capture = ComposerCaptureActivity.result(pendingCameraFile, data);
            SendTarget target = pendingAttachmentTarget;
            if (canSend(target) && capture.length() > 0) {
                mediaExecutor.execute(() -> {
                    try {
                        if (capture.getName().endsWith(".mp4")) prepareVideo(capture, target);
                        else prepareImage(capture, target);
                    } catch (IOException | RuntimeException failure) {
                        runOnUiThread(() -> { if (!destroyed) toast("无法读取拍摄内容"); });
                    }
                });
            } else capture.delete();
            pendingCameraFile = null;
        }
    }

    public void startScreenShareForAgent(Consumer<Boolean> completion) {
        if (MobileScreenCaptureService.isCapturing()) {
            completion.accept(true);
            return;
        }
        if (pendingScreenShare != null) {
            completion.accept(false);
            return;
        }
        MediaProjectionManager manager = getSystemService(MediaProjectionManager.class);
        if (manager == null) {
            completion.accept(false);
            return;
        }
        pendingScreenShare = completion;
        try {
            Toast.makeText(this, "请在系统弹窗选择「共享整个屏幕」", Toast.LENGTH_LONG).show();
            startActivityForResult(manager.createScreenCaptureIntent(), REQUEST_SCREEN_SHARE);
        } catch (RuntimeException error) {
            pendingScreenShare = null;
            completion.accept(false);
        }
    }

    @Override
    public void onRequestPermissionsResult(
        int requestCode,
        String[] permissions,
        int[] grantResults
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        boolean granted = grantResults.length > 0 && grantResults[0] == PackageManager.PERMISSION_GRANTED;
        if (maiChatHostTools != null && maiChatHostTools.onPermissionResult(requestCode)) return;
        if (requestCode == StudioDialog.CAPTURE) {
            if (studioDialog != null) studioDialog.cameraPermission(granted);
            return;
        }
        if (requestCode == REQUEST_GALLERY_ACCESS) {
            Runnable action = pendingGalleryAction;
            pendingGalleryAction = null;
            if (action != null && !destroyed) action.run();
            return;
        }
        if (requestCode == REQUEST_SAVE_VIDEO_PERMISSION) {
            String path = pendingVideoSavePath;
            Runnable completion = pendingVideoSaveCompletion;
            pendingVideoSavePath = null;
            pendingVideoSaveCompletion = null;
            if (granted && path != null) savePreviewVideo(path, completion);
            else {
                if (!granted) toast("没有存储权限，无法保存视频");
                if (completion != null) completion.run();
            }
            return;
        }
        if (requestCode == REQUEST_SAVE_IMAGE_PERMISSION) {
            String path = pendingImageSavePath;
            pendingImageSavePath = null;
            if (granted && path != null) savePreviewImage(path);
            else if (!granted) toast("没有存储权限，无法保存图片");
            return;
        }
        if (requestCode == REQUEST_RECORD_AUDIO) {
            if (granted) toast("麦克风已启用，请按住说话");
            else toast("没有麦克风权限，无法发送语音");
        } else if (requestCode == REQUEST_CAMERA_PERMISSION) {
            if (granted) openCamera();
            else toast("没有相机权限，无法拍照");
        } else if (requestCode == AIAssistantPanel.REQUEST_CAMERA_PERMISSION && aiAssistant != null) {
            aiAssistant.onCameraPermission(granted);
        } else if (requestCode == AIAssistantPanel.REQUEST_MUSIC_PERMISSION && aiAssistant != null) {
            aiAssistant.handleMusicPermission(granted);
        } else if (requestCode == AIAssistantPanel.REQUEST_AUDIO_PERMISSION && aiAssistant != null) {
            aiAssistant.onAudioPermission(granted);
        } else if (requestCode == REQUEST_POST_NOTIFICATIONS && !granted) {
            Log.i(TAG, "notification-suppressed reason=permission-denied");
        }
    }

    VoiceRecordingController voiceRecorderForAssistant() {
        return voiceRecorder;
    }

    MobileBrowserTools browserForAssistant() {
        return maiChatHostTools == null ? null : maiChatHostTools.browser();
    }

    SpeechRecognizer speechRecognizerForAssistant() {
        return speechRecognizer;
    }

    private void createMessageNotificationChannel() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) return;
        NotificationChannel channel = new NotificationChannel(
            MESSAGE_CHANNEL_ID,
            "新消息通知",
            NotificationManager.IMPORTANCE_HIGH
        );
        channel.setDescription("收到新的 MaiChat 私聊消息时提醒");
        channel.enableVibration(true);
        getSystemService(NotificationManager.class).createNotificationChannel(channel);
    }

    private void requestNotificationPermissionIfNeeded() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return;
        if (checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
            == PackageManager.PERMISSION_GRANTED) return;
        requestPermissions(
            new String[]{Manifest.permission.POST_NOTIFICATIONS},
            REQUEST_POST_NOTIFICATIONS
        );
    }

    private void showNewMessageNotification(RemoteIMMessage message,
                                            MaiChatPreferences.MessageNotificationState queued, String groupId) {
        if (!message.toUserId().equals(session.chatState().ownerUserId())) return;
        boolean group = !groupId.isEmpty();
        String destination = group ? groupId : message.fromUserId();
        if (session.roomFlags(group, destination).muted) return;
        if (!RemoteIMNewMessageNotificationPolicy.shouldNotify(
            true,
            activityInForeground
        )) {
            Log.d(TAG, "notification-suppressed reason=app-foreground"
                + " peer=" + message.fromUserId());
            return;
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
            && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED) {
            Log.i(TAG, "notification-suppressed reason=permission-denied"
                + " peer=" + message.fromUserId());
            return;
        }

        String peerUserId = group ? "group:" + groupId : destination;
        RemoteIMContact sender = contact(message.fromUserId());
        String title = sender == null ? message.fromUserId() : sender.displayName();
        if (group) title = session.group(groupId) == null ? "群消息" : session.group(groupId).name();
        Intent openIntent = new Intent(this, MainActivity.class)
            .putExtra(EXTRA_NOTIFICATION_OWNER, session.chatState().ownerUserId())
            .putExtra(group ? EXTRA_NOTIFICATION_GROUP : EXTRA_NOTIFICATION_PEER, destination)
            .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent pendingIntent = PendingIntent.getActivity(
            this,
            notificationId(peerUserId),
            openIntent,
            PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE
        );
        int unreadCount = Math.max(1, group ? session.groupUnreadCount(groupId) : session.unreadCount(peerUserId));
        String preview = RemoteIMNewMessageNotificationPolicy.aggregatedPreview(
            message,
            unreadCount
        );
        NotificationCompat.Builder builder = new NotificationCompat.Builder(this, MESSAGE_CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(title)
            .setContentText(preview)
            .setStyle(new NotificationCompat.BigTextStyle().bigText(preview))
            .setContentIntent(pendingIntent)
            .setAutoCancel(true)
            .setCategory(NotificationCompat.CATEGORY_MESSAGE)
            .setPriority(NotificationCompat.PRIORITY_HIGH)
            .setGroup(MESSAGE_GROUP_KEY)
            .setNumber(session.rooms() == null ? unreadCount : Math.max(1, session.totalUnreadCount()));
        // Re-read at the posting boundary. A muted arrival or an old callback
        // cannot reappear when DND is disabled before that callback executes.
        MaiChatPreferences.MessageNotificationState current = MaiChatPreferences.messageNotificationState(this);
        if (!RemoteIMNewMessageNotificationPolicy.shouldNotify(
            true, activityInForeground, queued.doNotDisturb, queued.epoch,
            current.doNotDisturb, current.epoch)) return;
        if (!session.roomFlags(group, destination).muted)
            NotificationManagerCompat.from(this).notify(notificationId(peerUserId), builder.build());
        Log.i(TAG, "notification-requested peer=" + peerUserId
            + " unread=" + session.unreadCount(peerUserId));
    }

    // One replaceable summary per app. Never expose reply text or a device ID.
    private void updateSessionBadge(SessionAlerts.Badge badge) {
        if (destroyed || session.isRestoringAccount()) return;
        int previous = sessionUnread;
        sessionUnread = badge.total;
        if (previous != sessionUnread && activityInForeground) refreshRootTabBar();
        SessionAlerts.update(this, MESSAGE_CHANNEL_ID, badge, !activityInForeground && !session.requiresLogin());
    }

    private void cancelSessionTap() {
        if (pendingSessionTap != null) pendingSessionTap.canceled = true;
        pendingSessionTap = null;
    }

    @Override public void onUserInteraction() {
        super.onUserInteraction();
        // A new user choice takes priority over an outstanding cold-start click.
        cancelSessionTap();
    }

    private void openSessionTapIfReady() {
        SessionAlerts.Tap tap = pendingSessionTap;
        if (tap == null || destroyed || session.isRestoringAccount()) return;
        if (!tap.live() || tap.generation != session.accountGeneration() || session.requiresLogin()) {
            cancelSessionTap();
            return;
        }
        if (tap.submitted || !activityInForeground || showInitialLogin
                || !displayedOwner.equals(session.settings().loginUserId())) return;
        tap.submitted = true;
        AIAssistantController controller = AIAssistantController.shared(this);
        controller.openNotification(tap, () -> {
            if (pendingSessionTap != tap || !activityInForeground || destroyed || !tap.live()
                    || tap.generation != session.accountGeneration() || session.requiresLogin()
                    || AIAssistantController.initializedAccountToolOwner() != controller) return;
            pendingSessionTap = null;
            rememberDraft();
            if (activeChatUserId != null) session.setConversationVisible(activeChatUserId, false);
            if (activeGroupId != null) {
                if (groupDraftInput != null)
                    groupDrafts.put(displayedOwner + "\0" + activeGroupId, groupDraftInput.getText().toString());
                session.setGroupConversationVisible(activeGroupId, false);
            }
            activeChatUserId = null;
            activeGroupId = null;
            activeFriendProfileUserId = null;
            chatBackdrop = null;
            activeTab = RemoteIMTab.ASSISTANT;
            render();
            controller.watchRemote(true);
        });
    }

    private void handleNotificationIntent(Intent intent) {
        if (intent == null) return;
        cancelSessionTap();
        if (SessionAlerts.ACTION.equals(intent.getAction())) {
            pendingNotificationPeerUserId = "";
            pendingSessionTap = SessionAlerts.consume(intent, session.accountGeneration());
            openSessionTapIfReady();
            return;
        }
        String group = intent.getStringExtra(EXTRA_NOTIFICATION_GROUP);
        String peer = intent.getStringExtra(EXTRA_NOTIFICATION_PEER);
        if (group == null && peer == null) return;
        pendingNotificationOwner = intent.getStringExtra(EXTRA_NOTIFICATION_OWNER);
        pendingNotificationGroup = group != null;
        pendingNotificationPeerUserId = (group != null ? group : peer).trim();
        intent.removeExtra(EXTRA_NOTIFICATION_OWNER);
        intent.removeExtra(EXTRA_NOTIFICATION_GROUP);
        intent.removeExtra(EXTRA_NOTIFICATION_PEER);
        openPendingNotificationConversationIfPossible();
    }

    private void openPendingNotificationConversationIfPossible() {
        if (pendingNotificationPeerUserId.isEmpty() || session == null || session.requiresLogin()) return;
        // On cold start, wait for the actual owner and group catalog before
        // consuming a tap. Never navigate a stale notification into a new login.
        if (pendingNotificationOwner != null && !pendingNotificationOwner.equals(session.chatState().ownerUserId())) {
            pendingNotificationPeerUserId = "";
            return;
        }
        String destination = pendingNotificationPeerUserId;
        if (pendingNotificationGroup && session.group(destination) == null) return;
        pendingNotificationPeerUserId = "";
        if (pendingNotificationGroup) openGroup(destination);
        else openChat(destination);
        NotificationManagerCompat.from(this).cancel(notificationId(pendingNotificationGroup ? "group:" + destination : destination));
    }

    private void setDoNotDisturb(boolean enabled) {
        MaiChatPreferences.doNotDisturb(this, enabled);
        if (enabled) cancelNewMessageNotifications();
        // Disabling resumes future incoming callbacks; never replay muted history.
    }

    private void cancelNewMessageNotifications() {
        NotificationManager manager = getSystemService(NotificationManager.class);
        if (manager == null) return;
        // Only this message channel belongs to DND. In particular the screen
        // capture foreground service must retain its mandatory ongoing notice.
        for (android.service.notification.StatusBarNotification item : manager.getActiveNotifications()) {
            if (MESSAGE_CHANNEL_ID.equals(item.getNotification().getChannelId()))
                manager.cancel(item.getTag(), item.getId());
        }
    }

    private static int notificationId(String peerUserId) {
        return 0x4d430000 ^ (peerUserId == null ? 0 : peerUserId.hashCode());
    }

    private void renderPreservingInput() {
        EditText previousInput = messageInput;
        boolean restoreFocus = messageInput != null && messageInput.hasFocus();
        if (messageInput != null) draftText = messageInput.getText().toString();
        render();
        if (restoreFocus && messageInput != null && messageInput != previousInput) {
            messageInput.requestFocus();
            messageInput.setSelection(messageInput.length());
            messageInput.post(() -> {
                InputMethodManager manager = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
                manager.showSoftInput(messageInput, InputMethodManager.SHOW_IMPLICIT);
            });
        }
    }

    @Override public void onActivityChanged(String peerId) {
        if (!activityInForeground) { pendingStateRefresh = true; return; }
        if (!destroyed && peerId.equals(activeChatUserId) && currentMessageList != null) refreshChatMessages();
    }

    private void rememberDraft() {
        if (activeChatUserId == null || displayedOwner.isEmpty()) return;
        String text = messageInput != null ? messageInput.getText().toString() : draftText;
        String key = displayedOwner + "\0" + activeChatUserId;
        if (text.isEmpty()) draftsByPeer.remove(key); else draftsByPeer.put(key, text);
    }

    private void updateComposerActions() {
        if (sendButton == null || attachmentButton == null) return;
        boolean canSend = !voiceMode && !draftText.trim().isEmpty();
        if (!voiceMode && messageInput != null) ChatComposerStyle.draft(messageInput, canSend);
        sendButton.setVisibility(canSend && GrowingMessageEditText.needsSendButton(this, false)
            ? View.VISIBLE : View.GONE);
        attachmentButton.setVisibility(View.VISIBLE);
        if (canSend) closeIMAttachmentPanel();
    }

    private boolean useLandscapeImLayout() {
        Configuration configuration = getResources().getConfiguration();
        return configuration.orientation == Configuration.ORIENTATION_LANDSCAPE
            && configuration.screenWidthDp >= 700 && activeTab == RemoteIMTab.MESSAGES
            && !showInitialLogin && session != null && !session.requiresLogin();
    }

    private View createPortraitConversationBackdrop() {
        LinearLayout previousContent = content;
        LinearLayout backdrop = new LinearLayout(this);
        backdrop.setOrientation(LinearLayout.VERTICAL);
        backdrop.setBackgroundColor(MaiChatTheme.PAGE);
        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        backdrop.addView(list, new LinearLayout.LayoutParams(-1, 0, 1));
        content = list;
        renderConversationList();
        content = previousContent;
        backdrop.addView(bottomTabBar(), match(dp(64)));
        return backdrop;
    }

    // 作用：根据账号、当前页签和正在打开的聊天状态更新 Android 主页面。
    // 切换页面时同步 Agent 前后台状态与输入草稿，避免重建页面时丢失原有会话内容。
    private void render() {
        if (destroyed) return;
        // 账号/登录代际变化立即清空并收起旧密码页；在途 HTTP 结果未知，不能说已取消。
        if (passwordDialog != null && !session.passwordChangeIdentity().equals(passwordRequestIdentity)) {
            passwordRequests.cancelActive("identity_changed");
            passwordDialog.dismiss();
        }
        // A local image is private account content too; retire it on login generation changes.
        if (imageDialog != null && !imagePreviewIdentity.equals(session.passwordChangeIdentity()))
            imageDialog.dismiss();
        if (videoDialog != null && cloudPlayerStreams.containsKey(videoDialog) &&
            !cloudPlayerOwner.equals(MaiChatAuthClient.shared(this).accountId()))
            videoDialog.dismiss();
        if (imageDialog != null && cloudImageFiles.containsKey(imageDialog) &&
            !cloudImageOwner.equals(MaiChatAuthClient.shared(this).accountId()))
            imageDialog.dismiss();
        boolean landscapeIm = useLandscapeImLayout();
        // Agent 页只在当前页签可见时消费实时事件；换账号先撤销旧页状态，再配置新工作区。
        boolean showingAssistant = activityInForeground && activeTab == RemoteIMTab.ASSISTANT
            && activeChatUserId == null && !showInitialLogin && !session.requiresLogin();
        if (aiAssistant != null) aiAssistant.setForeground(showingAssistant);
        String owner = session.requiresLogin() ? "" : session.settings().loginUserId();
        MaiAndroidAccountTools.bind(this, session);
        clearInvalidAvatarSelection();
        if ((accountDeletionPanel != null || safetyReportsPanel != null || storagePanel != null)
                && !settingsPanelIdentity.equals(session.passwordChangeIdentity())) {
            closeSettingsSubpages();
            mePage = MePage.SETTINGS;
            renderedMePage = null;
        }
        if (!owner.equals(displayedOwner)) {
            renderedPrimaryTab = null;
            mePage = MePage.HOME;
            cloudDirectoryState.activate(owner);
            if (videoDialog != null) videoDialog.dismiss();
            if (cloudDriveDialog != null && cloudDriveDialog.isShowing())
                cloudDriveDialog.dismiss();
            assistantVoiceActive = false;
            assistantVoiceText = "";
            retainedAssistantDrafts = null;
            if (aiAssistant != null) {
                aiAssistant.setForeground(false);
                if (maiChatHostTools != null) maiChatHostTools.browser().close();
                aiAssistant = null;
            }
            AIAssistantController.configureAccount(owner);
            // Account restoration starts with an empty placeholder. Clear stale
            // alerts only when leaving an actual login, never during bootstrap.
            if (!displayedOwner.isEmpty()) {
                cancelSessionTap();
                sessionUnread = 0;
                SessionAlerts.update(this, MESSAGE_CHANNEL_ID,
                        new SessionAlerts.Badge(new JSONArray(), true, ""), false);
            }
            AIAssistantController.shared(this).setSessionBadgeHandler(this::updateSessionBadge);
            if (maiChatHostTools != null)
                AIAssistantController.shared(this).setHostToolHandler(maiChatHostTools::execute);
            rememberDraft();
            if (!displayedOwner.isEmpty()) {
                hideKeyboard(); activeChatUserId = null; activeGroupId = null;
                activeFriendProfileUserId = null;
                renderedChatUserId = null;
                renderedGroupId = null; groupScroll = null; groupRows = null;
                groupDraftInput = null; groupDrafts.clear();
                chatBackdrop = null; draftText = ""; pendingQuote = null; presentationRequest++;
            }
            displayedOwner = owner;
        }
        if (retainedAppearance != null && !owner.isEmpty()) {
            if (owner.equals(retainedAppearance.owner)) {
                draftsByPeer.putAll(retainedAppearance.direct); groupDrafts.putAll(retainedAppearance.groups);
                activeTab = retainedAppearance.tab; mePage = retainedAppearance.page;
                retainedAssistantDrafts = retainedAppearance.assistantDrafts;
            }
            retainedAppearance = null;
        }
        if (activeChatUserId != null && contact(activeChatUserId) == null) {
            session.setConversationVisible(activeChatUserId, false);
            activeChatUserId = null; chatBackdrop = null;
        }
        if (activeGroupId != null && session.group(activeGroupId) == null) {
            session.setGroupConversationVisible(activeGroupId, false);
            activeGroupId = null; renderedGroupId = null;
            groupScroll = null; groupRows = null; groupDraftInput = null;
            chatBackdrop = null;
        }
        if (activeFriendProfileUserId != null && profileContact(activeFriendProfileUserId) == null)
            activeFriendProfileUserId = null;
        if (activeChatUserId != null && landscapeIm == renderedLandscapeIm
            && activeChatUserId.equals(renderedChatUserId)
            && currentMessageList != null && !showInitialLogin && !session.requiresLogin()) {
            // 同一会话的消息更新保留原列表实例、滚动位置和输入草稿。
            refreshChatMessages();
            updateChatRemoteAction();
            if (landscapeIm && currentConversationRows != null) {
                long fingerprint = conversationFingerprint();
                if (fingerprint != renderedConversationFingerprint) {
                    renderConversationRows(currentConversationRows, "", Collections.emptyList(), false);
                    renderedConversationFingerprint = fingerprint;
                }
            }
            if (renderedVoiceMode != voiceMode || !java.util.Objects.equals(renderedQuote, pendingQuote)) {
                content.removeView(chatComposer);
                session.stopHumanTyping();
                messageInput = null;
                chatComposer = composer();
                content.addView(chatComposer, matchWrap());
                renderedVoiceMode = voiceMode; renderedQuote = pendingQuote;
            }
            return;
        }
        if (activeGroupId != null && landscapeIm == renderedLandscapeIm
            && activeGroupId.equals(renderedGroupId) && groupRows != null
            && !showInitialLogin && !session.requiresLogin()) {
            renderGroupRows();
            if (landscapeIm && currentConversationRows != null) {
                long fingerprint = conversationFingerprint();
                if (fingerprint != renderedConversationFingerprint) {
                    renderConversationRows(currentConversationRows, "", Collections.emptyList(), false);
                    renderedConversationFingerprint = fingerprint;
                }
            }
            return;
        }
        if (activeTab == RemoteIMTab.ASSISTANT && activeChatUserId == null && aiAssistant != null
                && aiAssistant.isAttachedToWindow() && !showInitialLogin && !session.requiresLogin()) return;
        if (activeTab == RemoteIMTab.CLOUD && activeChatUserId == null
                && cloudDriveDialog != null && cloudDriveDialog.isEmbedded()
                && !showInitialLogin && !session.requiresLogin()) return;
        // 资料/回执更新只刷新当前页面的数据，保留滚动与导航对象。
        // 页面身份或账号真的变化时才走下面的完整重建。
        if (!landscapeIm && activeChatUserId == null && activeGroupId == null
                && activeFriendProfileUserId == null && !showInitialLogin
                && !session.requiresLogin() && renderedPrimaryTab == activeTab
                && root != null && root.isAttachedToWindow()) {
            if (activeTab == RemoteIMTab.MESSAGES && currentConversationRows != null) {
                long fingerprint = conversationFingerprint();
                if (fingerprint != renderedConversationFingerprint) {
                    int oldScroll = conversationScroll == null ? 0 : conversationScroll.getScrollY();
                    renderConversationRows(currentConversationRows, "", Collections.emptyList(), false);
                    renderedConversationFingerprint = fingerprint;
                    if (conversationScroll != null) conversationScroll.scrollTo(0, oldScroll);
                }
                refreshRootTabBar();
                return;
            }
            if (activeTab == RemoteIMTab.ME && renderedMePage == mePage) {
                updateSelfProfilePresentation();
                refreshRootTabBar();
                return;
            }
        }
        if (cloudDriveDialog != null && cloudDriveDialog.isEmbedded())
            cloudDriveDialog.dismiss();
        // 只有页面身份真的改变才重建导航容器；不能把每条新消息都当作换页。
        closeSettingsSubpages();
        currentMessageList = null;
        chatRemoteButton = null;
        chatRemoteProgress = null;
        renderedPrimaryTab = null;
        renderedTabBar = null;
        conversationScroll = null;
        selfNameLabel = null; selfAccountLabel = null; selfConnectionLabel = null;
        selfAvatarContainer = null; selfConnectionDot = null; renderedSelfAvatar = "";
        selfAvatarRow = null; selfAvatarProgress = null;
        speechProviderValue = null;
        renderedChatUserId = null;
        groupRows = null; groupScroll = null; groupDraftInput = null;
        renderedGroupId = null;
        messageInput = null;
        imAttachmentPanel = null;
        imAttachmentPanelRequested = false;
        root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(MaiChatTheme.PAGE);
        landscapeConversationPane = null;
        landscapeConversationDivider = null;
        if (swipeBack != null) swipeBack.dispose();
        FrameLayout navigation = new FrameLayout(this);
        if (!landscapeIm && (activeChatUserId != null || activeGroupId != null) && chatBackdrop == null)
            chatBackdrop = createPortraitConversationBackdrop();
        if ((activeChatUserId != null || activeGroupId != null) && chatBackdrop != null) {
            if (chatBackdrop.getParent() instanceof ViewGroup)
                ((ViewGroup) chatBackdrop.getParent()).removeView(chatBackdrop);
            navigation.addView(chatBackdrop, new FrameLayout.LayoutParams(-1, -1));
        }
        navigation.addView(root, new FrameLayout.LayoutParams(-1, -1));
        setContentView(navigation);
        // Debug 验收按钮随真实根容器重新附着；普通/Release 运行该字段为 null，不改变页面。
        com.kongshang.maichat.tools.MobilePdfSecurityAcceptance.reattach(this, pdfAcceptanceButton);
        renderedLandscapeIm = landscapeIm;
        navigation.post(this::updateLandscapeConversationLayout);
        swipeBack = new ChatSwipeBack(new ChatSwipeBack.Host() {
            @Override public View page() { return root; }
            @Override public boolean canGoBack() {
                return !destroyed && !renderedLandscapeIm
                    && (activeChatUserId != null || activeGroupId != null
                        || activeFriendProfileUserId != null);
            }
            @Override public boolean keyboardVisible() { return keyboardVisible; }
            @Override public boolean recordingVoice() { return holdingVoice; }
            @Override public void began() {
                session.stopHumanTyping(); cancelVoiceRecording();
                if (currentMessageList != null) currentMessageList.cancelPositionIntent();
                stickToLatestMessage = false;
            }
            @Override public void hideKeyboard() { MainActivity.this.hideKeyboard(); }
            @Override public void completed() {
                if (activeFriendProfileUserId != null) {
                    activeFriendProfileUserId = null;
                    render();
                } else if (activeGroupId != null) finishGroupBack();
                else finishChatBack();
            }
            @Override public void cancelled(boolean shown) { keyboardVisible = shown; }
        });
        insetsHost = navigation;
        imeAnimating = false;
        // 键盘动画期间只更新布局边距，结束后再执行一次滚动定位，避免消息跳到空白区域。
        androidx.core.view.ViewCompat.setOnApplyWindowInsetsListener(navigation, (view, insets) -> {
            if (insetsHost != navigation) return insets;
            latestInsets = insets;
            boolean visible = insets.isVisible(androidx.core.view.WindowInsetsCompat.Type.ime());
            if (visible && !keyboardVisible && allowKeyboardLocation && (swipeBack == null || !swipeBack.active())
                && currentMessageList != null && messageInput != null && messageInput.hasFocus()) {
                if (imeAnimating) currentMessageList.beginKeyboardReveal(); else currentMessageList.showLatest();
            }
            if (keyboardVisible != visible) navigation.post(this::updateLandscapeConversationLayout);
            keyboardVisible = visible;
            updateIMAttachmentPanelVisibility();
            if (!imeAnimating) applyChatInsets(navigation, insets);
            return insets;
        });
        androidx.core.view.ViewCompat.setWindowInsetsAnimationCallback(navigation,
                new androidx.core.view.WindowInsetsAnimationCompat.Callback(
                        androidx.core.view.WindowInsetsAnimationCompat.Callback.DISPATCH_MODE_CONTINUE_ON_SUBTREE) {
                    @Override
                    public void onPrepare(androidx.core.view.WindowInsetsAnimationCompat animation) {
                        if (insetsHost == navigation
                                && (animation.getTypeMask() & androidx.core.view.WindowInsetsCompat.Type.ime()) != 0)
                            imeAnimating = true;
                    }
                    @Override
                    public androidx.core.view.WindowInsetsCompat onProgress(
                            androidx.core.view.WindowInsetsCompat insets,
                            List<androidx.core.view.WindowInsetsAnimationCompat> running) {
                        if (insetsHost == navigation)
                            applyChatInsets(navigation, insets);
                        return insets;
                    }
                    @Override
                    public void onEnd(androidx.core.view.WindowInsetsAnimationCompat animation) {
                        if (insetsHost != navigation
                                || (animation.getTypeMask() & androidx.core.view.WindowInsetsCompat.Type.ime()) == 0)
                            return;
                        imeAnimating = false;
                        if (latestInsets != null)
                            applyChatInsets(navigation, latestInsets);
                        updateIMAttachmentPanelVisibility();
                        if (currentMessageList != null)
                            currentMessageList.endKeyboardReveal();
                    }
                });
        androidx.core.view.ViewCompat.requestApplyInsets(navigation);

        content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setBackgroundColor(MaiChatTheme.PAGE);
        root.addView(content, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            0,
            1
        ));

        if (session.isRestoringAccount()) {
            FrameLayout loading = new FrameLayout(this);
            loading.addView(
                    new android.widget.ProgressBar(this), new FrameLayout.LayoutParams(dp(32), dp(32), Gravity.CENTER));
            content.addView(loading, matchMatch());
            return;
        }
        if (showInitialLogin || session.requiresLogin()) {
            if (socialBindingVisible) renderSocialBinding();
            else renderLogin();
            return;
        }

        if (activeFriendProfileUserId != null) {
            renderFriendProfile(activeFriendProfileUserId);
            return;
        }

        if (landscapeIm) {
            renderLandscapeIm();
            return;
        }
        if (activeChatUserId != null) {
            // 页面容器建好以后再选择具体内容；聊天页不显示底部主导航。
            renderChatDetail(activeChatUserId);
        } else if (activeGroupId != null) {
            renderGroupDetail(activeGroupId);
        } else {
            switch (activeTab) {
                case CLOUD:
                    cloudDriveDialog = new MaiCloudDriveDialog(this, cloudDirectoryState);
                    cloudDriveDialog.showEmbedded(content);
                    break;
                case ASSISTANT:
                    if (aiAssistant == null) {
                        aiAssistant = new AIAssistantPanel(this);
                        aiAssistant.restoreDrafts(retainedAssistantDrafts); retainedAssistantDrafts = null;
                    }
                    if (aiAssistant.getParent() instanceof ViewGroup)
                        ((ViewGroup) aiAssistant.getParent()).removeView(aiAssistant);
                    content.addView(aiAssistant, matchMatch());
                    break;
                case CONTACTS:
                    renderContacts();
                    break;
                case REMOTE:
                    renderRemoteDesktop();
                    break;
                case ME:
                    renderSettings();
                    break;
                case MESSAGES:
                default:
                    renderConversationList();
                    break;
            }
        }

        boolean hideTabs = activeChatUserId != null || activeGroupId != null
            || (activeTab == RemoteIMTab.REMOTE && session.remoteDesktop() != null && session.remoteDesktop().isActive());
        if (!hideTabs) {
            renderedTabBar = bottomTabBar();
            if (activeTab == RemoteIMTab.ASSISTANT && aiAssistant != null) {
                // As on iOS, Creation owns its navigation inside the same moving page.
                // Other tabs keep the ordinary root bar and its existing inset handling.
                aiAssistant.setBottomNavigation(renderedTabBar);
            } else root.addView(renderedTabBar, match(dp(66)));
            renderedPrimaryTab = activeTab;
        }
    }

    private void refreshRootTabBar() {
        if (renderedTabBar == null || renderedTabBar.getParent() != root) return;
        int position = root.indexOfChild(renderedTabBar);
        root.removeView(renderedTabBar);
        renderedTabBar = bottomTabBar();
        root.addView(renderedTabBar, position, match(dp(66)));
    }

    private void applyChatInsets(FrameLayout target, androidx.core.view.WindowInsetsCompat insets) {
        // The fullscreen image owns system bars. Keep the covered page at its original
        // padding so its thumbnail does not jump under the return animation. Rotation
        // still relayouts the page and invalidates the saved source coordinates.
        if (imageDialog != null && imageDialog.isShowing()
                && target == imagePreviewCoveredHost
                && imagePreviewRotation == getWindowManager().getDefaultDisplay().getRotation()) return;
        androidx.core.graphics.Insets bars = insets.getInsets(androidx.core.view.WindowInsetsCompat.Type.systemBars()
                | androidx.core.view.WindowInsetsCompat.Type.displayCutout());
        int bottom = Math.max(bars.bottom, insets.getInsets(androidx.core.view.WindowInsetsCompat.Type.ime()).bottom);
        if (target.getPaddingLeft() != bars.left || target.getPaddingTop() != bars.top
                || target.getPaddingRight() != bars.right || target.getPaddingBottom() != bottom) {
            target.setPadding(bars.left, bars.top, bars.right, bottom);
        }
    }

    // 作用：组装手机号登录界面、协议状态和提交反馈。
    // 页面状态变化和用户操作在这里衔接；退出或失败时维持已显示内容。
    private void renderLogin() {
        // The verification field adds another row. Keep resend and sign-in reachable
        // with the keyboard open, including on compact displays.
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        FrameLayout page = new FrameLayout(this);
        page.setBackgroundColor(MaiChatTheme.PANEL);
        page.setFocusableInTouchMode(true);

        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setGravity(Gravity.CENTER_HORIZONTAL);
        int formWidth = Math.min(
            dp(420),
            getResources().getDisplayMetrics().widthPixels - dp(56)
        );
        FrameLayout.LayoutParams formParams = new FrameLayout.LayoutParams(
            formWidth,
            ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.CENTER_HORIZONTAL
        );
        boolean hasSecondField = loginUsesPassword || !loginChallengeId.isEmpty();
        formParams.topMargin = Math.max(dp(24),
            Math.round(getResources().getDisplayMetrics().heightPixels * (hasSecondField ? 0.08f : 0.18f)));
        page.addView(form, formParams);

        // 图标、手机号和验证码属于同一表单；手机号输入框占满输入行的可编辑部分。
        ImageView icon = new ImageView(this);
        icon.setImageResource(getApplicationInfo().icon);
        icon.setScaleType(ImageView.ScaleType.FIT_CENTER);
        LinearLayout.LayoutParams iconParams = new LinearLayout.LayoutParams(dp(92), dp(92));
        iconParams.setMargins(0, 0, 0, dp(70));
        form.addView(icon, iconParams);

        LinearLayout phoneRow = new LinearLayout(this);
        phoneRow.setGravity(Gravity.CENTER_VERTICAL);
        phoneRow.setPadding(dp(18), 0, dp(18), 0);
        phoneRow.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 30, this));
        if (!loginUsesPassword) {
            TextView prefix = MaiChatTheme.label(this, "+86", MaiChatTypographyTokens.Role.HEADING3, MaiChatTheme.SECONDARY);
            phoneRow.addView(prefix, wrapWrap());
            View divider = new View(this);
            divider.setBackgroundColor(MaiChatTheme.BORDER);
            LinearLayout.LayoutParams dividerParams = new LinearLayout.LayoutParams(dp(1), dp(24));
            dividerParams.setMargins(dp(15), 0, dp(15), 0);
            phoneRow.addView(divider, dividerParams);
        }
        EditText account = MaiChatTypography.input(this);
        account.setSingleLine(true);
        MaiChatTypography.apply(account, MaiChatTypographyTokens.Role.BODY);
        account.setHint(loginUsesPassword ? "MaiChat 账号或手机号" : "输入手机号");
        account.setInputType(loginUsesPassword ? android.text.InputType.TYPE_CLASS_TEXT :
            android.text.InputType.TYPE_CLASS_PHONE);
        account.setTextColor(MaiChatTheme.TEXT);
        account.setHintTextColor(MaiChatTheme.SECONDARY);
        account.setPadding(0, 0, 0, 0);
        account.setBackgroundColor(Color.TRANSPARENT);
        account.setImeOptions(EditorInfo.IME_ACTION_DONE);
        account.setText(loginUserDraft);
        // An issued code is bound to this phone. The alternate action starts a new request.
        account.setEnabled(loginChallengeId.isEmpty() && !loginSubmitting);
        account.setSelection(account.length());
        phoneRow.addView(account, new LinearLayout.LayoutParams(0, dp(58), 1));
        form.addView(phoneRow, match(dp(58)));

        EditText challengeInput = null;
        if (hasSecondField) {
            challengeInput = MaiChatTypography.input(this);
            challengeInput.setSingleLine(true);
            MaiChatTypography.apply(challengeInput, MaiChatTypographyTokens.Role.BODY);
            challengeInput.setHint(loginUsesPassword ? "输入登录密码" : "输入验证码");
            challengeInput.setInputType(loginUsesPassword
                ? android.text.InputType.TYPE_CLASS_TEXT
                    | android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD
                : android.text.InputType.TYPE_CLASS_NUMBER);
            challengeInput.setPadding(dp(18), 0, dp(18), 0);
            challengeInput.setBackground(MaiChatTheme.rounded(
                MaiChatTheme.ACCENT_SOFT, 30, this));
            challengeInput.setText(loginUsesPassword ? loginPasswordDraft : loginCodeDraft);
            LinearLayout.LayoutParams inputParams = match(dp(58));
            inputParams.setMargins(0, dp(16), 0, 0);
            form.addView(challengeInput, inputParams);
        }

        TextView hint = MaiChatTheme.text(this, loginUsesPassword ?
            "测试账号可不绑定手机号" : "目前仅支持中国大陆地区号码", MaiChatTypographyTokens.Role.DETAIL,
            MaiChatTheme.SECONDARY);
        LinearLayout.LayoutParams hintParams = matchWrap();
        hintParams.setMargins(dp(12), dp(14), 0, 0);
        form.addView(hint, hintParams);

        TextView errorText = MaiChatTheme.label(this, loginError, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.DANGER);
        errorText.setGravity(Gravity.CENTER);
        errorText.setVisibility(loginError.isEmpty() ? View.GONE : View.VISIBLE);
        LinearLayout.LayoutParams errorParams = matchWrap();
        errorParams.setMargins(0, dp(12), 0, 0);
        form.addView(errorText, errorParams);

        // 首次点击获取验证码；拿到 challenge 后同一主按钮切换为登录，错误仍留在表单内。
        Button login = MaiChatTypography.button(this);
        login.setText(loginSubmitting ? "请稍候..." :
            loginChallengeId.isEmpty() && !loginUsesPassword ? "获取验证码" : "登录");
        MaiChatTypography.apply(login, MaiChatTypographyTokens.Role.HEADING3);
        login.setAllCaps(false);
        login.setGravity(Gravity.CENTER);
        login.setPadding(dp(12), 0, dp(12), 0);
        LinearLayout.LayoutParams loginParams = match(dp(56));
        loginParams.setMargins(0, dp(22), 0, 0);
        form.addView(login, loginParams);

        CheckBox minimumAge = MaiChatTypography.checkBox(this);
        minimumAge.setText("我已年满 14 周岁");
        MaiChatTypography.apply(minimumAge, MaiChatTypographyTokens.Role.METADATA);
        minimumAge.setTextColor(MaiChatTheme.SECONDARY);
        minimumAge.setButtonTintList(android.content.res.ColorStateList.valueOf(
            MaiChatTheme.ACCENT));
        minimumAge.setChecked(loginConfirmedAge);
        LinearLayout.LayoutParams minimumAgeParams = matchWrap();
        minimumAgeParams.setMargins(0, dp(16), 0, 0);
        form.addView(minimumAge, minimumAgeParams);

        CheckBox agreement = MaiChatTypography.checkBox(this);
        agreement.setText("已阅读并同意");
        MaiChatTypography.apply(agreement, MaiChatTypographyTokens.Role.METADATA);
        agreement.setTextColor(MaiChatTheme.SECONDARY);
        agreement.setButtonTintList(android.content.res.ColorStateList.valueOf(
            MaiChatTheme.ACCENT));
        agreement.setChecked(loginAcceptedTerms);
        LinearLayout legalRow = new LinearLayout(this);
        legalRow.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams agreementParams = matchWrap();
        agreementParams.setMargins(0, dp(4), 0, 0);
        form.addView(legalRow, agreementParams);
        legalRow.addView(agreement, wrapWrap());
        TextView termsLink = MaiChatTheme.text(this, "《用户协议》", MaiChatTypographyTokens.Role.METADATA,
            MaiChatTheme.ACCENT);
        termsLink.setPaintFlags(termsLink.getPaintFlags() | android.graphics.Paint.UNDERLINE_TEXT_FLAG);
        termsLink.setContentDescription("查看用户协议");
        termsLink.setOnClickListener(view -> openLoginDocument(TERMS_URL));
        legalRow.addView(termsLink, wrapWrap());
        TextView privacyLink = MaiChatTheme.text(this, "《隐私政策》", MaiChatTypographyTokens.Role.METADATA,
            MaiChatTheme.ACCENT);
        privacyLink.setPaintFlags(privacyLink.getPaintFlags() | android.graphics.Paint.UNDERLINE_TEXT_FLAG);
        privacyLink.setContentDescription("查看隐私政策");
        privacyLink.setOnClickListener(view -> openLoginDocument(PRIVACY_URL));
        legalRow.addView(privacyLink, wrapWrap());
        TextView childrenLink = MaiChatTheme.text(this, "《儿童隐私保护声明》", MaiChatTypographyTokens.Role.METADATA,
            MaiChatTheme.ACCENT);
        childrenLink.setPaintFlags(childrenLink.getPaintFlags() | android.graphics.Paint.UNDERLINE_TEXT_FLAG);
        childrenLink.setContentDescription("查看儿童隐私保护声明");
        childrenLink.setOnClickListener(view -> openLoginDocument(CHILDREN_URL));
        LinearLayout.LayoutParams childrenParams = matchWrap();
        childrenParams.setMargins(dp(28), dp(2), 0, 0);
        form.addView(childrenLink, childrenParams);

        // 密码与短信两种入口共享手机号和协议状态，切换只清除当前挑战而不丢手机号。
        Button alternate = MaiChatTypography.button(this);
        alternate.setAllCaps(false);
        alternate.setText(loginUsesPassword ? "验证码登录" :
            loginChallengeId.isEmpty() ? "密码登录" : "重新获取");
        alternate.setTextColor(MaiChatTheme.ACCENT);
        alternate.setBackgroundColor(Color.TRANSPARENT);
        LinearLayout.LayoutParams alternateParams = match(dp(42));
        alternateParams.setMargins(0, dp(14), 0, 0);
        form.addView(alternate, alternateParams);
        if (MaiChatAccountDeletionPanel.hasSavedReceipt(this)) {
            Button receipt = MaiChatTypography.button(this);
            receipt.setText("查看注销进度");
            receipt.setTextColor(MaiChatTheme.ACCENT);
            receipt.setBackgroundColor(Color.TRANSPARENT);
            receipt.setOnClickListener(view -> MaiChatAccountDeletionPanel.showSavedReceipt(this, () -> {}));
            form.addView(receipt, match(dp(42)));
        }

        // 主按钮以手机号、验证码或密码以及两项确认共同决定可用性，避免触发无效请求。
        Runnable updateLoginAppearance = () -> {
            boolean validAccount = loginUsesPassword ? !loginUserDraft.trim().isEmpty() :
                loginUserDraft.replaceAll("\\D", "").length() == 11;
            boolean enabled = !loginSubmitting && validAccount
                && loginAcceptedTerms && loginConfirmedAge
                && (!loginUsesPassword || !loginPasswordDraft.isEmpty())
                && (loginUsesPassword || loginChallengeId.isEmpty() || loginCodeDraft.length() == 6);
            login.setEnabled(enabled);
            login.setTextColor(MaiChatTheme.ON_ACCENT);
            login.setBackground(MaiChatTheme.rounded(
                enabled ? MaiChatTheme.ACCENT : MaiChatTheme.DISABLED,
                30,
                this
            ));
        };
        updateLoginAppearance.run();
        minimumAge.setOnCheckedChangeListener((button, checked) -> {
            loginConfirmedAge = checked;
            updateLoginAppearance.run();
        });
        agreement.setOnCheckedChangeListener((button, checked) -> {
            loginAcceptedTerms = checked;
            updateLoginAppearance.run();
        });
        account.addTextChangedListener(new SimpleTextWatcher() {
            @Override
            public void afterTextChanged(Editable editable) {
                loginUserDraft = editable.toString();
                loginError = "";
                updateLoginAppearance.run();
            }
        });
        if (challengeInput != null) {
            challengeInput.addTextChangedListener(new SimpleTextWatcher() {
                @Override public void afterTextChanged(Editable editable) {
                    if (loginUsesPassword) loginPasswordDraft = editable.toString();
                    else loginCodeDraft = editable.toString();
                    updateLoginAppearance.run();
                }
            });
        }
        View.OnClickListener submit = view -> {
            // 入队前再次校验，防止键盘提交绕过按钮禁用态；失败后保留用户已输入的内容。
            String enteredAccount = account.getText().toString().trim();
            if ((!loginUsesPassword && enteredAccount.replaceAll("\\D", "").length() != 11)
                || (loginUsesPassword && enteredAccount.isEmpty()) || loginSubmitting
                || !loginAcceptedTerms || !loginConfirmedAge) return;
            if (expireSmsChallenge()) {
                render();
                return;
            }
            loginSubmitting = true;
            loginError = "";
            login.setText("请稍候...");
            account.setEnabled(false);
            updateLoginAppearance.run();
            if (loginUsesPassword) {
                session.loginWithAccountPassword(enteredAccount, loginPasswordDraft,
                    loginConfirmedAge, error -> {
                    loginSubmitting = false;
                    loginError = error == null ? "" : error;
                    if (error == null) showInitialLogin = false;
                    render();
                });
            } else if (loginChallengeId.isEmpty()) {
                session.requestAccountCode(enteredAccount, loginConfirmedAge, (challengeId, error) -> {
                    if (destroyed || !session.requiresLogin()) return;
                    loginSubmitting = false;
                    loginError = error == null ? "" : error;
                    if (error == null) {
                        loginChallengeId = challengeId;
                        // Same five-minute validity as auth/sms/challenge. Resuming never extends it.
                        loginChallengeExpiry = SystemClock.elapsedRealtime() + 300_000L;
                    }
                    render();
                });
            } else {
                session.loginWithAccountCode(enteredAccount, loginChallengeId, loginCodeDraft,
                    loginConfirmedAge, error -> {
                    loginSubmitting = false;
                    loginError = error == null ? "" : error;
                    if (error == null) showInitialLogin = false;
                    render();
                });
            }
        };
        login.setOnClickListener(submit);
        alternate.setOnClickListener(view -> {
            if (loginSubmitting) return;
            loginCodeDraft = "";
            if (!loginUsesPassword && !loginChallengeId.isEmpty()) {
                loginChallengeId = "";
            } else {
                loginUsesPassword = !loginUsesPassword;
                loginChallengeId = "";
            }
            loginError = "";
            render();
        });
        account.setOnEditorActionListener((view, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                submit.onClick(view);
                return true;
            }
            return false;
        });
        page.requestFocus();
        scroll.addView(page, matchWrap());
        content.addView(scroll, matchMatch());
    }

    public SocialCredentialCallback socialCredentialCallback() {
        return socialCredentialCallback;
    }

    private void handleLocalSocialIntent(Intent intent) {
        if (intent == null || !BuildConfig.DEBUG || !BuildConfig.USE_LOCAL_UI_AUTH
            || !(Build.FINGERPRINT.contains("sdk_gphone")
                || Build.FINGERPRINT.contains("generic"))) return;
        String provider = intent.getStringExtra(EXTRA_LOCAL_SOCIAL_PROVIDER);
        String credential = intent.getStringExtra(EXTRA_LOCAL_SOCIAL_CREDENTIAL);
        intent.removeExtra(EXTRA_LOCAL_SOCIAL_PROVIDER);
        intent.removeExtra(EXTRA_LOCAL_SOCIAL_CREDENTIAL);
        if (provider != null && credential != null)
            socialCredentialCallback.onCredential(provider, credential);
    }

    private static String socialProviderName(String provider) {
        return "wechat".equals(provider) ? "微信" : "qq".equals(provider) ? "QQ" : "社交账号";
    }

    private void beginSocialLogin(String provider, String credential) {
        if (destroyed || loginSubmitting || socialBindingVisible || !session.requiresLogin()) return;
        if (!"wechat".equals(provider) && !"qq".equals(provider)) {
            loginError = "授权来源无效，请重试";
            render();
            return;
        }
        if (credential == null || credential.isEmpty()) {
            loginError = socialProviderName(provider) + "授权失败，请重试";
            render();
            return;
        }
        if (!loginAcceptedTerms || !loginConfirmedAge) {
            loginError = "请先确认年龄并同意协议";
            render();
            return;
        }
        loginSubmitting = true;
        socialAuthInFlight = true;
        loginError = "";
        render();
        session.loginWithSocialCredential(provider, credential, loginConfirmedAge,
            (result, error) -> {
                if (destroyed) return;
                loginSubmitting = false;
                socialAuthInFlight = false;
                if (error != null) {
                    loginError = error;
                    render();
                    return;
                }
                if (result != null && result.needsPhoneBinding()) {
                    socialProvider = provider;
                    socialBindingToken = result.bindingToken;
                    socialBindingExpiresAt = SystemClock.elapsedRealtime()
                        + result.expiresIn * 1000L;
                    socialPhoneDraft = loginUserDraft;
                    socialCodeDraft = "";
                    socialChallengeId = "";
                    socialBindingError = "";
                    socialBindingVisible = true;
                    render();
                } else if (result != null && result.isSignedIn()) {
                    clearSocialBinding();
                    showInitialLogin = false;
                    render();
                } else {
                    loginError = "登录服务返回的账号数据无效";
                    render();
                }
            });
    }

    private boolean socialBindingExpired() {
        return socialBindingExpiresAt <= SystemClock.elapsedRealtime();
    }

    private void clearSocialBinding() {
        socialUiHandler.removeCallbacks(socialBindingTick);
        socialBindingCountdown = null;
        socialBindingVisible = false;
        socialSubmitting = false;
        socialProvider = "";
        socialBindingToken = "";
        socialPhoneDraft = "";
        socialCodeDraft = "";
        socialChallengeId = "";
        socialBindingError = "";
        socialBindingExpiresAt = 0;
    }

    private void renderSocialBinding() {
        socialUiHandler.removeCallbacks(socialBindingTick);
        socialBindingCountdown = null;
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackgroundColor(MaiChatTheme.PANEL);
        LinearLayout outer = new LinearLayout(this);
        outer.setGravity(Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(0, dp(8), 0, dp(32));
        int width = Math.min(dp(420), getResources().getDisplayMetrics().widthPixels - dp(56));
        outer.addView(form, new LinearLayout.LayoutParams(width, -2));
        scroll.addView(outer, new ScrollView.LayoutParams(-1, -2));
        content.addView(scroll, matchMatch());

        LinearLayout back = new LinearLayout(this);
        back.setGravity(Gravity.CENTER_VERTICAL);
        back.setContentDescription("返回手机号登录");
        TextView backArrow = MaiChatTheme.symbol(this, "‹", 30, MaiChatTheme.TEXT);
        backArrow.setGravity(Gravity.CENTER);
        back.addView(backArrow, new LinearLayout.LayoutParams(dp(30), dp(44)));
        TextView backLabel = MaiChatTheme.text(this, "返回", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        back.addView(backLabel, new LinearLayout.LayoutParams(dp(44), dp(44)));
        form.addView(back, new LinearLayout.LayoutParams(dp(88), dp(44)));
        back.setOnClickListener(view -> {
            clearSocialBinding();
            render();
        });
        TextView title = MaiChatTheme.label(this, "验证手机号", MaiChatTypographyTokens.Role.HEADING1, MaiChatTheme.TEXT);
        LinearLayout.LayoutParams titleParams = match(dp(48));
        titleParams.setMargins(0, dp(8), 0, 0);
        form.addView(title, titleParams);
        TextView explanation = MaiChatTheme.text(this,
            "首次使用" + socialProviderName(socialProvider) + "登录，需要验证手机号并绑定账号。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        explanation.setLineSpacing(dp(4), 1);
        form.addView(explanation, matchWrap());

        if (socialBindingExpired()) {
            TextView expired = MaiChatTheme.label(this,
                "授权已过期，请返回登录页重新授权。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.DANGER);
            LinearLayout.LayoutParams expiredParams = matchWrap();
            expiredParams.setMargins(0, dp(24), 0, 0);
            form.addView(expired, expiredParams);
            return;
        }

        socialBindingCountdown = MaiChatTheme.text(this, "", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        LinearLayout.LayoutParams countdownParams = match(dp(28));
        countdownParams.setMargins(0, dp(10), 0, 0);
        form.addView(socialBindingCountdown, countdownParams);
        socialUiHandler.post(socialBindingTick);

        EditText phone = MaiChatTypography.input(this);
        phone.setSingleLine(true);
        MaiChatTypography.apply(phone, MaiChatTypographyTokens.Role.BODY);
        phone.setHint("输入手机号");
        phone.setInputType(android.text.InputType.TYPE_CLASS_PHONE);
        phone.setPadding(dp(16), 0, dp(16), 0);
        phone.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 30, this));
        phone.setText(socialPhoneDraft);
        phone.setSelection(phone.length());
        LinearLayout.LayoutParams phoneParams = match(dp(56));
        phoneParams.setMargins(0, dp(14), 0, 0);
        form.addView(phone, phoneParams);

        EditText code = null;
        if (!socialChallengeId.isEmpty()) {
            code = MaiChatTypography.input(this);
            code.setSingleLine(true);
            MaiChatTypography.apply(code, MaiChatTypographyTokens.Role.BODY);
            code.setHint("输入六位验证码");
            code.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
            code.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(6)});
            code.setPadding(dp(16), 0, dp(16), 0);
            code.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 30, this));
            code.setText(socialCodeDraft);
            LinearLayout.LayoutParams codeParams = match(dp(56));
            codeParams.setMargins(0, dp(14), 0, 0);
            form.addView(code, codeParams);
        }

        TextView errorText = MaiChatTheme.label(this, socialBindingError, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.DANGER);
        errorText.setVisibility(socialBindingError.isEmpty() ? View.GONE : View.VISIBLE);
        LinearLayout.LayoutParams errorParams = matchWrap();
        errorParams.setMargins(0, dp(14), 0, 0);
        form.addView(errorText, errorParams);
        Button submit = MaiChatTypography.button(this);
        submit.setText(socialSubmitting ? "请稍候..." :
            socialChallengeId.isEmpty() ? "获取验证码" : "绑定并登录");
        MaiChatTypography.apply(submit, MaiChatTypographyTokens.Role.HEADING3);
        submit.setTextColor(MaiChatTheme.ON_ACCENT);
        submit.setAllCaps(false);
        submit.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams submitParams = match(dp(54));
        submitParams.setMargins(0, dp(24), 0, 0);
        form.addView(submit, submitParams);
        Runnable updateSubmit = () -> {
            String number = socialPhoneDraft.replaceAll("\\D", "");
            boolean valid = number.length() == 11 && !socialSubmitting
                && (socialChallengeId.isEmpty() || socialCodeDraft.matches("[0-9]{6}"));
            submit.setEnabled(valid);
            submit.setBackground(MaiChatTheme.rounded(
                valid ? MaiChatTheme.ACCENT : MaiChatTheme.DISABLED, 30, this));
        };
        EditText codeInput = code;
        Button[] resendButton = new Button[1];
        phone.addTextChangedListener(new SimpleTextWatcher() {
            @Override public void afterTextChanged(Editable value) {
                String updated = value.toString();
                if (!updated.equals(socialPhoneDraft)) {
                    socialPhoneDraft = updated;
                    if (!socialChallengeId.isEmpty()) {
                        socialChallengeId = "";
                        socialCodeDraft = "";
                        submit.setText("获取验证码");
                        if (codeInput != null) codeInput.setVisibility(View.GONE);
                        if (resendButton[0] != null) resendButton[0].setVisibility(View.GONE);
                    }
                }
                updateSubmit.run();
            }
        });
        if (code != null) {
            code.addTextChangedListener(new SimpleTextWatcher() {
                @Override public void afterTextChanged(Editable value) {
                    socialCodeDraft = value.toString();
                    updateSubmit.run();
                }
            });
        }
        updateSubmit.run();
        submit.setOnClickListener(view -> submitSocialBinding());
        if (!socialChallengeId.isEmpty()) {
            Button resend = MaiChatTypography.button(this);
            resend.setText("重新获取验证码");
            MaiChatTypography.apply(resend, MaiChatTypographyTokens.Role.DETAIL);
            resend.setTextColor(MaiChatTheme.ACCENT);
            resend.setAllCaps(false);
            resend.setBackgroundColor(Color.TRANSPARENT);
            resendButton[0] = resend;
            LinearLayout.LayoutParams resendParams = match(dp(44));
            resendParams.setMargins(0, dp(8), 0, 0);
            form.addView(resend, resendParams);
            resend.setOnClickListener(view -> {
                if (socialSubmitting) return;
                socialChallengeId = "";
                socialCodeDraft = "";
                socialBindingError = "";
                render();
            });
        }
        TextView notice = MaiChatTheme.text(this,
            "验证码用于绑定" + socialProviderName(socialProvider)
                + "身份；已有手机号沿用原账号。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        notice.setLineSpacing(dp(4), 1);
        LinearLayout.LayoutParams noticeParams = matchWrap();
        noticeParams.setMargins(0, dp(22), 0, 0);
        form.addView(notice, noticeParams);
    }

    private void submitSocialBinding() {
        if (socialSubmitting || !socialBindingVisible) return;
        if (socialBindingExpired()) {
            socialBindingError = "授权已过期，请返回重新授权";
            render();
            return;
        }
        String phone = socialPhoneDraft.trim();
        if (phone.replaceAll("\\D", "").length() != 11) return;
        String token = socialBindingToken;
        socialSubmitting = true;
        socialBindingError = "";
        hideKeyboard();
        render();
        if (socialChallengeId.isEmpty()) {
            session.requestSocialBindCode(phone, loginConfirmedAge, (challengeId, error) -> {
                if (destroyed || !socialBindingVisible || !token.equals(socialBindingToken)) return;
                socialSubmitting = false;
                socialBindingError = error == null ? "" : error;
                if (error == null) socialChallengeId = challengeId;
                render();
            });
        } else {
            String challengeId = socialChallengeId;
            String code = socialCodeDraft;
            if (!code.matches("[0-9]{6}")) {
                socialSubmitting = false;
                render();
                return;
            }
            session.bindSocialPhone(token, phone, challengeId, code, loginConfirmedAge,
                error -> {
                    if (destroyed || !socialBindingVisible || !token.equals(socialBindingToken))
                        return;
                    socialSubmitting = false;
                    if (error != null) {
                        socialBindingError = error;
                        render();
                        return;
                    }
                    clearSocialBinding();
                    showInitialLogin = false;
                    render();
                });
        }
    }

    private void openLoginDocument(String url) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (android.content.ActivityNotFoundException error) {
            toast("无法打开协议页面");
        }
    }

    // The root already applies the system insets. Draw just the app bar
    // and its hairline so that the two edges keep the same visual weight.
    private android.graphics.drawable.Drawable barSurface(boolean topEdge) {
        return chatChrome.barSurface(topEdge);
    }

    private View bottomTabBar() {
        LinearLayout outside = new LinearLayout(this);
        outside.setOrientation(LinearLayout.VERTICAL);
        outside.setBackground(barSurface(true));

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER);
        bar.setPadding(dp(12), dp(10), dp(12), dp(12));
        outside.addView(bar, new LinearLayout.LayoutParams(-1, 0, 1));
        bar.addView(tabButton(RemoteIMTab.MESSAGES), weightMatch());
        bar.addView(tabButton(RemoteIMTab.CLOUD), weightMatch());
        bar.addView(tabButton(RemoteIMTab.ASSISTANT), weightMatch());
        bar.addView(tabButton(RemoteIMTab.CONTACTS), weightMatch());
        bar.addView(tabButton(RemoteIMTab.ME), weightMatch());
        return outside;
    }

    private View tabButton(RemoteIMTab tab) {
        FrameLayout button = new FrameLayout(this);
        boolean selected = activeTab == tab;
        button.setContentDescription(tab.title());
        button.setSelected(selected);
        button.setClickable(true);
        button.setFocusable(true);

        ImageView icon = new ImageView(this);
        icon.setImageResource(tabIconResource(tab, selected));
        icon.setColorFilter(selected ? tabAccentColor(tab) : MaiChatTheme.SECONDARY);
        // Only the selected glyph changes; the original tab surface and inactive gray remain.
        if (selected) MaiNavigationIcons.apply(icon);
        FrameLayout.LayoutParams iconParams = new FrameLayout.LayoutParams(
            dp(23), dp(23), Gravity.CENTER);
        button.addView(icon, iconParams);

        if ((tab == RemoteIMTab.MESSAGES && session.totalUnreadCount() > 0)
            || (tab == RemoteIMTab.ASSISTANT && sessionUnread > 0)) {
            boolean assistant = tab == RemoteIMTab.ASSISTANT;
            TextView badge = new TextView(this);
            badge.setBackground(MaiChatTheme.rounded(MaiChatTheme.DANGER, 9, this));
            badge.setTextColor(Color.WHITE);
            badge.setTextSize(11);
            badge.setIncludeFontPadding(false);
            badge.setGravity(Gravity.CENTER);
            badge.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
            boolean countBadge = assistant || session.rooms() != null;
            if (countBadge) {
                int count = assistant ? sessionUnread : session.totalUnreadCount();
                badge.setText(count > 99 ? "99+" : String.valueOf(count));
                badge.setMinimumWidth(dp(16));
                badge.setPadding(dp(4), 0, dp(4), 0);
            }
            FrameLayout.LayoutParams badgeParams = new FrameLayout.LayoutParams(
                countBadge ? -2 : dp(6), dp(countBadge ? 16 : 6), Gravity.CENTER);
            badge.setTranslationX(dp(12));
            badge.setTranslationY(-dp(10));
            button.addView(badge, badgeParams);
        }
        button.setOnClickListener(view -> {
            if (settingsSubmissionInFlight()) return;
            cancelVoiceRecording();
            if (tab != activeTab && MaiChatPreferences.haptics(this))
                view.performHapticFeedback(android.view.HapticFeedbackConstants.CLOCK_TICK);
            if (tab == RemoteIMTab.ME && activeTab == RemoteIMTab.ME) mePage = MePage.HOME;
            activeTab = tab;
            if (activeChatUserId != null) session.setConversationVisible(activeChatUserId, false);
            activeChatUserId = null;
            if (activeGroupId != null) session.setGroupConversationVisible(activeGroupId, false);
            activeGroupId = null;
            render();
            if (tab == RemoteIMTab.CONTACTS) {
                session.refreshAcceptedFriends();
                WorkstationChannel studio = session.studio();
                if (studio != null) studio.refresh();
            }
        });
        return button;
    }

    private int tabIconResource(RemoteIMTab tab, boolean selected) {
        switch (tab) {
            case MESSAGES: return selected ? R.drawable.ic_nav_messages_filled : R.drawable.ic_nav_messages;
            case CLOUD: return selected ? R.drawable.ic_nav_cloud_filled : R.drawable.ic_nav_cloud;
            case ASSISTANT: return selected ? R.drawable.ic_nav_assistant_filled : R.drawable.ic_nav_assistant;
            case CONTACTS: return selected ? R.drawable.ic_nav_contacts_filled : R.drawable.ic_nav_contacts;
            case REMOTE: return R.drawable.ic_nav_remote;
            case ME: return selected ? R.drawable.ic_nav_profile_filled : R.drawable.ic_nav_profile;
        }
        return R.drawable.ic_nav_messages;
    }

    private int tabAccentColor(RemoteIMTab tab) {
        switch (tab) {
            case MESSAGES: return MaiChatTheme.ACCENT;
            case CLOUD: return MaiChatTheme.ACCENT;
            case ASSISTANT: return MaiChatTheme.ACCENT;
            case CONTACTS: return MaiChatTheme.ACCENT;
            case REMOTE: return MaiChatTheme.ACCENT;
            case ME: return MaiChatTheme.ACCENT;
        }
        return MaiChatTheme.ACCENT;
    }

    // The list and the landscape sidebar expose only the signed-in user's desktops.
    private FrameLayout conversationHeader() {
        FrameLayout header = pageNavigation(null, null);
        header.setBackground(barSurface(false));
        LinearLayout actions = new LinearLayout(this);
        actions.setGravity(Gravity.CENTER_VERTICAL);
        if (session.remoteDesktop() != null) {
            String identity = session.passwordChangeIdentity();
            String owner = session.settings().loginUserId();
            View computer = navigationIcon(R.drawable.ic_nav_remote, "我的电脑");
            computer.setOnClickListener(v -> openRemoteDesktop(owner, identity, true));
            LinearLayout.LayoutParams computerParams = new LinearLayout.LayoutParams(dp(44), dp(44));
            computerParams.setMarginEnd(dp(14));
            actions.addView(computer, computerParams);
        }
        View plus = navigationIcon(R.drawable.ic_ui_plus, "新建聊天");
        plus.setOnClickListener(this::showMessageActionMenu);
        actions.addView(plus, new LinearLayout.LayoutParams(dp(44), dp(44)));
        FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(-2, -2,
            Gravity.END | Gravity.CENTER_VERTICAL);
        params.setMarginEnd(dp(16));
        header.addView(actions, params);
        return header;
    }

    private void renderConversationList() {
        content.addView(conversationHeader(), match(dp(54)));
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        conversationScroll = scroll;
        LinearLayout rows = new LinearLayout(this);
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setBackgroundColor(MaiChatTheme.PANEL);
        currentConversationRows = rows;
        // Subscribe for exactly the lifetime of this list, including split view.
        WorkstationChannel studio = session.studio();
        if (studio != null) rows.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            Runnable unsubscribe;
            final Runnable refresh = new Runnable() {
                @Override public void run() {
                    if (destroyed || rows != currentConversationRows || !rows.isAttachedToWindow()
                            || session.studio() != studio) return;
                    renderConversationRows(rows, "", Collections.emptyList(), false);
                    long expiry = Long.MAX_VALUE;
                    for (StudioInbox.Device d : studio.devices())
                        if (studio.current(d)) expiry = Math.min(expiry, d.expires);
                    if (expiry != Long.MAX_VALUE) rows.postDelayed(this, Math.max(1, expiry - System.currentTimeMillis()));
                }
            };
            @Override public void onViewAttachedToWindow(View view) {
                unsubscribe = studio.subscribe(() -> {
                    rows.removeCallbacks(refresh);
                    rows.post(refresh);
                });
                rows.post(refresh);
            }
            @Override public void onViewDetachedFromWindow(View view) {
                rows.removeCallbacks(refresh);
                if (unsubscribe != null) unsubscribe.run();
            }
        });
        scroll.addView(rows, matchWrap());
        content.addView(scroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            0,
            1
        ));
        renderConversationRows(rows, "", Collections.emptyList(), false);
        renderedConversationFingerprint = conversationFingerprint();
    }

    private long conversationFingerprint() {
        // 连接成功会启用远端头像，在线状态会改变头像角标；它们也是列表内容的一部分。
        long hash = session.connectionState().hashCode();
        for (RemoteIMContact contact : session.chatState().contacts()) {
            hash = hash * 31 + contact.userId().hashCode();
            hash = hash * 31 + (session.roomFlags(false, contact.userId()).pinned ? 1 : 0);
            hash = hash * 31 + contact.displayName().hashCode();
            hash = hash * 31 + contact.avatarUrl().hashCode();
            hash = hash * 31 + session.presenceStatus(contact.userId()).hashCode();
            RemoteIMMessage latest = latestMessage(contact.userId());
            if (latest != null) {
                hash = hash * 31 + latest.id().hashCode();
                hash = hash * 31 + latest.text().hashCode();
            }
            hash = hash * 31 + session.unreadCount(contact.userId());
        }
        for (RemoteIMGroup group : session.groups()) {
            hash = hash * 31 + group.groupId().hashCode();
            hash = hash * 31 + group.name().hashCode();
            RemoteIMGroupMessage latest = session.latestGroupMessage(group.groupId());
            if (latest != null) hash = hash * 31 + latest.id().hashCode() + latest.text().hashCode();
            hash = hash * 31 + (session.roomFlags(true, group.groupId()).pinned ? 1 : 0);
            hash = hash * 31 + session.groupUnreadCount(group.groupId());
        }
        return hash * 31 + session.mediaRevision();
    }

    private void renderLandscapeIm() {
        LinearLayout columns = new LinearLayout(this);
        columns.setOrientation(LinearLayout.HORIZONTAL);
        content.addView(columns, matchMatch());

        LinearLayout sidebar = new LinearLayout(this);
        sidebar.setOrientation(LinearLayout.VERTICAL);
        sidebar.setBackgroundColor(MaiChatTheme.PAGE);
        int widthDp = getResources().getConfiguration().screenWidthDp;
        int sidebarDp = Math.min(Math.max((int) (widthDp * 0.32f), 280), 360);
        columns.addView(sidebar, new LinearLayout.LayoutParams(dp(sidebarDp), -1));
        View divider = new View(this);
        divider.setBackgroundColor(MaiChatTheme.BORDER);
        columns.addView(divider, new LinearLayout.LayoutParams(dp(1), -1));
        LinearLayout detail = new LinearLayout(this);
        detail.setOrientation(LinearLayout.VERTICAL);
        detail.setBackgroundColor(MaiChatTheme.PANEL);
        columns.addView(detail, new LinearLayout.LayoutParams(0, -1, 1));
        landscapeConversationPane = sidebar;
        landscapeConversationDivider = divider;

        content = sidebar;
        renderConversationList();
        // The two columns share a single resting divider baseline.
        sidebar.addView(bottomTabBar(), match(dp(ChatComposerStyle.SPLIT_BAR_DP)));
        content = detail;
        if (activeChatUserId != null) renderChatDetail(activeChatUserId);
        else if (activeGroupId != null) renderGroupDetail(activeGroupId);
        else detail.addView(emptyState("◇", "选择一个对话", "从左侧选择联系人开始聊天。"), matchMatch());
        columns.post(this::updateLandscapeConversationLayout);
    }

    // 用当前搜索条件生成会话列表行；搜索命中消息时保留其所属会话，避免打开错误联系人。
    // 每次重绘以稳定的会话标识绑定点击事件，不依赖行在列表中的当前位置。
    private void renderConversationRows(
        LinearLayout rows,
        String queryValue,
        List<RemoteIMMessageSearchHit> messageHits,
        boolean searchingMessages
    ) {
        rows.removeAllViews();
        String query = queryValue == null ? "" : queryValue.trim().toLowerCase(Locale.ROOT);
        List<RemoteIMContact> contacts = new ArrayList<>(session.chatState().contacts());
        List<RemoteIMGroup> groups = new ArrayList<>(session.groups());
        groups.removeIf(group -> !query.isEmpty()
            && !group.name().toLowerCase(Locale.ROOT).contains(query)
            && (session.latestGroupMessage(group.groupId()) == null
                || !session.latestGroupMessage(group.groupId()).text()
                    .toLowerCase(Locale.ROOT).contains(query)));
        contacts.removeIf(contact -> {
            if (query.isEmpty()) return false;
            RemoteIMMessage latest = latestMessage(contact.userId());
            return !contact.userId().toLowerCase(Locale.ROOT).contains(query)
                && !contact.displayName().toLowerCase(Locale.ROOT).contains(query)
                && (latest == null || !latest.text().toLowerCase(Locale.ROOT).contains(query));
        });
        List<Object> conversations = new ArrayList<>();
        conversations.addAll(groups); conversations.addAll(contacts);
        conversations.addAll(StudioRecent.list(session.studio(), query));
        conversations.sort((left,right) -> {
            int pinned = Boolean.compare(pinnedRoom(right), pinnedRoom(left));
            if (pinned != 0) return pinned;
            long leftTime = conversationTime(left), rightTime = conversationTime(right);
            return leftTime == rightTime ? conversationTitle(left).compareToIgnoreCase(conversationTitle(right))
                : Long.compare(rightTime,leftTime);
        });
        if (!query.isEmpty() && !conversations.isEmpty())
            rows.addView(searchSectionLabel("会话"), match(dp(34)));
        for (Object item : conversations) {
            if (item instanceof StudioRecent) {
                StudioRecent recent = (StudioRecent)item;
                rows.addView(summaryRow("工", recent.title, recent.preview, recent.time, recent.room.unread,
                    false, () -> openStudio(recent.device, recent.room)), match(dp(72)));
                continue;
            }
            if (item instanceof RemoteIMGroup) {
                rows.addView(groupConversationRow((RemoteIMGroup) item), match(dp(72)));
                continue;
            }
            RemoteIMContact contact = (RemoteIMContact) item;
            View rowContent = conversationRow(contact);
            SwipeActionRow row = new SwipeActionRow(
                this,
                rowContent,
                "清空消息",
                MaiChatTheme.DANGER,
                () -> confirm(
                    "清空聊天记录？",
                    "将清空与 " + contact.displayName() + " 的消息，但保留该好友。",
                    "清空",
                    () -> session.clearHistory(contact.userId())
                )
            );
            rows.addView(row, match(dp(72)));
        }

        if (searchingMessages) {
            TextView loading = MaiChatTheme.text(this, "正在搜索全部消息…", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
            loading.setGravity(Gravity.CENTER_VERTICAL);
            loading.setPadding(dp(16), 0, dp(16), 0);
            rows.addView(loading, match(dp(48)));
        } else if (!query.isEmpty() && messageHits != null && !messageHits.isEmpty()) {
            rows.addView(searchSectionLabel("消息"), match(dp(34)));
            for (RemoteIMMessageSearchHit hit : messageHits) {
                rows.addView(messageSearchResultRow(hit), match(dp(72)));
            }
        }

        if (conversations.isEmpty()
            && !searchingMessages
            && (messageHits == null || messageHits.isEmpty())) {
            String title = query.isEmpty() ? "暂无会话" : "没有搜索结果";
            String detail = query.isEmpty()
                ? "到通讯录添加好友账号后即可开始聊天。"
                : "换个关键词再试试。";
            LinearLayout empty = new LinearLayout(this);
            empty.setOrientation(LinearLayout.VERTICAL);
            empty.setGravity(Gravity.CENTER_HORIZONTAL);
            empty.setPadding(dp(24), dp(96), dp(24), dp(30));
            ImageView icon = new ImageView(this);
            icon.setImageResource(R.drawable.ic_nav_messages);
            icon.setColorFilter(MaiChatTheme.SECONDARY);
            empty.addView(icon, new LinearLayout.LayoutParams(dp(42), dp(42)));
            TextView heading = MaiChatTheme.label(this, title, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
            heading.setGravity(Gravity.CENTER);
            LinearLayout.LayoutParams headingParams = matchWrap();
            headingParams.topMargin = dp(16);
            empty.addView(heading, headingParams);
            TextView explanation = MaiChatTheme.text(this, detail, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
            explanation.setGravity(Gravity.CENTER);
            LinearLayout.LayoutParams explanationParams = matchWrap();
            explanationParams.topMargin = dp(8);
            empty.addView(explanation, explanationParams);
            rows.addView(empty, matchWrap());
        }
    }

    private boolean pinnedRoom(Object item) {
        if (item instanceof RemoteIMGroup) return session.roomFlags(true, ((RemoteIMGroup)item).groupId()).pinned;
        return item instanceof RemoteIMContact && session.roomFlags(false, ((RemoteIMContact)item).userId()).pinned;
    }

    private long conversationTime(Object item) {
        if (item instanceof StudioRecent) return ((StudioRecent)item).time;
        if (item instanceof RemoteIMGroup) {
            RemoteIMGroupMessage message = session.latestGroupMessage(((RemoteIMGroup) item).groupId());
            return message == null ? 0 : message.createdAtMillis();
        }
        RemoteIMMessage message = latestMessage(((RemoteIMContact) item).userId());
        return message == null ? 0 : message.createdAtMillis();
    }

    private String conversationTitle(Object item) {
        if (item instanceof StudioRecent) return ((StudioRecent)item).title;
        return item instanceof RemoteIMGroup ? ((RemoteIMGroup) item).name()
            : ((RemoteIMContact) item).displayName();
    }

    private TextView searchSectionLabel(String title) {
        TextView label = MaiChatTheme.label(this, title, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        label.setGravity(Gravity.BOTTOM);
        label.setPadding(dp(16), 0, dp(16), dp(6));
        label.setBackgroundColor(MaiChatTheme.PAGE);
        return label;
    }

    private View messageSearchResultRow(RemoteIMMessageSearchHit hit) {
        RemoteIMContact contact = contact(hit.peerUserId());
        RemoteIMMessage message = hit.message();
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(16), dp(7), dp(16), dp(7));
        row.setBackgroundColor(MaiChatTheme.PANEL);

        LinearLayout heading = new LinearLayout(this);
        heading.setGravity(Gravity.CENTER_VERTICAL);
        TextView name = MaiChatTheme.label(
            this,
            contact == null ? hit.peerUserId() : contact.displayName(), MaiChatTypographyTokens.Role.DETAIL,
            MaiChatTheme.TEXT
        );
        heading.addView(name, new LinearLayout.LayoutParams(0, dp(24), 1));
        heading.addView(
            MaiChatTheme.text(this, timestamp(message.createdAtMillis()), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY),
            wrapWrap()
        );
        row.addView(heading, match(dp(24)));

        TextView digest = MaiChatTheme.text(this, message.text(), MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        digest.setSingleLine(true);
        digest.setEllipsize(TextUtils.TruncateAt.END);
        row.addView(digest, match(dp(26)));
        row.setOnClickListener(view -> openMessageSearchHit(hit));
        return row;
    }

    private View conversationRow(RemoteIMContact contact) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(16), 0, dp(16), 0);
        row.setBackgroundColor(renderedLandscapeIm && contact.userId().equals(activeChatUserId)
            ? MaiChatTheme.ACCENT_SOFT : MaiChatTheme.PANEL);
        row.addView(avatar(contact, true, 42), new LinearLayout.LayoutParams(dp(42), dp(42)));

        LinearLayout text = new LinearLayout(this);
        text.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams textParams = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
        textParams.setMargins(dp(12), 0, 0, 0);
        row.addView(text, textParams);

        LinearLayout titleLine = new LinearLayout(this);
        titleLine.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = MaiChatTheme.label(this, contact.displayName(), MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        titleLine.addView(title, new LinearLayout.LayoutParams(0, dp(24), 1));
        RemoteIMMessage latest = latestMessage(contact.userId());
        if (latest != null) {
            TextView time = MaiChatTheme.text(this, timestamp(latest.createdAtMillis()), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
            titleLine.addView(time, wrapWrap());
        }
        text.addView(titleLine, match(dp(24)));

        LinearLayout subtitleLine = new LinearLayout(this);
        subtitleLine.setGravity(Gravity.CENTER_VERTICAL);
        TextView subtitle = MaiChatTheme.text(
            this,
            latest == null ? "暂无消息" : latest.text(), MaiChatTypographyTokens.Role.DETAIL,
            MaiChatTheme.SECONDARY
        );
        subtitle.setSingleLine(true);
        subtitle.setEllipsize(TextUtils.TruncateAt.END);
        subtitleLine.addView(subtitle, new LinearLayout.LayoutParams(0, dp(22), 1));
        int unread = session.unreadCount(contact.userId());
        if (unread > 0) subtitleLine.addView(unreadBadge(unread), wrapWrap());
        text.addView(subtitleLine, match(dp(22)));

        row.setOnClickListener(view -> openChat(contact.userId()));
        return row;
    }

    private void showMessageActionMenu(View anchor) {
        LinearLayout menu = new LinearLayout(this);
        menu.setOrientation(LinearLayout.VERTICAL);
        menu.setPadding(dp(6), dp(6), dp(6), dp(6));
        menu.setBackground(MaiChatTheme.popup(10, this));
        PopupWindow popup = new PopupWindow(menu, dp(184),
            ViewGroup.LayoutParams.WRAP_CONTENT, true);
        String[] labels = {"发起群聊", "添加朋友", "扫一扫"};
        Runnable[] actions = {this::showCreateGroupDialog, this::showAddContactDialog,
            () -> startActivityForResult(new Intent(this, FriendQrScanActivity.class), REQUEST_FRIEND_SCAN)};
        for (int index = 0; index < labels.length; index++) {
            int selected = index;
            TextView row = MaiChatTheme.label(this, labels[index], MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(16), 0, dp(12), 0);
            row.setContentDescription(labels[index]);
            row.setOnClickListener(view -> { popup.dismiss(); actions[selected].run(); });
            menu.addView(row, match(dp(48)));
        }
        popup.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        popup.setOutsideTouchable(true);
        popup.setElevation(dp(10));
        popup.showAsDropDown(anchor, -dp(128), dp(2));
    }

    private void openStudio(StudioInbox.Device device, StudioInbox.Room room) {
        WorkstationChannel studio = session.studio();
        if (studio == null || !studio.readable(device) || studioDialog != null) return;
        StudioDialog next = new StudioDialog(this, studio);
        next.setOnDismissListener(ignored -> {
            if (studioDialog == next) studioDialog = null;
            if (!destroyed && currentConversationRows != null && session.studio() == studio)
                renderConversationRows(currentConversationRows, "", Collections.emptyList(), false);
        });
        if (room == null) next.showDevice(device);
        else next.showRoom(device, room);
        if (next.isShowing()) studioDialog = next;
    }

    private View groupConversationRow(RemoteIMGroup group) {
        RemoteIMGroupMessage latest = session.latestGroupMessage(group.groupId());
        return summaryRow("群", group.name(), latest == null ? group.memberCount() + " 位成员" : latest.text(),
            latest == null ? 0 : latest.createdAtMillis(), session.groupUnreadCount(group.groupId()),
            renderedLandscapeIm && group.groupId().equals(activeGroupId), () -> openGroup(group.groupId()));
    }

    private View summaryRow(String avatarText, String name, String preview, long created, int unread,
                            boolean selected, Runnable open) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(16), 0, dp(16), 0);
        row.setBackgroundColor(selected
            ? MaiChatTheme.ACCENT_SOFT : MaiChatTheme.PANEL);
        TextView avatar = MaiChatTheme.label(this, avatarText, MaiChatTypographyTokens.Role.HEADING3, MaiChatTheme.LINK);
        avatar.setGravity(Gravity.CENTER);
        avatar.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 11, this));
        row.addView(avatar, new LinearLayout.LayoutParams(dp(42), dp(42)));

        LinearLayout text = new LinearLayout(this);
        text.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams textParams = new LinearLayout.LayoutParams(0, -2, 1);
        textParams.leftMargin = dp(12);
        row.addView(text, textParams);
        LinearLayout titleLine = new LinearLayout(this);
        titleLine.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = MaiChatTheme.label(this, name, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        title.setSingleLine(true); title.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        titleLine.addView(title, new LinearLayout.LayoutParams(0, dp(24), 1));
        if (created > 0) titleLine.addView(MaiChatTheme.text(this,
            timestamp(created), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY), wrapWrap());
        text.addView(titleLine, match(dp(24)));
        LinearLayout subtitleLine = new LinearLayout(this);
        subtitleLine.setGravity(Gravity.CENTER_VERTICAL);
        TextView subtitle = MaiChatTheme.text(this, preview, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        subtitle.setSingleLine(true); subtitle.setEllipsize(TextUtils.TruncateAt.END);
        subtitleLine.addView(subtitle, new LinearLayout.LayoutParams(0, dp(22), 1));
        if (unread > 0) subtitleLine.addView(unreadBadge(unread), wrapWrap());
        text.addView(subtitleLine, match(dp(22)));
        row.setContentDescription(name + ("群".equals(avatarText) ? " 群聊" : " 工作站") + (unread > 0 ? " " + unread + " 条未读" : ""));
        row.setOnClickListener(view -> open.run());
        return row;
    }

    private void showCreateGroupDialog() {
        session.refreshAcceptedFriends();
        List<RemoteIMContact> friends = new ArrayList<>(session.acceptedFriends());
        friends.sort((left,right) -> left.displayName().compareToIgnoreCase(right.displayName()));
        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(dp(20), dp(6), dp(20), dp(10));
        EditText name = MaiChatTypography.input(this);
        name.setHint("群聊名称（最多 30 字）");
        name.setSingleLine(true);
        name.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(30)});
        form.addView(name, match(dp(52)));
        TextView membersLabel = MaiChatTheme.label(this, "邀请好友 · 已选 0 人", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
        LinearLayout.LayoutParams labelParams = match(dp(42));
        labelParams.topMargin = dp(8);
        form.addView(membersLabel,labelParams);
        ScrollView scroll = new ScrollView(this);
        LinearLayout rows = new LinearLayout(this);
        rows.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(rows,matchWrap());
        form.addView(scroll,new LinearLayout.LayoutParams(-1,
            dp(friends.isEmpty() ? 92 : Math.min(260,Math.max(58,friends.size() * 48)))));
        java.util.Set<String> selected = new java.util.LinkedHashSet<>();
        if (friends.isEmpty()) {
            TextView empty = MaiChatTheme.text(this,"还没有可以邀请的好友，请先添加朋友。", MaiChatTypographyTokens.Role.DETAIL,
                MaiChatTheme.SECONDARY);
            empty.setGravity(Gravity.CENTER_VERTICAL);
            rows.addView(empty,match(dp(70)));
        }
        for (RemoteIMContact friend : friends) {
            CheckBox check = MaiChatTypography.checkBox(this);
            check.setText(friend.displayName());
            MaiChatTypography.apply(check, MaiChatTypographyTokens.Role.DETAIL);
            check.setContentDescription("邀请 " + friend.displayName());
            check.setOnCheckedChangeListener((button,checked) -> {
                if (checked && selected.size() >= 19) {
                    button.setChecked(false); toast("最多邀请 19 位好友"); return;
                }
                if (checked) selected.add(friend.userId()); else selected.remove(friend.userId());
                membersLabel.setText("邀请好友 · 已选 " + selected.size() + " 人");
            });
            rows.addView(check,match(dp(48)));
        }
        TextView error = MaiChatTheme.text(this,"最多邀请 19 位好友，含你共 20 人", MaiChatTypographyTokens.Role.METADATA,
            MaiChatTheme.SECONDARY);
        error.setPadding(0,dp(8),0,0);
        form.addView(error,matchWrap());
        AlertDialog dialog = new AlertDialog.Builder(this)
            .setTitle("发起群聊")
            .setView(form)
            .setNegativeButton("取消",null)
            .setPositiveButton(friends.isEmpty() ? "添加朋友" : "创建群聊",null)
            .create();
        final boolean[] creating = {false};
        final RemoteIMGroup[] recovered = {null};
        dialog.setOnShowListener(ignored -> dialog.getButton(AlertDialog.BUTTON_POSITIVE)
            .setOnClickListener(view -> {
                if (friends.isEmpty()) {
                    dialog.dismiss(); showAddContactDialog(); return;
                }
                if (recovered[0] != null) {
                    dialog.dismiss(); openGroup(recovered[0].groupId()); return;
                }
                if (creating[0]) return;
                String title = name.getText().toString().trim();
                if (title.isEmpty()) { name.setError("请填写群聊名称"); return; }
                if (selected.isEmpty()) { error.setText("至少选择一位好友");
                    error.setTextColor(MaiChatTheme.DANGER); return; }
                creating[0] = true;
                dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(false);
                error.setText("正在创建群聊…");
                session.createGroup(title,new ArrayList<>(selected),
                    (group,activated,newlyCreated,failure) -> {
                    creating[0] = false;
                    if (!dialog.isShowing()) return;
                    dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(true);
                    if (group == null) {
                        error.setText(failure == null ? "创建失败，请重试" : failure);
                        error.setTextColor(MaiChatTheme.DANGER);
                    } else if (activated) {
                        dialog.dismiss(); openGroup(group.groupId());
                    } else {
                        recovered[0] = group;
                        error.setText("群聊已创建，成员通知尚未送达。请打开现有群发送一条消息。\n"
                            + (failure == null ? "" : failure));
                        error.setTextColor(MaiChatTheme.TEXT);
                        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setText("打开已创建群聊");
                    }
                });
            }));
        dialog.show();
    }

    private void openGroup(String groupId) {
        if (session.group(groupId) == null) return;
        messageSelectionGeneration.incrementAndGet();
        hideKeyboard();
        if (activeChatUserId != null) {
            rememberDraft(); session.setConversationVisible(activeChatUserId,false);
            activeChatUserId = null;
        }
        if (activeGroupId == null) {
            chatBackdrop = renderedLandscapeIm ? null : root;
            returnTab = activeTab;
        }
        activeGroupId = groupId;
        activeTab = RemoteIMTab.MESSAGES;
        groupStickToLatest = true;
        groupWindowSize = 20;
        session.setGroupConversationVisible(groupId,true);
        session.loadGroupMessages(groupId,true);
        render();
    }

    private void openChat(String userId) {
        messageSelectionGeneration.incrementAndGet();
        allowKeyboardLocation = true;
        rememberDraft();
        draftText = draftsByPeer.getOrDefault(displayedOwner + "\0" + userId, "");
        if (activeChatUserId == null) {
            chatBackdrop = renderedLandscapeIm ? null : root;
            returnTab = activeTab;
        }
        activeGroupId = null;
        session.selectContact(userId);
        session.setConversationVisible(userId, true);
        session.loadInitialMessages(userId);
        messageWindowSize = 20;
        messageWindowStartId = null;
        activeChatUserId = userId;
        activeTab = RemoteIMTab.MESSAGES;
        stickToLatestMessage = true;
        messageSearchTargetId = null;
        pendingQuote = null;
        render();
    }

    private void openMessageSearchHit(RemoteIMMessageSearchHit hit) {
        messageSelectionGeneration.incrementAndGet();
        rememberDraft();
        draftText = draftsByPeer.getOrDefault(displayedOwner + "\0" + hit.peerUserId(), "");
        if (activeChatUserId == null) {
            chatBackdrop = renderedLandscapeIm ? null : root;
            returnTab = activeTab;
        }
        RemoteIMContact opened = session.openMessageSearchHit(hit);
        if (opened == null) return;
        activeGroupId = null;
        session.setConversationVisible(opened.userId(), true);
        activeChatUserId = opened.userId();
        activeTab = RemoteIMTab.MESSAGES;
        stickToLatestMessage = false;
        messageSearchTargetId = hit.message().id();
        render();
    }

    private void renderChatDetail(String userId) {
        RemoteIMContact peer = contact(userId);
        if (peer == null) {
            session.setConversationVisible(userId, false);
            activeChatUserId = null; renderConversationList(); return;
        }
        renderedChatUserId = userId;
        earlierPresentationPending = false;
        chatHistoryOwner = session.chatState().ownerUserId();
        chatHistoryEpoch = session.conversationHistoryEpoch(userId);
        waitingForChatEntry = true;
        content.addView(chatDetailHeader(peer), match(dp(54)));
        currentMessageList = new ChatMessageList(this, new ChatMessageList.Renderer() {
            @Override public View messageView(RemoteIMMessage message) {
                return messageBubble(message, contact(userId),
                    RemoteIMApprovalDisplayPolicy.stateFor(message.approvalRequest(), visibleApprovalStates));
            }
            @Override public View toolView(RemoteIMMessage message, RemoteIMToolCard card, RemoteIMToolCardView.State state) {
                return messageBubble(message, contact(userId),
                    RemoteIMApprovalDisplayPolicy.stateFor(message.approvalRequest(), visibleApprovalStates), card, state);
            }
            @Override public View bindMessage(RemoteIMMessage message, RemoteIMToolCard card, RemoteIMToolCardView.State state, View existing) {
                return messageBubble(message, contact(userId),
                    RemoteIMApprovalDisplayPolicy.stateFor(message.approvalRequest(), visibleApprovalStates), card, state, existing);
            }
            @Override public View groupView(Context context, ChatMessageRows.Group group, String owner, String peer, Runnable toggle, View existing) {
                return imToolGroupRow(group, toggle, existing);
            }
        });
        currentMessageList.setPadding(dp(12), 0, dp(12), 0);
        currentMessageList.setDivider(new android.graphics.drawable.ColorDrawable(
            androidx.core.graphics.ColorUtils.setAlphaComponent(MaiChatTheme.TEXT, 26)));
        currentMessageList.setDividerHeight(Math.max(1, dp(.5f)));
        currentMessageList.setClipToPadding(false);
        if (messageSearchTargetId != null) currentMessageList.showMessage(messageSearchTargetId);
        else if (stickToLatestMessage) currentMessageList.requestLatestAfterUpdate();
        stickToLatestMessage = false;
        FrameLayout stage = new ChatKeyboardDismissal(this, this::hideKeyboard);
        stage.setBackgroundColor(MaiChatTheme.PANEL);
        stage.addView(currentMessageList, new FrameLayout.LayoutParams(-1, -1));
        chatEmptyState = emptyState("◇", "暂无消息", "发送一条消息开始对话。");
        stage.addView(chatEmptyState, new FrameLayout.LayoutParams(-1, -2, Gravity.CENTER));
        content.addView(stage, new LinearLayout.LayoutParams(-1, 0, 1));
        chatComposer = composer();
        renderedVoiceMode = voiceMode; renderedQuote = pendingQuote;
        content.addView(chatComposer, matchWrap());
        configureChatHistoryPaging(currentMessageList, userId);
        refreshChatMessages();
    }

    // History gestures belong to the message list, independently of header and
    // composer creation. Both new and retained pages install the same policy.
    private void configureChatHistoryPaging(ChatMessageList list, String userId) {
        list.setOnScrollListener(new android.widget.AbsListView.OnScrollListener() {
            private int previousFirst = -1, previousTop;
            @Override public void onScrollStateChanged(android.widget.AbsListView view, int state) {
                if (view != currentMessageList || !userId.equals(activeChatUserId)) return;
                browsingHistory = state != SCROLL_STATE_IDLE;
                if (state == SCROLL_STATE_TOUCH_SCROLL) {
                    previousFirst = view.getFirstVisiblePosition();
                    previousTop = view.getChildCount() == 0 ? 0 : view.getChildAt(0).getTop();
                }
                if (browsingHistory) {
                    currentMessageList.cancelPositionIntent(); stickToLatestMessage = false;
                }
            }
            @Override public void onScroll(android.widget.AbsListView view, int first, int visible, int total) {
                if (view != currentMessageList || !userId.equals(activeChatUserId)) return;
                int top = view.getChildCount() == 0 ? 0 : view.getChildAt(0).getTop();
                boolean upward = previousFirst >= 0 && (first < previousFirst
                    || first == previousFirst && top > previousTop);
                previousFirst = first; previousTop = top;
                if (browsingHistory && upward && first <= 2)
                    requestEarlierChatMessages(userId, (ChatMessageList) view);
            }
        });
    }

    private void requestEarlierChatMessages(String peer, ChatMessageList list) {
        // Adapter callbacks can precede the next layout's ID restore. That
        // restore is still part of the current page's presentation transaction.
        if (destroyed || list != currentMessageList || !peer.equals(activeChatUserId)
            || earlierPresentationPending || list.hasPendingHistoryRestore() || session.isLoadingMessages(peer)) return;
        int cached = session.chatState().messagesWith(peer).size();
        if (cached > messageWindowSize) {
            earlierPresentationPending = true;
            messageWindowSize = Math.min(cached, messageWindowSize + 20);
            refreshChatMessages();
        } else if (session.hasEarlierMessages(peer)) {
            earlierPresentationPending = true;
            if (session.loadEarlierMessages(peer)) messageWindowSize += 20;
            else earlierPresentationPending = false;
        }
    }

    private void renderGroupDetail(String groupId) {
        RemoteIMGroup group = session.group(groupId);
        if (group == null) {
            session.setGroupConversationVisible(groupId, false);
            activeGroupId = null; renderConversationList(); return;
        }
        renderedGroupId = groupId;
        if (groupRows != null && groupAnchorLayout != null) groupRows.removeOnLayoutChangeListener(groupAnchorLayout);
        groupAnchorLayout = null; groupHistoryPending = false;
        groupWindowStartId = null;
        groupHistoryDemand++; groupRenderGeneration++; groupScrollGeneration++;
        LinearLayout header = new LinearLayout(this);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(8),dp(4),dp(16),dp(4));
        header.setBackgroundColor(MaiChatTheme.PANEL);
        View back = symbolButton(MaiChatSymbolView.Symbol.CHEVRON_LEFT,
            MaiChatTheme.TEXT,24,Color.TRANSPARENT,0);
        back.setContentDescription("返回会话列表");
        MaiNavigationIcons.apply(back);
        back.setOnClickListener(view -> {
            if (renderedLandscapeIm) finishGroupBack();
            else if (swipeBack != null) swipeBack.goBack();
        });
        header.addView(back,new LinearLayout.LayoutParams(dp(42),dp(46)));
        LinearLayout labels = new LinearLayout(this);
        labels.setOrientation(LinearLayout.VERTICAL);
        TextView title = MaiChatTheme.label(this,group.name(), MaiChatTypographyTokens.Role.TITLE,MaiChatTheme.TEXT);
        title.setSingleLine(true); title.setEllipsize(TextUtils.TruncateAt.END);
        labels.addView(title,match(dp(26)));
        labels.addView(MaiChatTheme.text(this,group.memberCount() + " 位成员", MaiChatTypographyTokens.Role.METADATA,
            MaiChatTheme.SECONDARY),match(dp(18)));
        header.addView(labels,new LinearLayout.LayoutParams(0,dp(46),1));
        if (session.rooms() != null) header.addView(roomButton(true, groupId), dp(44), dp(44));
        content.addView(header,match(dp(58)));

        groupScroll = new HistoryScrollView(this);
        groupScroll.setFillViewport(true);
        groupScroll.setBackgroundColor(MaiChatTheme.PAGE);
        groupRows = new LinearLayout(this);
        groupRows.setOrientation(LinearLayout.VERTICAL);
        groupRows.setPadding(dp(12),dp(8),dp(12),dp(8));
        groupScroll.addView(groupRows,matchWrap());
        groupScroll.setOnScrollChangeListener((view,scrollX,scrollY,oldX,oldY) -> {
            if (groupRows == null || view != groupScroll || !groupId.equals(activeGroupId)
                || restoringGroupScroll) return;
            groupScrollGeneration++;
            groupStickToLatest = scrollY >= Math.max(0,groupRows.getHeight()
                - groupScroll.getHeight() - dp(48));
            if (scrollY < oldY && scrollY <= dp(120)) requestEarlierGroupMessages(groupId, groupScroll);
        });
        groupScroll.setOnTouchListener((view, event) -> {
            if (event.getActionMasked() == android.view.MotionEvent.ACTION_DOWN
                || event.getActionMasked() == android.view.MotionEvent.ACTION_MOVE) groupScrollGeneration++;
            return false;
        });
        content.addView(groupScroll,new LinearLayout.LayoutParams(-1,0,1));

        LinearLayout composer = new LinearLayout(this);
        composer.setOrientation(LinearLayout.HORIZONTAL);
        composer.setGravity(Gravity.BOTTOM);
        composer.setPadding(dp(14),dp(8),dp(14),dp(10));
        composer.setBackgroundColor(MaiChatTheme.PANEL);
        groupDraftInput = MaiChatTypography.input(this);
        groupDraftInput.setHint("发送文字消息");
        MaiChatTypography.apply(groupDraftInput, MaiChatTypographyTokens.Role.BODY);
        groupDraftInput.setMinLines(1);
        groupDraftInput.setMaxLines(4);
        groupDraftInput.setInputType(android.text.InputType.TYPE_CLASS_TEXT
            | android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE
            | android.text.InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        groupDraftInput.setBackground(MaiChatTheme.bordered(MaiChatTheme.PAGE,
            MaiChatTheme.BORDER,12,this));
        groupDraftInput.setPadding(dp(12),dp(8),dp(12),dp(8));
        groupDraftInput.setText(groupDrafts.getOrDefault(displayedOwner + "\0" + groupId,""));
        groupDraftInput.addTextChangedListener(new SimpleTextWatcher() {
            @Override public void afterTextChanged(Editable value) {
                groupDrafts.put(displayedOwner + "\0" + groupId,value.toString());
            }
        });
        if (session.rooms() != null) {
            View media = chatChrome.attachmentToggle();
            media.setOnClickListener(v -> {
                if (!groupId.equals(activeGroupId) || !session.groupSendReady() || pickedRoute != null) return;
                pickedGroup = groupId;
                pickedRoute = session.rooms();
                try { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                    .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_GROUP_MEDIA); }
                catch (RuntimeException failed) { pickedRoute = null; pickedGroup = null; toast("无法打开文件选择器"); }
            });
            composer.addView(media,dp(44),dp(44));
        }
        composer.addView(groupDraftInput,new LinearLayout.LayoutParams(0,dp(44),1));
        TextView send = MaiChatTheme.symbol(this,"↑",23,MaiChatTheme.ON_ACCENT);
        send.setGravity(Gravity.CENTER);
        send.setContentDescription("发送群消息");
        send.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT,22,this));
        LinearLayout.LayoutParams sendParams = new LinearLayout.LayoutParams(dp(44),dp(44));
        sendParams.leftMargin = dp(10);
        composer.addView(send,sendParams);
        send.setOnClickListener(view -> {
            String body = groupDraftInput.getText().toString().trim();
            if (body.isEmpty()) return;
            if (!session.groupSendReady()) {
                toast("IM 尚未连接"); return;
            }
            session.sendGroupText(groupId,body);
            groupDraftInput.setText("");
            groupDrafts.put(displayedOwner + "\0" + groupId,"");
            groupStickToLatest = true;
        });
        content.addView(composer,matchWrap());
        renderGroupRows();
    }

    private void requestEarlierGroupMessages(String id, ScrollView expectedScroll) {
        if (destroyed || expectedScroll != groupScroll || !id.equals(activeGroupId)
            || groupHistoryPending || groupAnchorLayout != null || session.isLoadingGroupMessages(id)) return;
        int cached = session.groupMessages(id).size();
        if (cached <= groupWindowSize && !session.hasEarlierGroupMessages(id)) return;
        groupHistoryPending = true; groupStickToLatest = false;
        long demand = ++groupHistoryDemand;
        String owner = session.chatState().ownerUserId();
        int account = session.accountGeneration();
        if (cached > groupWindowSize) {
            groupWindowSize = Math.min(cached, groupWindowSize + 20);
            // Finish the current scroll callback before mutating its child tree.
            // The render captures the live reading anchor, never an old request anchor.
            expectedScroll.post(() -> {
                if (destroyed || demand != groupHistoryDemand || expectedScroll != groupScroll
                    || !id.equals(activeGroupId) || account != session.accountGeneration()
                    || !owner.equals(session.chatState().ownerUserId())) return;
                renderGroupRows();
            });
        } else {
            groupWindowSize += 20;
            session.loadGroupMessages(id, false);
        }
    }

    private void renderGroupRows() {
        if (groupRows == null || groupScroll == null || activeGroupId == null) return;
        final String id = activeGroupId, owner = session.chatState().ownerUserId();
        final int account = session.accountGeneration();
        List<RemoteIMGroupMessage> all = session.groupMessages(id);
        int first = Math.max(0, all.size() - groupWindowSize);
        if (groupWindowStartId != null) for (int index = 0; index < all.size(); index++)
            if (groupWindowStartId.equals(all.get(index).id())) { first = Math.min(first, index); break; }
        List<RemoteIMGroupMessage> window = new ArrayList<>(all.subList(first, all.size()));
        groupWindowStartId = window.isEmpty() ? null : window.get(0).id();
        groupWindowSize = Math.max(groupWindowSize, window.size());
        final long render = ++groupRenderGeneration;
        final LinearLayout rows = groupRows;
        final HistoryScrollView scroll = groupScroll;
        MessagePresentation.Scope scope = new MessagePresentation.Scope(owner, account, MessagePresentation.Channel.GROUP_IM, id, "", "");
        List<MessagePresentation> values = new ArrayList<>();
        List<MarkdownRenderer.Presentation> prepare = new ArrayList<>();
        for (RemoteIMGroupMessage message : window) {
            MessagePresentation value = RemoteIMMessagePresentation.projectGroup(scope, message, owner, session.groupSenderName(message.senderId()));
            values.add(withRecall(value));
            View existing = rows.findViewWithTag("group-message:" + message.id());
            if (!(existing instanceof MessageRowView) || !((MessageRowView) existing).presentationMatches(value))
                prepare.add(new MarkdownRenderer.Presentation(message.text(), message.createdAtMillis()));
        }
        java.util.function.BooleanSupplier current = () -> !destroyed && rows == groupRows && scroll == groupScroll
            && id.equals(activeGroupId) && render == groupRenderGeneration && account == session.accountGeneration()
            && owner.equals(session.chatState().ownerUserId());
        // Only added/changed bounded page entries need parsing. Old keyed rows
        // keep their actual Markdown children and selected/scrolling content.
        if (prepare.isEmpty()) applyPreparedGroupRows(id, values, rows, scroll, render, account, owner);
        else MarkdownRenderer.preparePresentations(prepare, current, () -> {
            if (current.getAsBoolean()) applyPreparedGroupRows(id, values, rows, scroll, render, account, owner);
        });
    }
    private void applyPreparedGroupRows(String id, List<MessagePresentation> values, LinearLayout rows, HistoryScrollView scroll,
            long render, int account, String owner) {
        if (destroyed || rows != groupRows || scroll != groupScroll || !id.equals(activeGroupId)
            || render != groupRenderGeneration || account != session.accountGeneration()) return;
        String anchor = ""; int anchorTop = 0;
        Map<String, View> previous = new HashMap<>();
        for (int index = 0; index < rows.getChildCount(); index++) {
            View child = rows.getChildAt(index);
            if (child.getTag() instanceof String && ((String) child.getTag()).startsWith("group-message:")) {
                previous.put((String) child.getTag(), child);
                if (anchor.isEmpty() && child.getBottom() > scroll.getScrollY()) {
                    anchor = (String) child.getTag(); anchorTop = child.getTop() - scroll.getScrollY();
                }
            }
        }
        final String visibleAnchor = anchor;
        final int visibleTop = anchorTop;
        final boolean following = groupStickToLatest;
        final long scrollIntent = groupScrollGeneration;
        // Preserve the same focused source/selection through descendant
        // preDraw. Explicit interaction invalidates this existing restoration;
        // natural completion after a stable draw does not create a new intent.
        scroll.beginPassiveLayout(() -> !destroyed && rows == groupRows && scroll == groupScroll
            && id.equals(activeGroupId) && render == groupRenderGeneration && account == session.accountGeneration()
            && owner.equals(session.chatState().ownerUserId()) && scrollIntent == groupScrollGeneration,
            () -> {
                if (!destroyed && rows == groupRows && scroll == groupScroll && id.equals(activeGroupId)
                    && render == groupRenderGeneration && account == session.accountGeneration()
                    && owner.equals(session.chatState().ownerUserId())) groupScrollGeneration++;
            });
        if (groupAnchorLayout != null) rows.removeOnLayoutChangeListener(groupAnchorLayout);
        int position = 0;
        for (MessagePresentation value : values) {
            String key = "group-message:" + value.displayRowId;
            View old = previous.remove(key);
            MessageRowView row = old instanceof MessageRowView && ((MessageRowView) old).matches(value.visibleScope, value.displayRowId)
                && ((MessageRowView) old).actions() instanceof GroupRowActions
                && ((GroupRowActions) ((MessageRowView) old).actions()).selectedGeneration == messageSelectionGeneration.get()
                ? (MessageRowView) old : new MessageRowView(this, new GroupRowActions(value.visibleScope, value.source.messageId), messageMenu(), sharedMessageArtifacts);
            row.bind(value); row.setTag(key);
            if (row.getParent() != rows || rows.indexOfChild(row) != position) {
                if (row.getParent() instanceof ViewGroup) ((ViewGroup) row.getParent()).removeView(row);
                rows.addView(row, position, matchWrap());
            }
            position++;
        }
        while (rows.getChildCount() > position) rows.removeViewAt(rows.getChildCount() - 1);
        if (values.isEmpty() && !session.isLoadingGroupMessages(id)) {
            TextView empty = MaiChatTheme.text(this, "群聊已创建，发条消息开始聊天吧", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
            empty.setGravity(Gravity.CENTER); rows.addView(empty, match(dp(180)));
        }
        groupAnchorLayout = new View.OnLayoutChangeListener() {
            @Override public void onLayoutChange(View view, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                rows.removeOnLayoutChangeListener(this);
                if (groupAnchorLayout == this) groupAnchorLayout = null;
                if (destroyed || rows != groupRows || scroll != groupScroll || !id.equals(activeGroupId)
                    || render != groupRenderGeneration || account != session.accountGeneration()
                    || !owner.equals(session.chatState().ownerUserId()) || scrollIntent != groupScrollGeneration) return;
                restoringGroupScroll = true;
                try {
                    if (following) scroll.fullScroll(View.FOCUS_DOWN);
                    else if (!visibleAnchor.isEmpty()) for (int index = 0; index < rows.getChildCount(); index++) {
                        View child = rows.getChildAt(index);
                        if (visibleAnchor.equals(child.getTag())) { scroll.scrollTo(0, child.getTop() - visibleTop); break; }
                    }
                } finally { restoringGroupScroll = false; }
            }
        };
        rows.addOnLayoutChangeListener(groupAnchorLayout);
        if (!session.isLoadingGroupMessages(id)) groupHistoryPending = false;
    }

    private void refreshChatMessages() {
        if (sharedMessageMenu != null) sharedMessageMenu.dismissIfStale();
        if (currentMessageList == null || activeChatUserId == null) return;
        String owner = session.chatState().ownerUserId();
        int epoch = session.conversationHistoryEpoch(activeChatUserId);
        if (!owner.equals(chatHistoryOwner) || epoch != chatHistoryEpoch) {
            chatHistoryOwner = owner; chatHistoryEpoch = epoch;
            earlierPresentationPending = false;
            messageWindowSize = 20; messageWindowStartId = null;
        }
        if (waitingForChatEntry && session.isLoadingMessages(activeChatUserId)) {
            currentMessageList.setVisibility(View.INVISIBLE); chatEmptyState.setVisibility(View.GONE); return;
        }
        String peer = activeChatUserId;
        ChatMessageList list = currentMessageList;
        long request = ++presentationRequest;
        int account = session.accountGeneration();
        List<RemoteIMMessage> all = session.chatState().messagesWith(peer);
        List<RemoteIMMessage> values = new ArrayList<>();
        int first = messageSearchTargetId != null ? 0 : Math.max(0, all.size() - messageWindowSize);
        if (messageWindowStartId != null) {
            for (int index = 0; index < all.size(); index++) if (messageWindowStartId.equals(all.get(index).id())) {
                first = Math.min(first, index); break;
            }
        }
        for (int index = first; index < all.size(); index++) values.add(all.get(index).snapshot());
        int visible = Math.max(0, values.size() - 20);
        String prepareTarget = messageSearchTargetId != null ? messageSearchTargetId : list.firstVisibleMessageId();
        if (!stickToLatestMessage && prepareTarget != null) {
            for (int index = 0; index < values.size(); index++)
                if (values.get(index).id().equals(prepareTarget)) {
                    visible = index;
                    break;
                }
        }
        // 只准备当前视口及少量预取消息，不把累计历史一次性交给列表。
        java.util.Set<String> needed = new java.util.LinkedHashSet<>();
        for (int index = Math.max(0, visible - 20); index < Math.min(values.size(), visible + 24); index++)
            needed.add(values.get(index).text());
        for (int index = Math.max(0, values.size() - 20); index < values.size(); index++)
            needed.add(values.get(index).text());
        List<MarkdownRenderer.Presentation> sources = new ArrayList<>();
        for (RemoteIMMessage message : values) if (needed.contains(message.text()) && message.toolCardJson().isEmpty()) {
                sources.add(new MarkdownRenderer.Presentation(
                        message.text(), usesInlineDate(message) ? message.createdAtMillis() : null));
        }
        MarkdownRenderer.preparePresentations(sources, () -> !destroyed && request == presentationRequest
            && account == session.accountGeneration() && epoch == session.conversationHistoryEpoch(peer), () -> {
            if (list != currentMessageList || !peer.equals(activeChatUserId)
                || !owner.equals(session.chatState().ownerUserId())) return;
            RemoteIMActivitySignal activity = session.activity(peer);
            visibleApprovalStates = RemoteIMApprovalDisplayPolicy.statesFor(values);
            list.update(values, activity,
                    java.util.Objects.hash(visibleApprovalStates, playingMessageId, session.mediaRevision()),
                    session.toolCardScopeKey(), session.chatState().ownerUserId(), peer);
            list.setVisibility(View.VISIBLE);
            if (diagnostics != null)
                diagnostics.context("chat rows=" + list.getCount() + " peerHash=" + peer.hashCode());
            chatEmptyState.setVisibility(values.isEmpty() && activity == null ? View.VISIBLE : View.GONE);
            waitingForChatEntry = false;
            if (!values.isEmpty()) messageWindowStartId = values.get(0).id();
            messageWindowSize = Math.max(messageWindowSize, values.size());
            if (!session.isLoadingMessages(peer)) earlierPresentationPending = false;
            if (!session.isLoadingMessages(peer)) stickToLatestMessage = false;
            if (messageSearchTargetId != null) {
                messageSearchTargetId = null;
                messageWindowSize = Math.max(messageWindowSize, all.size());
            }
        });
    }



    // 作用：构建聊天详情标题栏与当前联系人的操作入口。
    private MessagePresentation withRecall(MessagePresentation value) {
        if (session == null || session.rooms() == null || value.direction != MessagePresentation.Direction.OUTGOING
                || value.delivery != MessagePresentation.Delivery.NONE || value.source.transportMessageId.isEmpty()
                || "消息已撤回".equals(value.copyBody)) return value;
        long age = System.currentTimeMillis() - value.createdAtMillis;
        if (age < 0 || age > 120000) return value;
        java.util.EnumMap<MessagePresentation.Action,Boolean> actions = new java.util.EnumMap<>(MessagePresentation.Action.class);
        actions.putAll(value.actions);
        actions.put(MessagePresentation.Action.RECALL, true);
        return value.withActions(actions);
    }

    private View roomButton(boolean group, String id) {
        View button = navigationIcon(R.drawable.ic_ai_more, "会话设置");
        ChatRooms route = session.rooms();
        java.util.function.BooleanSupplier current = () -> !destroyed && route != null && route == session.rooms()
            && id.equals(group ? activeGroupId : activeChatUserId);
        button.setOnClickListener(v -> {
            if (!current.getAsBoolean()) return;
            ChatRooms.Flags flags = route.flags(group,id);
            List<String> choices = new ArrayList<>();
            choices.add(flags.pinned ? "取消置顶" : "置顶");
            choices.add(flags.muted ? "关闭消息免打扰" : "消息免打扰");
            if (group) Collections.addAll(choices, "邀请好友", "成员禁言", "解散群聊");
            new AlertDialog.Builder(this).setTitle("会话设置").setItems(choices.toArray(new String[0]), (d,i) -> {
                if (!current.getAsBoolean()) return;
                if (i < 2) {
                    session.editRoom(route.preference(group,id,i == 0,i == 0 ? !flags.pinned : !flags.muted), null);
                } else if (i == 4) {
                    confirm("解散群聊", "解散后所有成员都将退出，确认继续？", "解散", () -> {
                        if (current.getAsBoolean()) session.editRoom(route.dismiss(id), () -> {
                            if (current.getAsBoolean()) finishGroupBack();
                            session.refreshJoinedGroups();
                        });
                    });
                } else route.members(id).whenComplete((members, error) -> runOnUiThread(() -> {
                    if (!current.getAsBoolean()) return;
                    if (error != null) { toast("暂时无法获取成员列表"); return; }
                    List<String> candidates = new ArrayList<>(), labels = new ArrayList<>();
                    if (i == 2) {
                        for (RemoteIMContact friend : session.acceptedFriends()) {
                            if (members.contains(friend.userId())) continue;
                            candidates.add(friend.userId()); labels.add(friend.displayName());
                        }
                    } else for (String member : members) {
                        if (member.equals(displayedOwner)) continue;
                        candidates.add(member); labels.add(session.groupSenderName(member));
                    }
                    if (candidates.isEmpty()) { toast("暂无可选成员"); return; }
                    new AlertDialog.Builder(this).setTitle(choices.get(i)).setItems(labels.toArray(new String[0]), (list,index) -> {
                        if (!current.getAsBoolean()) return;
                        String member = candidates.get(index);
                        if (i == 2) {
                            confirm("邀请好友", "邀请 " + labels.get(index) + " 加入群聊？", "邀请", () -> {
                                if (current.getAsBoolean())
                                    session.editRoom(route.invite(id, Collections.singletonList(member)), session::refreshJoinedGroups);
                            });
                        } else new AlertDialog.Builder(this).setTitle(labels.get(index))
                            .setItems(new String[]{"禁言 10 分钟", "禁言 1 小时", "解除禁言"}, (menu, duration) -> {
                                if (current.getAsBoolean()) session.editRoom(route.mute(id,member,
                                    new int[]{600,3600,0}[duration]), () -> toast("成员设置已更新"));
                            }).show();
                    }).show();
                }));
            }).show();
        });
        return button;
    }

    // Copy only the explicitly selected document into the ordinary media root.
    // Keep the group and login fixed across the picker and background decode.
    private void sendGroupFile(ChatRooms route, String group, Uri uri) {
        if (route != session.rooms() || !group.equals(activeGroupId)) return;
        String owner = displayedOwner;
        mediaExecutor.execute(() -> {
            File target = null;
            try {
                String name = queryDisplayName(uri);
                if (name == null || name.trim().isEmpty()) name = "attachment";
                String type = getContentResolver().getType(uri);
                if (type == null) type = "application/octet-stream";
                target = mediaStore.createOutgoingFile(name);
                try (java.io.InputStream data = getContentResolver().openInputStream(uri);
                     java.io.OutputStream out = new java.io.FileOutputStream(target)) {
                    StudioFiles.copy(data,out);
                }
                RemoteIMMessage draft = GroupMedia.fromFile(mediaStore,owner,group,target,name,type);
                File copied = target;
                runOnUiThread(() -> {
                    if (destroyed || route != session.rooms() || !group.equals(activeGroupId)
                            || session.sendGroupMedia(group,draft) == null) {
                        mediaExecutor.execute(copied::delete);
                        return;
                    }
                    groupStickToLatest = true;
                });
            } catch (Exception failed) {
                if (target != null) target.delete();
                runOnUiThread(() -> { if (!destroyed && route == session.rooms()) toast("无法发送附件，请检查文件及 20 MiB 大小限制"); });
            }
        });
    }

    private View chatDetailHeader(RemoteIMContact contact) {
        TextView title = chatChrome.chatTitle(contact.displayName());
        LinearLayout header = chatChrome.chatHeader(title, () -> {
            if (renderedLandscapeIm) finishChatBack();
            else if (swipeBack != null) swipeBack.goBack();
        });
        if (session.rooms() != null) header.addView(roomButton(false, contact.userId()), dp(44), dp(44));
        // This development-only menu is not a second chat send button.
        // Availability, peer and login are rechecked on each action.
        if (session.relayForFriend(contact.userId()) != null) {
            View relayMenu = navigationIcon(R.drawable.ic_ai_more, "好友会话转交");
            relayMenu.setOnClickListener(v -> {
                if (contact.userId().equals(activeChatUserId))
                    new SessionRelayMenu(this, session, contact.userId()).show();
            });
            header.addView(relayMenu, new LinearLayout.LayoutParams(dp(44), dp(44)));
        }

        String identity = session.passwordChangeIdentity();
        if (session.remoteDesktop() == null) {
            chatRemoteButton = null;
            chatRemoteProgress = null;
            header.addView(new android.widget.Space(this), new LinearLayout.LayoutParams(dp(44), dp(44)));
            return header;
        }
        FrameLayout remoteAction = new FrameLayout(this);
        ImageButton remote = chatHeaderAction(R.drawable.ic_nav_remote, "查看远程桌面");
        chatRemoteButton = remote;
        remote.setOnClickListener(view -> openRemoteDesktop(contact.userId(), identity, false));
        remoteAction.addView(remote, new FrameLayout.LayoutParams(-1, -1));
        chatRemoteProgress = new ProgressBar(this, null, android.R.attr.progressBarStyleSmall);
        chatRemoteProgress.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        remoteAction.addView(chatRemoteProgress, new FrameLayout.LayoutParams(dp(14), dp(14), Gravity.TOP | Gravity.END));
        header.addView(remoteAction, new LinearLayout.LayoutParams(dp(44), dp(44)));
        // Peer-log troubleshooting moved out of IM. The independent remote
        // desktop action above keeps its identity/permission checks.
        updateChatRemoteAction();
        return header;
    }

    // Discovery uses the intended IM identity only. Never re-enter a different peer's call.
    private void openRemoteDesktop(String peer, String identity, boolean own) {
        if (destroyed || session.requiresLogin() || peer == null || peer.isEmpty()
            || !identity.equals(session.passwordChangeIdentity()) || activeTab != RemoteIMTab.MESSAGES
            || !(own ? peer.equals(session.settings().loginUserId()) : peer.equals(activeChatUserId))) return;
        RemoteDesktopController controller = session.remoteDesktop();
        if (controller == null) return;
        if (controller.isActive() && !peer.equals(controller.peerUserId())) {
            toast("请先结束当前远程查看");
            return;
        }
        rememberDraft();
        hideKeyboard();
        if (!controller.isActive()) controller.requestView(peer);
        if (activeChatUserId != null) session.setConversationVisible(activeChatUserId, false);
        if (activeGroupId != null) session.setGroupConversationVisible(activeGroupId, false);
        activeChatUserId = null;
        activeGroupId = null;
        activeTab = RemoteIMTab.REMOTE;
        render();
    }

    private ImageButton chatHeaderAction(int icon, String description) {
        ImageButton button = new ImageButton(this);
        button.setImageResource(icon);
        button.setImageTintList(ColorStateList.valueOf(MaiChatTheme.SECONDARY));
        button.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        button.setContentDescription(description);
        return button;
    }

    private void updateChatRemoteAction() {
        if (chatRemoteButton == null || chatRemoteProgress == null) return;
        RemoteDesktopController controller = session.remoteDesktop();
        if (controller == null) return;
        boolean connecting = controller.state() == RemoteDesktopController.State.INVITING
            || controller.state() == RemoteDesktopController.State.CONNECTING;
        boolean viewing = controller.state() == RemoteDesktopController.State.VIEWING;
        boolean enabled = true;
        int color = connecting ? MaiChatTheme.DANGER
            : enabled ? MaiChatTheme.ACCENT : MaiChatTheme.SECONDARY;
        int background = connecting ? MaiChatTheme.DANGER_SOFT
            : viewing ? MaiChatTheme.ACCENT_SOFT : MaiChatTheme.GROUPED_PAGE;
        chatRemoteButton.setImageTintList(ColorStateList.valueOf(color));
        chatRemoteButton.setImageAlpha(255);
        chatRemoteButton.setContentDescription(connecting ? "查看远程连接进度"
            : viewing ? "进入远程桌面" : "远程控制");
        // Keep the full navigation target while scaling the visible monitor.
        chatRemoteButton.setBackground(new InsetDrawable(MaiChatTheme.rounded(background, 7, this), dp(7)));
        chatRemoteButton.setPadding(dp(13), dp(13), dp(13), dp(13));
        chatRemoteButton.setEnabled(enabled);
        // Connection warnings and unavailable controls retain their status colors.
        if (enabled && !connecting) MaiNavigationIcons.apply(chatRemoteButton);
        else MaiNavigationIcons.clear(chatRemoteButton);
        chatRemoteButton.setAlpha(enabled ? 1f : 0.45f);
        chatRemoteProgress.setIndeterminateTintList(ColorStateList.valueOf(color));
        chatRemoteProgress.setVisibility(connecting ? View.VISIBLE : View.GONE);
    }

    // 按消息类型拼装同一气泡内的正文、媒体与审批状态；附件缺失时仍保留消息外壳。
    // 点击和长按动作只绑定当前消息标识，避免列表重绘后操作到相邻消息。
    private MessageActionMenu sharedMessageMenu;
    // Explicit navigation/selection only. A-B-A is a new UI binding even when
    // account/peer strings are equal again; ordinary page cursors are unrelated.
    private final java.util.concurrent.atomic.AtomicLong messageSelectionGeneration = new java.util.concurrent.atomic.AtomicLong();
    private final AIAssistantArtifactThumbnail sharedMessageArtifacts = new AIAssistantArtifactThumbnail();
    private MessageActionMenu messageMenu() {
        if (sharedMessageMenu == null) sharedMessageMenu = new MessageActionMenu(this);
        return sharedMessageMenu;
    }
    AIAssistantArtifactThumbnail messageArtifacts() { return sharedMessageArtifacts; }
    void openPreparedMessageMedia(String path, boolean video, List<GalleryItem> playlist, View thumbnail,
                                  java.util.function.BooleanSupplier current) {
        // Only ordinary worker/cache APIs call this after authority/existence
        // checks. No repeated path stat is performed on the UI thread.
        if (destroyed || !current.getAsBoolean() || thumbnail != null && !thumbnail.isAttachedToWindow()) return;
        if (video) openVideoPlayer(path, 0, playlist); else showFullScreenImage(path, playlist, thumbnail);
    }
    private MessagePresentation.Scope imPresentationScope(RemoteIMMessage source) {
        boolean outgoing = source.direction() == RemoteIMMessage.Direction.OUTGOING;
        return new MessagePresentation.Scope(outgoing ? source.fromUserId() : source.toUserId(),
            session == null ? 0 : session.accountGeneration(), MessagePresentation.Channel.PRIVATE_IM,
            outgoing ? source.toUserId() : source.fromUserId(), "", "");
    }
    private class ImRowActions implements MessageRowActions {
        final MessagePresentation.Scope scope;
        final long selectedGeneration = messageSelectionGeneration.get();
        volatile RemoteIMMessage initial;
        final RemoteIMToolCardView.State disclosure;
        RemoteIMApprovalDisplayPolicy.State approval;
        final Map<String, java.util.function.Consumer<MessagePresentation.Media>> mediaUpdates = new HashMap<>();
        MessagePresentation.Binding ownedBinding;
        java.util.function.BooleanSupplier currentView = () -> false;
        @Override public void lifetime(MessagePresentation.Binding binding, java.util.function.BooleanSupplier current) {
            ownedBinding = binding; currentView = current;
        }
        ImRowActions(MessagePresentation.Scope scope, RemoteIMMessage initial,
                     RemoteIMToolCardView.State disclosure, RemoteIMApprovalDisplayPolicy.State approval) {
            this.scope = scope; this.initial = initial.snapshot(); this.disclosure = disclosure; this.approval = approval;
        }
        private RemoteIMMessage message() {
            if (session == null || initial == null) return null;
            for (RemoteIMMessage source : session.chatState().messagesWith(scope.conversationId))
                if (source.id().equals(initial.id())) return source;
            return null;
        }
        @Override public boolean current(MessagePresentation.Binding binding) {
            return binding == ownedBinding && currentView.getAsBoolean() && ownerCurrent() && scope.equals(binding.visibleScope)
                && message() != null;
        }
        private boolean ownerCurrent() {
            return !destroyed && session != null
                && selectedGeneration == messageSelectionGeneration.get()
                && scope.accountGeneration == session.accountGeneration()
                && scope.accountId.equals(session.chatState().ownerUserId())
                && scope.conversationId.equals(activeChatUserId);
        }
        @Override public boolean ownerCurrentForWorker(MessagePresentation.Binding binding) {
            return !destroyed && session != null && scope.equals(binding.visibleScope)
                && selectedGeneration == messageSelectionGeneration.get()
                && scope.accountGeneration == session.accountGeneration();
        }
        private MessagePresentation presentation() {
            RemoteIMMessage source = message(); if (source == null) return null;
            RemoteIMToolCard card = RemoteIMToolCard.read(source, source.toolCardScope(), scope.accountId, scope.conversationId);
            return RemoteIMMessagePresentation.project(scope, source, approval, card, disclosure,
                sender -> quoteSenderName(sender, contact(scope.conversationId)), fullMessageText(source));
        }
        @Override public void perform(MessagePresentation.Action action, MessagePresentation value,
                MessagePresentation.Binding binding, String blockKey) {
            if (!current(binding) || !value.enabled(action)) return;
            switch (action) {
                case COPY_BODY: copyToClipboard(value.copyBody); break;
                case COPY_INFO: copyToClipboard(value.copyInfo); break;
                case RECALL: session.recall(scope.conversationId, "", value.source.transportMessageId, value.createdAtMillis); break;
                case QUOTE:
                    pendingQuote = MessageQuote.from(message()); render();
                    if (messageInput != null) { messageInput.requestFocus(); messageInput.post(() ->
                        ((InputMethodManager) getSystemService(INPUT_METHOD_SERVICE)).showSoftInput(messageInput, InputMethodManager.SHOW_IMPLICIT)); }
                    break;
                case FORWARD:
                    int history = session.conversationHistoryEpoch(scope.conversationId);
                    showForwardContentDialog(value.forward, () -> ownerCurrent() && history == session.conversationHistoryEpoch(scope.conversationId)); break;
                default:
                    for (MessagePresentation.Block block : value.blocks) if (block instanceof MessagePresentation.Media
                        && block.key.equals(blockKey)) mediaAction(binding, (MessagePresentation.Media) block,
                            action == MessagePresentation.Action.SAVE_MEDIA ? MessagePresentation.MediaAction.SAVE : MessagePresentation.MediaAction.SHARE);
            }
        }
        @Override public void jumpToQuote(MessagePresentation.Binding binding, MessagePresentation.Source target) {
            if (current(binding) && message().quote() != null) jumpToQuotedMessage(message().quote());
        }
        @Override public void preview(MessagePresentation.Binding binding, MessagePresentation.Media media, View thumbnail) {
            if (!current(binding)) return;
            mediaExecutor.execute(() -> {
                try {
                    File file = resolveMediaForWorker(binding, media);
                    List<GalleryItem> playlist = imMediaPlaylist(scope.conversationId);
                    runOnUiThread(() -> {
                        if (!current(binding)) return;
                        if (media.kind == MessagePresentation.MediaKind.IMAGE) showFullScreenImage(file.getPath(), playlist, thumbnail);
                        else if (media.kind == MessagePresentation.MediaKind.VIDEO) openVideoPlayer(file.getPath(), 0, playlist);
                        else if (message().fileAttachment() != null) showFilePreview(message().fileAttachment());
                    });
                } catch (Exception failure) { runOnUiThread(() -> { if (current(binding)) toast("附件已移动或不可用"); }); }
            });
        }
        @Override public void mediaAction(MessagePresentation.Binding binding, MessagePresentation.Media media, MessagePresentation.MediaAction action) {
            if (!current(binding)) return;
            if (action == MessagePresentation.MediaAction.PLAY && message().voiceAttachment() != null) {
                if (voicePlayback == null) voicePlayback = new VoicePlaybackController();
                String audio = audioOwner(binding, media);
                voicePlayback.toggle(audio, media.originalPath, this::ownerCurrent, playing -> {
                    if (!current(binding)) return;
                    java.util.function.Consumer<MessagePresentation.Media> changed = mediaUpdates.get(media.key);
                    if (changed != null) changed.accept(media.withPlaying(playing));
                }, MainActivity.this::refreshMessageAudio, error -> { if (current(binding)) toast(error); });
            }
            else if (action == MessagePresentation.MediaAction.OPEN || action == MessagePresentation.MediaAction.PREVIEW) preview(binding, media, null);
        }
        @Override public File resolveMediaForWorker(MessagePresentation.Binding binding, MessagePresentation.Media media) throws Exception {
            if (Looper.myLooper() == Looper.getMainLooper()) throw new IllegalStateException("Media authority check on UI thread");
            if (!ownerCurrentForWorker(binding)) throw new IOException("附件所属会话已改变");
            RemoteIMMessage source = initial;
            String path = source.imageAttachment() != null ? source.imageAttachment().localPath()
                : source.videoAttachment() != null ? source.videoAttachment().localPath()
                : source.voiceAttachment() != null ? source.voiceAttachment().localPath()
                : source.fileAttachment() != null ? source.fileAttachment().localPath() : "";
            if (path.isEmpty() || !path.equals(media.originalPath)) throw new IOException("附件身份已改变");
            File file = new File(path); if (!file.isFile()) throw new IOException("附件不可用"); return file;
        }
        @Override public File previewRoot(MessagePresentation.Binding binding) { return getFilesDir().getParentFile(); }
        @Override public void observeMedia(MessagePresentation.Binding binding, MessagePresentation.Media media,
                java.util.function.Consumer<MessagePresentation.Media> updated) {
            mediaUpdates.put(media.key, updated);
            if ((media.kind == MessagePresentation.MediaKind.AUDIO || media.kind == MessagePresentation.MediaKind.VOICE) && voicePlayback != null) {
                boolean playing = voicePlayback.isPlaying(audioOwner(binding, media));
                if (playing != media.playing) updated.accept(media.withPlaying(playing));
            }
        }
        @Override public void mediaDecodeFailed(MessagePresentation.Binding binding, MessagePresentation.Media media) { }
        @Override public void releaseMedia(MessagePresentation.Binding binding, MessagePresentation.Media media) {
            mediaUpdates.remove(media.key);
            if (media.kind == MessagePresentation.MediaKind.AUDIO && voicePlayback != null) voicePlayback.stopOwner(audioOwner(binding, media));
        }
        @Override public void requestToolField(MessagePresentation.Binding binding, MessagePresentation.ToolField field) { }
        @Override public void requestToolField(MessagePresentation.Binding binding, MessagePresentation.ToolField field, boolean restart) {
            if (!current(binding) || disclosure == null) return;
            disclosure.limits.put(field.name, restart ? 8192 : disclosure.limits.getOrDefault(field.name, 8192) + 8192);
        }
        @Override public void disclosure(MessagePresentation.Binding binding, String key, boolean expanded,
                java.util.function.Consumer<MessagePresentation> updated) {
            if (!current(binding) || disclosure == null) return;
            disclosure.expanded = expanded; MessagePresentation projected = presentation(); if (projected != null) updated.accept(projected);
        }
        @Override public void decide(MessagePresentation.Binding binding, MessagePresentation.DecisionBlock block, MessagePresentation.DecisionOption option) {
            if (!current(binding) || message().approvalRequest() == null
                || !message().approvalRequest().token().equals(block.targetId)) return;
            RemoteIMApprovalAction action = RemoteIMApprovalAction.fromWireValue(option.actionId);
            if (action == null || !message().approvalRequest().allows(action)) return;
            try { session.sendApprovalDecision(scope.conversationId, message().approvalRequest(), action); }
            catch (IOException | RuntimeException failure) { toast(failure.getMessage() == null ? "审批发送失败" : failure.getMessage()); refreshChatMessages(); }
        }
    }
    private final class ImRunActions extends ImRowActions {
        ChatMessageRows.Group group;
        Runnable toggle;
        ImRunActions(MessagePresentation.Scope scope, ChatMessageRows.Group group, Runnable toggle) {
            super(scope, group.members.get(0), new RemoteIMToolCardView.State(), RemoteIMApprovalDisplayPolicy.State.RESOLVED);
            this.group = group; this.toggle = toggle;
        }
        @Override public void disclosure(MessagePresentation.Binding binding, String key, boolean expanded,
                java.util.function.Consumer<MessagePresentation> updated) {
            if (current(binding) && group.key.equals(key)) toggle.run();
        }
    }
    private View imToolGroupRow(ChatMessageRows.Group group, Runnable toggle, View existing) {
        MessagePresentation.Scope scope = imPresentationScope(group.members.get(0));
        MessageRowView row;
        if (existing instanceof MessageRowView && ((MessageRowView) existing).matches(scope, group.key)
            && ((MessageRowView) existing).actions() instanceof ImRunActions
            && ((ImRowActions) ((MessageRowView) existing).actions()).ownerCurrent()) {
            row = (MessageRowView) existing; ImRunActions host = (ImRunActions) row.actions(); host.group = group; host.toggle = toggle;
        } else row = new MessageRowView(this, new ImRunActions(scope, group, toggle), messageMenu(), sharedMessageArtifacts);
        row.bind(RemoteIMMessagePresentation.groupSummary(scope, group, MainActivity.this::fullMessageText));
        return row;
    }

    private final class GroupRowActions implements MessageRowActions {
        final MessagePresentation.Scope scope;
        final long selectedGeneration = messageSelectionGeneration.get();
        final String messageId;
        MessagePresentation.Binding binding;
        java.util.function.BooleanSupplier viewCurrent = () -> false;
        GroupRowActions(MessagePresentation.Scope scope, String messageId) { this.scope = scope; this.messageId = messageId; }
        @Override public void lifetime(MessagePresentation.Binding value, java.util.function.BooleanSupplier current) { binding = value; viewCurrent = current; }
        @Override public boolean ownerCurrentForWorker(MessagePresentation.Binding value) {
            return !destroyed && session != null && scope.equals(value.visibleScope)
                && selectedGeneration == messageSelectionGeneration.get() && scope.accountGeneration == session.accountGeneration();
        }
        @Override public boolean current(MessagePresentation.Binding value) {
            if (binding != value || !viewCurrent.getAsBoolean() || !ownerCurrentForWorker(value)
                || !scope.conversationId.equals(activeGroupId) || !scope.accountId.equals(session.chatState().ownerUserId())) return false;
            for (RemoteIMGroupMessage message : session.groupMessages(scope.conversationId)) if (message.id().equals(messageId)) return true;
            return false;
        }
        @Override public void perform(MessagePresentation.Action action, MessagePresentation value, MessagePresentation.Binding binding, String blockKey) {
            if (!current(binding) || !value.enabled(action)) return;
            switch (action) {
                case COPY_BODY: copyToClipboard(value.copyBody); break;
                case COPY_INFO: copyToClipboard(value.copyInfo); break;
                case RECALL: session.recall("", scope.conversationId, value.source.transportMessageId, value.createdAtMillis); break;
                case FORWARD: showForwardContentDialog(value.forward, () -> ownerCurrentForWorker(binding) && scope.conversationId.equals(activeGroupId)); break;
                default: break;
            }
        }
        @Override public void preview(MessagePresentation.Binding token, MessagePresentation.Media media, View anchor) {
            if (!current(token) || media.originalPath.isEmpty()) return;
            try {
                Uri uri = FileProvider.getUriForFile(MainActivity.this, getPackageName()+".files",new File(media.originalPath));
                startActivity(new Intent(Intent.ACTION_VIEW).setDataAndType(uri,media.mimeType)
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
            } catch (RuntimeException failure) { toast("无法打开群附件"); }
        }
        @Override public void mediaAction(MessagePresentation.Binding token, MessagePresentation.Media media,
                MessagePresentation.MediaAction action) {
            if (!current(token)) return;
            if (action == MessagePresentation.MediaAction.PLAY) {
                String key = audioOwner(token,media);
                voicePlayback.toggle(key, media.originalPath, () -> ownerCurrentForWorker(token),
                    playing -> refreshGroupAudio(), MainActivity.this::refreshGroupAudio,
                    error -> { if (current(token)) toast(error); });
            } else if (action == MessagePresentation.MediaAction.OPEN) preview(token,media,null);
        }
        @Override public void observeMedia(MessagePresentation.Binding token, MessagePresentation.Media media,
                java.util.function.Consumer<MessagePresentation.Media> updated) {
            if (voicePlayback != null && media.kind == MessagePresentation.MediaKind.VOICE) {
                boolean playing = voicePlayback.isPlaying(audioOwner(token,media));
                if (playing != media.playing) updated.accept(media.withPlaying(playing));
            }
        }
        @Override public void disclosure(MessagePresentation.Binding binding, String key, boolean expanded,
                java.util.function.Consumer<MessagePresentation> updated) { throw new UnsupportedOperationException("Group messages have no disclosure"); }
    }
    static String audioOwner(MessagePresentation.Binding binding, MessagePresentation.Media media) {
        MessagePresentation.Scope scope = binding.visibleScope;
        return new JSONArray().put(scope.accountId).put(scope.accountGeneration).put(scope.channel.name())
            .put(scope.conversationId).put(scope.deviceSlot).put(scope.ownerLoginId).put(binding.displayRowId).put(media.key)
            .put(media.originalPath).put(media.local == null ? "" : media.local.resolvedPath).put(media.receiptGeneration).toString();
    }
    private void refreshGroupAudio() {
        if (groupRows == null || destroyed) return;
        for (int i = 0; i < groupRows.getChildCount(); i++) {
            View row = groupRows.getChildAt(i);
            if (row instanceof MessageRowView) ((MessageRowView)row).refreshAudio();
        }
    }
    private void refreshMessageAudio() {
        if (destroyed || currentMessageList == null) return;
        for (int index = 0; index < currentMessageList.getChildCount(); index++) {
            View row = currentMessageList.getChildAt(index); if (row instanceof MessageRowView) ((MessageRowView) row).refreshAudio();
        }
    }
    VoicePlaybackController messageAudio() {
        if (voicePlayback == null) voicePlayback = new VoicePlaybackController();
        return voicePlayback;
    }

    private interface ForwardSelection {
        void selected(String target, java.util.function.Consumer<RemoteIMSessionController.ForwardContentResult> accepted,
                      java.util.function.Consumer<String> failed);
    }
    void showForwardContentDialog(MessagePresentation.Forward payload, java.util.function.BooleanSupplier current) {
        if (session == null || payload == null || !current.getAsBoolean()) return;
        showForwardTargetDialog((target, accepted, failed) -> session.sendForwardContentAsync(payload, target, current, accepted, failed));
    }


    private View messageBubble(
        RemoteIMMessage message,
        RemoteIMContact peer,
        RemoteIMApprovalDisplayPolicy.State approvalState
    ) {
        return messageBubble(message, peer, approvalState, null, null);
    }

    // The list supplies only a scoped canonical card. Keep its original message
    // shell, quote and actions while the read-only tool body owns disclosure.
    private View messageBubble(RemoteIMMessage message, RemoteIMContact peer,
            RemoteIMApprovalDisplayPolicy.State approvalState, RemoteIMToolCard card,
            RemoteIMToolCardView.State toolState) {
        return messageBubble(message, peer, approvalState, card, toolState, null);
    }
    private View messageBubble(RemoteIMMessage message, RemoteIMContact peer,
            RemoteIMApprovalDisplayPolicy.State approvalState, RemoteIMToolCard card,
            RemoteIMToolCardView.State toolState, View convert) {
        MessagePresentation.Scope scope = imPresentationScope(message);
        ImRowActions host = convert instanceof MessageRowView && ((MessageRowView) convert).matches(scope, message.id())
            && ((MessageRowView) convert).actions() instanceof ImRowActions ? (ImRowActions) ((MessageRowView) convert).actions() : null;
        if (host != null && !host.ownerCurrent()) host = null;
        if (host != null && toolState != null && host.disclosure != toolState) host = null;
        RemoteIMToolCardView.State disclosure = toolState != null ? toolState : host == null ? new RemoteIMToolCardView.State() : host.disclosure;
        MessageRowView row;
        if (host == null) row = new MessageRowView(this, new ImRowActions(scope, message, disclosure, approvalState), messageMenu(), sharedMessageArtifacts);
        else { host.initial = message.snapshot(); host.approval = approvalState; row = (MessageRowView) convert; }
        row.bind(withRecall(RemoteIMMessagePresentation.project(scope, message, approvalState, card, disclosure,
            sender -> quoteSenderName(sender, peer), fullMessageText(message))));
        return row;
    }

    private static boolean usesInlineDate(RemoteIMMessage message) {
        return message.imageAttachment() == null && message.videoAttachment() == null
                && message.voiceAttachment() == null && message.fileAttachment() == null
                && message.approvalRequest() == null;
    }

    private View pendingQuoteBar(RemoteIMQuote quote) {
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(10), 0, dp(4), 0);
        bar.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 9, this));

        String sender = quoteSenderName(quote.senderId(), contact(activeChatUserId));
        TextView text = MaiChatTheme.text(
            this,
            sender.isEmpty() ? quote.digest() : "回复 " + sender + "：" + quote.digest(), MaiChatTypographyTokens.Role.METADATA,
            MaiChatTheme.SECONDARY
        );
        text.setSingleLine(true);
        text.setEllipsize(TextUtils.TruncateAt.END);
        bar.addView(text, new LinearLayout.LayoutParams(0, dp(42), 1));

        TextView close = iconButton("×", 18, MaiChatTheme.SECONDARY);
        close.setGravity(Gravity.CENTER);
        close.setContentDescription("取消引用回复");
        close.setOnClickListener(view -> {
            pendingQuote = null;
            render();
        });
        bar.addView(close, new LinearLayout.LayoutParams(dp(38), dp(38)));
        return bar;
    }

    private String quoteSenderName(String senderId, RemoteIMContact peer) {
        String cleanSender = senderId == null ? "" : senderId.trim();
        if (cleanSender.isEmpty()) return "";
        if (cleanSender.equals(session.chatState().ownerUserId())) return "我";
        if (peer != null && cleanSender.equals(peer.userId())) return peer.displayName();
        RemoteIMContact contact = contact(cleanSender);
        return contact == null ? cleanSender : contact.displayName();
    }

    private void jumpToQuotedMessage(RemoteIMQuote quote) {
        if (activeChatUserId == null || quote == null || quote.messageId().isEmpty()) return;
        String peer = activeChatUserId;
        ChatMessageList list = currentMessageList;
        long intent = list.cancelPositionIntent();
        session.findQuotedMessage(peer, quote.messageId(), target -> {
            if (destroyed || list != currentMessageList || !peer.equals(activeChatUserId)
                    || !list.acceptsIntent(intent))
                return;
            if (target == null) {
                toast("原消息不在本地记录中");
                return;
            }
            messageSearchTargetId = target.id();
            list.showMessage(target.id());
            stickToLatestMessage = false;
            render();
        });
    }

    // 根据审批状态展示当前有效的操作；已经处理的请求只能显示结果，不能再次决策。
    // 提交时携带原请求标识，服务端回执晚到也不会误改另一条审批消息。
    @SuppressLint("ClickableViewAccessibility")
    // 作用：组装聊天输入栏、附件入口和语音手势。
    // 页面状态变化和用户操作在这里衔接；退出或失败时维持已显示内容。
    private View composer() {
        LinearLayout wrapper = new LinearLayout(this);
        imAttachmentPanelRequested = false;
        wrapper.setOrientation(LinearLayout.VERTICAL);
        ChatComposerStyle.spacing(wrapper, false, keyboardVisible, useLandscapeImLayout());
        wrapper.setClipToPadding(false);
        wrapper.setBackground(barSurface(true));

        if (pendingQuote != null) {
            wrapper.addView(pendingQuoteBar(pendingQuote), match(dp(42)));
        }

        speechPreview = MaiChatTheme.text(this, speechText, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.LINK);
        speechPreview.setMaxLines(4);
        speechPreview.setPadding(dp(12), dp(8), dp(12), dp(8));
        speechPreview.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT_SOFT, 12, this));
        speechPreview.setVisibility(holdingVoice ? View.VISIBLE : View.GONE);
        wrapper.addView(speechPreview, matchWrap());

        LinearLayout suggestions = new LinearLayout(this);
        suggestions.setOrientation(LinearLayout.VERTICAL);
        wrapper.addView(suggestions, matchWrap());

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.BOTTOM);

        View voiceToggle = chatChrome.voiceModeButton(voiceMode);
        voiceToggle.setOnClickListener(view -> setIMVoiceMode(!voiceMode));
        bar.addView(voiceToggle, new LinearLayout.LayoutParams(dp(44), dp(44)));

        if (voiceMode) {
            VoiceHoldView press = new VoiceHoldView(this, new VoiceHoldView.Listener() {
                @Override public boolean start(VoiceHoldView view) {
                    if (!microphoneReady()) return false;
                    heldButton = view;
                    if (startVoiceRecording(false, 0, 0)) return true;
                    heldButton = null;
                    return false;
                }
                @Override public void release(VoiceHoldView.Action action) {
                    if (!holdingVoice || heldButton == null) return;
                    heldButton = null;
                    if (action == VoiceHoldView.Action.CANCEL) cancelVoiceRecording();
                    else if (action == VoiceHoldView.Action.DRAFT) {
                        voiceToDraft = true;
                        holdingVoice = false;
                        updateSpeechPreview();
                        long generation = voiceUiGeneration;
                        MaiChatAuthClient auth = MaiChatAuthClient.shared(MainActivity.this);
                        long login = auth.accountSessionGeneration();
                        voiceRecorder.finishAsDraft(auth::realtimeAsrTicket,
                            () -> generation == voiceUiGeneration && login == auth.accountSessionGeneration());
                    } else finishVoiceRecording();
                }
            });
            LinearLayout.LayoutParams pressParams = new LinearLayout.LayoutParams(0, dp(44), 1);
            pressParams.setMargins(dp(4), 0, dp(4), 0);
            bar.addView(press, pressParams);
        } else {
            messageInput = chatChrome.chatEditor(draftText);
            GrowingMessageEditText editor = messageInput;
            // 空框长按与 iOS 一样进入实时转写；有草稿时仍由系统处理选择、复制和粘贴。
            ComposerVoiceInput.attach(editor, new ComposerVoiceInput.Listener() {
                @Override public void touched() {
                    if (messageInput == editor) closeIMAttachmentPanel();
                    allowKeyboardLocation = true;
                }
                @Override public boolean start(float rawX, float rawY) {
                    if (messageInput != editor) return false;
                    if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                        requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, REQUEST_RECORD_AUDIO);
                        return false;
                    }
                    hideKeyboard();
                    return startVoiceRecording(true, rawX, rawY);
                }
                @Override public void move(float rawX, float rawY) {
                    if (imTranscriptionOverlay != null) imTranscriptionOverlay.move(rawX, rawY);
                }
                @Override public void finish(float rawX, float rawY, boolean cancelled) {
                    if (imTranscriptionOverlay != null)
                        finishIMTranscription(imTranscription, cancelled ? VoiceTranscriptionOverlay.Action.CANCEL
                            : imTranscriptionOverlay.move(rawX, rawY));
                }
                @Override public void detached() { if (imTranscriptionOverlay != null) cancelVoiceRecording(); }
            });
            String editingPeer = activeChatUserId, editingOwner = displayedOwner;
            messageInput.setOnEditorActionListener((view, actionId, event) -> {
                if (messageInput != editor || !java.util.Objects.equals(editingPeer, activeChatUserId)
                        || !editingOwner.equals(displayedOwner))
                    return false;
                if (!GrowingMessageEditText.isSendAction(editor, actionId, event)) return false;
                sendText();
                return true;
            });
            messageInput.setOnFocusChangeListener((view, focused) -> {
                if (focused && messageInput == editor) closeIMAttachmentPanel();
                if (!focused && messageInput == editor)
                    session.stopHumanTyping();
            });
            messageInput.addTextChangedListener(new SimpleTextWatcher() {
                @Override
                public void afterTextChanged(Editable editable) {
                    if (messageInput != editor || !java.util.Objects.equals(editingPeer, activeChatUserId)
                            || !editingOwner.equals(displayedOwner))
                        return;
                    if (imVoiceResultGuard.edited() && imTranscriptionOverlay != null) cancelVoiceRecording();
                    draftText = editable.toString();
                    rememberDraft(); updateComposerActions();
                    session.updateHumanTyping(activeChatUserId, messageInput.hasFocus() && !draftText.isEmpty());
                    renderCommandSuggestions(suggestions, draftText);
                }
            });
            LinearLayout.LayoutParams inputParams =
                    new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            inputParams.setMargins(dp(4), 0, dp(4), 0);
            bar.addView(messageInput, inputParams);
            renderCommandSuggestions(suggestions, draftText);
        }

        View plus = chatChrome.attachmentToggle();
        plus.setOnClickListener(this::showAttachmentMenu);
        attachmentButton = plus;
        LinearLayout action = new LinearLayout(this);
        action.setOrientation(LinearLayout.HORIZONTAL);
        action.addView(plus, new LinearLayout.LayoutParams(dp(44), dp(44)));
        sendButton = MaiChatTheme.symbol(this, "↑", 24, MaiChatTheme.ON_ACCENT);
        sendButton.setGravity(Gravity.CENTER);
        sendButton.setContentDescription("发送消息");
        sendButton.setBackground(ChatComposerStyle.circle(this, MaiChatTheme.ACCENT, false));
        sendButton.setOnClickListener(view -> sendText());
        LinearLayout.LayoutParams sendParams = new LinearLayout.LayoutParams(dp(44), dp(44));
        sendParams.leftMargin = dp(8);
        action.addView(sendButton, sendParams);
        bar.addView(action, new LinearLayout.LayoutParams(-2, dp(44)));
        updateComposerActions();
        wrapper.addView(bar, matchWrap());
        String attachmentPeer = activeChatUserId;
        String attachmentIdentity = session.passwordChangeIdentity();
        imAttachmentPanel = MaiIMAttachmentPanel.create(this, selected -> {
            if (chatComposer != wrapper || !java.util.Objects.equals(attachmentPeer, activeChatUserId)
                || !attachmentIdentity.equals(session.passwordChangeIdentity())) return;
            closeIMAttachmentPanel();
            switch (selected) {
                case ALBUM: openImagePicker(); break;
                case CAMERA: requestCamera(); break;
                case FILE: openFilePicker(); break;
                case VOICE_INPUT: setIMVoiceMode(true); break;
            }
        });
        imAttachmentPanel.setVisibility(View.GONE);
        LinearLayout.LayoutParams panelParams = matchWrap();
        panelParams.setMargins(-dp(16), dp(10), -dp(16), -dp(10));
        wrapper.addView(imAttachmentPanel, panelParams);
        return wrapper;
    }

    private void setIMVoiceMode(boolean enabled) {
        closeIMAttachmentPanel();
        cancelVoiceRecording();
        rememberDraft();
        voiceMode = enabled;
        session.stopHumanTyping();
        if (voiceMode) hideKeyboard();
        else allowKeyboardLocation = true;
        render();
        if (!voiceMode && messageInput != null) {
            messageInput.requestFocus();
            ((InputMethodManager) getSystemService(INPUT_METHOD_SERVICE))
                .showSoftInput(messageInput, InputMethodManager.SHOW_IMPLICIT);
        }
    }

    private void renderCommandSuggestions(LinearLayout container, String value) {
        List<RemoteIMSlashCommand> commands = RemoteIMSlashCommandCatalog.suggestions(value);
        if (commands.equals(container.getTag())) return;
        container.setTag(new ArrayList<>(commands));
        container.removeAllViews();
        if (commands.isEmpty()) return;
        int maximum = Math.min(commands.size(), 6);
        for (int index = 0; index < maximum; index += 1) {
            RemoteIMSlashCommand command = commands.get(index);
            TextView row = MaiChatTheme.text(
                this,
                command.command() + "   " + command.label(), MaiChatTypographyTokens.Role.DETAIL,
                MaiChatTheme.TEXT
            );
            row.setTypeface(Typeface.MONOSPACE);
            row.setPadding(dp(12), 0, dp(12), 0);
            row.setBackground(MaiChatTheme.bordered(MaiChatTheme.ACCENT_SOFT, MaiChatTheme.BORDER, 9, this));
            row.setOnClickListener(view -> {
                draftText = command.command();
                if (messageInput != null) {
                    messageInput.setText(draftText);
                    messageInput.setSelection(messageInput.length());
                }
            });
            LinearLayout.LayoutParams params = match(dp(46));
            params.setMargins(0, 0, 0, dp(5));
            container.addView(row, params);
        }
    }

    private void renderContacts() {
        // Contacts has the same title-free navigation space as the iOS list.
        View bar = new View(this);
        bar.setBackgroundColor(MaiChatTheme.PAGE);
        content.addView(bar, match(dp(54)));
        LinearLayout rows = new LinearLayout(this);
        rows.setOrientation(LinearLayout.VERTICAL);
        rows.setPadding(0, 0, 0, dp(16));
        WorkstationChannel studio = session.studio();
        rows.setBackgroundColor(MaiChatTheme.PANEL);
        LinearLayout requests = new LinearLayout(this);
        requests.setOrientation(LinearLayout.VERTICAL);
        requests.setVisibility(View.GONE);
        rows.addView(requests, matchWrap());
        LinearLayout friends = new LinearLayout(this);
        friends.setOrientation(LinearLayout.VERTICAL);
        if (studio != null) {
            String nickname = session.nickname().trim();
            StudioContactRows devices = new StudioContactRows(this, studio,
                nickname.isEmpty() ? session.accountId() : nickname, device -> openStudio(device, null), () -> renderContactRows(friends));
            rows.addView(devices, 0, matchWrap());
        }
        rows.addView(friends, matchWrap());
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(MaiChatTheme.PANEL);
        scroll.addView(rows, matchWrap());
        content.addView(scroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            0,
            1
        ));

        renderContactRows(friends);
        String identity = session.passwordChangeIdentity();
        // 与 iOS 相同：申请只在列表顶部按需出现，不再占据标题栏；折叠好友分组不清空申请。
        requests.post(() -> refreshContactRequests(requests, identity));
    }

    private void renderContactRows(LinearLayout rows) {
        rows.removeAllViews();
        List<RemoteIMContact> contacts = new ArrayList<>(session.acceptedFriends());
        WorkstationChannel studio = session.studio();
        boolean hasDevices = false;
        if (studio != null) {
            // A managed device must never expose ordinary friend deletion or chat actions.
            java.util.Set<String> peers = new java.util.HashSet<>();
            for (StudioInbox.Device device : studio.devices()) {
                peers.add(device.peer);
                if (studio.readable(device)) hasDevices = true;
            }
            contacts.removeIf(contact -> peers.contains(contact.userId()));
        }
        List<String> groups = session.chatState().contactGroups();
        if (contacts.isEmpty() && groups.isEmpty() && !hasDevices) {
            rows.addView(emptyState("◎", "暂无联系人", "添加好友账号后即可开始聊天。"), match(dp(280)));
            return;
        }

        for (ContactGroupDisplayPolicy.Row row : ContactGroupDisplayPolicy.rows(
            groups, contacts, collapsedContactGroups, ""
        )) {
            if (row.kind() == ContactGroupDisplayPolicy.Kind.GROUP_HEADER) {
                rows.addView(contactGroupHeader(
                    rows, row.groupName(), row.memberCount()
                ), match(dp(42)));
            } else {
                addContactRow(rows, row.contact(), row.isIndented());
            }
        }
    }

    private void addContactRow(LinearLayout rows, RemoteIMContact contact, boolean grouped) {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackgroundColor(MaiChatTheme.PANEL);
        card.setPadding(dp(grouped ? 30 : 16), 0, 0, 0);
        card.addView(contactRow(contact), match(dp(60)));
        // Keep the sync hint outside the selected fill and inside the swipe target.
        View divider = new View(this);
        divider.setBackgroundColor(MaiChatTheme.BORDER);
        divider.setAlpha(.65f);
        LinearLayout.LayoutParams line = match(Math.max(1, dp(.5f)));
        line.topMargin = -line.height;
        line.setMarginStart(dp(52));
        card.addView(divider, line);
        int height = dp(60);
        card.setOnClickListener(view -> openFriendProfile(contact.userId()));
        card.setOnLongClickListener(view -> {
            showContactGroupPicker(contact);
            return true;
        });
        SwipeActionRow row = new SwipeActionRow(
            this,
            card,
            "删除",
            MaiChatTheme.DANGER,
            () -> confirm(
                "删除好友？",
                "将从好友列表移除 " + contact.displayName() + "，聊天记录仍会保留。",
                "删除",
                () -> session.deleteContact(contact.userId())
            )
        );
        // SwipeActionRow fills its parent. Give it the measured content height,
        // otherwise a single item can consume the entire ScrollView viewport.
        rows.addView(row, match(height));
    }

    private View contactGroupHeader(LinearLayout rows, String group, int count) {
        LinearLayout header = new LinearLayout(this);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(16), dp(7), dp(16), dp(7));
        boolean collapsed = collapsedContactGroups.contains(group);
        ImageView arrow = new ImageView(this);
        arrow.setImageResource(R.drawable.ic_ai_menu_chevron);
        arrow.setColorFilter(MaiChatTheme.TEXT);
        arrow.setRotation(collapsed ? 0 : 90);
        header.addView(arrow, new LinearLayout.LayoutParams(dp(11), dp(11)));
        TextView name = MaiChatTheme.label(this, group, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
        name.setTypeface(MaiChatTypography.semibold());
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.END);
        LinearLayout.LayoutParams nameParams = new LinearLayout.LayoutParams(0, -2, 1);
        nameParams.setMargins(dp(8), 0, dp(8), 0);
        header.addView(name, nameParams);
        header.addView(MaiChatTheme.label(this, String.valueOf(count),
            MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY), wrapWrap());
        header.setContentDescription(group + "，" + count + "人，" + (collapsed ? "已折叠" : "已展开"));
        header.setOnClickListener(view -> {
            if (collapsedContactGroups.contains(group)) collapsedContactGroups.remove(group);
            else collapsedContactGroups.add(group);
            renderContactRows(rows);
        });
        header.setOnLongClickListener(view -> {
            showContactGroupActions(group);
            return true;
        });
        return header;
    }

    private void showContactGroupPicker(RemoteIMContact contact) {
        List<String> groups = session.chatState().contactGroups();
        List<String> labels = new ArrayList<>(groups);
        if (!contact.groupName().isEmpty()) labels.add("移出分组");
        if (labels.isEmpty()) return;
        new AlertDialog.Builder(this)
            .setTitle("移动到分组")
            .setItems(labels.toArray(new String[0]), (dialog, index) -> {
                if (index < groups.size()) {
                    session.setContactGroup(contact.userId(), groups.get(index));
                } else if (!contact.groupName().isEmpty() && index == groups.size()) {
                    session.setContactGroup(contact.userId(), "");
                }
            })
            .show();
    }

    private void showContactGroupActions(String group) {
        new AlertDialog.Builder(this)
            .setTitle(group)
            .setItems(new String[]{"重命名分组", "删除分组"}, (dialog, index) -> {
                if (index == 0) {
                    showContactGroupNameDialog("重命名分组", group, null);
                    return;
                }
                int members = 0;
                for (RemoteIMContact contact : session.acceptedFriends()) {
                    if (group.equals(contact.groupName())) members += 1;
                }
                String detail = members == 0
                    ? "这个分组是空的，删除后不影响任何联系人。"
                    : "组里的 " + members + " 位联系人会直接列在通讯录里，好友本身不会被删除。";
                confirm("删除分组？", detail, "删除分组", () -> session.deleteContactGroup(group));
            })
            .show();
    }

    private void showContactGroupNameDialog(String title, String originalName, String moveUserId) {
        EditText input = MaiChatTypography.input(this);
        input.setSingleLine(true);
        input.setText(originalName);
        input.setSelection(input.length());
        input.setHint("分组名");
        int horizontalPadding = dp(20);
        FrameLayout wrapper = new FrameLayout(this);
        wrapper.setPadding(horizontalPadding, dp(8), horizontalPadding, 0);
        wrapper.addView(input, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            dp(48)
        ));
        AlertDialog dialog = new AlertDialog.Builder(this)
            .setTitle(title)
            .setView(wrapper)
            .setNegativeButton("取消", null)
            .setPositiveButton("确定", null)
            .create();
        dialog.setOnShowListener(ignored -> dialog.getButton(AlertDialog.BUTTON_POSITIVE)
            .setOnClickListener(view -> {
                String name = ContactGroups.normalize(input.getText().toString());
                if (!ContactGroups.isAcceptableName(name)) {
                    input.setError("分组名不能为空");
                    return;
                }
                boolean changed = originalName.isEmpty()
                    ? session.createContactGroup(name)
                    : session.renameContactGroup(originalName, name);
                if (!changed) {
                    input.setError("已经有同名分组");
                    return;
                }
                if (moveUserId != null) session.setContactGroup(moveUserId, name);
                dialog.dismiss();
            }));
        allowKeyboardLocation = false;
        dialog.show();
    }

    private View contactRow(RemoteIMContact contact) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(10), dp(16), dp(10));
        boolean selected = contact.userId().equals(session.chatState().selectedPeerId());
        row.setBackgroundColor(selected ? MaiChatTheme.ACCENT_SOFT : MaiChatTheme.PANEL);
        View portrait = avatar(contact, true, 40);
        boolean online = session.presenceStatus(contact.userId()) == RemoteIMClient.PresenceStatus.ONLINE;
        if (selected || online) {
            android.graphics.drawable.GradientDrawable ring = new android.graphics.drawable.GradientDrawable();
            ring.setCornerRadius(dp(10));
            ring.setStroke(dp(online ? 2 : 1), MaiChatTheme.ACCENT);
            portrait.setForeground(ring);
        }
        row.addView(portrait, new LinearLayout.LayoutParams(dp(40), dp(40)));
        TextView name = MaiChatTheme.text(this, contact.displayName(), MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        LinearLayout.LayoutParams textParams = new LinearLayout.LayoutParams(0, -2, 1);
        textParams.setMargins(dp(12), 0, dp(12), 0);
        row.addView(name, textParams);
        TextView presence = presenceBadge(contact.userId());
        // Unknown presence has no text or information; do not draw an empty capsule.
        if (TextUtils.isEmpty(presence.getText())) presence.setVisibility(View.GONE);
        row.addView(presence, wrapWrap());
        return row;
    }

    private RemoteIMContact profileContact(String userId) {
        for (RemoteIMContact contact : session.acceptedFriends())
            if (contact.userId().equals(userId)) return contact;
        return null;
    }

    private void openFriendProfile(String userId) {
        if (profileContact(userId) == null) return;
        hideKeyboard();
        activeFriendProfileUserId = userId;
        render();
    }

    private void renderFriendProfile(String userId) {
        RemoteIMContact contact = profileContact(userId);
        if (contact == null) { activeFriendProfileUserId = null; render(); return; }
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setBackgroundColor(MaiChatTheme.PAGE);
        content.addView(page, matchMatch());

        LinearLayout header = new LinearLayout(this);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(16), 0, dp(16), 0);
        TextView back = iconButton("‹", 29, MaiChatTheme.TEXT);
        back.setContentDescription("返回通讯录");
        MaiNavigationIcons.apply(back);
        back.setOnClickListener(view -> { activeFriendProfileUserId = null; render(); });
        header.addView(back, new LinearLayout.LayoutParams(dp(44), dp(52)));
        TextView title = MaiChatTheme.label(this, "好友资料", MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.TEXT);
        title.setGravity(Gravity.CENTER);
        header.addView(title, new LinearLayout.LayoutParams(0, dp(52), 1));
        header.addView(new View(this), new LinearLayout.LayoutParams(dp(44), dp(52)));
        page.addView(header, match(dp(60)));

        ScrollView scroll = new ScrollView(this);
        LinearLayout details = new LinearLayout(this);
        details.setOrientation(LinearLayout.VERTICAL);
        details.setPadding(dp(24), dp(24), dp(24), dp(24));
        scroll.addView(details, matchWrap());
        page.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));

        LinearLayout.LayoutParams avatarParams = new LinearLayout.LayoutParams(dp(88), dp(88));
        avatarParams.gravity = Gravity.CENTER_HORIZONTAL;
        details.addView(avatar(contact, false, 88), avatarParams);
        TextView name = MaiChatTheme.text(this, contact.displayName(), MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        name.setGravity(Gravity.CENTER);
        name.setContentDescription("好友昵称 " + contact.displayName());
        LinearLayout.LayoutParams nameParams = matchWrap();
        nameParams.topMargin = dp(20);
        details.addView(name, nameParams);

        LinearLayout accountCard = new LinearLayout(this);
        accountCard.setOrientation(LinearLayout.VERTICAL);
        accountCard.setPadding(dp(18), dp(16), dp(18), dp(16));
        accountCard.setBackground(MaiChatTheme.rounded(MaiChatTheme.PANEL, 14, this));
        LinearLayout.LayoutParams cardParams = matchWrap();
        cardParams.topMargin = dp(28);
        details.addView(accountCard, cardParams);
        accountCard.addView(MaiChatTheme.text(this, "MaiChat ID", MaiChatTypographyTokens.Role.DETAIL,
            MaiChatTheme.SECONDARY), match(dp(24)));
        LinearLayout accountLine = new LinearLayout(this);
        accountLine.setGravity(Gravity.CENTER_VERTICAL);
        accountCard.addView(accountLine, matchWrap());
        String accountId = session.friendAccountId(userId);
        TextView id = MaiChatTheme.text(this, accountId.isEmpty() ? "正在读取账号" : accountId, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        id.setTextIsSelectable(true);
        id.setContentDescription("MaiChat ID " + accountId);
        accountLine.addView(id, new LinearLayout.LayoutParams(0, dp(42), 1));
        // Profile Copy follows iOS's dedicated blue action, not the neutral app link role.
        TextView copy = iconButton("复制", 16, MaiCloudColors.action());
        copy.setEnabled(!accountId.isEmpty());
        copy.setOnClickListener(view -> {
            ClipboardManager clipboard = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            clipboard.setPrimaryClip(ClipData.newPlainText("MaiChat ID", accountId));
            toast("MaiChat ID 已复制");
        });
        accountLine.addView(copy, wrapWrap());

        Button message = primaryButton("发消息");
        GradientDrawable messageFill = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
            new int[]{MaiChatTheme.isDark() ? 0xff67d4f5 : 0xff087bb7,
                MaiChatTheme.isDark() ? 0xff79a9f7 : 0xff2563db});
        messageFill.setCornerRadius(dp(24));
        message.setBackground(messageFill);
        message.setTextColor(MaiChatTheme.ON_ACCENT);
        message.setContentDescription("向 " + contact.displayName() + " 发消息");
        message.setOnClickListener(view -> {
            activeFriendProfileUserId = null;
            openChat(userId);
        });
        LinearLayout.LayoutParams messageParams = match(dp(44));
        messageParams.topMargin = dp(28);
        details.addView(message, messageParams);

        Button delete = secondaryButton("删除好友");
        delete.setBackgroundColor(Color.TRANSPARENT);
        delete.setTextColor(MaiChatTheme.DANGER);
        delete.setOnClickListener(view -> confirm("删除好友？",
            "删除后不再显示在通讯录，已有聊天记录会保留。", "删除好友",
            () -> session.deleteContact(userId)));
        LinearLayout.LayoutParams deleteParams = match(dp(52));
        deleteParams.topMargin = dp(10);
        details.addView(delete, deleteParams);
    }

    // 作用：展示联系人添加表单并处理提交结果。
    private void showAddContactDialog() {
        showAddContactDialog("");
    }

    private void showAddContactDialog(String presetAccount) {
        Dialog dialog = new Dialog(this);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(20), dp(20), dp(20), dp(20));
        card.setBackground(MaiChatTheme.popup(16, this));
        card.addView(MaiChatTheme.label(this, "添加好友", MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.TEXT), match(dp(28)));
        TextView description = MaiChatTheme.text(this, "输入手机号或好友账号 ID", MaiChatTypographyTokens.Role.DETAIL,
            MaiChatTheme.SECONDARY);
        LinearLayout.LayoutParams descriptionParams = match(dp(24));
        descriptionParams.setMargins(0, dp(2), 0, dp(12));
        card.addView(description, descriptionParams);
        EditText input = MaiChatTypography.input(this);
        input.setSingleLine(true);
        MaiChatTypography.apply(input, MaiChatTypographyTokens.Role.DETAIL);
        input.setHint("手机号或账号 ID");
        input.setImeOptions(EditorInfo.IME_ACTION_DONE);
        input.setPadding(dp(14), 0, dp(14), 0);
        input.setBackground(MaiChatTheme.bordered(MaiChatTheme.PAGE, MaiChatTheme.BORDER, 9, this));
        input.setText(presetAccount);
        input.setSelection(input.length());
        card.addView(input, match(dp(44)));

        LinearLayout qrActions = new LinearLayout(this);
        qrActions.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams qrParams = match(dp(46));
        qrParams.setMargins(0, dp(8), 0, 0);
        card.addView(qrActions, qrParams);
        Button scanFriend = secondaryButton("扫一扫");
        Button myCode = secondaryButton("我的二维码");
        qrActions.addView(scanFriend, new LinearLayout.LayoutParams(0, dp(40), 1));
        LinearLayout.LayoutParams myCodeParams = new LinearLayout.LayoutParams(0, dp(40), 1);
        myCodeParams.setMargins(dp(10), 0, 0, 0);
        qrActions.addView(myCode, myCodeParams);
        scanFriend.setOnClickListener(view -> {
            dialog.dismiss();
            startActivityForResult(new Intent(this, FriendQrScanActivity.class), REQUEST_FRIEND_SCAN);
        });
        myCode.setOnClickListener(view -> showMyFriendCodeDialog());

        LinearLayout actions = new LinearLayout(this);
        actions.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams actionsParams = match(dp(46));
        actionsParams.setMargins(0, dp(16), 0, 0);
        card.addView(actions, actionsParams);
        Button cancel = secondaryButton("取消");
        Button add = primaryButton("发送申请");
        LinearLayout.LayoutParams buttonParams = new LinearLayout.LayoutParams(0, dp(42), 1);
        actions.addView(cancel, buttonParams);
        LinearLayout.LayoutParams addParams = new LinearLayout.LayoutParams(0, dp(42), 1);
        addParams.setMargins(dp(10), 0, 0, 0);
        actions.addView(add, addParams);
        cancel.setOnClickListener(view -> dialog.dismiss());
        View.OnClickListener submit = view -> {
            String userId = input.getText().toString().trim();
            if (userId.isEmpty()) return;
            add.setEnabled(false);
            session.addContact(userId, added -> {
                add.setEnabled(true);
                if (added) {
                    dialog.dismiss();
                    toast("好友申请已发送");
                }
            });
        };
        add.setOnClickListener(submit);
        input.setOnEditorActionListener((view, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                submit.onClick(view);
                return true;
            }
            return false;
        });
        dialog.setContentView(card);
        dialog.setCanceledOnTouchOutside(true);
        allowKeyboardLocation = false;
        dialog.show();
        Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setDimAmount(0.28f);
            window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            window.setLayout((int) (getResources().getDisplayMetrics().widthPixels * 0.86f),
                    ViewGroup.LayoutParams.WRAP_CONTENT);
        }
        input.requestFocus();
        input.post(() -> ((InputMethodManager) getSystemService(INPUT_METHOD_SERVICE))
            .showSoftInput(input, InputMethodManager.SHOW_IMPLICIT));
    }

    private void showMyFriendCodeDialog() {
        String userId = session.accountId();
        String link = FriendQrPolicy.link(userId);
        if (link.isEmpty()) { toast("请先登录账号"); return; }
        try {
            int size = 600;
            BitMatrix bits = new QRCodeWriter().encode(link, BarcodeFormat.QR_CODE, size, size);
            Bitmap bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++)
                    bitmap.setPixel(x, y, bits.get(x, y) ? Color.BLACK : Color.WHITE);
            LinearLayout content = new LinearLayout(this);
            content.setOrientation(LinearLayout.VERTICAL);
            content.setGravity(Gravity.CENTER_HORIZONTAL);
            content.setPadding(dp(20), dp(12), dp(20), dp(8));
            ImageView image = new ImageView(this);
            image.setImageBitmap(bitmap);
            content.addView(image, match(dp(248)));
            TextView account = MaiChatTheme.text(this, userId, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
            account.setGravity(Gravity.CENTER);
            account.setTextIsSelectable(true);
            content.addView(account, match(dp(45)));
            new AlertDialog.Builder(this).setTitle("我的好友二维码")
                .setMessage("让对方扫一扫，或复制下方账号 ID 添加你")
                .setView(content)
                .setPositiveButton("完成", null).show();
        } catch (Exception failure) { toast("无法生成好友二维码"); }
    }

    private boolean isContactRequestPageCurrent(LinearLayout list, String identity) {
        return !destroyed && activeTab == RemoteIMTab.CONTACTS && activeChatUserId == null
            && activeGroupId == null && activeFriendProfileUserId == null && list.isAttachedToWindow()
            && !identity.isEmpty() && identity.equals(session.passwordChangeIdentity());
    }

    private void refreshContactRequests(LinearLayout list, String identity) {
        if (!isContactRequestPageCurrent(list, identity)) return;
        session.friendRequests((requests, error) -> {
            // 离页、页面重建、切号或同号重登后，旧读取不能把申请安装到新页面。
            if (!isContactRequestPageCurrent(list, identity)) return;
            if (error != null) { toast(error); return; }
            list.removeAllViews();
            list.setVisibility(requests.isEmpty() ? View.GONE : View.VISIBLE);
            if (requests.isEmpty()) return;
            TextView heading = MaiChatTheme.text(this, "好友申请", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
            heading.setPadding(0, dp(8), 0, dp(4));
            list.addView(heading, matchWrap());
            for (RemoteIMFriendRequest request : requests) {
                LinearLayout row = new LinearLayout(this);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setPadding(0, dp(10), 0, dp(10));
                list.addView(row, matchWrap());
                row.addView(avatar(new RemoteIMContact(request.userId, request.displayName,
                    request.avatarUrl), false, 38), new LinearLayout.LayoutParams(dp(38), dp(38)));
                LinearLayout labels = new LinearLayout(this);
                labels.setOrientation(LinearLayout.VERTICAL);
                TextView name = MaiChatTheme.label(this, request.displayName, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
                name.setSingleLine(true);
                name.setEllipsize(TextUtils.TruncateAt.END);
                labels.addView(name, matchWrap());
                TextView message = MaiChatTheme.text(this,
                    request.message == null || request.message.isEmpty()
                        ? "请求添加你为好友" : request.message, MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
                message.setMaxLines(2);
                labels.addView(message, matchWrap());
                LinearLayout.LayoutParams labelParams = new LinearLayout.LayoutParams(0, -2, 1);
                labelParams.setMargins(dp(12), 0, dp(8), 0);
                row.addView(labels, labelParams);
                Button refuse = secondaryButton("拒绝");
                Button accept = primaryButton("同意");
                row.addView(accept, new LinearLayout.LayoutParams(dp(64), dp(38)));
                LinearLayout.LayoutParams refuseParams = new LinearLayout.LayoutParams(dp(64), dp(38));
                refuseParams.leftMargin = dp(8);
                row.addView(refuse, refuseParams);
                refuse.setOnClickListener(view -> decideContactRequest(list, identity,
                    request.userId, false, accept, refuse));
                accept.setOnClickListener(view -> decideContactRequest(list, identity,
                    request.userId, true, accept, refuse));
            }
        });
    }

    private void decideContactRequest(LinearLayout list, String identity, String userId,
                                      boolean accepted, Button accept, Button refuse) {
        if (!isContactRequestPageCurrent(list, identity)) return;
        accept.setEnabled(false);
        refuse.setEnabled(false);
        session.decideFriendRequest(userId, accepted, done -> {
            if (!isContactRequestPageCurrent(list, identity)) return;
            if (done) refreshContactRequests(list, identity);
            else { accept.setEnabled(true); refuse.setEnabled(true); }
        });
    }

    private void showNicknameDialog() {
        EditText input = MaiChatTypography.input(this);
        input.setSingleLine(true);
        input.setHint("昵称");
        input.setText(session.nickname());
        input.setSelection(input.length());
        FrameLayout wrapper = new FrameLayout(this);
        wrapper.setPadding(dp(20), dp(8), dp(20), 0);
        wrapper.addView(input, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(48)));
        AlertDialog dialog = new AlertDialog.Builder(this)
            .setTitle("修改昵称")
            .setView(wrapper)
            .setNegativeButton("取消", null)
            .setPositiveButton("保存", null)
            .create();
        dialog.setOnShowListener(ignored -> {
            Button save = dialog.getButton(AlertDialog.BUTTON_POSITIVE);
            save.setOnClickListener(view -> {
                String value = input.getText().toString().trim();
                if (value.codePointCount(0, value.length()) > 32
                    || value.getBytes(StandardCharsets.UTF_8).length > 120) {
                    input.setError("昵称最多 32 个字符，且不能超过 120 字节");
                    return;
                }
                save.setEnabled(false);
                session.setNickname(value, error -> {
                    if (!dialog.isShowing()) return;
                    save.setEnabled(true);
                    if (error != null) { input.setError(error); return; }
                    dialog.dismiss();
                    render();
                });
            });
        });
        allowKeyboardLocation = false;
        dialog.show();
    }

    /** 普通 UI 入口与 Agent 共用安全表单，返回值只有展示状态，不包含任何密码内容。UI 线程调用。 */
    public JSONObject openAccountPasswordForm() throws JSONException {
        if (Looper.myLooper() != Looper.getMainLooper() || !isHostToolForeground() || session.requiresLogin())
            throw new IllegalStateException("请先登录后在前台打开密码页");
        final String identity = session.passwordChangeIdentity();
        if (passwordDialog != null && !identity.equals(passwordRequestIdentity)) {
            passwordRequests.cancelActive("identity_changed");
            passwordDialog.dismiss();
        }
        final String id = passwordRequests.open(identity);
        if (passwordDialog != null && passwordDialog.isShowing()) return passwordRequests.status(id, identity);

        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(dp(22), dp(12), dp(22), dp(8));
        EditText password = MaiChatTypography.input(this);
        EditText confirmation = MaiChatTypography.input(this);
        EditText[] fields = {password, confirmation};
        for (EditText field : fields) {
            field.setSingleLine(true);
            field.setInputType(android.text.InputType.TYPE_CLASS_TEXT |
                android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD);
            // 不写 Activity 保存状态或普通草稿；系统密码管理器仍可通过原生输入框工作。
            field.setSaveEnabled(false);
            if (Build.VERSION.SDK_INT >= 26) field.setAutofillHints("newPassword");
            form.addView(field, match(dp(56)));
        }
        password.setHint("新密码");
        password.setContentDescription("新密码");
        confirmation.setHint("再次输入新密码");
        confirmation.setContentDescription("再次输入新密码");
        TextView help = MaiChatTheme.label(this,
            "密码须为 6–32 个字符。修改前须在最近 10 分钟内登录。保存后其他设备需重新登录，当前设备保持登录。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        form.addView(help, matchWrap());
        TextView result = MaiChatTheme.label(this, "", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.DANGER);
        form.addView(result, matchWrap());
        AlertDialog dialog = new AlertDialog.Builder(this).setTitle("登录密码")
            .setView(form).setNegativeButton("取消", (ignored, which) -> {})
            .setPositiveButton("保存密码", null).create();
        passwordDialog = dialog;
        passwordRequestId = id;
        passwordRequestIdentity = identity;
        final boolean[] saving = {false};
        dialog.setOnShowListener(ignored -> {
            passwordRequests.visible(id, identity);
            Button save = dialog.getButton(AlertDialog.BUTTON_POSITIVE);
            save.setEnabled(false);
            TextWatcher watcher = new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
                @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
                @Override public void afterTextChanged(Editable value) {
                    save.setEnabled(!saving[0] && MaiAccountPasswordRequests.isValidPassword(
                        password.getText().toString(), confirmation.getText().toString()));
                }
            };
            password.addTextChangedListener(watcher);
            confirmation.addTextChangedListener(watcher);
            save.setOnClickListener(view -> {
                if (saving[0] || !MaiAccountPasswordRequests.isValidPassword(
                    password.getText().toString(), confirmation.getText().toString())) return;
                if (!identity.equals(session.passwordChangeIdentity())) {
                    passwordRequests.cancelActive("identity_changed");
                    dialog.dismiss();
                    return;
                }
                // HTTP 在途不可由关闭页撤回；显式 submitting，禁止关闭和重复提交，不增加确认弹窗。
                saving[0] = true;
                passwordRequests.submitting(id, identity);
                dialog.setCancelable(false);
                dialog.setCanceledOnTouchOutside(false);
                save.setEnabled(false);
                dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setEnabled(false);
                for (EditText field : fields) field.setEnabled(false);
                result.setText("正在保存…");
                session.setAccountPassword(password.getText().toString(), identity, error -> {
                    if (!identity.equals(session.passwordChangeIdentity()) || destroyed) return;
                    String errorCode = error == null ? null :
                        "请重新登录后再修改密码".equals(error) ? "reauth_required" : "failed";
                    passwordRequests.finished(id, identity, errorCode);
                    if (!dialog.isShowing()) return;
                    saving[0] = false;
                    if (error == null) {
                        dialog.dismiss();
                        toast("密码已保存");
                        return;
                    }
                    dialog.setCancelable(true);
                    dialog.setCanceledOnTouchOutside(true);
                    dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setEnabled(true);
                    for (EditText field : fields) field.setEnabled(true);
                    save.setEnabled(true);
                    result.setText(error);
                });
            });
        });
        dialog.setOnDismissListener(ignored -> {
            // 无论设置页还是工具页，退出都清空输入，不把密码带入下次展示或系统保存状态。
            password.setText("");
            confirmation.setText("");
            passwordRequests.dismiss(id);
            if (passwordDialog == dialog) {
                passwordDialog = null;
                passwordRequestId = null;
                passwordRequestIdentity = null;
            }
        });
        allowKeyboardLocation = false;
        dialog.show();
        return passwordRequests.status(id, identity);
    }

    /** 工具桥只提交无凭据的 open/status。等待 UI 调度，不等待用户输入或 HTTP，避免占住 Agent。 */
    public JSONObject passwordChangeRequestForAgent(JSONObject arguments) throws Exception {
        java.util.Iterator<String> keys = arguments.keys();
        while (keys.hasNext()) {
            String key = keys.next();
            if (!key.equals("action") && !key.equals("request_id"))
                throw new IllegalArgumentException("密码只能在本机安全输入页填写");
        }
        Object rawAction = arguments.opt("action");
        if (!(rawAction instanceof String)) throw new IllegalArgumentException("需要 open 或 status");
        final String action = (String) rawAction;
        final String id;
        if (action.equals("open") && !arguments.has("request_id")) id = null;
        else if (action.equals("status") && arguments.opt("request_id") instanceof String) {
            String value = arguments.getString("request_id");
            id = UUID.fromString(value).toString();
            if (!id.equalsIgnoreCase(value)) throw new IllegalArgumentException("请求 ID 格式不正确");
        } else throw new IllegalArgumentException("需要 open 或 status");
        AtomicReference<JSONObject> output = new AtomicReference<>();
        AtomicReference<Exception> failure = new AtomicReference<>();
        AtomicBoolean abandoned = new AtomicBoolean();
        CountDownLatch ready = new CountDownLatch(1);
        Runnable task = () -> {
            try {
                if (abandoned.get()) return;
                if (destroyed || session.requiresLogin()) throw new IllegalStateException("请先登录 MaiChat");
                output.set(action.equals("open") ? openAccountPasswordForm() :
                    passwordRequests.status(id, session.passwordChangeIdentity()));
            } catch (Exception error) { failure.set(error); }
            finally { ready.countDown(); }
        };
        if (Looper.myLooper() == Looper.getMainLooper()) task.run();
        else runOnUiThread(task);
        if (!ready.await(5, TimeUnit.SECONDS)) {
            abandoned.set(true);
            throw new IllegalStateException("密码输入页暂时不可用，请回到 App 后重试");
        }
        if (failure.get() != null) throw failure.get();
        return output.get();
    }

    private void renderSettings() {
        renderedMePage = mePage;
        content.setBackgroundColor(MaiChatTheme.GROUPED_PAGE);
        String title = mePage == MePage.HOME ? "我的"
            : mePage == MePage.PROFILE ? "个人资料"
            : mePage == MePage.ACCOUNT_DELETION ? "注销账号"
            : mePage == MePage.REPORTS ? "我的举报"
            : mePage == MePage.PREFERENCES ? "偏好设置"
            : mePage == MePage.STORAGE ? "存储空间"
            : mePage == MePage.ABOUT ? "关于 MaiChat" : "账号与安全";
        content.addView(pageNavigation(title, mePage == MePage.HOME ? null : this::leaveMeSubpage), match(dp(56)));
        if (mePage == MePage.ACCOUNT_DELETION) {
            settingsPanelIdentity = session.passwordChangeIdentity();
            accountDeletionPanel = new MaiChatAccountDeletionPanel(this, session, this::finishAcceptedAccountDeletion);
            content.addView(accountDeletionPanel, new LinearLayout.LayoutParams(-1, 0, 1));
            return;
        }
        if (mePage == MePage.REPORTS) {
            settingsPanelIdentity = session.passwordChangeIdentity();
            safetyReportsPanel = new MaiChatSafetyReportsPanel(this, session);
            content.addView(safetyReportsPanel, new LinearLayout.LayoutParams(-1, 0, 1));
            return;
        }
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackgroundColor(MaiChatTheme.GROUPED_PAGE);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        int inset = dp(mePage == MePage.HOME ? 20 : 18);
        page.setPadding(inset, dp(mePage == MePage.HOME ? 35 : 20), inset, dp(28));
        scroll.addView(page, matchWrap());
        content.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        if (mePage == MePage.HOME) renderMeHome(page);
        else if (mePage == MePage.PROFILE) renderPersonalProfile(page);
        else if (mePage == MePage.PREFERENCES) renderPreferences(page);
        else if (mePage == MePage.ABOUT) renderAbout(page);
        else if (mePage == MePage.STORAGE) {
            settingsPanelIdentity = session.passwordChangeIdentity();
            try {
                storagePanel = new MaiChatStoragePanel(this, AIAssistantController.shared(this).storageRootsForHost());
                page.addView(storagePanel, matchWrap());
            } catch (Exception error) {
                page.addView(MaiChatTheme.text(this, "暂时无法打开存储空间，请返回重试。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY));
            }
        } else renderAccountPreferences(page);
        updateSelfProfilePresentation();
    }

    /** 工具只能打开与普通设置相同的本地验证页，不能提交注销或读取输入内容。 */
    public JSONObject openAccountDeletionForAgent() throws JSONException {
        if (Looper.myLooper() != Looper.getMainLooper() || !isHostToolForeground() || session.requiresLogin())
            throw new IllegalStateException("请先登录并回到 App 前台");
        if (activeTab == RemoteIMTab.ME && mePage == MePage.ACCOUNT_DELETION
                && accountDeletionPanel != null)
            return new JSONObject().put("shown", true);
        if (activeChatUserId != null) {
            rememberDraft();
            session.setConversationVisible(activeChatUserId, false);
        }
        if (activeGroupId != null) {
            if (groupDraftInput != null)
                groupDrafts.put(displayedOwner + "\0" + activeGroupId, groupDraftInput.getText().toString());
            session.setGroupConversationVisible(activeGroupId, false);
        }
        cancelVoiceRecording();
        activeChatUserId = null; activeGroupId = null; activeFriendProfileUserId = null;
        activeTab = RemoteIMTab.ME;
        mePage = MePage.ACCOUNT_DELETION;
        render();
        return new JSONObject().put("shown", true);
    }

    /** 普通举报页和工具共用同一只读服务；网络只允许在 worker 执行。 */
    public JSONObject safetyReportsForAgent() throws Exception {
        if (Looper.myLooper() == Looper.getMainLooper())
            throw new IllegalStateException("举报记录不能阻塞界面线程");
        String identity = session.passwordChangeIdentity();
        String account = session.accountId();
        java.util.function.BooleanSupplier current = () -> !destroyed && !session.requiresLogin()
            && identity.equals(session.passwordChangeIdentity());
        MaiChatAccountSettingsService service = new MaiChatAccountSettingsService(account, current,
            (path, method, body) -> MaiChatAuthClient.shared(this).accountSettingsRequest(
                path, method, body, account, current));
        JSONArray reports = new JSONArray();
        for (MaiChatAccountSettingsService.Report report : service.reports())
            reports.put(new JSONObject().put("id", report.id).put("status", report.status)
                .put("resolution", report.resolution).put("created_at", report.createdAt));
        return new JSONObject().put("reports", reports).put("count", reports.length());
    }

    private MePage parentMePage() {
        return mePage == MePage.ACCOUNT_DELETION || mePage == MePage.REPORTS
            ? MePage.SETTINGS : MePage.HOME;
    }

    private boolean settingsSubmissionInFlight() {
        if (accountDeletionPanel == null || !accountDeletionPanel.isSubmitting()) return false;
        toast("正在提交注销申请，请稍候");
        return true;
    }

    private void leaveMeSubpage() {
        if (settingsSubmissionInFlight()) return;
        mePage = parentMePage();
        render();
    }

    private void closeSettingsSubpages() {
        if (accountDeletionPanel != null) accountDeletionPanel.close();
        if (safetyReportsPanel != null) safetyReportsPanel.close();
        if (storagePanel != null) storagePanel.close();
        storagePanel = null;
        accountDeletionPanel = null; safetyReportsPanel = null;
        speechProviderValue = null; notificationPreferenceValue = null;
        settingsPanelIdentity = "";
    }

    /** 页面标题采用独立中心对齐，左右操作区域不会把标题推偏。 */
    private FrameLayout pageNavigation(String title, Runnable back) {
        FrameLayout header = new FrameLayout(this);
        header.setBackgroundColor(MaiChatTheme.PANEL);
        if (title != null) {
            TextView heading = MaiChatTheme.label(this, title, MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.TEXT);
            heading.setGravity(Gravity.CENTER);
            heading.setTypeface(MaiChatTypography.semibold());
            heading.setSingleLine(true);
            header.addView(heading, new FrameLayout.LayoutParams(-1, -1));
        }
        if (back != null) {
            View arrow = symbolButton(MaiChatSymbolView.Symbol.CHEVRON_LEFT,
                MaiChatTheme.TEXT, 28, Color.TRANSPARENT, 0);
            MaiNavigationIcons.apply(arrow);
            arrow.setContentDescription("返回");
            arrow.setBackgroundColor(Color.TRANSPARENT);
            arrow.setOnClickListener(view -> back.run());
            FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(dp(44), dp(44),
                Gravity.START | Gravity.CENTER_VERTICAL);
            params.leftMargin = dp(16);
            header.addView(arrow, params);
        }
        View line = new View(this);
        line.setBackgroundColor(MaiChatTheme.BORDER);
        header.addView(line, new FrameLayout.LayoutParams(-1, dp(0.5f), Gravity.BOTTOM));
        return header;
    }

    private View navigationIcon(int resource, String description) {
        FrameLayout button = new FrameLayout(this);
        button.setContentDescription(description);
        button.setClickable(true);
        button.setFocusable(true);
        // Navigation is a plain icon button; popup/control borders are not page chrome.
        button.setBackgroundColor(Color.TRANSPARENT);
        ImageView image = new ImageView(this);
        image.setImageResource(resource);
        image.setColorFilter(MaiChatTheme.TEXT);
        MaiNavigationIcons.apply(image);
        button.addView(image, new FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER));
        return button;
    }

    private void renderMeHome(LinearLayout page) {
        LinearLayout profile = new LinearLayout(this);
        profile.setGravity(Gravity.CENTER_VERTICAL);
        profile.setPadding(dp(20), dp(29), dp(20), dp(29));
        profile.setBackground(MaiChatTheme.rounded(MaiChatTheme.PANEL, 26, this));
        profile.setContentDescription("个人资料");
        profile.setOnClickListener(view -> { mePage = MePage.PROFILE; render(); });
        selfAvatarSize = 64;
        selfAvatarContainer = new FrameLayout(this);
        profile.addView(selfAvatarContainer, new LinearLayout.LayoutParams(dp(64), dp(64)));
        LinearLayout text = new LinearLayout(this);
        text.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams textParams = new LinearLayout.LayoutParams(0, -2, 1);
        textParams.leftMargin = dp(16);
        profile.addView(text, textParams);
        selfNameLabel = MaiChatTheme.label(this, "", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        selfNameLabel.setTypeface(MaiChatTypography.normal());
        selfNameLabel.setSingleLine(true);
        selfNameLabel.setEllipsize(TextUtils.TruncateAt.END);
        text.addView(selfNameLabel, matchWrap());
        selfAccountLabel = MaiChatTheme.text(this, "", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        selfAccountLabel.setSingleLine(true);
        selfAccountLabel.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        LinearLayout.LayoutParams accountParams = matchWrap();
        accountParams.topMargin = dp(6);
        text.addView(selfAccountLabel, accountParams);
        LinearLayout connection = new LinearLayout(this);
        connection.setGravity(Gravity.CENTER_VERTICAL);
        selfConnectionDot = statusDot();
        connection.addView(selfConnectionDot, new LinearLayout.LayoutParams(dp(8), dp(8)));
        selfConnectionLabel = MaiChatTheme.text(this, "", MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.SECONDARY);
        LinearLayout.LayoutParams statusParams = wrapWrap();
        statusParams.leftMargin = dp(6);
        connection.addView(selfConnectionLabel, statusParams);
        LinearLayout.LayoutParams connectionParams = matchWrap();
        connectionParams.topMargin = dp(6);
        text.addView(connection, connectionParams);
        profile.addView(settingsChevron(), new LinearLayout.LayoutParams(dp(14), dp(20)));
        page.addView(profile, matchWrap());
        LinearLayout.LayoutParams gap = matchWrap(); gap.topMargin = dp(35);
        page.addView(preferenceGroup("",
            preferenceRow("主题色", MaiChatPreferences.themeTitle(this), R.drawable.ic_ui_theme, this::chooseTheme),
            preferenceRow("偏好设置", "", R.drawable.ic_ui_preferences, () -> openMePage(MePage.PREFERENCES)),
            preferenceRow("存储空间", "", R.drawable.ic_ui_storage, () -> openMePage(MePage.STORAGE))), gap);
        page.addView(preferenceGroup("",
            preferenceRow("账号与安全", "", R.drawable.ic_ai_menu_shield, () -> openMePage(MePage.SETTINGS))), matchWrap());
        page.addView(preferenceGroup("",
            preferenceRow("关于 MaiChat", "", R.drawable.ic_ui_info, () -> openMePage(MePage.ABOUT)),
            preferenceRow("版本信息", BuildConfig.VERSION_NAME + " (" + BuildConfig.VERSION_CODE + ")", R.drawable.ic_ui_version, null)), matchWrap());
        TextView logout = MaiChatTheme.text(this, "退出登录", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        logout.setGravity(Gravity.CENTER); logout.setPadding(dp(16), dp(16), dp(16), dp(16));
        logout.setContentDescription("退出登录"); logout.setBackground(MaiChatTheme.rounded(MaiChatTheme.PANEL, 26, this));
        logout.setOnClickListener(v -> confirmLogout(false)); page.addView(logout, matchWrap());
    }

    private void openMePage(MePage page) { mePage = page; render(); }

    private void chooseTheme() {
        chooseAppearance("主题", "theme", new String[]{"跟随系统", "浅色", "深色"}, new String[]{"system", "light", "dark"}, MaiChatPreferences.theme(this));
    }
    private void chooseFontFamily() {
        MaiChatFontFamilyTokens.Family[] choices = {MaiChatFontFamilyTokens.Family.SYSTEM,
            MaiChatFontFamilyTokens.Family.NOTOSANS, MaiChatFontFamilyTokens.Family.NOTOSERIF};
        String[] titles = new String[choices.length], values = new String[choices.length];
        for (int index = 0; index < choices.length; ++index) {
            titles[index] = choices[index].title; values[index] = choices[index].id;
        }
        chooseAppearance("字体", MaiChatFontFamilyTokens.PREFERENCE_KEY, titles, values, MaiChatPreferences.fontFamily(this));
    }
    private void chooseFont() {
        chooseAppearance("字体大小", "font", new String[]{"跟随系统", "标准", "大", "特大"}, new String[]{"system", "standard", "large", "extraLarge"}, MaiChatPreferences.font(this));
    }
    private void chooseAppearance(String title, String key, String[] titles, String[] values, String selected) {
        int checked = java.util.Arrays.asList(values).indexOf(selected);
        android.widget.ArrayAdapter<String> adapter = new android.widget.ArrayAdapter<String>(this,
            android.R.layout.simple_list_item_single_choice, titles) {
            @Override public View getView(int position, View convert, ViewGroup parent) {
                View row = super.getView(position, convert, parent);
                if (row instanceof TextView) MaiChatTypography.apply((TextView) row, MaiChatTypographyTokens.Role.BODY);
                return row;
            }
        };
        new AlertDialog.Builder(this).setTitle(title).setSingleChoiceItems(adapter, Math.max(checked, 0), (dialog, which) -> {
            dialog.dismiss();
            if (!values[which].equals(selected)) { rememberDraft(); MaiChatPreferences.set(this, key, values[which]); recreate(); }
        }).setNegativeButton("取消", null).show();
    }
    private void renderPreferences(LinearLayout page) {
        View notifications = preferenceRow("消息通知", notificationState(), 0, this::openNotificationSettings);
        notificationPreferenceValue = notifications.findViewWithTag("preference-value");
        View doNotDisturb = preferenceRow("免打扰模式", "", 0, null);
        android.widget.Switch dndToggle = new android.widget.Switch(this);
        dndToggle.setContentDescription("免打扰模式");
        dndToggle.setChecked(MaiChatPreferences.doNotDisturb(this));
        dndToggle.setOnCheckedChangeListener((button, checked) -> setDoNotDisturb(checked));
        ((LinearLayout) doNotDisturb).addView(dndToggle);
        View haptics = preferenceRow("触感反馈", "", 0, null);
        android.widget.Switch toggle = new android.widget.Switch(this);
        toggle.setContentDescription("触感反馈"); toggle.setChecked(MaiChatPreferences.haptics(this));
        toggle.setOnCheckedChangeListener((button, checked) -> MaiChatPreferences.haptics(this, checked));
        ((LinearLayout) haptics).addView(toggle);
        page.addView(preferenceGroup("",
            preferenceRow("语言", "简体中文", 0, null), notifications, doNotDisturb,
            preferenceRow("字体", MaiChatPreferences.fontFamilyTitle(this), 0, this::chooseFontFamily),
            preferenceRow("字体大小", MaiChatPreferences.fontTitle(this), 0, this::chooseFont), haptics), matchWrap());
        page.addView(MaiChatTheme.text(this, "开启后不弹出新消息通知；消息仍会正常接收，未读数量保留。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY));
        View provider = preferenceRow("语音识别服务", MaiChatAuthClient.shared(this).speechRecognitionProvider().title(), 0, this::chooseSpeechRecognitionProvider);
        speechProviderValue = provider.findViewWithTag("preference-value");
        page.addView(preferenceGroup("语音", provider), matchWrap());
        page.addView(MaiChatTheme.text(this, "语言为当前应用支持的界面语言。触感反馈作用于底部页签切换，并遵循系统触感设置。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY));
    }
    private String notificationState() {
        android.app.NotificationManager manager = (android.app.NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        boolean enabled = manager != null && manager.areNotificationsEnabled();
        android.app.NotificationChannel channel = manager == null ? null : manager.getNotificationChannel(MESSAGE_CHANNEL_ID);
        if (channel != null && channel.getImportance() == android.app.NotificationManager.IMPORTANCE_NONE) enabled = false;
        return enabled ? "已开启" : "未开启";
    }
    private void openNotificationSettings() {
        try { startActivity(new Intent(android.provider.Settings.ACTION_APP_NOTIFICATION_SETTINGS)
            .putExtra(android.provider.Settings.EXTRA_APP_PACKAGE, getPackageName())); }
        catch (Exception unavailable) { startActivity(new Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
            Uri.parse("package:" + getPackageName()))); }
    }
    private void confirmLogout(boolean switching) {
        new AlertDialog.Builder(this).setTitle(switching ? "切换账号" : "退出登录")
            .setMessage("退出后需要重新登录。本地聊天和工作区文件不会在此操作中清除。")
            .setNegativeButton("取消", null).setPositiveButton(switching ? "切换账号" : "退出登录", (d, w) -> switchAccountFromSettings()).show();
    }
    private void renderAbout(LinearLayout page) {
        TextView brand = MaiChatTheme.label(this, "MaiChat", MaiChatTypographyTokens.Role.HERO, MaiChatTheme.TEXT);
        brand.setGravity(Gravity.CENTER); brand.setPadding(0, dp(12), 0, dp(8)); page.addView(brand, matchWrap());
        TextView version = MaiChatTheme.text(this, BuildConfig.VERSION_NAME + " (" + BuildConfig.VERSION_CODE + ")", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        version.setGravity(Gravity.CENTER); version.setPadding(0, 0, 0, dp(28)); page.addView(version, matchWrap());
        page.addView(preferenceGroup("",
            preferenceRow("分享诊断日志", "选择时间范围", 0, this::chooseDiagnosticRange),
            preferenceRow("清除诊断日志", "", 0, this::confirmClearDiagnostics),
            preferenceRow("意见反馈", "", 0, () -> openLoginDocument("mailto:1925271463@kongshang.com"))), matchWrap());
        page.addView(preferenceGroup("隐私与协议",
            preferenceRow("用户协议", "", 0, () -> openLoginDocument(TERMS_URL)),
            preferenceRow("隐私政策", "", 0, () -> openLoginDocument(PRIVACY_URL)),
            preferenceRow("儿童隐私保护政策", "", 0, () -> openLoginDocument(CHILDREN_URL))), matchWrap());
        page.addView(MaiChatTheme.text(this, "诊断日志仅记录应用运行与性能信息。分享前可以在系统分享面板选择接收方式。", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY));
    }
    private void chooseDiagnosticRange() {
        String[] titles = {"最近1小时", "最近24小时", "最近7天", "全部保留日志"};
        long[] durations = {3600000L, 86400000L, 604800000L, 0};
        new AlertDialog.Builder(this).setTitle("分享诊断日志").setItems(titles, (d, which) -> {
            if (diagnostics == null) return;
            File output = new File(getCacheDir(), "diagnostic-exports/MaiChat-" + System.currentTimeMillis() + ".txt");
            long since = durations[which] == 0 ? 0 : System.currentTimeMillis() - durations[which];
            String header = "MaiChat Android\nversion=" + BuildConfig.VERSION_NAME + " (" + BuildConfig.VERSION_CODE + ")\nrange=" + titles[which]
                + "\naccount=" + maskedAccount(session.settings().loginUserId()) + "\n";
            toast("正在导出日志");
            diagnostics.export(output, header, since, file -> {
                Uri uri = FileProvider.getUriForFile(this, getPackageName() + ".files", file);
                Intent share = new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_STREAM, uri)
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                share.setClipData(ClipData.newRawUri("MaiChat diagnostics", uri));
                try { startActivity(Intent.createChooser(share, "分享诊断日志")); }
                catch (Exception error) { toast("没有可用的分享应用"); }
            }, () -> toast("日志导出失败，请重试"));
        }).setNegativeButton("取消", null).show();
    }
    private void confirmClearDiagnostics() {
        new AlertDialog.Builder(this).setTitle("清除诊断日志")
            .setMessage("仅清除本机已保留的应用诊断日志，此操作无法恢复。聊天记录和工作区文件不会清除。")
            .setNegativeButton("取消", null).setPositiveButton("清除", (d, w) -> {
                if (diagnostics != null) diagnostics.clear(() -> toast("已清除诊断日志"), () -> toast("部分日志未清除，请重试"));
            }).show();
    }

    private void renderPersonalProfile(LinearLayout page) {
        LinearLayout avatarRow = new LinearLayout(this);
        avatarRow.setGravity(Gravity.CENTER_VERTICAL);
        avatarRow.setPadding(dp(16), dp(12), dp(16), dp(12));
        avatarRow.addView(MaiChatTheme.text(this, "头像", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT),
            new LinearLayout.LayoutParams(0, -2, 1));
        selfAvatarRow = avatarRow;
        avatarRow.setContentDescription("更换头像");
        avatarRow.setOnClickListener(view -> chooseAvatar());
        selfAvatarProgress = new ProgressBar(this);
        LinearLayout.LayoutParams savingParams = new LinearLayout.LayoutParams(dp(20), dp(20));
        savingParams.rightMargin = dp(12);
        avatarRow.addView(selfAvatarProgress, savingParams);
        selfAvatarSize = 48;
        selfAvatarContainer = new FrameLayout(this);
        avatarRow.addView(selfAvatarContainer, new LinearLayout.LayoutParams(dp(48), dp(48)));
        LinearLayout.LayoutParams arrowParams = new LinearLayout.LayoutParams(dp(12), dp(18));
        arrowParams.leftMargin = dp(10);
        avatarRow.addView(settingsChevron(), arrowParams);
        View nickname = preferenceRow("昵称", session.nickname(), 0, this::showNicknameDialog);
        selfNameLabel = (TextView) nickname.findViewWithTag("preference-value");
        View account = preferenceRow("账号", session.accountId(), 0, this::copyOwnAccountId);
        selfAccountLabel = (TextView) account.findViewWithTag("preference-value");
        page.addView(preferenceGroup("", avatarRow, nickname, account,
            preferenceRow("我的好友二维码", "", R.drawable.ic_ui_qr,
                this::showMyFriendCodeDialog),
            preferenceRow("扫码登录桌面端", "", R.drawable.ic_ui_scan,
                () -> startActivity(new Intent(this, DesktopLoginApprovalActivity.class)))), matchWrap());
    }

    private void chooseChatTransport() {
        String identity = session.passwordChangeIdentity();
        new AlertDialog.Builder(this).setTitle("普通聊天通道（重启后生效）")
            .setSingleChoiceItems(ChatStartup.options(), ChatStartup.next(this), (dialog, selected) -> {
                    dialog.dismiss();
                    if (!identity.equals(session.passwordChangeIdentity())) return;
                    ChatStartup.save(this, selected);
                    toast("已保存，下次启动应用时生效");
                    render();
                })
            .setNegativeButton("取消", null).show();
    }

    private void renderAccountPreferences(LinearLayout page) {
        page.addView(preferenceGroup("账号",
            preferenceRow("登录账号", session.accountId(), 0, this::copyOwnAccountId, false),
            preferenceRow("普通聊天通道", ChatStartup.summary(this), 0, this::chooseChatTransport),
            preferenceRow("切换账号", "", 0, () -> confirmLogout(true), false),
            preferenceRow("设置或修改登录密码", "", 0, () -> {
                try { openAccountPasswordForm(); }
                catch (Exception failure) { toast("请先登录后在前台打开密码页"); }
            }),
            preferenceRow("注销账号", "", 0,
                () -> { mePage = MePage.ACCOUNT_DELETION; render(); })), matchWrap());
        page.addView(preferenceGroup("安全与支持",
            preferenceRow("我的举报", "", 0, () -> openMePage(MePage.REPORTS))), matchWrap());
    }

    private void chooseSpeechRecognitionProvider() {
        SpeechRecognitionProvider[] providers = SpeechRecognitionProvider.values();
        String[] titles = new String[providers.length];
        SpeechRecognitionProvider selected = MaiChatAuthClient.shared(this).speechRecognitionProvider();
        int checked = 0;
        for (int index = 0; index < providers.length; index++) {
            titles[index] = providers[index].title();
            if (providers[index] == selected) checked = index;
        }
        new AlertDialog.Builder(this).setTitle("语音识别服务")
            .setSingleChoiceItems(titles, checked, (dialog, which) -> {
                SpeechRecognitionProvider provider = providers[which];
                getSharedPreferences("maichat.speech", MODE_PRIVATE).edit()
                    .putString("maichat.speech.provider", provider.id()).apply();
                MaiChatAuthClient.shared(this).setSpeechRecognitionProvider(provider);
                if (speechProviderValue != null) speechProviderValue.setText(provider.title());
                dialog.dismiss();
            }).setNegativeButton("取消", null).show();
    }

    private void updateSelfProfilePresentation() {
        RemoteIMContact profile = session.selfProfile();
        boolean savingAvatar = avatarUploadIdentity != null
            && session.isAvatarChangeIdentityCurrent(avatarUploadIdentity);
        if (selfAvatarProgress != null) selfAvatarProgress.setVisibility(savingAvatar ? View.VISIBLE : View.GONE);
        if (selfAvatarRow != null) selfAvatarRow.setEnabled(!savingAvatar
            && session.connectionState() == RemoteIMClient.ConnectionState.CONNECTED);
        if (selfNameLabel != null) selfNameLabel.setText(mePage == MePage.PROFILE
            ? (session.nickname().isEmpty() ? "未设置" : session.nickname()) : profile.displayName());
        if (selfAccountLabel != null) selfAccountLabel.setText(session.accountId());
        if (selfConnectionLabel != null) selfConnectionLabel.setText("消息" + connectionText());
        if (selfConnectionDot != null)
            selfConnectionDot.setBackground(statusDot().getBackground());
        String avatarKey = profile.userId() + "|" + profile.avatarUrl() + "|" + session.connectionState();
        if (selfAvatarContainer != null && !avatarKey.equals(renderedSelfAvatar)) {
            selfAvatarContainer.removeAllViews();
            selfAvatarContainer.addView(avatar(profile, true, selfAvatarSize),
                new FrameLayout.LayoutParams(-1, -1));
            renderedSelfAvatar = avatarKey;
        }
    }

    private ImageView settingsChevron() {
        ImageView arrow = new ImageView(this);
        arrow.setImageResource(R.drawable.ic_ui_chevron_right);
        arrow.setColorFilter(MaiChatTheme.SECONDARY);
        return arrow;
    }

    private View preferenceRow(String title, String value, int iconResource, Runnable action) {
        return preferenceRow(title, value, iconResource, action, true);
    }

    private View preferenceRow(String title, String value, int iconResource, Runnable action, boolean chevron) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(16), dp(12), dp(16), dp(12));
        row.setMinimumHeight(dp(52));
        row.setContentDescription(title);
        if (iconResource != 0) {
            ImageView icon = new ImageView(this);
            icon.setImageResource(iconResource);
            icon.setColorFilter(MaiChatTheme.SECONDARY);
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(dp(23), dp(23));
            params.rightMargin = dp(13);
            row.addView(icon, params);
        }
        TextView label = MaiChatTheme.text(this, title, MaiChatTypographyTokens.Role.BODY,
            title.equals("注销账号") ? MaiChatTheme.DANGER
                : title.equals("切换账号") || title.equals("隐私政策") || title.equals("用户协议")
                    || title.equals("联系我们") ? MaiChatTheme.ACCENT : MaiChatTheme.TEXT);
        row.addView(label, new LinearLayout.LayoutParams(0, -2, 1));
        TextView detail = MaiChatTheme.text(this, value, MaiChatTypographyTokens.Role.DETAIL,
            title.equals("登录账号") ? MaiChatTheme.TEXT : MaiChatTheme.SECONDARY);
        detail.setTag("preference-value");
        detail.setSingleLine(true);
        detail.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        detail.setMaxWidth(dp(190));
        row.addView(detail, wrapWrap());
        if (action != null) {
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(dp(12), dp(18));
            params.leftMargin = dp(10);
            if (chevron) row.addView(settingsChevron(), params);
            row.setOnClickListener(view -> action.run());
        }
        return row;
    }

    private View preferenceGroup(String title, View... rows) {
        LinearLayout group = new LinearLayout(this);
        group.setOrientation(LinearLayout.VERTICAL);
        boolean home = mePage == MePage.HOME;
        group.setPadding(0, 0, 0, dp(home ? 35 : 24));
        if (!title.isEmpty()) {
            TextView heading = MaiChatTheme.text(this, title, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
            heading.setPadding(dp(16), 0, 0, dp(8));
            group.addView(heading, matchWrap());
        }
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        // Ordinary inset settings groups use a flat panel, not a modal popup contour.
        card.setBackground(MaiChatTheme.rounded(MaiChatTheme.PANEL, home ? 26 : 18, this));
        card.setClipToOutline(true);
        for (int index = 0; index < rows.length; index++) {
            if (index > 0) {
                View divider = new View(this);
                divider.setBackgroundColor(MaiChatTheme.BORDER);
                LinearLayout.LayoutParams line = match(dp(0.5f));
                line.leftMargin = dp(home ? 56 : 16);
                if (home) line.rightMargin = dp(20);
                card.addView(divider, line);
            }
            if (home) rows[index].setMinimumHeight(dp(59));
            card.addView(rows[index], matchWrap());
        }
        group.addView(card, matchWrap());
        return group;
    }

    /** 只申请用户选中的图片 URI，避免为换头像索取整个相册权限。 */
    private void chooseAvatar() {
        if (destroyed || avatarUploadIdentity != null) return;
        if (session.connectionState() != RemoteIMClient.ConnectionState.CONNECTED) {
            toast("消息连接恢复后可更换头像");
            return;
        }
        String identity = session.avatarChangeIdentity();
        if (!session.isAvatarChangeIdentityCurrent(identity)) return;
        pendingAvatarIdentity = identity;
        Intent picker = Build.VERSION.SDK_INT >= 33
            ? new Intent(MediaStore.ACTION_PICK_IMAGES).setType("image/*")
            : avatarDocumentPicker();
        try {
            startActivityForResult(picker, REQUEST_PICK_AVATAR);
        } catch (android.content.ActivityNotFoundException unavailable) {
            try { startActivityForResult(avatarDocumentPicker(), REQUEST_PICK_AVATAR); }
            catch (android.content.ActivityNotFoundException failure) {
                pendingAvatarIdentity = null;
                toast("无法打开相册，请稍后重试");
            }
        }
    }

    private Intent avatarDocumentPicker() {
        return new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
            .setType("image/*").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
    }

    private void uploadSelectedAvatar(File file, String identity) {
        if (file == null) return;
        if (destroyed || !session.isAvatarChangeIdentityCurrent(identity)) { file.delete(); return; }
        avatarUploadIdentity = identity;
        avatarUploadFile = file;
        updateSelfProfilePresentation();
        // 普通资料页和工具共用同一 Session 事务；只有 SDK 确认成功后才显示新头像。
        session.uploadSelfAvatar(file, identity, error -> {
            file.delete();
            if (avatarUploadFile == file) avatarUploadFile = null;
            if (!identity.equals(avatarUploadIdentity)) return;
            avatarUploadIdentity = null;
            if (destroyed || !session.isAvatarChangeIdentityCurrent(identity)) return;
            updateSelfProfilePresentation();
            toast(error == null ? "头像已更新" : error);
        });
    }

    private void clearInvalidAvatarSelection() {
        if (pendingAvatarIdentity != null && !session.isAvatarChangeIdentityCurrent(pendingAvatarIdentity))
            pendingAvatarIdentity = null;
        if (avatarUploadIdentity != null && !session.isAvatarChangeIdentityCurrent(avatarUploadIdentity)) {
            avatarUploadIdentity = null;
            clearAvatarUploadFile();
        }
        if (avatarCropIdentity != null && !session.isAvatarChangeIdentityCurrent(avatarCropIdentity)) {
            avatarCropIdentity = null;
            Dialog stale = avatarCropDialog;
            avatarCropDialog = null;
            if (stale != null) stale.dismiss();
        }
    }

    private void clearAvatarSelection() {
        pendingAvatarIdentity = avatarCropIdentity = avatarUploadIdentity = null;
        clearAvatarUploadFile();
        Dialog stale = avatarCropDialog;
        avatarCropDialog = null;
        if (stale != null) stale.dismiss();
    }

    private void clearAvatarUploadFile() {
        File stale = avatarUploadFile;
        avatarUploadFile = null;
        if (stale != null) stale.delete();
    }

    private void copyOwnAccountId() {
        ClipboardManager clipboard = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        clipboard.setPrimaryClip(ClipData.newPlainText("MaiChat account ID", session.accountId()));
        toast("完整账号 ID 已复制");
    }

    private void switchAccountFromSettings() {
        try {
            session.logout();
            showLoginAfterAccountChange();
        } catch (IOException error) { toast("切换账号失败"); }
    }

    private void finishAcceptedAccountDeletion() {
        // 仅已受理的注销回执可进入；离线退出并按原 owner 清理，不再用失效凭据请求远端 logout。
        session.completeAcceptedAccountDeletion();
        showLoginAfterAccountChange();
    }

    private void showLoginAfterAccountChange() {
        loginAcceptedTerms = false; loginConfirmedAge = false;
        loginUserDraft = ""; loginCodeDraft = ""; loginPasswordDraft = "";
        loginChallengeId = ""; loginUsesPassword = false;
        showInitialLogin = true; activeTab = RemoteIMTab.MESSAGES;
        activeChatUserId = null; mePage = MePage.HOME;
        render();
    }

    private void showCloudDrive() {
        if (cloudDriveDialog != null && cloudDriveDialog.isShowing()) return;
        cloudDriveDialog = new MaiCloudDriveDialog(this, cloudDirectoryState);
        cloudDriveDialog.show();
    }

    void showCloudSave(File media) {
        showCloudDrive();
        if (cloudDriveDialog != null && cloudDriveDialog.isShowing())
            cloudDriveDialog.confirmAgentFile(media);
    }

    MaiCloudDriveDialog currentCloudDriveDialog() { return cloudDriveDialog; }

    void clearCloudDriveDialog(MaiCloudDriveDialog value) {
        if (cloudDriveDialog == value) cloudDriveDialog = null;
    }

    void pickCloudDriveMedia(MaiCloudDriveDialog requester) {
        if (requester != cloudDriveDialog || !requester.isShowing()) return;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.putExtra(Intent.EXTRA_MIME_TYPES,
            new String[]{"video/mp4", "video/quicktime", "image/*"});
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION |
            Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        startActivityForResult(intent, REQUEST_CLOUD_DRIVE_MEDIA);
    }

    private LinearLayout settingsSection(String title, String[][] rows) {
        LinearLayout section = new LinearLayout(this);
        section.setOrientation(LinearLayout.VERTICAL);
        TextView heading = MaiChatTheme.label(this, title, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        heading.setPadding(dp(4), 0, 0, dp(7));
        section.addView(heading, match(dp(26)));
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(12), dp(4), dp(12), dp(4));
        card.setBackground(MaiChatTheme.bordered(MaiChatTheme.PANEL, MaiChatTheme.BORDER, 12, this));
        for (String[] row : rows) {
            LinearLayout line = new LinearLayout(this);
            line.setGravity(Gravity.CENTER_VERTICAL);
            line.addView(MaiChatTheme.text(this, row[0], MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT),
                    new LinearLayout.LayoutParams(0, dp(46), 1));
            TextView value = MaiChatTheme.text(this, row[1], MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
            value.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
            value.setSingleLine(true);
            value.setEllipsize(TextUtils.TruncateAt.END);
            line.addView(value, new LinearLayout.LayoutParams(0, dp(46), 1));
            card.addView(line, match(dp(46)));
        }
        if (rows.length > 0) section.addView(card, matchWrap());
        return section;
    }

    private static String compactAccountId(String accountId) {
        if (accountId == null || accountId.length() <= 12) return accountId == null ? "" : accountId;
        return accountId.substring(0, 4) + "…" + accountId.substring(accountId.length() - 4);
    }

    // 作用：根据远控会话状态展示画面、授权和操作入口。
    private void renderRemoteDesktop() {
        RemoteDesktopController controller = session.remoteDesktop();
        if (controller == null) {
            content.addView(emptyState("▣", "远程桌面暂不可用", "当前版本未包含 WebRTC 组件。"), matchMatch());
            return;
        }
        if (!controller.isActive()) {
            content.addView(remoteHeader(false), match(dp(44)));
            content.addView(
                emptyState("▣", "没有进行中的远程桌面", "从消息列表查看我的电脑，或从好友聊天页查看对方的电脑。"),
                new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1)
            );
            if (controller.state() == RemoteDesktopController.State.FAILED && !controller.error().isEmpty()) {
                toast(controller.error());
            }
            return;
        }

        FrameLayout stage = new FrameLayout(this);
        stage.setBackgroundColor(Color.BLACK);
        content.addView(stage, matchMatch());
        View videoView = controller.createRenderView(this);
        videoView.setBackgroundColor(Color.BLACK);
        stage.addView(videoView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT
        ));
        installRemoteGestures(videoView, controller);

        LinearLayout overlay = new LinearLayout(this);
        overlay.setOrientation(LinearLayout.VERTICAL);
        overlay.setGravity(Gravity.BOTTOM);
        stage.addView(overlay, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT
        ));
        overlay.addView(remoteHeader(true), match(dp(44)));
        Space spacer = new Space(this);
        overlay.addView(spacer, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            0,
            1
        ));

        if (controller.state() != RemoteDesktopController.State.VIEWING) {
            TextView status = MaiChatTheme.label(this, controller.statusText(), MaiChatTypographyTokens.Role.DETAIL, Color.WHITE);
            status.setGravity(Gravity.CENTER);
            stage.addView(status, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                dp(80),
                Gravity.CENTER
            ));
        }
        if (!controller.notice().isEmpty()) {
            TextView notice = MaiChatTheme.label(this, controller.notice(), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.ON_ACCENT);
            notice.setGravity(Gravity.CENTER);
            notice.setBackground(MaiChatTheme.rounded(MaiChatTheme.DANGER, 8, this));
            FrameLayout.LayoutParams noticeParams = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                dp(40),
                Gravity.TOP | Gravity.CENTER_HORIZONTAL
            );
            noticeParams.topMargin = dp(48);
            stage.addView(notice, noticeParams);
        }
        if (controller.state() == RemoteDesktopController.State.VIEWING) {
            overlay.addView(remoteControlBar(controller), matchWrap());
        }
    }

    private View remoteHeader(boolean active) {
        LinearLayout header = new LinearLayout(this);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(12), 0, dp(12), 0);
        header.setBackgroundColor(active ? Color.TRANSPARENT : MaiChatTheme.PANEL);
        View dot = new View(this);
        int dotColor;
        switch (session.remoteDesktop().state()) {
            case VIEWING:
                dotColor = MaiChatTheme.SUCCESS;
                break;
            case INVITING:
            case CONNECTING:
                dotColor = MaiChatTheme.DANGER;
                break;
            case FAILED:
                dotColor = MaiChatTheme.DANGER;
                break;
            case IDLE:
            default:
                dotColor = MaiChatTheme.SECONDARY;
                break;
        }
        dot.setBackground(MaiChatTheme.rounded(dotColor, 4, this));
        header.addView(dot, new LinearLayout.LayoutParams(dp(8), dp(8)));
        header.addView(new Space(this), new LinearLayout.LayoutParams(0, 1, 1));
        if (active) {
            TextView close = iconButton("×", 19, Color.WHITE);
            close.setBackground(MaiChatTheme.rounded(Color.RED, 14, this));
            close.setContentDescription("停止远程查看");
            close.setOnClickListener(view -> {
                session.remoteDesktop().stop();
                render();
            });
            LinearLayout.LayoutParams closeParams = new LinearLayout.LayoutParams(dp(28), dp(28));
            closeParams.setMargins(0, dp(8), dp(8), dp(8));
            header.addView(close, closeParams);
        }
        return header;
    }

    private View remoteControlBar(RemoteDesktopController controller) {
        LinearLayout wrapper = new LinearLayout(this);
        wrapper.setOrientation(LinearLayout.VERTICAL);
        wrapper.setPadding(dp(8), dp(4), dp(8), dp(6));
        wrapper.setBackgroundColor(Color.argb(120, 0, 0, 0));
        LinearLayout controls = new LinearLayout(this);
        controls.setGravity(Gravity.CENTER);
        TextView control = remoteControlButton("◎", controller.isControlEnabled());
        control.setContentDescription(controller.isControlEnabled() ? "停止控制" : "开始控制");
        control.setOnClickListener(view -> {
            controller.setControlEnabled(!controller.isControlEnabled());
            render();
        });
        controls.addView(control, new LinearLayout.LayoutParams(dp(44), dp(44)));
        if (controller.isControlEnabled()) {
            TextView keyboard = remoteControlButton("⌨", false);
            keyboard.setContentDescription("输入远程文字");
            keyboard.setOnClickListener(view -> showRemoteKeyboard(controller));
            LinearLayout.LayoutParams keyboardParams = new LinearLayout.LayoutParams(dp(44), dp(44));
            keyboardParams.setMargins(dp(4), 0, dp(4), 0);
            controls.addView(keyboard, keyboardParams);
            TextView more = remoteControlButton("⋯", false);
            more.setContentDescription("更多远程按键");
            more.setOnClickListener(view -> showRemoteMoreMenu(more, controller));
            controls.addView(more, new LinearLayout.LayoutParams(dp(44), dp(44)));
        }
        wrapper.addView(controls, match(dp(44)));
        return wrapper;
    }

    private void showRemoteKeyboard(RemoteDesktopController controller) {
        Dialog dialog = new Dialog(this);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(16), dp(16), dp(16), dp(12));
        card.setBackground(MaiChatTheme.popup(14, this));
        EditText input = MaiChatTypography.input(this);
        input.setTextColor(MaiChatTheme.TEXT);
        input.setHintTextColor(MaiChatTheme.SECONDARY);
        input.setHint("输入远程文字");
        input.setMinLines(2);
        input.setMaxLines(5);
        input.setGravity(Gravity.TOP | Gravity.START);
        input.setBackground(MaiChatTheme.bordered(MaiChatTheme.PAGE, MaiChatTheme.CONTROL_BORDER, 10, this));
        input.setPadding(dp(12), dp(10), dp(12), dp(10));
        card.addView(input, match(dp(96)));
        LinearLayout actions = new LinearLayout(this);
        actions.setGravity(Gravity.END);
        Button cancel = secondaryButton("取消");
        Button send = primaryButton("发送到远程");
        cancel.setOnClickListener(view -> dialog.dismiss());
        send.setOnClickListener(view -> {
            controller.sendText(input.getText().toString());
            dialog.dismiss();
        });
        actions.addView(cancel, new LinearLayout.LayoutParams(dp(82), dp(42)));
        LinearLayout.LayoutParams sendParams = new LinearLayout.LayoutParams(dp(130), dp(42));
        sendParams.setMargins(dp(8), 0, 0, 0);
        actions.addView(send, sendParams);
        LinearLayout.LayoutParams actionsParams = match(dp(42));
        actionsParams.setMargins(0, dp(10), 0, 0);
        card.addView(actions, actionsParams);
        dialog.setContentView(card);
        allowKeyboardLocation = false;
        dialog.show();
        Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setLayout((int) (getResources().getDisplayMetrics().widthPixels * 0.92f),
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
                    | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
        }
        input.requestFocus();
    }

    private void showRemoteMoreMenu(View anchor, RemoteDesktopController controller) {
        LinearLayout menu = new LinearLayout(this);
        menu.setOrientation(LinearLayout.VERTICAL);
        menu.setPadding(dp(8), dp(8), dp(8), dp(8));
        menu.setBackground(MaiChatTheme.popup(10, this));
        PopupWindow popup = new PopupWindow(menu, dp(190), ViewGroup.LayoutParams.WRAP_CONTENT, true);
        String[] labels = new String[]{
            "Esc", "Tab", "退格", "回车", "↑", "↓", "←", "→", "右键",
            controller.isLeftButtonHeld() ? "松开左键" : "保持左键"
        };
        int[] codes = new int[]{0x1B, 0x09, 0x08, 0x0D, 0x26, 0x28, 0x25, 0x27, -1, -2};
        for (int index = 0; index < labels.length; index += 1) {
            TextView row = MaiChatTheme.text(this, labels[index], MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
            row.setPadding(dp(12), 0, dp(12), 0);
            int code = codes[index];
            row.setOnClickListener(view -> {
                if (code >= 0) controller.sendKey(code);
                else if (code == -1) controller.click(1, 0.5, 0.5);
                else controller.toggleLeftButtonHeld();
                popup.dismiss();
            });
            menu.addView(row, match(dp(40)));
        }
        popup.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        popup.setOutsideTouchable(true);
        popup.showAsDropDown(anchor, -dp(146), -dp(390));
    }

    @SuppressLint("ClickableViewAccessibility")
    // 作用：把触摸和缩放手势转换为远程桌面输入事件。
    private void installRemoteGestures(View view, RemoteDesktopController controller) {
        final float[] scale = {1f};
        final double[][] lastPoint = {new double[]{0.5, 0.5}};
        final float[][] translation = {new float[]{0f, 0f}};
        ScaleGestureDetector scaleDetector =
                new ScaleGestureDetector(this, new ScaleGestureDetector.SimpleOnScaleGestureListener() {
                    @Override
                    public boolean onScale(ScaleGestureDetector detector) {
                        if (controller.isControlEnabled())
                            return false;
                        scale[0] = Math.max(1f, Math.min(4f, scale[0] * detector.getScaleFactor()));
                        view.setScaleX(scale[0]);
                        view.setScaleY(scale[0]);
                        if (scale[0] <= 1.01f) {
                            translation[0][0] = 0;
                            translation[0][1] = 0;
                            view.setTranslationX(0);
                            view.setTranslationY(0);
                        }
                        return true;
                    }
                });
        GestureDetector gestures = new GestureDetector(this, new GestureDetector.SimpleOnGestureListener() {
            @Override
            public boolean onDown(MotionEvent event) {
                return true;
            }

            @Override
            public boolean onSingleTapConfirmed(MotionEvent event) {
                double[] point = controller.mapPoint(event.getX(), event.getY(), view.getWidth(), view.getHeight());
                if (point == null) return false;
                lastPoint[0] = point;
                controller.click(0, point[0], point[1]);
                return true;
            }

            @Override
            public boolean onDoubleTap(MotionEvent event) {
                double[] point = controller.mapPoint(event.getX(), event.getY(), view.getWidth(), view.getHeight());
                if (point == null) return false;
                controller.click(0, point[0], point[1]);
                controller.click(0, point[0], point[1]);
                return true;
            }

            @Override
            public boolean onScroll(MotionEvent first, MotionEvent current, float distanceX, float distanceY) {
                if (!controller.isControlEnabled()
                    && scale[0] > 1.01f
                    && current.getPointerCount() < 2) {
                    float maximumX = (view.getWidth() * (scale[0] - 1f)) / 2f;
                    float maximumY = (view.getHeight() * (scale[0] - 1f)) / 2f;
                    translation[0][0] = Math.max(
                        -maximumX,
                        Math.min(maximumX, translation[0][0] - distanceX)
                    );
                    translation[0][1] = Math.max(
                        -maximumY,
                        Math.min(maximumY, translation[0][1] - distanceY)
                    );
                    view.setTranslationX(translation[0][0]);
                    view.setTranslationY(translation[0][1]);
                    return true;
                }
                double[] point = controller.mapPoint(current.getX(), current.getY(), view.getWidth(), view.getHeight());
                if (point == null) return false;
                lastPoint[0] = point;
                if (current.getPointerCount() >= 2) {
                    controller.scroll((int) Math.max(-120, Math.min(120, distanceY)), point[0], point[1]);
                } else {
                    controller.move(point[0], point[1]);
                }
                return true;
            }
        });
        view.setOnTouchListener((target, event) -> {
            scaleDetector.onTouchEvent(event);
            gestures.onTouchEvent(event);
            if (event.getActionMasked() == MotionEvent.ACTION_UP) target.performClick();
            return true;
        });
    }

    private void sendText() {
        if (messageInput == null) return;
        imVoiceResultGuard.submitted();
        if (imTranscriptionOverlay != null) cancelVoiceRecording();
        String text = messageInput.getText().toString().trim();
        if (text.isEmpty()) return;
        try {
            RemoteIMMessage queued = session.sendTextMessage(text, pendingQuote);
            if (currentMessageList != null) currentMessageList.requestMessageBottomAfterUpdate(queued.id());
            draftText = "";
            if (messageInput != null) messageInput.setText("");
            pendingQuote = null;
            render();
        } catch (IOException | IllegalStateException error) {
            toast(error.getMessage() == null ? "文本消息发送失败" : error.getMessage());
        }
    }

    // Both ordinary chats and workstation rooms use the same composer controls.
    boolean microphoneReady() {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) return true;
        requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, REQUEST_RECORD_AUDIO);
        return false;
    }




    VoiceRecordingController chatRecorder() { return voiceRecorder; }
    VoicePlaybackController chatPlayback() { return voicePlayback; }

    private static final class SendTarget {
        final String peer, owner;
        final int generation;
        final RemoteIMQuote quote;
        SendTarget(RemoteIMSessionController session, String peer, RemoteIMQuote quote) {
            this.peer = peer; this.owner = session.chatState().ownerUserId();
            this.generation = session.accountGeneration(); this.quote = quote;
        }
    }
    private SendTarget sendTarget() {
        return activeChatUserId == null ? null : new SendTarget(session, activeChatUserId, pendingQuote);
    }
    private boolean canSend(SendTarget target) {
        return !destroyed && target != null && session.acceptsOutgoing(target.generation, target.owner, target.peer);
    }
    private void didSend(SendTarget target, RemoteIMMessage message) {
        if (target != null && target.peer.equals(activeChatUserId)) {
            if (java.util.Objects.equals(pendingQuote, target.quote)) pendingQuote = null;
            if (currentMessageList != null) currentMessageList.requestMessageBottomAfterUpdate(message.id());
            if (activityInForeground) render(); else pendingStateRefresh = true;
        }
    }
    private void updateSpeechPreview() {
        if (speechPreview != null) {
            speechPreview.setText(speechText);
            speechPreview.setVisibility(holdingVoice && heldButton == null && imTranscriptionOverlay == null && videoDialog == null
                ? View.VISIBLE : View.GONE);
        }
        if (videoTranscriptOverlay != null) {
            String text = assistantVoiceActive ? assistantVoiceText
                : speechText;
            videoTranscriptOverlay.setText(text.isEmpty() ? "正在听，请说话…" : text);
            videoTranscriptOverlay.setVisibility((holdingVoice && imTranscriptionOverlay == null) || assistantVoiceActive
                ? View.VISIBLE : View.GONE);
        }
    }

    void setAssistantVoiceTranscript(boolean active, String text) {
        assistantVoiceActive = active;
        assistantVoiceText = text == null ? "" : text;
        updateSpeechPreview();
    }

    // 独立语音按钮直接发语音；空编辑框长按才领取账号临时凭据并直连 ASR。
    private boolean startVoiceRecording(boolean transcribe, float rawX, float rawY) {
        if (imTranscriptionOverlay != null) cancelVoiceRecording();
        SendTarget target = sendTarget();
        if (!canSend(target)) return false;
        stopAudioPlayback();
        voiceToDraft = false;
        long uiGeneration = ++voiceUiGeneration;
        long revision = imVoiceResultGuard.snapshot();
        VoiceTranscriptionResult capture = transcribe ? new VoiceTranscriptionResult() : null;
        VoiceTranscriptionOverlay overlay = transcribe ? new VoiceTranscriptionOverlay(this, false, rawX, rawY,
            action -> finishIMTranscription(capture, action)) : null;
        boolean started = voiceRecorder.tryStart(new VoiceRecordingController.Completion() {
            @Override public void amplitude(int peak) {
                if (uiGeneration == voiceUiGeneration && heldButton != null) heldButton.amplitude(peak);
            }
            @Override public void partial(String text) {
                if (uiGeneration != voiceUiGeneration || !holdingVoice || !canSend(target)) return;
                // 统一由浮层按真实宽度保留末 180 字及末八行，宿主不提前截短结果。
                speechText = text == null ? "" : text;
                if (overlay != null) overlay.updateText(speechText);
                updateSpeechPreview(); session.updateHumanTyping(target.peer, true);
            }
            @Override public void recognized(String text, File file, int seconds) {
                if (transcribe) {
                    mediaExecutor.execute(file::delete);
                    deliverIMTranscription(capture, overlay, target, uiGeneration, revision, text);
                    return;
                }
                if (uiGeneration != voiceUiGeneration || !canSend(target)) {
                    mediaExecutor.execute(file::delete);
                    return;
                }
                mediaExecutor.execute(file::delete);
                if (!voiceToDraft || !target.peer.equals(activeChatUserId) || !target.owner.equals(displayedOwner)) return;
                // Finish in edit mode, never submit a right-swipe transcript.
                setIMVoiceMode(false);
                String combined = draftText.isEmpty() ? text : draftText + "\n" + text;
                draftText = combined;
                if (messageInput != null) {
                    messageInput.setText(combined);
                    messageInput.setSelection(combined.length());
                }
                rememberDraft();
            }
            @Override public void finished(File file, int seconds) {
                if (uiGeneration != voiceUiGeneration || !canSend(target) || transcribe || voiceToDraft) {
                    mediaExecutor.execute(file::delete);
                    if (transcribe) closeIMTranscription(capture);
                    if ((transcribe || voiceToDraft) && uiGeneration == voiceUiGeneration && canSend(target))
                        toast("没有识别到文字");
                    return;
                }
                sendVoiceFallback(file, seconds, target);
            }
            @Override public void failed() {
                if (destroyed || uiGeneration != voiceUiGeneration) return;
                if (transcribe) closeIMTranscription(capture);
                holdingVoice = false; updateSpeechPreview();
                if (heldButton != null) { heldButton.reset(); heldButton = null; }
                toast(transcribe || voiceToDraft ? "语音转文字失败，请重试" : "录音失败，请重试");
            }
        }, transcribe ? () -> MaiChatAuthClient.shared(this).realtimeAsrTicket() : null);
        if (!started) {
            toast("麦克风正在被其他录音使用");
            return false;
        }
        holdingVoice = true; speechText = "正在听，请说话…";
        if (transcribe) {
            imTranscription = capture; imTranscriptionOverlay = overlay;
            overlay.show();
        }
        updateSpeechPreview();
        return true;
    }
    private void finishVoiceRecording() {
        if (!holdingVoice) return;
        holdingVoice = false; updateSpeechPreview(); session.stopHumanTyping();
        if (voiceRecorder != null) voiceRecorder.finish(false);
    }

    private void finishIMTranscription(VoiceTranscriptionResult capture, VoiceTranscriptionOverlay.Action action) {
        if (capture == null || capture != imTranscription || !capture.release(action)) return;
        if (action == VoiceTranscriptionOverlay.Action.CANCEL) { cancelVoiceRecording(); return; }
        holdingVoice = false;
        session.stopHumanTyping();
        imTranscriptionOverlay.finishing(action);
        updateSpeechPreview();
        voiceRecorder.finish(false);
    }
    private boolean currentIMTranscription(VoiceTranscriptionResult capture, SendTarget target,
                                           long generation, long revision) {
        return capture == imTranscription && generation == voiceUiGeneration && canSend(target)
            && target.peer.equals(activeChatUserId) && target.owner.equals(displayedOwner)
            && messageInput != null && imVoiceResultGuard.accepts(revision, true);
    }
    private void deliverIMTranscription(VoiceTranscriptionResult capture, VoiceTranscriptionOverlay overlay,
                                        SendTarget target, long generation, long revision, String text) {
        boolean current = currentIMTranscription(capture, target, generation, revision);
        VoiceTranscriptionOverlay.Action action = capture.finalAction(text, current);
        if (action == null) { closeIMTranscription(capture); return; }
        String finalText = text.trim();
        overlay.updateText(finalText);
        getWindow().getDecorView().postDelayed(() -> {
            if (!currentIMTranscription(capture, target, generation, revision)) {
                closeIMTranscription(capture); return;
            }
            closeIMTranscription(capture);
            imVoiceResultGuard.writeTranscript(() -> messageInput.setText(finalText));
            if (action == VoiceTranscriptionOverlay.Action.EDIT) {
                messageInput.requestFocus();
                messageInput.setSelection(messageInput.length());
                ((InputMethodManager) getSystemService(INPUT_METHOD_SERVICE))
                    .showSoftInput(messageInput, InputMethodManager.SHOW_IMPLICIT);
            } else sendText();
        }, 240);
    }
    private void closeIMTranscription(VoiceTranscriptionResult capture) {
        if (capture != imTranscription) return;
        if (imTranscriptionOverlay != null) imTranscriptionOverlay.dismiss();
        imTranscriptionOverlay = null; imTranscription = null;
    }

    private void sendVoiceFallback(File audioFile, int duration, SendTarget target) {
        if (!canSend(target)) return;
        try {
            didSend(target,
                    session.sendVoiceMessageTo(target.peer, audioFile.getAbsolutePath(), duration, target.quote));
        } catch (RuntimeException | IOException error) {
            toast("语音消息发送失败");
        }
    }
    private void cancelVoiceRecording() {
        if (imTranscription != null) {
            imTranscription.invalidate();
            closeIMTranscription(imTranscription);
        }
        if (heldButton != null) { heldButton.reset(); heldButton = null; }
        holdingVoice = false; voiceUiGeneration++; updateSpeechPreview();
        if (session != null) session.stopHumanTyping();
        if (voiceRecorder != null) voiceRecorder.finish(true);
    }

    private void showAttachmentMenu(View anchor) {
        if (anchor != attachmentButton || imAttachmentPanel == null || activeChatUserId == null) return;
        if (imAttachmentPanelRequested) { closeIMAttachmentPanel(); return; }
        cancelVoiceRecording();
        allowKeyboardLocation = false;
        hideKeyboard();
        imAttachmentPanelRequested = true;
        // 等 IME 收起后再展示，不能把键盘高度和附件面板同时挤进消息区域。
        updateIMAttachmentPanelVisibility();
    }

    private void closeIMAttachmentPanel() {
        imAttachmentPanelRequested = false;
        updateIMAttachmentPanelVisibility();
    }

    private void updateIMAttachmentPanelVisibility() {
        if (imAttachmentPanel == null) return;
        if (chatComposer != null) ChatComposerStyle.spacing(chatComposer, false,
            keyboardVisible || imAttachmentPanelRequested, useLandscapeImLayout());
        imAttachmentPanel.setVisibility(imAttachmentPanelRequested && !keyboardVisible && !imeAnimating
            ? View.VISIBLE : View.GONE);
    }

    private void addPopupAction(LinearLayout menu, String title, Runnable action) {
        TextView row = MaiChatTheme.text(this, title, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
        row.setPadding(dp(12), 0, dp(12), 0);
        row.setOnClickListener(view -> action.run());
        menu.addView(row, match(dp(46)));
    }

    private void openImagePicker() {
        pendingAttachmentTarget = sendTarget();
        requestGalleryAccess(() -> {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("*/*");
            intent.putExtra(Intent.EXTRA_MIME_TYPES, new String[]{"image/*", "video/*"});
            startActivityForResult(intent, REQUEST_PICK_IMAGE);
        });
    }

    void requestGalleryAccess(Runnable action) {
        if (action == null || destroyed) return;
        if (Build.VERSION.SDK_INT < 33) {
            if (checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)
                    == PackageManager.PERMISSION_GRANTED) {
                action.run();
            } else {
                pendingGalleryAction = action;
                requestPermissions(new String[]{Manifest.permission.READ_EXTERNAL_STORAGE},
                    REQUEST_GALLERY_ACCESS);
            }
            return;
        }
        boolean images = checkSelfPermission(Manifest.permission.READ_MEDIA_IMAGES)
            == PackageManager.PERMISSION_GRANTED;
        boolean videos = checkSelfPermission(Manifest.permission.READ_MEDIA_VIDEO)
            == PackageManager.PERMISSION_GRANTED;
        if (images && videos) {
            action.run();
            return;
        }
        pendingGalleryAction = action;
        String[] permissions = Build.VERSION.SDK_INT >= 34
            ? new String[]{Manifest.permission.READ_MEDIA_IMAGES,
                Manifest.permission.READ_MEDIA_VIDEO,
                Manifest.permission.READ_MEDIA_VISUAL_USER_SELECTED}
            : new String[]{Manifest.permission.READ_MEDIA_IMAGES,
                Manifest.permission.READ_MEDIA_VIDEO};
        requestPermissions(permissions, REQUEST_GALLERY_ACCESS);
    }

    private void openFilePicker() {
        pendingAttachmentTarget = sendTarget();
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQUEST_PICK_FILE);
    }

    private void requestCamera() {
        pendingAttachmentTarget = sendTarget();
        if (checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
            openCamera();
        } else {
            requestPermissions(new String[]{Manifest.permission.CAMERA}, REQUEST_CAMERA_PERMISSION);
        }
    }

    private void openCamera() {
        SendTarget target = pendingAttachmentTarget;
        mediaExecutor.execute(() -> {
            try {
                File file = mediaStore.createCameraPhotoFile();
                runOnUiThread(() -> {
                    if (!canSend(target)) { file.delete(); return; }
                    pendingCameraFile = file;
                    startActivityForResult(ComposerCaptureActivity.intent(this, file), REQUEST_TAKE_PHOTO);
                });
            } catch (IOException error) { runOnUiThread(() -> { if (!destroyed) toast("无法创建拍照文件"); }); }
        });
    }

    private void sendPickedImage(Uri uri) {
        SendTarget target = pendingAttachmentTarget;
        mediaExecutor.execute(() -> {
            try (InputStream input = getContentResolver().openInputStream(uri)) {
                String mime = getContentResolver().getType(uri);
                if (mime != null && mime.startsWith("video/")) {
                    File file = mediaStore.createOutgoingFile(queryDisplayName(uri));
                    copy(input, file); prepareVideo(file, target);
                } else {
                    File file = mediaStore.copyPickedImage(input, uri.getLastPathSegment());
                    prepareImage(file, target);
                }
            } catch (IOException | RuntimeException error) {
                runOnUiThread(() -> {
                    if (!destroyed)
                        toast("图片读取失败");
                });
            }
        });
    }
    private void prepareImage(File file, SendTarget target) {
        BitmapFactory.Options options = new BitmapFactory.Options();
        options.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(file.getAbsolutePath(), options);
        long size = file.length();
        runOnUiThread(() -> {
            if (!canSend(target)) return;
            try {
                didSend(target,
                        session.sendImageMessageTo(target.peer, file.getAbsolutePath(), Math.max(0, options.outWidth),
                                Math.max(0, options.outHeight), size, target.quote));
            } catch (IOException | IllegalStateException error) { toast("图片发送失败"); }
        });
    }
    private void prepareVideo(File file, SendTarget target) throws IOException {
        android.media.MediaMetadataRetriever retriever = new android.media.MediaMetadataRetriever();
        Bitmap cover = null;
        try {
            retriever.setDataSource(file.getAbsolutePath());
            int width = mediaNumber(
                    retriever.extractMetadata(android.media.MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH));
            int height = mediaNumber(
                    retriever.extractMetadata(android.media.MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT));
            int seconds = Math.max(1,
                    mediaNumber(retriever.extractMetadata(android.media.MediaMetadataRetriever.METADATA_KEY_DURATION))
                            / 1000);
            if (Build.VERSION.SDK_INT >= 27)
                cover = retriever.getScaledFrameAtTime(0, android.media.MediaMetadataRetriever.OPTION_CLOSEST_SYNC, 480,
                        Math.max(1, Math.min(480, height * 480 / Math.max(1, width))));
            if (cover == null) {
                cover = Bitmap.createBitmap(160, 90, Bitmap.Config.RGB_565);
                cover.eraseColor(MaiChatTheme.SECONDARY);
            }
            File poster = mediaStore.createOutgoingFile("video-" + java.util.UUID.randomUUID() + ".jpg");
            try (FileOutputStream output = new FileOutputStream(poster)) {
                cover.compress(Bitmap.CompressFormat.JPEG, 85, output);
            }
            RemoteIMVideoAttachment attachment = new RemoteIMVideoAttachment(
                    file.getAbsolutePath(), poster.getAbsolutePath(), seconds, width, height, file.length());
            runOnUiThread(() -> {
                if (!canSend(target)) return;
                try { didSend(target, session.sendVideoMessageTo(target.peer, attachment, target.quote)); }
                catch (IOException | RuntimeException error) { toast("视频发送失败"); }
            });
        } finally {
            if (cover != null) cover.recycle();
            retriever.release();
        }
    }
    private static int mediaNumber(String value) {
        try { return value == null ? 0 : Integer.parseInt(value); } catch (NumberFormatException error) { return 0; }
    }

    private void sendPickedFile(Uri uri) {
        SendTarget target = pendingAttachmentTarget;
        mediaExecutor.execute(() -> {
            String fileName = queryDisplayName(uri);
            String type = getContentResolver().getType(uri);
            String mimeType = type == null || type.trim().isEmpty() ? "application/octet-stream" : type;
            try (InputStream input = getContentResolver().openInputStream(uri)) {
                File file = mediaStore.createOutgoingFile(fileName);
                copy(input, file);
                long size = file.length();
                runOnUiThread(() -> {
                    if (!canSend(target)) return;
                    try {
                        didSend(target,
                                session.sendFileMessageTo(
                                        target.peer, file.getAbsolutePath(), fileName, mimeType, size, target.quote));
                    } catch (IOException | RuntimeException error) {
                        toast("文件发送失败");
                    }
                });
            } catch (IOException | RuntimeException error) {
                runOnUiThread(() -> {
                    if (!destroyed)
                        toast("文件读取失败");
                });
            }
        });
    }

    private String queryDisplayName(Uri uri) {
        try (android.database.Cursor cursor = getContentResolver().query(
            uri,
            new String[]{android.provider.OpenableColumns.DISPLAY_NAME},
            null,
            null,
            null
        )) {
            if (cursor != null && cursor.moveToFirst()) return cursor.getString(0);
        } catch (RuntimeException ignored) {
        }
        String name = uri.getLastPathSegment();
        return name == null || name.trim().isEmpty() ? "file" : name;
    }

    private void showVideoPlayer(RemoteIMVideoAttachment attachment) {
        String peer = activeChatUserId;
        mediaExecutor.execute(() -> {
            boolean exists = new File(attachment.localPath()).isFile();
            runOnUiThread(() -> {
                if (destroyed) return;
                if (exists) openVideoPlayer(attachment.localPath(), 0, imMediaPlaylist(peer));
                else toast("视频还在下载中，稍后再试");
            });
        });
    }

    private List<GalleryItem> imMediaPlaylist(String peer) {
        if (peer == null || session == null) return Collections.emptyList();
        List<GalleryItem> items = new ArrayList<>();
        for (RemoteIMMessage message : session.chatState().messagesWith(peer)) {
            RemoteIMImageAttachment image = message.imageAttachment();
            if (image != null && new File(image.localPath()).isFile())
                items.add(new GalleryItem(image.localPath(), false));
            RemoteIMVideoAttachment video = message.videoAttachment();
            if (video != null && new File(video.localPath()).isFile())
                items.add(new GalleryItem(video.localPath(), true));
        }
        return items;
    }

    private List<GalleryItem> normalizeGallery(String path, boolean video,
                                                List<GalleryItem> candidates) {
        List<GalleryItem> result = new ArrayList<>();
        Set<String> seen = new HashSet<>();
        for (GalleryItem item : candidates) {
            if (item == null || item.path == null || !new File(item.path).isFile()) continue;
            if (seen.add(item.video + "\0" + item.path)) result.add(item);
        }
        if (seen.add(video + "\0" + path)) result.add(0, new GalleryItem(path, video));
        return result;
    }

    private int galleryIndex(List<GalleryItem> items, String path, boolean video) {
        for (int i = 0; i < items.size(); i++) {
            GalleryItem item = items.get(i);
            if (item.video == video && item.path.equals(path)) return i;
        }
        return 0;
    }

    private void openVideoPlayer(String path) {
        openVideoPlayer(path, 0);
    }

    private void openVideoPlayer(String path, long startPositionUs) {
        openVideoPlayer(path, startPositionUs, Collections.emptyList());
    }

    private void openVideoPlayer(String path, long startPositionUs,
                                 List<GalleryItem> candidates) {
        openVideoPlayer(path, startPositionUs, candidates, 0);
    }

    // 打开指定视频及会话媒体序列，并把初始播放位置交给播放器。
    // 图片交给视频时保留旧帧，待新播放器首帧呈现后再移除。
    private void openVideoPlayer(String path, long startPositionUs,
                                 List<GalleryItem> candidates, int entryDirection) {
        openVideoPlayer(path, startPositionUs, candidates, entryDirection, null);
    }

    private void openVideoPlayer(String path, long startPositionUs,
                                 List<GalleryItem> candidates, int entryDirection,
                                 MaiCloudVod.Session cloudVod) {
        if (entryDirection == 0) galleryImageOrigin = null;
        if (videoDialog != null) videoDialog.dismiss();
        String previousImagePath = galleryImagePath;
        Bitmap handoffFrame = entryDirection != 0 && galleryImageView != null
            ? galleryImageView.snapshot() : null;
        galleryHandoff = true;
        if (imageDialog != null) imageDialog.dismiss();
        galleryHandoff = false;
        List<GalleryItem> playlist = normalizeGallery(path, true, candidates);
        final int[] selected = {galleryIndex(playlist, path, true)};
        final String[] currentPath = {path};
        MaiVideoPreviewDialog dialog = new MaiVideoPreviewDialog(this);
        LinearLayout rootView = new LinearLayout(this);
        rootView.setOrientation(LinearLayout.VERTICAL);
        rootView.setBackgroundColor(Color.BLACK);
        FrameLayout frame = new FrameLayout(this);
        rootView.addView(frame, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        // 44dp 点击区加上下各 8dp；操作行与播放器预留使用同一高度，避免留下空白或遮挡。
        final int actionsHeightDp = 60;
        MaiFfplayVideoView video = new MaiFfplayVideoView(this);
        video.setOnOrientationToggleListener(dialog::toggleOrientation);
        video.setControlsBottomInset(cloudVod == null ? actionsHeightDp : 0);
        if (cloudVod != null) video.setCloudVodHandle(cloudVod.handle());
        video.setVideoPath(path, startPositionUs);
        TextView mediaName = MaiChatTheme.text(this, "", MaiChatTypographyTokens.Role.METADATA, Color.WHITE);
        mediaName.setGravity(Gravity.CENTER);
        mediaName.setSingleLine(true);
        mediaName.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        mediaName.setBackground(MaiChatTheme.rounded(Color.argb(140, 0, 0, 0), 12, this));
        if (playlist.size() > 1) {
            mediaName.setText((selected[0] + 1) + "/" + playlist.size() + " · "
                + new File(path).getName());
        } else {
            mediaName.setVisibility(View.GONE);
        }
        video.setOnVideoSwipeListener(direction -> {
            int next = selected[0] + direction;
            while (next >= 0 && next < playlist.size()
                && !new File(playlist.get(next).path).isFile()) next += direction;
            if (next < 0 || next >= playlist.size()) {
                toast(direction > 0 ? "已经是最后一项" : "已经是第一项");
                return;
            }
            selected[0] = next;
            GalleryItem item = playlist.get(next);
            if (!item.video) {
                showFullScreenImage(item.path, playlist, direction);
                return;
            }
            currentPath[0] = item.path;
            mediaName.setText((next + 1) + "/" + playlist.size() + " · "
                + new File(currentPath[0]).getName());
            video.animate().cancel();
            video.setTranslationX(direction * dp(48));
            video.setAlpha(0.48f);
            video.setVideoPath(currentPath[0]);
            video.animate().translationX(0).alpha(1).setDuration(220).start();
        });
        FrameLayout.LayoutParams videoParams = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT,
            Gravity.CENTER
        );
        frame.addView(video, videoParams);
        View handoffPreview = handoffFrame == null ? null : gallerySnapshot(handoffFrame);
        if (handoffPreview != null)
            frame.addView(handoffPreview, new FrameLayout.LayoutParams(-1, -1));
        FrameLayout.LayoutParams nameParams = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(32), Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        nameParams.setMargins(dp(80), dp(20), dp(80), 0);
        frame.addView(mediaName, nameParams);

        TextView transcript = MaiChatTheme.text(this, speechText, MaiChatTypographyTokens.Role.TITLE, Color.WHITE);
        transcript.setContentDescription("实时语音转写");
        transcript.setMaxLines(3);
        transcript.setEllipsize(TextUtils.TruncateAt.START);
        transcript.setPadding(dp(16), dp(12), dp(16), dp(12));
        // Captions stay white on an intentionally dark media overlay in both appearances.
        transcript.setBackground(MaiChatTheme.rounded(Color.rgb(38, 38, 38), 18, this));
        transcript.setVisibility(holdingVoice || assistantVoiceActive
            ? View.VISIBLE : View.GONE);
        FrameLayout.LayoutParams transcriptParams = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        transcriptParams.setMargins(dp(24), dp(72), dp(24), 0);
        frame.addView(transcript, transcriptParams);
        videoTranscriptOverlay = transcript;

        TextView close = iconButton("×", 26, Color.WHITE);
        close.setContentDescription("关闭视频");
        close.setBackground(MaiChatTheme.rounded(Color.argb(175, 55, 55, 55), 25, this));
        close.setOnClickListener(view -> dialog.dismiss());
        FrameLayout.LayoutParams closeParams =
            new FrameLayout.LayoutParams(dp(50), dp(50), Gravity.TOP | Gravity.START);
        closeParams.setMargins(dp(18), dp(16), 0, 0);
        frame.addView(close, closeParams);

        LinearLayout actions = new LinearLayout(this);
        actions.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        actions.setPadding(dp(12), dp(8), dp(12), dp(8));
        ImageButton share = videoAction(R.drawable.ic_ui_share, "转发或分享");
        share.setOnClickListener(view -> {
            if (cloudVod != null) toast("云盘视频正在点播，无法直接转发");
            else sharePreviewVideo(currentPath[0]);
        });
        actions.addView(share, new LinearLayout.LayoutParams(dp(44), dp(44)));
        ImageButton save = videoAction(R.drawable.ic_ui_download, "保存到相册");
        save.setOnClickListener(view -> {
            if (cloudVod != null) toast("云盘视频正在点播，未下载到相册");
            else savePreviewVideo(currentPath[0]);
        });
        LinearLayout.LayoutParams actionSpacing = new LinearLayout.LayoutParams(dp(44), dp(44));
        actionSpacing.leftMargin = dp(6);
        actions.addView(save, actionSpacing);
        ImageButton copyPath = videoAction(R.drawable.ic_ui_copy, "复制文件路径");
        copyPath.setOnClickListener(view -> {
            if (cloudVod != null) toast("云盘视频没有本地文件路径");
            else copyToClipboard(currentPath[0]);
        });
        LinearLayout.LayoutParams copySpacing = new LinearLayout.LayoutParams(dp(44), dp(44));
        copySpacing.leftMargin = dp(6);
        actions.addView(copyPath, copySpacing);
        if (cloudVod == null) frame.addView(actions, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(actionsHeightDp), Gravity.BOTTOM));

        dialog.setOnDismissListener(d -> {
            MaiCloudVod.Session stream = cloudPlayerStreams.remove(dialog);
            if (stream != null) stream.cancel();
            video.stop();
            if (stream != null) {
                stream.close();
                cloudPlayerOwner = "";
            }
            if (videoDialog == dialog) {
                videoDialog = null;
                videoTranscriptOverlay = null;
                updateSpeechPreview();
            }
        });
        dialog.setContentView(rootView);
        allowKeyboardLocation = false;
        videoDialog = dialog;
        dialog.show();
        updateSpeechPreview();
        if (handoffPreview != null) {
            Handler handler = new Handler(Looper.getMainLooper());
            long deadline = SystemClock.uptimeMillis() + 8000;
            Runnable[] check = new Runnable[1];
            check[0] = () -> {
                if (videoDialog != dialog || !dialog.isShowing()) return;
                if (video.hasPresentedFrame()) {
                    handoffPreview.animate().alpha(0).setDuration(180)
                        .withEndAction(() -> frame.removeView(handoffPreview)).start();
                } else if (SystemClock.uptimeMillis() >= deadline) {
                    if (previousImagePath != null && new File(previousImagePath).isFile()) {
                        dialog.dismiss();
                        showFullScreenImage(previousImagePath, playlist, 0);
                        toast("视频暂不可播放");
                    } else {
                        handoffPreview.animate().alpha(0).setDuration(180)
                            .withEndAction(() -> frame.removeView(handoffPreview)).start();
                    }
                } else handler.postDelayed(check[0], 40);
            };
            handler.post(check[0]);
        }
        animateGalleryEntry(rootView, entryDirection);
    }

    // 横屏会话只按宿主的完整宽度排版；媒体预览在独立窗口中，不占据页面空间。
    private void updateLandscapeConversationLayout() {
        if (insetsHost == null) return;
        int width = insetsHost.getWidth();
        if (width <= 0) return;
        if (landscapeConversationPane != null) {
            boolean showSidebar = activeChatUserId == null || width >= dp(700);
            landscapeConversationPane.setVisibility(showSidebar ? View.VISIBLE : View.GONE);
            if (landscapeConversationDivider != null)
                landscapeConversationDivider.setVisibility(showSidebar ? View.VISIBLE : View.GONE);
            if (showSidebar) {
                int paneDp = Math.min(Math.max((int) (width /
                    getResources().getDisplayMetrics().density * 0.32f), 280), 360);
                ViewGroup.LayoutParams paneParams = landscapeConversationPane.getLayoutParams();
                if (paneParams != null && paneParams.width != dp(paneDp)) {
                    paneParams.width = dp(paneDp);
                    landscapeConversationPane.setLayoutParams(paneParams);
                }
            }
        }
    }

    private void animateGalleryEntry(View content, int direction) {
        if (direction == 0) return;
        content.setTranslationX(direction * dp(48));
        content.setAlpha(0.48f);
        content.animate().translationX(0).alpha(1).setDuration(220).start();
    }

    private ImageButton videoAction(int icon, String label) {
        ImageButton button = new ImageButton(this);
        button.setImageResource(icon);
        button.setImageTintList(ColorStateList.valueOf(Color.WHITE));
        button.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        button.setContentDescription(label);
        // 44dp 按钮内绘制 24dp 矢量，只在按压时给轻反馈，不用大圆底抢占画面。
        button.setBackground(new RippleDrawable(ColorStateList.valueOf(Color.argb(35, 255, 255, 255)),
            null, MaiChatTheme.rounded(MaiChatTheme.PANEL, 8, this)));
        button.setPadding(dp(10), dp(10), dp(10), dp(10));
        return button;
    }

    private void sharePreviewVideo(String path) {
        File source = new File(path);
        if (!source.isFile()) { toast("视频文件已丢失"); return; }
        String shareOwner = displayedOwner;
        int shareGeneration = session.accountGeneration();
        try {
            mediaExecutor.execute(() -> {
                File exported = null;
                try {
                    if (destroyed || shareGeneration != session.accountGeneration()) return;
                    // 创作附件可能位于 no_backup 工作区，FileProvider 只允许 files/cache；
                    // 沿用创作媒体的缓存导出方式，不扩大共享根目录，也不改动原视频。
                    String name = source.getName();
                    int dot = name.lastIndexOf('.');
                    String suffix = dot >= 0 && name.length() - dot <= 16 ? name.substring(dot) : ".video";
                    exported = File.createTempFile("shared-video-", suffix, getCacheDir());
                    try (InputStream input = new FileInputStream(source);
                         OutputStream output = new FileOutputStream(exported)) {
                        byte[] buffer = new byte[64 * 1024];
                        int count;
                        while ((count = input.read(buffer)) != -1) {
                            if (destroyed || shareGeneration != session.accountGeneration()
                                || Thread.currentThread().isInterrupted())
                                throw new IOException("Video export canceled");
                            output.write(buffer, 0, count);
                        }
                    }
                    File ready = exported;
                    runOnUiThread(() -> {
                        // 同一 Activity 内切换账号也必须取消旧账号尚未完成的导出。
                        if (destroyed || isFinishing() || shareGeneration != session.accountGeneration()
                            || !java.util.Objects.equals(shareOwner, displayedOwner)) {
                            ready.delete(); return;
                        }
                        try {
                            Uri uri = FileProvider.getUriForFile(this, getPackageName() + ".files", ready);
                            Intent share = new Intent(Intent.ACTION_SEND);
                            share.setType("video/*");
                            share.putExtra(Intent.EXTRA_STREAM, uri);
                            share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                            startActivity(Intent.createChooser(share, "转发或分享视频"));
                            // 接收方会异步读取 URI；成功启动后保留缓存，交由系统按缓存策略回收。
                        } catch (Exception error) {
                            ready.delete();
                            toast("无法分享视频");
                        }
                    });
                } catch (Exception error) {
                    if (exported != null) exported.delete();
                    runOnUiThread(() -> {
                        if (!destroyed && !isFinishing() && shareGeneration == session.accountGeneration())
                            toast("无法分享视频");
                    });
                }
            });
        } catch (java.util.concurrent.RejectedExecutionException closed) {
            if (!destroyed && !isFinishing()) toast("无法分享视频");
        }
    }

    private void savePreviewVideo(String path) {
        savePreviewVideo(path, null);
    }

    public void saveCloudDriveVideo(String path, Runnable completion) {
        try {
            File source = new File(path).getCanonicalFile();
            File cache = getCacheDir().getCanonicalFile();
            if (!source.getPath().startsWith(cache.getPath() + File.separator)) {
                toast("云盘保存路径无效");
                if (completion != null) completion.run();
                return;
            }
            savePreviewVideo(source.getAbsolutePath(), completion);
        } catch (IOException failure) {
            toast("云盘保存路径无效");
            if (completion != null) completion.run();
        }
    }

    private void savePreviewVideo(String path, Runnable completion) {
        File source = new File(path);
        if (!source.isFile()) {
            toast("视频文件已丢失");
            if (completion != null) completion.run();
            return;
        }
        if (Build.VERSION.SDK_INT < 29) {
            if (checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                != PackageManager.PERMISSION_GRANTED) {
                pendingVideoSavePath = path;
                pendingVideoSaveCompletion = completion;
                requestPermissions(new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE},
                    REQUEST_SAVE_VIDEO_PERMISSION);
                return;
            }
            saveLegacyPreviewVideo(source, completion);
            return;
        }
        mediaExecutor.execute(() -> {
            Uri target = null;
            try {
                String extension = source.getName().toLowerCase(Locale.US).endsWith(".mov")
                    ? ".mov" : ".mp4";
                ContentValues values = new ContentValues();
                values.put(MediaStore.MediaColumns.DISPLAY_NAME, "MaiChat-"
                    + new SimpleDateFormat("yyyyMMdd-HHmmss-SSS", Locale.US).format(new Date())
                    + extension);
                values.put(MediaStore.MediaColumns.MIME_TYPE,
                    extension.equals(".mov") ? "video/quicktime" : "video/mp4");
                values.put(MediaStore.MediaColumns.RELATIVE_PATH,
                    Environment.DIRECTORY_MOVIES + "/MaiChat");
                values.put(MediaStore.Video.Media.DATE_TAKEN, System.currentTimeMillis());
                values.put(MediaStore.MediaColumns.IS_PENDING, 1);
                target = getContentResolver().insert(
                    MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), values);
                if (target == null) throw new IOException("Cannot create gallery video");
                try (InputStream input = new FileInputStream(source);
                     OutputStream output = getContentResolver().openOutputStream(target)) {
                    if (output == null) throw new IOException("Cannot write gallery video");
                    byte[] buffer = new byte[64 * 1024];
                    int count;
                    while ((count = input.read(buffer)) != -1) output.write(buffer, 0, count);
                }
                values.clear();
                values.put(MediaStore.MediaColumns.IS_PENDING, 0);
                getContentResolver().update(target, values, null, null);
                runOnUiThread(() -> toast("已保存到相册"));
            } catch (Exception error) {
                if (target != null) getContentResolver().delete(target, null, null);
                runOnUiThread(() -> toast("保存视频失败"));
            } finally {
                if (completion != null) completion.run();
            }
        });
    }

    private void saveLegacyPreviewVideo(File source, Runnable completion) {
        mediaExecutor.execute(() -> {
            File destination = null;
            try {
                File directory = new File(Environment.getExternalStoragePublicDirectory(
                    Environment.DIRECTORY_MOVIES), "MaiChat");
                if (!directory.isDirectory() && !directory.mkdirs())
                    throw new IOException("Cannot create gallery directory");
                String extension = source.getName().toLowerCase(Locale.US).endsWith(".mov")
                    ? ".mov" : ".mp4";
                destination = new File(directory, "MaiChat-"
                    + new SimpleDateFormat("yyyyMMdd-HHmmss-SSS", Locale.US).format(new Date())
                    + extension);
                try (InputStream input = new FileInputStream(source);
                     OutputStream output = new FileOutputStream(destination)) {
                    byte[] buffer = new byte[64 * 1024];
                    int count;
                    while ((count = input.read(buffer)) != -1) output.write(buffer, 0, count);
                }
                destination.setLastModified(System.currentTimeMillis());
                MediaScannerConnection.scanFile(this,
                    new String[]{destination.getAbsolutePath()},
                    new String[]{extension.equals(".mov") ? "video/quicktime" : "video/mp4"},
                    null);
                runOnUiThread(() -> toast("视频已保存"));
            } catch (Exception error) {
                if (destination != null) destination.delete();
                runOnUiThread(() -> toast("保存视频失败"));
            } finally {
                if (completion != null) completion.run();
            }
        });
    }

    private String previewImageExtension(File source) {
        String name = source.getName().toLowerCase(Locale.US);
        for (String extension : new String[]{".jpeg", ".jpg", ".png", ".webp", ".gif", ".heic"})
            if (name.endsWith(extension)) return extension;
        return ".png";
    }

    private String previewImageMime(String extension) {
        if (extension.equals(".jpeg") || extension.equals(".jpg")) return "image/jpeg";
        if (extension.equals(".webp")) return "image/webp";
        if (extension.equals(".gif")) return "image/gif";
        if (extension.equals(".heic")) return "image/heic";
        return "image/png";
    }

    private void sharePreviewImage(String path) {
        File source = new File(path);
        if (!source.isFile()) { toast("图片文件已丢失"); return; }
        try {
            Uri uri = FileProvider.getUriForFile(this, getPackageName() + ".files", source);
            Intent share = new Intent(Intent.ACTION_SEND);
            share.setType(previewImageMime(previewImageExtension(source)));
            share.putExtra(Intent.EXTRA_STREAM, uri);
            share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivity(Intent.createChooser(share, "转发或分享图片"));
        } catch (Exception error) {
            toast("无法分享图片");
        }
    }

    private void savePreviewImage(String path) {
        File source = new File(path);
        if (!source.isFile()) { toast("图片文件已丢失"); return; }
        if (Build.VERSION.SDK_INT < 29) {
            if (checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                != PackageManager.PERMISSION_GRANTED) {
                pendingImageSavePath = path;
                requestPermissions(new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE},
                    REQUEST_SAVE_IMAGE_PERMISSION);
                return;
            }
            saveLegacyPreviewImage(source);
            return;
        }
        mediaExecutor.execute(() -> {
            Uri target = null;
            try {
                String extension = previewImageExtension(source);
                ContentValues values = new ContentValues();
                values.put(MediaStore.MediaColumns.DISPLAY_NAME, "MaiChat-"
                    + new SimpleDateFormat("yyyyMMdd-HHmmss-SSS", Locale.US).format(new Date())
                    + extension);
                values.put(MediaStore.MediaColumns.MIME_TYPE, previewImageMime(extension));
                values.put(MediaStore.MediaColumns.RELATIVE_PATH,
                    Environment.DIRECTORY_PICTURES + "/MaiChat");
                values.put(MediaStore.Images.Media.DATE_TAKEN, System.currentTimeMillis());
                values.put(MediaStore.MediaColumns.IS_PENDING, 1);
                target = getContentResolver().insert(
                    MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), values);
                if (target == null) throw new IOException("Cannot create gallery image");
                try (InputStream input = new FileInputStream(source);
                     OutputStream output = getContentResolver().openOutputStream(target)) {
                    if (output == null) throw new IOException("Cannot write gallery image");
                    byte[] buffer = new byte[64 * 1024];
                    int count;
                    while ((count = input.read(buffer)) != -1) output.write(buffer, 0, count);
                }
                values.clear();
                values.put(MediaStore.MediaColumns.IS_PENDING, 0);
                getContentResolver().update(target, values, null, null);
                runOnUiThread(() -> toast("已保存到相册"));
            } catch (Exception error) {
                if (target != null) getContentResolver().delete(target, null, null);
                runOnUiThread(() -> toast("保存图片失败"));
            }
        });
    }

    private void saveLegacyPreviewImage(File source) {
        mediaExecutor.execute(() -> {
            File destination = null;
            try {
                File directory = new File(Environment.getExternalStoragePublicDirectory(
                    Environment.DIRECTORY_PICTURES), "MaiChat");
                if (!directory.isDirectory() && !directory.mkdirs())
                    throw new IOException("Cannot create gallery directory");
                String extension = previewImageExtension(source);
                destination = new File(directory, "MaiChat-"
                    + new SimpleDateFormat("yyyyMMdd-HHmmss-SSS", Locale.US).format(new Date())
                    + extension);
                try (InputStream input = new FileInputStream(source);
                     OutputStream output = new FileOutputStream(destination)) {
                    byte[] buffer = new byte[64 * 1024];
                    int count;
                    while ((count = input.read(buffer)) != -1) output.write(buffer, 0, count);
                }
                destination.setLastModified(System.currentTimeMillis());
                MediaScannerConnection.scanFile(this,
                    new String[]{destination.getAbsolutePath()},
                    new String[]{previewImageMime(extension)}, null);
                runOnUiThread(() -> toast("已保存到相册"));
            } catch (Exception error) {
                if (destination != null) destination.delete();
                runOnUiThread(() -> toast("保存图片失败"));
            }
        });
    }

    public boolean openAgentVideo(String path) {
        return openAgentVideo(path, 0);
    }

    public boolean openAgentVideo(String path, List<String> playlist) {
        if (destroyed || path == null || !new File(path).isFile()) return false;
        List<GalleryItem> items = new ArrayList<>();
        for (String candidate : playlist) items.add(new GalleryItem(candidate, true));
        openVideoPlayer(path, 0, items);
        return true;
    }

    public boolean openAgentMedia(String path, boolean video, List<GalleryItem> playlist) {
        return openAgentMedia(path, video, playlist, null);
    }

    public boolean openAgentMedia(String path, boolean video, List<GalleryItem> playlist, View source) {
        if (destroyed || path == null || !new File(path).isFile()) return false;
        if (video) openVideoPlayer(path, 0, playlist);
        else showFullScreenImage(path, playlist, source);
        return true;
    }

    public boolean openCloudDriveVideo(MaiCloudVod.Session source) {
        if (destroyed || source == null || source.handle() == 0) return false;
        String account = MaiChatAuthClient.shared(this).accountId();
        if (account.isEmpty()) return false;
        openVideoPlayer(source.displayPath, 0, Collections.emptyList(), 0, source);
        if (videoDialog == null) return false;
        cloudPlayerStreams.put(videoDialog, source);
        cloudPlayerOwner = account;
        return true;
    }

    public boolean openCloudDriveImage(String path) {
        return openCloudDriveImage(path, null);
    }

    public boolean openCloudDriveImage(String path, View thumbnail) {
        if (destroyed || path == null) return false;
        try {
            String account = MaiChatAuthClient.shared(this).accountId();
            if (account.isEmpty()) return false;
            File source = new File(path).getCanonicalFile();
            File cache = new File(getCacheDir(), "cloud-drive-images").getCanonicalFile();
            if (!source.isFile() || !source.getParentFile().equals(cache)) return false;
            if (imageDialog != null) imageDialog.dismiss();
            showFullScreenImage(source.getAbsolutePath(), Collections.emptyList(), thumbnail);
            if (imageDialog == null) return false;
            cloudImageFiles.put(imageDialog, source);
            cloudImageOwner = account;
            return true;
        } catch (IOException failure) { return false; }
    }

    void cleanupIdleCloudDriveImages() {
        File directory = new File(getCacheDir(), "cloud-drive-images");
        File active = imageDialog == null ? null : cloudImageFiles.get(imageDialog);
        File[] files = directory.listFiles();
        if (files == null) return;
        for (File file : files) {
            if (file.isFile() && !file.equals(active)) file.delete();
        }
    }

    public boolean openAgentVideo(String path, long startPositionUs) {
        if (destroyed || path == null || !new File(path).isFile()) return false;
        openVideoPlayer(path, startPositionUs);
        return true;
    }

    public boolean commandAgentVideo(String action, double percent, double speed,
                                     double seconds) {
        if (action.equals("close")) {
            if (videoDialog == null) return false;
            videoDialog.dismiss();
            return true;
        }
        MaiFfplayVideoView video = MaiFfplayVideoView.activeView();
        if (video == null) return false;
        if (action.equals("seek_percent")) return video.seekPercent(percent / 100.0);
        if (action.equals("seek_seconds"))
            return seconds == 0 ? video.replay() : video.seekSeconds(seconds);
        if (action.equals("replay")) return video.replay();
        if (action.equals("set_speed")) return video.setSpeed(speed);
        return video.command(action);
    }

    @SuppressLint("ClickableViewAccessibility")
    public void showFullScreenImage(String path) {
        showFullScreenImage(path, Collections.emptyList());
    }

    @SuppressLint("ClickableViewAccessibility")
    private void showFullScreenImage(String path, List<GalleryItem> candidates) {
        galleryImageOrigin = null;
        showFullScreenImage(path, candidates, 0);
    }

    private void showFullScreenImage(String path, List<GalleryItem> candidates, View source) {
        galleryImageOrigin = source == null ? null : new MaiImagePreviewOrigin(path, source,
            session.passwordChangeIdentity(), getWindowManager().getDefaultDisplay().getRotation());
        showFullScreenImage(path, candidates, 0, source);
    }

    @SuppressLint("ClickableViewAccessibility")
    // 将选中的图片放入全屏媒体序列，接收左右滑动以导航相邻图片或视频。
    // 封面、来源路径和序列索引在进入前确定，避免滑动时拿错文件。
    private void showFullScreenImage(String path, List<GalleryItem> candidates,
                                     int entryDirection) {
        showFullScreenImage(path, candidates, entryDirection, null);
    }

    private void showFullScreenImage(String path, List<GalleryItem> candidates,
                                     int entryDirection, View source) {
        boolean reuseDialog = imageDialog != null && imageDialog.isShowing();
        if (!reuseDialog) {
            imagePreviewRotation = getWindowManager().getDefaultDisplay().getRotation();
            imagePreviewCoveredHost = insetsHost;
        }
        MaiImagePreviewOrigin origin = galleryImageOrigin;
        String identity = session.passwordChangeIdentity();
        boolean bubbleEntry = !reuseDialog && entryDirection == 0 && source != null && origin != null;
        String previousPath = galleryImagePath;
        Bitmap previousFrame = reuseDialog && entryDirection != 0 && galleryImageView != null
            ? galleryImageView.snapshot() : null;
        if (previousFrame == null && entryDirection != 0 && videoDialog != null) {
            MaiFfplayVideoView previousVideo = MaiFfplayVideoView.activeView();
            if (previousVideo != null) previousFrame = previousVideo.snapshot();
        }
        if (videoDialog != null) videoDialog.dismiss();
        if (galleryImageTransition != null) galleryImageTransition.dispose();
        List<GalleryItem> playlist = normalizeGallery(path, false, candidates);
        int selected = galleryIndex(playlist, path, false);
        Dialog dialog = reuseDialog ? imageDialog :
            new Dialog(this, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            WindowManager.LayoutParams attributes = window.getAttributes();
            attributes.windowAnimations = 0;
            if (Build.VERSION.SDK_INT >= 28)
                attributes.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            if (Build.VERSION.SDK_INT >= 30) attributes.setFitInsetsTypes(0);
            window.setAttributes(attributes);
            window.setNavigationBarColor(Color.BLACK);
            window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING
                | WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
            window.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        }
        FrameLayout frame = new FrameLayout(this);
        FrameLayout page = new FrameLayout(this);
        page.setBackgroundColor(Color.BLACK);
        page.setAlpha(bubbleEntry ? 0f : 1f);
        frame.addView(page, new FrameLayout.LayoutParams(-1, -1));
        // Preserve the complete image. Any aspect-ratio remainder stays pure black,
        // rather than exposing a blurred copy as gray bands above/below the image.
        MaiGraphicsImageView image = new MaiGraphicsImageView(this);
        page.addView(image, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));
        View previousPreview = previousFrame == null ? null : gallerySnapshot(previousFrame);
        if (previousPreview != null) page.addView(previousPreview, new FrameLayout.LayoutParams(-1, -1));
        MaiImagePreviewTransition transition = new MaiImagePreviewTransition(frame, page, image);
        galleryImageTransition = transition;
        Bitmap thumbnail = source instanceof ImageView
            && ((ImageView) source).getDrawable() instanceof android.graphics.drawable.BitmapDrawable
            ? ((android.graphics.drawable.BitmapDrawable) ((ImageView) source).getDrawable()).getBitmap() : null;
        // The source drawable is already a complete image, like the iOS pager's initial thumbnail.
        // It can start the transition while the larger shared decode is still queued.
        final Bitmap[] fullImage = {thumbnail};
        final boolean[] presented = {false}, opened = {false}, closing = {false};
        List<View> controls = new ArrayList<>();
        final Runnable[] tryOpen = {null};
        final Runnable[] requestClose = {null};
        MaiImagePreviewGestures gestures = new MaiImagePreviewGestures(frame, image, () -> {
            requestClose[0].run();
        }, direction -> {
            if (opened[0] && !closing[0] && !transition.running())
                showMediaNeighbor(playlist, selected, direction);
        });
        frame.setOnTouchListener(gestures);
        frame.setContentDescription("图片预览，单击关闭，双击缩放");
        Runnable close = () -> {
            if (closing[0] || transition.running() || imageDialog != dialog || galleryImageView != image) return;
            closing[0] = true;
            gestures.setEnabled(false);
            for (View control : controls) control.setEnabled(false);
            android.graphics.RectF destination = origin == null ? null : origin.frame(path,
                session.passwordChangeIdentity(),
                getWindowManager().getDefaultDisplay().getRotation(), frame);
            transition.close(fullImage[0], destination, dialog::dismiss);
        };
        requestClose[0] = close;
        tryOpen[0] = () -> {
            if (opened[0] || closing[0] || !presented[0] || fullImage[0] == null || frame.getWidth() <= 0
                    || frame.getHeight() <= 0 || imageDialog != dialog || galleryImageView != image) return;
            opened[0] = true;
            android.graphics.RectF start = bubbleEntry ? origin.frame(path,
                session.passwordChangeIdentity(),
                getWindowManager().getDefaultDisplay().getRotation(), frame) : null;
            if (bubbleEntry) {
                gestures.setEnabled(false);
                transition.open(fullImage[0], start, () -> {
                    gestures.setEnabled(true);
                    for (View control : controls) control.setEnabled(true);
                });
            } else {
                animateGalleryEntry(image, entryDirection);
                gestures.setEnabled(true);
                for (View control : controls) control.setEnabled(true);
            }
            if (previousPreview != null)
                previousPreview.animate().translationX(-entryDirection * dp(48)).alpha(0)
                    .setDuration(220).withEndAction(() -> page.removeView(previousPreview)).start();
        };
        image.setPresentationListener(success -> {
            if (success && !closing[0] && identity.equals(session.passwordChangeIdentity())) {
                presented[0] = true; tryOpen[0].run();
            }
        });
        image.showImage(path, false, () -> {
            if (closing[0] || imageDialog != dialog || galleryImageView != image) return;
            toast("图片暂不可预览");
            if (entryDirection != 0 && previousPath != null && !previousPath.equals(path))
                showFullScreenImage(previousPath, candidates, 0);
            else dialog.dismiss();
        });
        // The shared decoder supplies a bounded, oriented full image, never a cropped View screenshot.
        // Its borrowed bitmap stays alive for both directions of the transition; Graphics renders the page.
        ImageView decoded = new ImageView(this);
        frame.setTag(decoded); // Keep the loader's weak target alive until this page is retired.
        android.util.DisplayMetrics metrics = getResources().getDisplayMetrics();
        MessageImageLoader.load(path, Math.max(metrics.widthPixels, metrics.heightPixels),
            Math.max(metrics.widthPixels, metrics.heightPixels), decoded, () -> {
                if (!closing[0] && imageDialog == dialog && galleryImageView == image) {
                    fullImage[0] = image.snapshot();
                    if (fullImage[0] == null) dialog.dismiss();
                    else { fitPreviewImage(frame, image, fullImage[0]); tryOpen[0].run(); }
                }
            }, bitmap -> {
                if (closing[0] || imageDialog != dialog || galleryImageView != image
                        || !identity.equals(session.passwordChangeIdentity())) return;
                fullImage[0] = bitmap;
                fitPreviewImage(frame, image, bitmap);
                tryOpen[0].run();
            });
        frame.addOnLayoutChangeListener((view, l, t, r, b, oldL, oldT, oldR, oldB) -> {
            if (r - l == oldR - oldL && b - t == oldB - oldT) return;
            if (fullImage[0] != null) fitPreviewImage(frame, image, fullImage[0]);
            gestures.reset();
            tryOpen[0].run();
        });
        if (playlist.size() > 1) {
            TextView mediaName = MaiChatTheme.text(this,
                (selected + 1) + "/" + playlist.size() + " · " + new File(path).getName(), MaiChatTypographyTokens.Role.METADATA, Color.WHITE);
            mediaName.setGravity(Gravity.CENTER);
            mediaName.setSingleLine(true);
            mediaName.setEllipsize(TextUtils.TruncateAt.MIDDLE);
            mediaName.setBackground(MaiChatTheme.rounded(Color.argb(140, 0, 0, 0), 12, this));
            FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(-1, dp(32), Gravity.TOP);
            params.setMargins(dp(80), dp(20), dp(80), 0);
            page.addView(mediaName, params);
        }
        LinearLayout actions = new LinearLayout(this);
        actions.setGravity(Gravity.CENTER_VERTICAL);
        actions.setPadding(dp(6), 0, dp(6), 0);
        actions.setBackground(MaiChatTheme.rounded(Color.argb(170, 0, 0, 0), 26, this));
        ImageButton share = videoAction(R.drawable.ic_ui_share, "分享图片");
        share.setEnabled(false);
        controls.add(share);
        share.setOnClickListener(view -> sharePreviewImage(path));
        actions.addView(share, new LinearLayout.LayoutParams(dp(44), dp(44)));
        ImageButton save = videoAction(R.drawable.ic_ui_download, "保存图片");
        save.setEnabled(false);
        controls.add(save);
        save.setOnClickListener(view -> savePreviewImage(path));
        actions.addView(save, new LinearLayout.LayoutParams(dp(44), dp(44)));
        FrameLayout.LayoutParams actionParams = new FrameLayout.LayoutParams(dp(112), dp(48),
            Gravity.BOTTOM | Gravity.END);
        actionParams.setMargins(0, 0, dp(20), dp(66));
        page.addView(actions, actionParams);
        dialog.setContentView(frame);
        dialog.setOnKeyListener((ignored, key, event) -> {
            if (key != KeyEvent.KEYCODE_BACK) return false;
            if (event.getAction() == KeyEvent.ACTION_UP) close.run();
            return true;
        });
        dialog.setOnDismissListener(ignored -> {
            transition.dispose();
            gestures.setEnabled(false);
            File cloudFile = cloudImageFiles.remove(dialog);
            if (cloudFile != null) { cloudFile.delete(); cloudImageOwner = ""; }
            if (imageDialog == dialog) {
                imageDialog = null;
                galleryImageView = null;
                galleryImagePath = null;
                galleryImageTransition = null;
                imagePreviewIdentity = "";
                imagePreviewCoveredHost = null;
                if (!galleryHandoff) galleryImageOrigin = null;
            }
        });
        allowKeyboardLocation = false;
        imageDialog = dialog;
        galleryImageView = image;
        galleryImagePath = path;
        imagePreviewIdentity = identity;
        if (!reuseDialog) dialog.show();
        if (window != null) window.setLayout(-1, -1);
    }

    private void fitPreviewImage(FrameLayout frame, View image, Bitmap bitmap) {
        if (frame.getWidth() <= 0 || frame.getHeight() <= 0) return;
        android.graphics.RectF fit = MaiImagePreviewTransition.fitted(bitmap.getWidth(), bitmap.getHeight(),
            frame.getWidth(), frame.getHeight());
        FrameLayout.LayoutParams params = (FrameLayout.LayoutParams) image.getLayoutParams();
        int width = Math.max(1, Math.round(fit.width())), height = Math.max(1, Math.round(fit.height()));
        if (params.width == width && params.height == height) return;
        params.width = width;
        params.height = height;
        params.gravity = Gravity.CENTER;
        image.setLayoutParams(params);
    }

    private View gallerySnapshot(Bitmap bitmap) {
        FrameLayout snapshot = new FrameLayout(this);
        snapshot.setBackgroundColor(Color.BLACK);
        // Neighbor handoffs use the same black letterboxing as the final preview.
        ImageView foreground = new ImageView(this);
        foreground.setImageBitmap(bitmap);
        foreground.setScaleType(ImageView.ScaleType.FIT_CENTER);
        snapshot.addView(foreground, new FrameLayout.LayoutParams(-1, -1));
        return snapshot;
    }

    private void showMediaNeighbor(List<GalleryItem> playlist, int selected, int direction) {
        int next = selected + direction;
        while (next >= 0 && next < playlist.size()
            && !new File(playlist.get(next).path).isFile()) next += direction;
        if (next < 0 || next >= playlist.size()) {
            toast(direction > 0 ? "已经是最后一项" : "已经是第一项");
            return;
        }
        GalleryItem item = playlist.get(next);
        if (item.video) openVideoPlayer(item.path, 0, playlist, direction);
        else showFullScreenImage(item.path, playlist, direction);
    }

    // 作用：根据附件类型展示可打开的文件预览。
    private void showFilePreview(RemoteIMFileAttachment attachment) {
        if (RemoteIMGitDiffDisplayPolicy.isGitDiff(attachment)
            && !RemoteIMGitDiffDisplayPolicy.hasValidIntegrity(attachment)) {
            Toast.makeText(this, "Diff 文件 SHA256 校验失败，已停止渲染", Toast.LENGTH_LONG).show();
            return;
        }
        String mime = attachment.mimeType().toLowerCase(Locale.ROOT);
        String name = attachment.fileName().toLowerCase(Locale.ROOT);
        if (mime.equals("application/pdf") || name.endsWith(".pdf")) {
            PdfPreviewDialog.show(this, new File(attachment.localPath()), null,
                attachment.fileName());
            return;
        }
        if (mime.contains("html") || name.endsWith(".html") || name.endsWith(".htm")) {
            Dialog dialog = previewDialog(
                RemoteIMGitDiffDisplayPolicy.isGitDiff(attachment) ? "代码 Diff" : attachment.fileName()
            );
            WebView web = new WebView(this);
            web.getSettings().setJavaScriptEnabled(false);
            mediaExecutor.execute(() -> {
                String html = readTextFile(attachment.localPath());
                runOnUiThread(() -> {
                    if (!destroyed && dialog.isShowing())
                        web.loadDataWithBaseURL(new File(attachment.localPath()).getParentFile().toURI().toString(),
                                html, "text/html", "utf-8", null);
                });
            });
            addPreviewContent(dialog, web);
            return;
        }
        if (mime.contains("markdown") || name.endsWith(".md") || name.endsWith(".markdown")
                || mime.startsWith("text/")) {
            // Both IM and creation artifacts use the same bounded, cancelable Markdown preview.
            allowKeyboardLocation = false;
            MarkdownPreviewDialog.show(this, new File(attachment.localPath()), null, attachment.fileName());
            return;
        }
        try {
            Uri uri = FileProvider.getUriForFile(
                this,
                getPackageName() + ".files",
                new File(attachment.localPath())
            );
            Intent intent = new Intent(Intent.ACTION_VIEW);
            intent.setDataAndType(uri, attachment.mimeType());
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivity(intent);
        } catch (RuntimeException error) {
            toast("没有可预览此文件的应用");
        }
    }

    private Dialog previewDialog(String title) {
        Dialog dialog = new Dialog(this);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout frame = new LinearLayout(this);
        frame.setId(android.R.id.content);
        frame.setOrientation(LinearLayout.VERTICAL);
        frame.setBackgroundColor(MaiChatTheme.PANEL);
        TextView header = MaiChatTheme.label(this, title, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        header.setPadding(dp(16), 0, dp(16), 0);
        frame.addView(header, match(dp(52)));
        dialog.setContentView(frame);
        allowKeyboardLocation = false;
        dialog.show();
        Window window = dialog.getWindow();
        if (window != null) {
            window.setLayout(
                (int) (getResources().getDisplayMetrics().widthPixels * 0.94f),
                (int) (getResources().getDisplayMetrics().heightPixels * 0.88f)
            );
        }
        return dialog;
    }

    private void addPreviewContent(Dialog dialog, View contentView) {
        Window window = dialog.getWindow();
        if (window == null) return;
        View rootView = window.getDecorView().findViewById(android.R.id.content);
        if (!(rootView instanceof ViewGroup)) return;
        ViewGroup root = (ViewGroup) rootView;
        if (root.getChildCount() == 0 || !(root.getChildAt(0) instanceof LinearLayout)) return;
        LinearLayout frame = (LinearLayout) root.getChildAt(0);
        frame.addView(contentView, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            0,
            1
        ));
        Button close = secondaryButton("关闭");
        close.setOnClickListener(view -> dialog.dismiss());
        LinearLayout.LayoutParams closeParams = match(dp(46));
        closeParams.setMargins(dp(16), dp(8), dp(16), dp(12));
        frame.addView(close, closeParams);
    }

    private void toggleVoicePlayback(RemoteIMMessage message) {
        if (message.voiceAttachment() == null) return;
        if (message.id().equals(playingMessageId)) { stopAudioPlayback(); render(); return; }
        stopAudioPlayback();
        playingMessageId = message.id();
        voicePlayback.play(message.voiceAttachment().localPath(), () -> {
            if (destroyed || !message.id().equals(playingMessageId)) return;
            playingMessageId = null; render();
        });
        render();
    }
    private void stopAudioPlayback() {
        if (voicePlayback != null) voicePlayback.stop();
        playingMessageId = null;
    }

    // 作用：展示消息转发目标并提交选中的转发操作。
    private void showForwardTargetDialog(ForwardSelection selection) {
        List<RemoteIMContact> contacts = session.acceptedFriends();
        if (contacts.isEmpty()) {
            toast("还没有联系人，暂时无法转发");
            return;
        }

        Dialog dialog = new Dialog(this);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(18), dp(18), dp(18), dp(16));
        card.setBackground(MaiChatTheme.popup(16, this));
        card.addView(MaiChatTheme.label(this, "转发给", MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.TEXT), match(dp(32)));

        EditText filter = MaiChatTypography.input(this);
        filter.setSingleLine(true);
        filter.setHint("搜索联系人");
        filter.setPadding(dp(12), 0, dp(12), 0);
        filter.setBackground(MaiChatTheme.bordered(
            MaiChatTheme.PAGE, MaiChatTheme.BORDER, 9, this
        ));
        card.addView(filter, match(dp(42)));

        ScrollView scroll = new ScrollView(this);
        LinearLayout rows = new LinearLayout(this);
        rows.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(rows, matchWrap());
        LinearLayout.LayoutParams scrollParams = match(dp(340));
        scrollParams.setMargins(0, dp(10), 0, dp(4));
        card.addView(scroll, scrollParams);

        Runnable refreshRows = () -> {
            String query = filter.getText().toString().trim().toLowerCase(java.util.Locale.ROOT);
            rows.removeAllViews();
            for (RemoteIMContact contact : contacts) {
                String displayName = contact.displayName().isEmpty()
                    ? contact.userId() : contact.displayName();
                if (!query.isEmpty()
                    && !displayName.toLowerCase(java.util.Locale.ROOT).contains(query)
                    && !contact.userId().toLowerCase(java.util.Locale.ROOT).contains(query)) {
                    continue;
                }
                LinearLayout row = new LinearLayout(this);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setPadding(dp(12), dp(7), dp(12), dp(7));
                row.setBackground(MaiChatTheme.rounded(MaiChatTheme.PAGE, 10, this));
                TextView name = MaiChatTheme.label(this, displayName, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
                row.addView(name, new LinearLayout.LayoutParams(0, dp(44), 1));
                TextView arrow = MaiChatTheme.text(this, "➜", MaiChatTypographyTokens.Role.BODY, MaiChatTheme.LINK);
                row.addView(arrow, new LinearLayout.LayoutParams(dp(30), dp(44)));
                row.setContentDescription("转发给 " + displayName);
                row.setOnClickListener(view -> {
                    row.setEnabled(false);
                    selection.selected(contact.userId(), result -> {
                        if (destroyed) return;
                        dialog.dismiss();
                        toast(result.error.isEmpty() ? "已加入发送队列 · " + result.accepted.size() + " 条"
                            : "部分内容已加入发送队列：" + result.error);
                        if (contact.userId().equals(activeChatUserId) && currentMessageList != null && !result.accepted.isEmpty()) {
                            currentMessageList.requestMessageBottomAfterUpdate(result.accepted.get(result.accepted.size() - 1).id()); refreshChatMessages();
                        }
                    }, error -> { row.setEnabled(true); if (!destroyed) toast(error == null ? "转发失败" : error); });
                });
                LinearLayout.LayoutParams rowParams = match(dp(58));
                rowParams.setMargins(0, 0, 0, dp(8));
                rows.addView(row, rowParams);
            }
            if (rows.getChildCount() == 0) {
                TextView empty = MaiChatTheme.text(
                    this, "没有匹配的联系人", MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY
                );
                empty.setGravity(Gravity.CENTER);
                rows.addView(empty, match(dp(72)));
            }
        };
        filter.addTextChangedListener(new SimpleTextWatcher() {
            @Override
            public void afterTextChanged(Editable editable) { refreshRows.run(); }
        });
        refreshRows.run();

        dialog.setContentView(card);
        allowKeyboardLocation = false;
        dialog.show();
        Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setDimAmount(0.28f);
            window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            window.setLayout(
                (int) (getResources().getDisplayMetrics().widthPixels * 0.88f),
                ViewGroup.LayoutParams.WRAP_CONTENT
            );
        }
    }

    private void confirm(String title, String message, String confirmTitle, Runnable action) {
        Dialog dialog = new Dialog(this);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(20), dp(20), dp(20), dp(18));
        card.setBackground(MaiChatTheme.popup(16, this));
        card.addView(MaiChatTheme.label(this, title, MaiChatTypographyTokens.Role.TITLE, MaiChatTheme.TEXT), match(dp(28)));
        TextView body = MaiChatTheme.text(this, message, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        body.setPadding(0, dp(8), 0, dp(16));
        card.addView(body, matchWrap());
        LinearLayout buttons = new LinearLayout(this);
        Button cancel = secondaryButton("取消");
        Button confirm = primaryButton(confirmTitle);
        confirm.setBackground(MaiChatTheme.rounded(MaiChatTheme.DANGER, 9, this));
        cancel.setOnClickListener(view -> dialog.dismiss());
        confirm.setOnClickListener(view -> {
            dialog.dismiss();
            action.run();
        });
        buttons.addView(cancel, new LinearLayout.LayoutParams(0, dp(42), 1));
        LinearLayout.LayoutParams confirmParams = new LinearLayout.LayoutParams(0, dp(42), 1);
        confirmParams.setMargins(dp(10), 0, 0, 0);
        buttons.addView(confirm, confirmParams);
        card.addView(buttons, match(dp(42)));
        dialog.setContentView(card);
        allowKeyboardLocation = false;
        dialog.show();
        Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setDimAmount(0.28f);
            window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            window.setLayout((int) (getResources().getDisplayMetrics().widthPixels * 0.86f),
                    ViewGroup.LayoutParams.WRAP_CONTENT);
        }
    }

    private View statusDot() {
        View dot = new View(this);
        int color;
        switch (session.connectionState()) {
            case CONNECTED: color = MaiChatTheme.SUCCESS; break;
            case CONNECTING: color = MaiChatTheme.DANGER; break;
            case FAILED: color = MaiChatTheme.DANGER; break;
            case DISCONNECTED:
            default: color = MaiChatTheme.SECONDARY; break;
        }
        dot.setBackground(MaiChatTheme.rounded(color, 4, this));
        return dot;
    }

    private String connectionText() {
        switch (session.connectionState()) {
            case CONNECTED: return "已连接";
            case CONNECTING: return "连接中";
            case FAILED: return "连接失败";
            case DISCONNECTED:
            default: return "未连接";
        }
    }

    private View avatar(RemoteIMContact contact, boolean outgoing, int sizeDp) {
        FrameLayout frame = new FrameLayout(this);
        byte[] accountBytes = contact.userId().getBytes(StandardCharsets.UTF_8);
        int avatarHash = 0x811c9dc5;
        for (byte accountByte : accountBytes)
            avatarHash = (avatarHash ^ (accountByte & 0xff)) * 0x01000193;
        ImageView fallback = new ImageView(this);
        fallback.setImageBitmap(DefaultAvatarAtlas.portrait(
            this, Integer.remainderUnsigned(avatarHash, 26)));
        fallback.setScaleType(ImageView.ScaleType.CENTER_CROP);
        fallback.setBackground(MaiChatTheme.rounded(Color.TRANSPARENT, 10, this));
        fallback.setClipToOutline(true);
        frame.addView(fallback, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT
        ));
        if (!contact.avatarUrl().isEmpty()
                && session.connectionState() == RemoteIMClient.ConnectionState.CONNECTED) {
            ImageView image = new ImageView(this);
            image.setScaleType(ImageView.ScaleType.CENTER_CROP);
            image.setBackground(MaiChatTheme.rounded(Color.TRANSPARENT, 10, this));
            image.setClipToOutline(true);
            frame.addView(image, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            ));
            AvatarImageLoader.load(contact.avatarUrl(), image);
        }
        if (session.presenceStatus(contact.userId()) == RemoteIMClient.PresenceStatus.ONLINE) {
            View dot = new View(this);
            dot.setBackground(MaiChatTheme.bordered(MaiChatTheme.SUCCESS, Color.WHITE, 6, this));
            FrameLayout.LayoutParams dotParams =
                    new FrameLayout.LayoutParams(dp(11), dp(11), Gravity.BOTTOM | Gravity.END);
            dotParams.rightMargin = -dp(1);
            dotParams.bottomMargin = -dp(1);
            frame.addView(dot, dotParams);
        }
        return frame;
    }

    private TextView presenceBadge(String userId) {
        RemoteIMClient.PresenceStatus status = session.presenceStatus(userId);
        String text = status == RemoteIMClient.PresenceStatus.ONLINE
            ? "在线"
            : status == RemoteIMClient.PresenceStatus.OFFLINE ? "离线" : "";
        TextView badge = MaiChatTheme.label(
            this,
            text, MaiChatTypographyTokens.Role.METADATA,
            status == RemoteIMClient.PresenceStatus.ONLINE ? MaiChatTheme.SUCCESS : MaiChatTheme.SECONDARY
        );
        badge.setGravity(Gravity.CENTER);
        badge.setPadding(dp(7), 0, dp(7), 0);
        badge.setBackground(MaiChatTheme.rounded(
            status == RemoteIMClient.PresenceStatus.ONLINE
                ? MaiChatTheme.ACCENT_SOFT
                : MaiChatTheme.PAGE,
            10,
            this
        ));
        return badge;
    }

    private TextView unreadBadge(int count) {
        TextView badge = MaiChatTheme.label(this, count > 99 ? "99+" : String.valueOf(count), MaiChatTypographyTokens.Role.METADATA, MaiChatTheme.ON_ACCENT);
        badge.setGravity(Gravity.CENTER);
        badge.setMinWidth(dp(18));
        badge.setMinHeight(dp(18));
        badge.setPadding(dp(5), 0, dp(5), 0);
        badge.setBackground(MaiChatTheme.rounded(MaiChatTheme.DANGER, 9, this));
        return badge;
    }

    private View emptyState(String symbol, String title, String detail) {
        LinearLayout empty = new LinearLayout(this);
        empty.setOrientation(LinearLayout.VERTICAL);
        empty.setGravity(Gravity.CENTER);
        TextView icon = MaiChatTheme.text(this, symbol, MaiChatTypographyTokens.Role.HERO, MaiChatTheme.SECONDARY);
        icon.setGravity(Gravity.CENTER);
        empty.addView(icon, new LinearLayout.LayoutParams(dp(48), dp(48)));
        TextView heading = MaiChatTheme.label(this, title, MaiChatTypographyTokens.Role.BODY, MaiChatTheme.TEXT);
        heading.setGravity(Gravity.CENTER);
        empty.addView(heading, match(dp(30)));
        TextView body = MaiChatTheme.text(this, detail, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.SECONDARY);
        body.setGravity(Gravity.CENTER);
        empty.addView(body, match(dp(28)));
        return empty;
    }

    private Button primaryButton(String title) {
        Button button = MaiChatTypography.button(this);
        button.setText(title);
        MaiChatTypography.apply(button, MaiChatTypographyTokens.Role.DETAIL);
        button.setTextColor(MaiChatTheme.ON_ACCENT);
        button.setAllCaps(false);
        button.setGravity(Gravity.CENTER);
        button.setPadding(dp(12), 0, dp(12), 0);
        button.setBackground(MaiChatTheme.rounded(MaiChatTheme.ACCENT, 10, this));
        return button;
    }

    private Button secondaryButton(String title) {
        Button button = MaiChatTypography.button(this);
        button.setText(title);
        MaiChatTypography.apply(button, MaiChatTypographyTokens.Role.DETAIL);
        button.setTextColor(MaiChatTheme.TEXT);
        button.setAllCaps(false);
        button.setGravity(Gravity.CENTER);
        button.setPadding(dp(12), 0, dp(12), 0);
        button.setBackground(MaiChatTheme.bordered(MaiChatTheme.PAGE, MaiChatTheme.BORDER, 9, this));
        return button;
    }

    private TextView iconButton(String title, float textSize, int color) {
        TextView view = MaiChatTheme.symbol(this, title, textSize, color);
        view.setGravity(Gravity.CENTER);
        view.setClickable(true);
        view.setFocusable(true);
        return view;
    }

    private View symbolButton(
        MaiChatSymbolView.Symbol symbol,
        int color,
        int iconSizeDp,
        int backgroundColor,
        int cornerRadiusDp
    ) {
        return chatChrome.symbolButton(symbol, color, iconSizeDp, backgroundColor, cornerRadiusDp);
    }

    private TextView remoteControlButton(String title, boolean selected) {
        TextView button = iconButton(title, 19, Color.WHITE);
        button.setBackground(MaiChatTheme.bordered(
            selected ? Color.argb(220, 82, 82, 82) : Color.argb(130, 38, 38, 38),
            Color.argb(90, 255, 255, 255),
            10,
            this
        ));
        return button;
    }

    private TextView popupTextButton(String title) {
        TextView view = MaiChatTheme.text(this, title, MaiChatTypographyTokens.Role.DETAIL, MaiChatTheme.TEXT);
        view.setGravity(Gravity.CENTER);
        view.setBackground(MaiChatTheme.rounded(MaiChatTheme.PAGE, 9, this));
        return view;
    }

    private LinearLayout.LayoutParams sectionParams() {
        LinearLayout.LayoutParams params = matchWrap();
        params.setMargins(0, dp(16), 0, 0);
        return params;
    }

    private RemoteIMContact contact(String userId) {
        for (RemoteIMContact contact : session.chatState().contacts()) {
            if (contact.userId().equals(userId)) return contact;
        }
        return null;
    }

    public RemoteIMMessage latestMessage(String userId) {
        return session.latestMessageWith(userId);
    }

    private String statusText(RemoteIMMessage.Status status) {
        switch (status) {
            case PENDING: return "发送中";
            case SENT: return "已发送";
            case RECEIVED: return "已接收";
            case FAILED:
            default: return "发送失败";
        }
    }

    private int statusColor(RemoteIMMessage.Status status) {
        if (status == RemoteIMMessage.Status.FAILED) return MaiChatTheme.DANGER;
        if (status == RemoteIMMessage.Status.SENT) return MaiChatTheme.MESSAGE_SENT;
        return MaiChatTheme.SECONDARY;
    }

    private String fileSubtitle(RemoteIMFileAttachment attachment) {
        if (RemoteIMGitDiffDisplayPolicy.isGitDiff(attachment)) return "代码 Diff · 点击查看";
        if (attachment.mimeType().contains("html")) return "HTML 文件，点击预览";
        if (attachment.mimeType().contains("markdown") || attachment.fileName().endsWith(".md")) {
            return "Markdown 文件，点击预览";
        }
        return "点击使用系统应用预览";
    }

    private String fullMessageText(RemoteIMMessage message) {
        String type = message.imageAttachment() != null
            ? "图片"
            : message.voiceAttachment() != null
                ? "语音"
                : message.videoAttachment() != null
                    ? "视频"
                    : message.fileAttachment() != null ? "文件" : "文本";
        return "发送人：" + message.fromUserId() + "\n"
            + "接收人：" + message.toUserId() + "\n"
            + "时间：" + new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.CHINA)
                .format(new Date(message.createdAtMillis())) + "\n"
            + "方向：" + (message.direction() == RemoteIMMessage.Direction.OUTGOING ? "发出" : "收到") + "\n"
            + "状态：" + statusText(message.status()) + "\n"
            + "类型：" + type + "\n"
            + "内容：\n" + message.text();
    }

    private String timestamp(long millis) {
        Date date = new Date(millis);
        java.util.Calendar now = java.util.Calendar.getInstance();
        java.util.Calendar value = java.util.Calendar.getInstance();
        value.setTime(date);
        if (sameDay(now, value)) return new SimpleDateFormat("HH:mm", Locale.CHINA).format(date);
        now.add(java.util.Calendar.DAY_OF_YEAR, -1);
        if (sameDay(now, value)) return "昨天 " + new SimpleDateFormat("HH:mm", Locale.CHINA).format(date);
        return new SimpleDateFormat("M 月 d 日 HH:mm", Locale.CHINA).format(date);
    }

    private boolean sameDay(java.util.Calendar left, java.util.Calendar right) {
        return left.get(java.util.Calendar.ERA) == right.get(java.util.Calendar.ERA)
            && left.get(java.util.Calendar.YEAR) == right.get(java.util.Calendar.YEAR)
            && left.get(java.util.Calendar.DAY_OF_YEAR) == right.get(java.util.Calendar.DAY_OF_YEAR);
    }

    private void copyToClipboard(String value) {
        ClipboardManager manager = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        manager.setPrimaryClip(ClipData.newPlainText("MaiChat message", value));
        toast("已复制");
    }

    public JSONObject exportDiagnosticsForAgent() throws Exception {
        if (android.os.Looper.myLooper() == android.os.Looper.getMainLooper())
            throw new IllegalStateException("排障日志不能在 UI 线程导出");
        if (diagnostics == null || destroyed)
            throw new IllegalStateException("排障日志暂不可用");
        File report = AIAssistantController.shared(this).workspaceDiagnosticOutputForHost();
        String header = "MaiChat Android\nversion=" + BuildConfig.VERSION_NAME
            + "\naccount=" + maskedAccount(session.settings().loginUserId())
            + "\nconnection=" + connectionText()
            + "\ncontacts=" + session.chatState().contacts().size()
            + "\nmessages_in_memory=" + session.chatState().messages().size() + "\n";
        CountDownLatch finished = new CountDownLatch(1);
        java.util.concurrent.atomic.AtomicBoolean failed =
            new java.util.concurrent.atomic.AtomicBoolean();
        diagnostics.export(report, header, file -> finished.countDown(), () -> {
            failed.set(true);
            finished.countDown();
        });
        if (!finished.await(30, TimeUnit.SECONDS) || failed.get()
            || !report.isFile() || report.length() < header.getBytes(StandardCharsets.UTF_8).length
            || report.length() > 20L * 1024 * 1024) {
            report.delete();
            throw new IOException("排障日志导出失败");
        }
        // 工具结果不包含日志正文，只提供 AI 会话卡片所需的工作区文件名。
        return new JSONObject().put("path", report.getName())
            .put("mime_type", "text/plain").put("bytes", report.length());
    }

    private String maskedAccount(String value) {
        if (value == null || value.isEmpty()) return "none";
        if (value.length() <= 4) return "***";
        return value.substring(0, 2) + "***" + value.substring(value.length() - 2);
    }

    private String readTextFile(String path) {
        try (InputStream input = new FileInputStream(path)) {
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            byte[] buffer = new byte[8192];
            int count;
            while ((count = input.read(buffer)) >= 0) output.write(buffer, 0, count);
            return output.toString(StandardCharsets.UTF_8.name());
        } catch (IOException error) {
            return "文件暂不可预览";
        }
    }

    private void copy(InputStream input, File target) throws IOException {
        if (input == null) throw new IOException("input unavailable");
        try (FileOutputStream output = new FileOutputStream(target)) {
            byte[] buffer = new byte[8192];
            int count;
            while ((count = input.read(buffer)) >= 0) output.write(buffer, 0, count);
        }
    }

    private void hideKeyboard() {
        closeIMAttachmentPanel();
        View focus = getCurrentFocus();
        if (focus == null) return;
        ((InputMethodManager) getSystemService(INPUT_METHOD_SERVICE))
            .hideSoftInputFromWindow(focus.getWindowToken(), 0);
        focus.clearFocus();
    }

    private void toast(String message) {
        Toast.makeText(this, message, Toast.LENGTH_SHORT).show();
    }

    private int dp(float value) {
        return MaiChatTheme.dp(this, value);
    }

    private LinearLayout.LayoutParams match(int height) {
        return new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, height);
    }

    private LinearLayout.LayoutParams matchWrap() {
        return new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        );
    }

    private LinearLayout.LayoutParams matchMatch() {
        return new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT
        );
    }

    private LinearLayout.LayoutParams wrapWrap() {
        return new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT,
            ViewGroup.LayoutParams.WRAP_CONTENT
        );
    }

    private LinearLayout.LayoutParams weightMatch() {
        return new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1);
    }

    private abstract static class SimpleTextWatcher implements TextWatcher {
        @Override
        public void beforeTextChanged(CharSequence value, int start, int count, int after) {
        }

        @Override
        public void onTextChanged(CharSequence value, int start, int before, int count) {
        }
    }
}
