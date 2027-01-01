// 文件作用：Android IM 身份、消息同步与本地历史。
// RemoteIMSessionController 负责流程编排、异步回调和状态转换，本文件给出其实现。
// 主要入口：enqueueIO、switchAccount、persistContact、updateHumanTyping。
package com.kongshang.maichat;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.json.JSONArray;
import org.json.JSONObject;

public final class RemoteIMSessionController {
    static final String FALLBACK_OWNER_USER_ID = "android-user";
    static final String DEFAULT_CONTACT_USER_ID = "mac-office";
    private static final long SESSION_CHECK_INTERVAL_MS = 30_000L;
    static final long AVATAR_SDK_TIMEOUT_MS = 60_000L;

    public interface Listener {
        void onStateChanged();
        void onError(String message);
        default void onActivityChanged(String peerId) { }
        default void onGroupArrival(RemoteIMGroupMessage message) { }

        default void onNewIncomingMessage(
            RemoteIMMessage message,
            boolean conversationVisible
        ) {
        }
    }

    public interface BroadcastCompletion {
        void onFinished(int total, List<String> failedUserIds);
    }

    public interface AccountCompletion {
        void onFinished(String error);
    }

    /** 只有公开资料；accountId 是 MaiChat 账号 ID，imUserId 是独立的 IM 身份。 */
    public static final class CurrentAccount {
        public final boolean loggedIn;
        public final String accountId, imUserId, nickname, phoneMasked, avatarUrl;

        public CurrentAccount(boolean loggedIn, String accountId, String imUserId,
                       String nickname, String phoneMasked, String avatarUrl) {
            this.loggedIn = loggedIn;
            this.accountId = accountId;
            this.imUserId = imUserId;
            this.nickname = nickname;
            this.phoneMasked = phoneMasked;
            this.avatarUrl = avatarUrl;
        }

        public static CurrentAccount loggedOut() {
            return new CurrentAccount(false, null, null, null, null, null);
        }
    }

    public interface AccountProfileCompletion {
        void onFinished(CurrentAccount profile, String error);
    }

    public interface AvatarCompletion {
        void onFinished(String avatarUrl, String error);
    }

    public interface AccountTask { void cancel(); }

    public interface MessageHistoryCompletion {
        void onFinished(RemoteIMMessageHistory.Page page, String error);
    }

    public interface CodeCompletion {
        void onFinished(String challengeId, String error);
    }

    public interface SocialLoginCompletion {
        void onFinished(MaiChatAuthClient.SocialLoginResult result, String error);
    }

    public interface GroupCreationCompletion {
        void onFinished(RemoteIMGroup group, boolean activated,
                        boolean newlyCreated, String error);
    }

    public interface GroupSendCompletion {
        void onFinished(RemoteIMGroupMessage message, String error);
    }

    public interface GroupHistoryCompletion {
        void onFinished(String error);
    }

    private final LocalSettingsStore settingsStore;
    private final Context appContext;
    private final MaiChatAuthClient authClient;
    private final LocalChatHistoryStore legacyHistoryStore;
    private final AndroidChatHistoryStore historyStore;
    private final AndroidIMIngressWriter ingressWriter;
    private final AndroidRemoteToolEvents toolEvents;
    private final RemoteIMClient client;
    private final IMClients clients;
    private final ClientListener events = new ClientListener();
    private volatile ChatTransport chat;
    private volatile SessionRelay relay;

    SessionRelay relayForFriend(String peer) {
        SessionRelay binding = relay;
        if (binding == null || !binding.live() || peer == null || peer.equals(settings.loginUserId())
                || friendAccountId(peer).isEmpty()) return null;
        return binding;
    }
    private volatile long chatEpoch;
    private StudioChannel studio;

    // Studio follows the same account generation as ordinary IM, not the selected friend.
    StudioChannel studio() {
        if (destroyed || !productionMode || requiresLogin() || accountId().isEmpty()) return null;
        if (studio != null && !studio.current()) closeStudio();
        if (studio == null) {
            String account = accountId();
            long generation = authClient.accountSessionGeneration();
            studio = new StudioChannel(authClient.studioPhone(account, generation), account, settings.loginUserId(),
                () -> generation == authClient.accountSessionGeneration() && account.equals(authClient.accountId()),
                client::sendStudio, appContext.getCacheDir(), appContext.getNoBackupFilesDir(), ioExecutor,
                clients.studioPolicy(), clients::studio);
        }
        // The shared connection can become available after inbox startup.
        studio.bindDirectory(AIAssistantController.desktopConnection(settings.loginUserId(),
            authClient.accountSessionGeneration()));
        return studio;
    }

    private void closeStudio() {
        if (studio != null) studio.close();
        studio = null;
    }
    private final RemoteIMGroupCreationCoordinator groupCreation;
    private final RemoteDesktopController remoteDesktop;
    private final Listener listener;
    private final Handler mainHandler;
    private final Map<String, Integer> unreadByUserId = new HashMap<>();
    private final Map<String, RemoteIMClient.PresenceStatus> presenceByUserId = new HashMap<>();
    private final Map<String, Boolean> hasEarlierByUserId = new HashMap<>();
    private final Map<String, Long> oldestLoadedCreatedAtByUserId = new HashMap<>();
    private final Map<String, String> oldestLoadedMessageIdByUserId = new HashMap<>();
    private final RemoteIMSelfProfileState selfProfileState = new RemoteIMSelfProfileState();
    private final boolean productionMode;

    private volatile RemoteIMSettings settings;
    private volatile MaiChatAuthClient.Credential imCredential;
    private volatile String knownToolScope = "";
    private volatile ChatState chatState;
    private volatile boolean destroyed;
    // 密码等账号绑定写入也会在 worker 开始前检查代际，切号必须对该线程立即可见。
    private volatile int accountGeneration;
    private volatile MaiChatAcceptedAccountCleanup.Pending acceptedAccountDeletion;
    private final java.util.Set<AccountRequest> accountRequests = new java.util.HashSet<>();
    private final java.util.Set<MessageHistoryRequest> messageHistoryRequests = new java.util.HashSet<>();
    // 历史查询不能排在网络、上传或媒体任务后；队列有界，每次请求同时限制排队和 SQL 时间。
    private static final long MESSAGE_HISTORY_TIMEOUT_MS = 5_000L;
    private static final java.util.concurrent.ScheduledThreadPoolExecutor MESSAGE_HISTORY_TIMEOUTS =
        createMessageHistoryTimeouts();

    private static java.util.concurrent.ScheduledThreadPoolExecutor createMessageHistoryTimeouts() {
        // 全进程只保留一个独立时钟；主线程繁忙时仍能取消 SQLite 和清除排队任务。
        java.util.concurrent.ScheduledThreadPoolExecutor timers = new java.util.concurrent.ScheduledThreadPoolExecutor(1,
            action -> { Thread thread = new Thread(action, "MaiChat-HistoryTimeout"); thread.setDaemon(true); return thread; });
        timers.setRemoveOnCancelPolicy(true);
        return timers;
    }

    private final java.util.concurrent.ThreadPoolExecutor messageHistoryExecutor =
        new java.util.concurrent.ThreadPoolExecutor(1, 1, 0L, java.util.concurrent.TimeUnit.MILLISECONDS,
            new java.util.concurrent.ArrayBlockingQueue<>(8));
    // 由主线程保留到 SDK 回执或超时；上传 worker 返回不代表头像资料写入已经结束。
    private AccountRequest avatarRequest;
    private volatile String selfAvatarUrl;
    interface AvatarUploadOperation {
        String upload(File source, String accountId, long authGeneration,
                      java.util.function.BooleanSupplier current,
                      java.util.function.Consumer<MaiAccountAvatar.Scope> uploadScope) throws Exception;
    }
    private AvatarUploadOperation avatarUploadOperation = this::prepareAndUploadAvatar;
    private final Map<String, RemoteIMVideoAttachment> pendingVideoMedia = new java.util.LinkedHashMap<>();
    private int mediaRevision;
    public int mediaRevision() { return mediaRevision; }
    private boolean restoringAccount;
    private final java.util.concurrent.ExecutorService ioExecutor =
            java.util.concurrent.Executors.newSingleThreadExecutor();
    private final java.util.Set<String> loadingPeers = new java.util.HashSet<>();
    private final Map<String, Integer> pageRequests = new HashMap<>();
    // A queued read can be revoked without waiting for the shared IO worker.
    // Only main publishes pages; workers consult the token before touching SQL.
    private final Map<String, java.util.concurrent.atomic.AtomicBoolean> conversationPageCancellations =
        new java.util.concurrent.ConcurrentHashMap<>();
    // 工具 writer 在落库前读取同一个撤销代际；主线程清空历史后不能由迟到片段复活。
    private final Map<String, Integer> peerEpochs = new java.util.concurrent.ConcurrentHashMap<>();
    private final java.util.Set<String> acceptedFriendUserIds = java.util.concurrent.ConcurrentHashMap.newKeySet();
    private final java.util.Set<String> pendingFriendSyncUserIds = new java.util.HashSet<>();
    private final Map<String, String> friendAccountByIm = new HashMap<>();
    private final Map<String, String> friendDisplayByIm = new HashMap<>();
    private final Map<String, String> friendRequestIdByIm = new HashMap<>();
    private final Map<String, RemoteIMGroup> groupsById = new java.util.LinkedHashMap<>();
    private final Map<String, List<RemoteIMGroupMessage>> groupMessagesById = new HashMap<>();
    private final Map<String, Integer> unreadByGroupId = new HashMap<>();
    private final Map<String, Boolean> hasEarlierByGroupId = new HashMap<>();
    private final java.util.Set<String> loadingGroupIds = new java.util.HashSet<>();
    private final Map<String, Integer> groupPageRequests = new HashMap<>();
    private final Map<String, java.util.concurrent.atomic.AtomicBoolean> groupPageCancellations =
        new java.util.concurrent.ConcurrentHashMap<>();
    private final Map<String, String> groupSenderNames = new HashMap<>();
    private final java.util.Set<String> requestedGroupSenderNames = new java.util.HashSet<>();
    private final Map<String, List<GroupHistoryCompletion>> groupHistoryWaiters = new HashMap<>();
    private final Map<String, GroupSendCompletion> groupSendWaiters = new HashMap<>();
    private String visibleGroupId = "";
    private int groupMembershipRequest;
    private interface IOAction { void run() throws Exception; }

    private RemoteIMClient.ConnectionState connectionState = RemoteIMClient.ConnectionState.DISCONNECTED;
    private String connectionDetail = "未连接";
    private String visibleConversationUserId = "";
    private Runnable pendingStateNotification;
    private final RemoteIMActivityState activities = new RemoteIMActivityState();
    private Runnable activityExpiry;
    private Runnable typingIdle;
    private String typingPeer = "", typingId = "";
    private long typingSequence, typingLastSent;
    private boolean appForeground;
    private final Runnable sessionValidation = new Runnable() {
        @Override public void run() {
            if (destroyed || !appForeground || requiresLogin() || restoringAccount) return;
            int generation = accountGeneration;
            ioExecutor.execute(() -> {
                try {
                    String previousNickname = authClient.nickname();
                    authClient.validateSession();
                    if (!previousNickname.equals(authClient.nickname()))
                        runOnMain(() -> {
                            if (generation == accountGeneration) notifyStateChanged();
                        });
                } catch (Exception failure) {
                    if (authClient.hasSession()) return;
                    runOnMain(() -> {
                        if (generation != accountGeneration || requiresLogin()) return;
                        switchAccount(RemoteIMSettings.empty());
                        reportError("登录已过期，请重新登录");
                    });
                }
            });
            mainHandler.postDelayed(this, SESSION_CHECK_INTERVAL_MS);
        }
    };


    public RemoteIMSessionController(
        LocalSettingsStore settingsStore,
        LocalChatHistoryStore historyStore
    ) {
        this.settingsStore = settingsStore;
        this.appContext = null;
        this.authClient = null;
        this.legacyHistoryStore = historyStore;
        this.historyStore = null;
        this.ingressWriter = null;
        this.toolEvents = null;
        this.client = null;
        this.clients = IMClients.DEFAULT;
        this.groupCreation = null;
        this.remoteDesktop = null;
        this.listener = null;
        this.mainHandler = null;
        this.productionMode = false;
        settings = loadSettings();
        chatState = loadLegacyChatState();
        ensureDefaultContactIfNeeded();
    }

    public RemoteIMSessionController(Context context, Listener listener) {
        this(context, listener, IMClients.DEFAULT);
    }

    RemoteIMSessionController(Context context, Listener listener, IMClients clients) {
        this.clients = clients;
        Context applicationContext = context.getApplicationContext();
        this.appContext = applicationContext;
        this.settingsStore = new LocalSettingsStore(
            new java.io.File(applicationContext.getFilesDir(), "remote-im-settings/settings.properties")
        );
        this.authClient = MaiChatAuthClient.shared(applicationContext);
        this.legacyHistoryStore = null;
        this.historyStore = new AndroidChatHistoryStore(applicationContext);
        this.ingressWriter = new AndroidIMIngressWriter(this.historyStore, ioExecutor);
        this.toolEvents = new AndroidRemoteToolEvents(this.historyStore);
        this.listener = listener;
        this.mainHandler = new Handler(Looper.getMainLooper());
        this.productionMode = true;
        this.authClient.setSessionTerminationListener(message -> runOnMain(() -> {
            if (!requiresLogin()) switchAccount(RemoteIMSettings.empty());
            reportError(message);
        }));
        this.client = clients.ordinary(applicationContext, events);
        this.chat = ChatTransport.UNAVAILABLE;
        this.groupCreation = new RemoteIMGroupCreationCoordinator((name,members,completion) ->
            createOnRoute(name,members,new RemoteIMClient.GroupCreationCompletion() {
                @Override public void onCreated(RemoteIMGroup group,boolean activated,
                                                 String activationError) {
                    runOnMain(() -> completion.onCreated(group,activated,activationError));
                }
                @Override public void onError(int code,String message) {
                    runOnMain(() -> completion.onError(code,message));
                }
            }));
        // Ordinary chat never carries a desktop invitation or SDP.
        this.remoteDesktop = new AndroidDesktopViewer(appContext, authClient,
            () -> settings.loginUserId(), this::notifyStateChanged);
        settings = RemoteIMSettings.empty();
        chatState = new ChatState(FALLBACK_OWNER_USER_ID);
        restoringAccount = true;
        int generation = ++accountGeneration;
        enqueueIO(() -> {
            List<MaiChatAcceptedAccountCleanup.Pending> pendingDeletions;
            try { pendingDeletions = MaiChatAcceptedAccountCleanup.pending(appContext.getNoBackupFilesDir()); }
            catch (Exception invalidCleanupRecord) { pendingDeletions = Collections.emptyList(); }
            // 已受理账号在恢复登录前离线清 token；另一个账号的设置和认证不能受影响。
            RemoteIMSettings cachedBeforeRestore = loadSettings();
            for (MaiChatAcceptedAccountCleanup.Pending pending : pendingDeletions)
                if (pending.owner.equals(cachedBeforeRestore.loginUserId()) && pending.account.equals(authClient.accountId())) {
                    authClient.discardLocalSession(); settingsStore.save(RemoteIMSettings.empty());
                }
            List<MaiChatAcceptedAccountCleanup.Pending> cleanupAfterPresentation = pendingDeletions;
            // 旧版只存 IM UserID 的设置不能代表已验证手机号；以服务端会话为准。
            RemoteIMSettings restoredSettings = RemoteIMSettings.empty();
            if (authClient.hasSession()) {
                RemoteIMSettings cached = loadSettings();
                try {
                    MaiChatAuthClient.Credential credential = authClient.credential();
                    restoredSettings = new RemoteIMSettings(credential.userId);
                    historyStore.rememberToolScope(credential.userId, toolScope(credential.sdkAppId, credential.userId));
                    if (!restoredSettings.equals(cached)) settingsStore.save(restoredSettings);
                } catch (Exception ignored) {
                    // 断网可显示已验证会话的本地记录，但 IM 连接仍须先领取服务端凭证。
                    if (authClient.hasSession()) restoredSettings = cached;
                }
            }
            RemoteIMSettings accountToRestore = restoredSettings;
            ChatState restored = readProductionChatState(accountToRestore);
            List<RemoteIMGroup> restoredGroups = accountToRestore.requiresLogin()
                ? Collections.emptyList() : historyStore.loadGroups(accountToRestore.loginUserId());
            List<RemoteIMGroupMessage> groupSummaries = accountToRestore.requiresLogin()
                ? Collections.emptyList() : historyStore.loadGroupSummaries(accountToRestore.loginUserId());
            runOnMain(() -> {
                if (generation != accountGeneration) return;
                settings = accountToRestore; chatState = restored; restoringAccount = false;
                restoreGroupCache(restoredGroups, groupSummaries);
                AIAssistantController.configureAccount(accountToRestore.loginUserId());
                notifyStateChanged();
                if (!requiresLogin()) connect();
                scheduleSessionValidation();
                // 大目录和 SQLite 清理排在页面恢复之后，不延迟登录页展示。
                for (MaiChatAcceptedAccountCleanup.Pending pending : cleanupAfterPresentation)
                    ioExecutor.execute(() -> cleanAcceptedAccount(pending, null));
            });
        });
    }

    int accountGeneration() { return accountGeneration; }
    boolean acceptsOutgoing(int generation, String owner, String peer) {
        return !destroyed && !requiresLogin() && generation == accountGeneration
            && chatState.ownerUserId().equals(owner) && contactExists(peer);
    }

    public boolean isRestoringAccount() { return restoringAccount; }
    public boolean isLoadingMessages(String peer) { return loadingPeers.contains(clean(peer)); }

    private void enqueueIO(IOAction action) {
        if (destroyed) return;
        int generation = accountGeneration;
        ioExecutor.execute(() -> {
            try { action.run(); }
            catch (Exception error) {
                runOnMain(() -> {
                    if (generation != accountGeneration) return;
                    restoringAccount = false;
                    reportError("本地数据操作失败：" + error.getMessage());
                    notifyStateChanged();
                });
            }
        });
    }

    // Reconnects preserve the process route. A new login owns a fresh receiver
    // and worker, never the previous account’s pending sends or receipts.
    private void retireChat() {
        invalidateUnreadRefresh();
        endReadVisit();
        ++chatEpoch;
        historyBefore.clear();
        roomConnectionFailed = false;
        SessionRelay previous = relay;
        relay = null;
        if (previous != null) previous.close();
        if (chat != null) chat.stop();
        chat = ChatTransport.UNAVAILABLE;
    }

    private void startChat(String login) {
        if (chat != ChatTransport.UNAVAILABLE) return;
        String account = accountId();
        long generation = authClient.accountSessionGeneration(), epoch = chatEpoch;
        java.util.function.BooleanSupplier current = () -> !destroyed && chatEpoch == epoch
            && generation == authClient.accountSessionGeneration();
        chat = clients.chat(appContext, client, login, authClient.ordinaryMail(account, generation), events, current);
        String transport = ChatStartup.relayTransport();
        if (!transport.isEmpty() && chat != ChatTransport.UNAVAILABLE) {
            relay = new SessionRelay(login, transport, chat, events,
                authClient.sessionRelay(account, generation), current,
                appContext.getSharedPreferences("session_relay_delivery", Context.MODE_PRIVATE),
                acceptedFriendUserIds::contains);
            relay.start();
        }
        chat.start();
    }

    private void switchAccount(RemoteIMSettings next) {
        retireChat();
        closeStudio();
        // Revoke the old input path before replacing its owner, including
        // direct account switches that never pass through the login page.
        if (remoteDesktop != null && remoteDesktop.isActive()) remoteDesktop.stop();
        if (productionMode) AIAssistantController.configureAccount(next.loginUserId());
        resetActivities();
        int generation = ++accountGeneration;
        cancelAccountRequests();
        selfAvatarUrl = null;
        settings = next;
        imCredential = null;
        knownToolScope = "";
        historyStore.setToolScope("");
        acceptedFriendUserIds.clear();
        pendingFriendSyncUserIds.clear();
        friendAccountByIm.clear();
        friendDisplayByIm.clear();
        friendRequestIdByIm.clear();
        chatState = new ChatState(next.requiresLogin() ? FALLBACK_OWNER_USER_ID : next.loginUserId());
        selfProfileState.activate(chatState.ownerUserId(), nickname());
        // 同号重新登录也属于新代际，与公开头像缓存一起清除旧资料。
        selfProfileState.accept(new RemoteIMContact(chatState.ownerUserId(), nickname(), ""));
        unreadByUserId.clear(); presenceByUserId.clear(); hasEarlierByUserId.clear();
        oldestLoadedCreatedAtByUserId.clear(); oldestLoadedMessageIdByUserId.clear();
        for (java.util.concurrent.atomic.AtomicBoolean cancellation : conversationPageCancellations.values())
            cancellation.set(true);
        conversationPageCancellations.clear();
        for (java.util.concurrent.atomic.AtomicBoolean cancellation : groupPageCancellations.values())
            cancellation.set(true);
        groupPageCancellations.clear();
        loadingPeers.clear(); pageRequests.clear(); peerEpochs.clear(); pendingVideoMedia.clear(); mediaRevision++;
        visibleConversationUserId = "";
        visibleGroupId = "";
        groupsById.clear(); groupMessagesById.clear(); unreadByGroupId.clear();
        hasEarlierByGroupId.clear();
        loadingGroupIds.clear(); groupPageRequests.clear();
        groupSenderNames.clear(); requestedGroupSenderNames.clear();
        for (List<GroupHistoryCompletion> waiters : groupHistoryWaiters.values())
            for (GroupHistoryCompletion completion : waiters) completion.onFinished("账号已切换");
        groupHistoryWaiters.clear();
        for (GroupSendCompletion completion : groupSendWaiters.values())
            completion.onFinished(null,"账号已切换");
        groupSendWaiters.clear();
        groupMembershipRequest++;
        if (groupCreation != null) groupCreation.reset();
        restoringAccount = !next.requiresLogin();
        scheduleSessionValidation();
        if (next.requiresLogin()) {
            client.disconnect(new EmptyOperationCompletion());
            connectionState = RemoteIMClient.ConnectionState.DISCONNECTED;
            connectionDetail = "未连接";
        }
        enqueueIO(() -> {
            toolEvents.reset();
            settingsStore.save(next);
            if (next.requiresLogin()) return;
            ChatState restored = readProductionChatState(next);
            List<RemoteIMGroup> restoredGroups = historyStore.loadGroups(next.loginUserId());
            List<RemoteIMGroupMessage> groupSummaries = historyStore.loadGroupSummaries(next.loginUserId());
            runOnMain(() -> {
                if (generation != accountGeneration) return;
                chatState = restored; restoringAccount = false;
                restoreGroupCache(restoredGroups, groupSummaries);
                connect(); notifyStateChanged();
                scheduleSessionValidation();
            });
        });
        notifyStateChanged();
    }

    private void persistContact(RemoteIMContact contact) {
        String owner = chatState.ownerUserId();
        enqueueIO(() -> historyStore.upsertContact(owner, contact));
    }

    public RemoteIMActivitySignal activity(String peerId) { return activities.get(clean(peerId)); }

    public void updateHumanTyping(String peerId, boolean active) {
        if (!productionMode) return;
        String peer = clean(peerId);
        if (!active || !peer.equals(typingPeer)) stopHumanTyping();
        if (!active || peer.isEmpty() || connectionState != RemoteIMClient.ConnectionState.CONNECTED) return;
        long now = android.os.SystemClock.elapsedRealtime();
        if (typingId.isEmpty()) {
            typingId = "typing:" + java.util.UUID.randomUUID();
            typingPeer = peer; typingSequence = 0; typingLastSent = now - 3000;
        }
        if (now - typingLastSent >= 3000) {
            typingLastSent = now;
            chat.sendActivity(peer, new RemoteIMActivitySignal(typingId, ++typingSequence,
                RemoteIMActivitySignal.Kind.HUMAN_TYPING, true, 12000));
        }
        if (typingIdle != null) mainHandler.removeCallbacks(typingIdle);
        typingIdle = this::stopHumanTyping;
        mainHandler.postDelayed(typingIdle, 4000);
    }

    public void stopHumanTyping() {
        if (!productionMode) return;
        if (typingIdle != null) mainHandler.removeCallbacks(typingIdle);
        typingIdle = null;
        if (!typingId.isEmpty() && connectionState == RemoteIMClient.ConnectionState.CONNECTED) {
            chat.sendActivity(typingPeer, new RemoteIMActivitySignal(typingId, ++typingSequence,
                RemoteIMActivitySignal.Kind.HUMAN_TYPING, false, 1000));
        }
        typingId = ""; typingPeer = "";
    }

    private void resetActivities() {
        stopHumanTyping();
        if (activityExpiry != null) mainHandler.removeCallbacks(activityExpiry);
        activityExpiry = null;
        activities.reset();
    }

    private void scheduleActivityExpiry() {
        if (activityExpiry != null) mainHandler.removeCallbacks(activityExpiry);
        long next = activities.nextExpiry();
        if (next == Long.MAX_VALUE) { activityExpiry = null; return; }
        activityExpiry = () -> {
            for (String peer : activities.expire(android.os.SystemClock.elapsedRealtime())) {
                if (listener != null) listener.onActivityChanged(peer);
            }
            scheduleActivityExpiry();
        };
        mainHandler.postDelayed(activityExpiry, Math.max(1, next - android.os.SystemClock.elapsedRealtime()));
    }

    public RemoteIMSettings settings() {
        return settings;
    }

    public String accountId() {
        return productionMode ? authClient.accountId() : settings.loginUserId();
    }

    public String nickname() {
        return productionMode ? authClient.nickname() : "";
    }

    /** 本人身份使用 IM owner；账号昵称优先，头像未取得时由现有头像控件回退。 */
    public RemoteIMContact selfProfile() {
        selfProfileState.activate(chatState.ownerUserId(), nickname());
        return selfProfileState.current();
    }

    /** Picker, crop UI and host tools bind the whole operation to this login generation. */
    public String avatarChangeIdentity() {
        return destroyed || !productionMode || requiresLogin() ? ""
            : accountId() + "|" + accountGeneration + "|" + authClient.accountSessionGeneration()
                + "|" + chatState.ownerUserId();
    }
    public boolean isAvatarChangeIdentityCurrent(String expectedIdentity) {
        return expectedIdentity != null && !expectedIdentity.isEmpty()
            && expectedIdentity.equals(avatarChangeIdentity());
    }
    /** 普通照片选择只适配正式账号事务，和工具共用上传、SDK 确认及并发门禁。 */
    public void uploadSelfAvatar(java.io.File image, String expectedIdentity, AccountCompletion completion) {
        if (mainHandler != null && Looper.myLooper() != Looper.getMainLooper()) {
            mainHandler.post(() -> uploadSelfAvatar(image, expectedIdentity, completion)); return;
        }
        if (!isAvatarChangeIdentityCurrent(expectedIdentity)) {
            runAvatarCompletion(() -> completion.onFinished("登录账号已变化，请重新选择头像")); return;
        }
        setSelfAvatar(image, () -> isAvatarChangeIdentityCurrent(expectedIdentity),
            (url, error) -> runAvatarCompletion(() -> completion.onFinished(error)));
    }
    private void runAvatarCompletion(Runnable action) {
        // 即使 Activity/Session 已销毁也交付清理回调；current 仍阻止资料安装和 SDK 写入。
        if (mainHandler == null || Looper.myLooper() == Looper.getMainLooper()) action.run();
        else mainHandler.post(action);
    }

    private interface AccountFailure { void fail(String message); }

    // 一个请求同时绑定控制器代际、鉴权代际、公开账号和 IM 身份；同账号重登也不复用旧请求。
    private final class AccountRequest implements AccountTask {
        final int generation = accountGeneration;
        final long authGeneration = authClient == null ? -1 : authClient.accountSessionGeneration();
        final String account = accountId();
        final String imUser = settings.loginUserId();
        final java.util.function.BooleanSupplier scope;
        final java.util.function.BooleanSupplier externalCancellation;
        final AccountFailure failure;
        final java.util.concurrent.atomic.AtomicBoolean finished =
            new java.util.concurrent.atomic.AtomicBoolean();
        private MaiAccountAvatar.Scope upload;
        private volatile boolean cancellationRequested;
        private volatile boolean sdkWriteStarted;
        private Runnable sdkTimeout;

        AccountRequest(java.util.function.BooleanSupplier scope, AccountFailure failure) {
            this(scope, () -> false, failure);
        }

        AccountRequest(java.util.function.BooleanSupplier scope,
                       java.util.function.BooleanSupplier externalCancellation, AccountFailure failure) {
            this.scope = scope;
            this.externalCancellation = externalCancellation;
            this.failure = failure;
        }

        boolean isCurrent() {
            return !finished.get() && !cancellationRequested &&
                !externalCancellation.getAsBoolean() && identityIsCurrent();
        }

        boolean identityIsCurrent() {
            return accountIdentityIsCurrent() && scope.getAsBoolean();
        }

        boolean accountIdentityIsCurrent() {
            return !destroyed && productionMode && !requiresLogin() &&
                generation == accountGeneration && authGeneration == authClient.accountSessionGeneration() &&
                !account.isEmpty() && account.equals(accountId()) &&
                imUser.equals(settings.loginUserId());
        }

        synchronized void attach(MaiAccountAvatar.Scope value) {
            upload = value;
            if (value != null && finished.get()) value.cancel();
        }

        void succeed(Runnable completion) {
            runOnMain(() -> {
                boolean current = isCurrent();
                if (!finished.compareAndSet(false, true)) return;
                accountRequests.remove(this);
                if (!sdkWriteStarted) releaseAvatarRequest(this);
                if (current) completion.run();
                else failure.fail("登录账号或工作区已变化，请重新操作");
            });
        }

        void reject(String message) {
            runOnMain(() -> cancelOnMain(message, true));
        }

        void cancelOnMain(String message) {
            cancelOnMain(message, true);
        }

        void cancelOnMain(String message, boolean identityChangedOrFailed) {
            cancellationRequested = true;
            // IM 写入一旦发送就无法撤回；普通停止等 SDK 回执，不能把已更新的头像报成未更新。
            if (!identityChangedOrFailed && sdkWriteStarted && !finished.get()) return;
            if (!finished.compareAndSet(false, true)) return;
            synchronized (this) { if (upload != null) upload.cancel(); }
            accountRequests.remove(this);
            if (!sdkWriteStarted) releaseAvatarRequest(this);
            failure.fail(message);
        }

        void sdkSending() {
            sdkWriteStarted = true;
            runOnMain(() -> {
                if (avatarRequest != this) return;
                sdkTimeout = () -> {
                    releaseAvatarRequest(this);
                    cancelOnMain("IM 头像更新回执超时，请先查询当前头像再操作", true);
                };
                mainHandler.postDelayed(sdkTimeout, AVATAR_SDK_TIMEOUT_MS);
            });
        }

        void rejectSdk(String message) {
            runOnMain(() -> {
                releaseAvatarRequest(this);
                cancelOnMain(message, true);
            });
        }

        void confirmAvatar(Runnable completion) {
            runOnMain(() -> {
                releaseAvatarRequest(this);
                boolean current = accountIdentityIsCurrent();
                if (!finished.compareAndSet(false, true)) return;
                accountRequests.remove(this);
                if (current) completion.run();
                else failure.fail("登录账号或工作区已变化，请重新操作");
            });
        }

        @Override public void cancel() {
            cancellationRequested = true;
            synchronized (this) { if (upload != null) upload.cancel(); }
            runOnMain(() -> cancelOnMain("账号资料操作已取消", false));
        }
    }

    private void cancelAccountRequests() {
        for (AccountRequest request : new ArrayList<>(accountRequests))
            request.cancelOnMain("登录账号已变化，请重新操作");
        for (MessageHistoryRequest request : new ArrayList<>(messageHistoryRequests))
            request.reject("登录账号已变化，请重新操作");
    }

    /** 普通业务与 Agent 共用：主线程捕获账号，独立 worker 查询，主线程校验后交付。 */
    public AccountTask queryPersistedMessages(RemoteIMMessageHistory.Query query,
            MessageHistoryCompletion completion) {
        return queryPersistedMessages(query, () -> true, completion);
    }

    public AccountTask queryPersistedMessages(RemoteIMMessageHistory.Query query,
            java.util.function.BooleanSupplier scope, MessageHistoryCompletion completion) {
        MessageHistoryRequest request = new MessageHistoryRequest(query, scope, completion);
        // 在主线程交接前计时，普通代码调用也不能依靠 Agent 的七秒等待来兜底。
        request.timeoutFuture = MESSAGE_HISTORY_TIMEOUTS.schedule(
            () -> request.reject("本机消息查询超时"), MESSAGE_HISTORY_TIMEOUT_MS, java.util.concurrent.TimeUnit.MILLISECONDS);
        runHistoryCompletion(() -> {
            if (request.finished.get()) return;
            if (request.cancellation.isCanceled()) { request.finish(null, "本机消息查询已取消"); return; }
            if (destroyed || requiresLogin() || historyStore == null || !scope.getAsBoolean()) {
                request.finish(null, "本机消息数据库或登录账号不可用"); return;
            }
            request.owner = settings.loginUserId();
            request.loginScope = messageHistoryLoginScope();
            messageHistoryRequests.add(request);
            long remaining = request.deadline - android.os.SystemClock.uptimeMillis();
            if (remaining <= 0) { request.reject("本机消息查询超时"); return; }
            try {
                request.future = messageHistoryExecutor.submit(() -> {
                    if (!request.current()) { request.reject("登录账号已变化或查询已取消"); return; }
                    try {
                        RemoteIMMessageHistory.Page page = historyStore.queryMessages(request.owner,
                            request.loginScope, query, request.cancellation);
                        runHistoryCompletion(() -> request.finish(page, null));
                    } catch (IllegalArgumentException invalid) {
                        request.reject("消息筛选或分页游标无效");
                    } catch (android.os.OperationCanceledException canceled) {
                        request.reject("本机消息查询已取消");
                    } catch (Exception failure) {
                        // 数据库异常不能成为成功的空结果，也不能把 SQL/消息内容写入日志。
                        request.reject("本机消息数据库查询失败");
                    }
                });
            } catch (java.util.concurrent.RejectedExecutionException busy) {
                request.reject("本机消息查询繁忙，请稍后重试");
            }
        });
        return request;
    }

    private String messageHistoryLoginScope() {
        return accountGeneration + ":" + (authClient == null ? -1 : authClient.accountSessionGeneration());
    }

    /** 保留页面供普通业务使用时也可检查账号；不读取可变的聊天窗口或联系人缓存。 */
    public boolean isMessageHistoryCurrent(RemoteIMMessageHistory.Page page) {
        return page != null && !destroyed && !requiresLogin() && page.owner.equals(settings.loginUserId())
            && page.loginScope.equals(messageHistoryLoginScope()) && historyStore != null
            && historyStore.isMessageHistoryCurrent(page);
    }

    private void runHistoryCompletion(Runnable completion) {
        // 销毁和取消仍须结束等待者；runOnMain 的 destroyed 丢弃规则不适用于只读查询清理。
        if (mainHandler == null || Looper.myLooper() == Looper.getMainLooper()) completion.run();
        else mainHandler.post(completion);
    }

    private final class MessageHistoryRequest implements AccountTask {
        final android.os.CancellationSignal cancellation = new android.os.CancellationSignal();
        final java.util.concurrent.atomic.AtomicBoolean finished = new java.util.concurrent.atomic.AtomicBoolean();
        final java.util.function.BooleanSupplier scope;
        final MessageHistoryCompletion completion;
        final long deadline = android.os.SystemClock.uptimeMillis() + MESSAGE_HISTORY_TIMEOUT_MS;
        volatile java.util.concurrent.ScheduledFuture<?> timeoutFuture;
        volatile java.util.concurrent.Future<?> future;
        volatile String owner, loginScope;

        MessageHistoryRequest(RemoteIMMessageHistory.Query query,
                java.util.function.BooleanSupplier scope, MessageHistoryCompletion completion) {
            if (query == null || scope == null || completion == null)
                throw new IllegalArgumentException("History query and completion are required");
            this.scope = scope; this.completion = completion;
        }

        boolean current() {
            return !finished.get() && !cancellation.isCanceled() && !destroyed && !requiresLogin()
                && android.os.SystemClock.uptimeMillis() < deadline && scope.getAsBoolean()
                && owner != null && owner.equals(settings.loginUserId())
                && loginScope.equals(messageHistoryLoginScope());
        }

        void finish(RemoteIMMessageHistory.Page page, String error) {
            if (error == null && (!current() || !isMessageHistoryCurrent(page)))
                error = "登录账号或数据库已变化，或查询已超时";
            if (!finished.compareAndSet(false, true)) return;
            cancelTimeout();
            messageHistoryRequests.remove(this);
            completion.onFinished(error == null ? page : null, error);
        }

        void reject(String error) {
            cancelTimeout();
            cancellation.cancel();
            java.util.concurrent.Future<?> task = future;
            if (task != null) {
                task.cancel(true);
                if (task instanceof Runnable) messageHistoryExecutor.remove((Runnable) task);
            }
            runHistoryCompletion(() -> finish(null, error));
        }

        void cancelTimeout() {
            java.util.concurrent.ScheduledFuture<?> timer = timeoutFuture;
            if (timer != null) { timer.cancel(false); timeoutFuture = null; }
        }

        @Override public void cancel() { reject("本机消息查询已取消"); }
    }

    private void releaseAvatarRequest(AccountRequest request) {
        if (request.sdkTimeout != null) {
            mainHandler.removeCallbacks(request.sdkTimeout);
            request.sdkTimeout = null;
        }
        if (avatarRequest == request) avatarRequest = null;
    }

    public AccountTask getCurrentAccount(AccountProfileCompletion completion) {
        return getCurrentAccount(() -> true, completion);
    }

    /** 普通资料入口与 Agent 共用；只读当前公开缓存，不发鉴权或 IM SDK 查询。
     * 账号验证和 IM 本人资料监听按原流程刷新缓存，离线时仍可读取上次同步结果。
     */
    public AccountTask getCurrentAccount(java.util.function.BooleanSupplier scope,
                                          AccountProfileCompletion completion) {
        if (destroyed) {
            completion.onFinished(null, "账号会话已关闭"); return () -> { };
        }
        if (requiresLogin()) {
            completion.onFinished(CurrentAccount.loggedOut(), null); return () -> { };
        }
        if (!productionMode) {
            completion.onFinished(new CurrentAccount(true, accountId(), settings.loginUserId(),
                null, null, null), null);
            return () -> { };
        }
        AccountRequest request = new AccountRequest(scope,
            error -> completion.onFinished(null, error));
        runOnMain(() -> {
            if (!request.isCurrent()) {
                request.cancelOnMain("登录账号或工作区已变化，请重新操作"); return;
            }
            accountRequests.add(request);
            try {
                MaiChatAuthClient.AccountProfile profile = authClient.currentAccountProfile(
                    request.account, request.authGeneration);
                // 升级前的公开缓存没有 IM 字段；本机会话已经绑定的 IM ID 可补足该字段，
                // 但缓存明确属于其他 IM 身份时必须拒绝，不能把两份账号资料拼在一起。
                if (!profile.imUserId.isEmpty() && !request.imUser.equals(profile.imUserId))
                    throw new IOException("IM 身份不一致");
                String avatar = selfAvatarUrl;
                request.succeed(() -> completion.onFinished(new CurrentAccount(true,
                    profile.accountId, request.imUser, profile.nickname, profile.phoneMasked,
                    avatar == null || avatar.isEmpty() ? null : avatar), null));
            } catch (Exception failure) {
                request.reject("当前账号资料缓存不可用，请检查登录状态");
            }
        });
        return request;
    }

    public AccountTask setSelfAvatar(File source, AvatarCompletion completion) {
        return setSelfAvatar(source, () -> true, completion);
    }

    /** 图片准备、共享上传和 SDK 写入共用这一条路径；成功意味着 SDK 已确认 faceURL。 */
    public AccountTask setSelfAvatar(File source, java.util.function.BooleanSupplier scope,
                                      AvatarCompletion completion) {
        return setSelfAvatar(source, scope, () -> false, completion);
    }

    public AccountTask setSelfAvatar(File source, java.util.function.BooleanSupplier scope,
                                      java.util.function.BooleanSupplier canceled,
                                      AvatarCompletion completion) {
        if (destroyed || !productionMode || requiresLogin()) {
            completion.onFinished(null, "请先登录 MaiChat 账号"); return () -> { };
        }
        AccountRequest request = new AccountRequest(scope, canceled,
            error -> completion.onFinished(null, error));
        runOnMain(() -> {
            if (!request.isCurrent() || !profileReady(request.imUser)) {
                request.cancelOnMain("请等待当前账号 IM 登录后再更新头像"); return;
            }
            if (avatarRequest != null) {
                request.cancelOnMain("已有头像修改正在处理中，请等待回执后再操作"); return;
            }
            avatarRequest = request;
            accountRequests.add(request);
            ioExecutor.execute(() -> {
                try {
                    if (!request.isCurrent()) throw new IOException("账号已变化");
                    String avatar = avatarUploadOperation.upload(source, request.account,
                        request.authGeneration,
                        () -> request.isCurrent() && profileReady(request.imUser), request::attach);
                    if (!request.isCurrent() || !profileReady(request.imUser))
                        throw new IOException("账号已变化");
                    String confirmedUrl = avatar;
                setAvatarOnRoute(request, avatar,
                        new RemoteIMClient.OperationCompletion() {
                            @Override public void onSuccess() {
                                request.confirmAvatar(() -> {
                                    installSelfProfile(request.imUser, selfProfile().displayName(), confirmedUrl);
                                    notifyStateChanged();
                                    completion.onFinished(confirmedUrl, null);
                                });
                            }
                            @Override public void onError(int code, String message) {
                                request.rejectSdk("IM 尚未确认头像更新，请检查登录和网络");
                            }
                        });
                } catch (Exception | LinkageError failure) {
                    // 不转发签名 URL、鉴权响应或底层 HTTP 异常文本到 Agent。
                    request.reject("头像尚未更新，请检查图片、登录状态和网络后重试");
                }
            });
        });
        return request;
    }

    // 正式传输仍只走图片准备和共享 C ABI；独立边界允许测试控制上传完成与 SDK 回执的次序。
    private String prepareAndUploadAvatar(File source, String accountId, long authGeneration,
            java.util.function.BooleanSupplier current,
            java.util.function.Consumer<MaiAccountAvatar.Scope> uploadScope) throws Exception {
        if (!current.getAsBoolean()) throw new IOException("账号已变化");
        byte[] jpeg = MaiAccountAvatar.prepare(source);
        if (!current.getAsBoolean()) throw new IOException("账号已变化");
        MaiChatAuthClient.MediaServiceAccess access = authClient.avatarServiceAccess(accountId, authGeneration);
        try (MaiAccountAvatar.Scope upload = new MaiAccountAvatar.Scope()) {
            uploadScope.accept(upload);
            try {
                if (!current.getAsBoolean()) throw new IOException("账号已变化");
                return MaiAccountAvatar.upload(access, accountId, jpeg, upload);
            } finally { uploadScope.accept(null); }
        }
    }

    private void installSelfProfile(String owner, String displayName, String avatarUrl) {
        selfAvatarUrl = avatarUrl;
        selfProfileState.activate(owner, nickname());
        selfProfileState.accept(new RemoteIMContact(owner, displayName, avatarUrl));
        if (connectionState == RemoteIMClient.ConnectionState.CONNECTED)
            AvatarImageLoader.prefetch(avatarUrl);
    }

    /** 安全表单绑定账号和本次登录代际；同账号重新登录也不得沿用旧密码页。 */
    public String passwordChangeIdentity() {
        return !productionMode || requiresLogin() ? "" : accountId() + "|" + accountGeneration;
    }

    public void setAccountPassword(String password, String expectedIdentity, AccountCompletion completion) {
        if (!productionMode || requiresLogin() || !passwordChangeIdentity().equals(expectedIdentity)) {
            completion.onFinished("登录账号已变化，请重新打开密码页");
            return;
        }
        final int generation = accountGeneration;
        final String owner = accountId();
        ioExecutor.execute(() -> {
            String error = null;
            try {
                if (generation != accountGeneration)
                    throw new IOException("登录账号已变化，请重新打开密码页");
                authClient.setPassword(password, owner);
            } catch (Exception failure) {
                // 不转发任意异常/请求体，避免密码进入通用错误日志或 Agent 记录。
                error = "请重新登录后再修改密码".equals(failure.getMessage()) ||
                    "登录已过期，请重新登录".equals(failure.getMessage())
                    ? "请重新登录后再修改密码" : "密码修改尚未确认，请检查账号和网络后重试";
            }
            final String result = error;
            runOnMain(() -> {
                if (destroyed || generation != accountGeneration) {
                    completion.onFinished("登录账号已变化，请重新打开密码页");
                    return;
                }
                completion.onFinished(result);
            });
        });
    }

    public void setNickname(String nickname, AccountCompletion completion) {
        if (requiresLogin() || !productionMode) {
            completion.onFinished("请先登录 MaiChat 账号");
            return;
        }
        int generation = accountGeneration;
        ioExecutor.execute(() -> {
            String error = null;
            try { authClient.updateNickname(nickname); }
            catch (Exception failure) { error = failure.getMessage(); }
            String result = error;
            runOnMain(() -> {
                if (generation != accountGeneration || destroyed) return;
                if (result == null) notifyStateChanged();
                else reportError(result);
                completion.onFinished(result);
            });
        });
    }

    public String friendAccountId(String imUserId) {
        return friendAccountByIm.getOrDefault(imUserId, "");
    }

    public boolean isFriendSyncPending(String imUserId) {
        return pendingFriendSyncUserIds.contains(imUserId);
    }

    public List<RemoteIMContact> acceptedFriends() {
        if (!productionMode) return chatState.contacts();
        List<RemoteIMContact> result = new ArrayList<>();
        for (RemoteIMContact contact : chatState.contacts())
            if (acceptedFriendUserIds.contains(contact.userId())) result.add(contact);
        return result;
    }

    private void restoreGroupCache(List<RemoteIMGroup> groups,
                                   List<RemoteIMGroupMessage> summaries) {
        groupsById.clear(); groupMessagesById.clear();
        for (RemoteIMGroup group : groups) groupsById.put(group.groupId(), group);
        for (RemoteIMGroupMessage message : summaries) {
            if (!groupsById.containsKey(message.groupId())) continue;
            if (message.status() == RemoteIMGroupMessage.Status.PENDING) {
                message.updateDelivery("",RemoteIMGroupMessage.Status.FAILED);
                persistGroupMessage(message);
            }
            mergeGroupMessage(message);
        }
    }

    public List<RemoteIMGroup> groups() {
        return new ArrayList<>(groupsById.values());
    }

    public RemoteIMGroup group(String groupId) { return groupsById.get(clean(groupId)); }

    ChatRooms rooms() { return chat == null ? null : chat.rooms(); }

    ChatRooms.Flags roomFlags(boolean group, String id) {
        ChatRooms r = rooms();
        return r == null ? ChatRooms.Flags.NONE : r.flags(group, id);
    }

    private boolean profileReady(String user) {
        return rooms() == null ? client.isLoggedInAs(user)
            : chat.ready() && user.equals(settings.loginUserId());
    }

    private void setAvatarOnRoute(AccountRequest request, String url, RemoteIMClient.OperationCompletion done) {
        ChatRooms route = rooms();
        if (route == null) {
            client.setSelfAvatar(request.imUser, url, request::isCurrent,
                request::accountIdentityIsCurrent, request::sdkSending, done);
            return;
        }
        request.sdkSending();
        route.avatar(url, request::isCurrent).whenComplete((unused, failure) -> {
            if (failure == null && route == rooms() && request.accountIdentityIsCurrent()) done.onSuccess();
            else done.onError(-1, "头像更新未确认");
        });
    }

    private void createOnRoute(String name, List<String> members, RemoteIMClient.GroupCreationCompletion done) {
        ChatRooms route = rooms();
        if (route == null) { client.createGroup(name, members, done); return; }
        route.create(name, members).whenComplete((group, failure) -> {
            if (failure == null && route == rooms()) done.onCreated(group, true, null);
            else done.onError(-1, "建群未确认，请刷新群列表");
        });
    }

    private void joinedOnRoute(RemoteIMClient.GroupsCompletion done) {
        ChatRooms route = rooms();
        if (route == null) { client.joinedGroups(done); return; }
        route.groups().whenComplete((groups, failure) -> {
            if (failure == null && route == rooms()) done.onSuccess(groups);
            else done.onError(-1, "群列表不可用");
        });
    }

    void editRoom(java.util.concurrent.CompletableFuture<Void> request, Runnable applied) {
        ChatRooms route = rooms();
        int generation = accountGeneration;
        request.whenComplete((unused, failure) -> runOnMain(() -> {
            if (destroyed || generation != accountGeneration || route != rooms()) return;
            if (failure != null) { reportError("操作未确认，请刷新会话后查看"); return; }
            if (applied != null) applied.run();
            notifyStateChanged();
        }));
    }

    boolean supportsRecall() { return !destroyed && chat != null && chat.supportsRecall(); }

    // The action can outlive its popup. Check age, route and login again on dispatch and completion.
    void recall(String peer, String group, String id, long created) {
        ChatTransport route = chat;
        long now = System.currentTimeMillis();
        if (!supportsRecall() || id.isEmpty() || peer.isEmpty() == group.isEmpty()
                || created > now || now - created > 120000) {
            reportError("仅能撤回两分钟内本人已发送的消息"); return;
        }
        int generation = accountGeneration;
        String self = chatState.ownerUserId();
        java.util.function.BooleanSupplier current = () -> !destroyed && route == chat
            && generation == accountGeneration && self.equals(chatState.ownerUserId());
        route.recallMessage(peer, group, id).whenComplete((unused, failure) -> runOnMain(() -> {
            if (!current.getAsBoolean()) return;
            if (failure != null) { reportError("未能撤回消息，请检查网络和发送时间"); return; }
            events.recall(self, peer, group, id, self, created, current).whenComplete((ok, error) -> {
                if (current.getAsBoolean() && (error != null || !Boolean.TRUE.equals(ok)))
                    reportError("撤回已确认，正在等待本地记录更新");
            });
        }));
    }

    // Directory callbacks can arrive once per watch batch. Keep only one
    // reconciliation per login/connection, with a cooldown even after errors.
    private static final long UNREAD_REFRESH_MS = 8000L;
    private volatile long unreadEpoch;
    private long nextUnreadRefresh;
    private boolean refreshingUnread;

    private void invalidateUnreadRefresh() {
        ++unreadEpoch;
        refreshingUnread = false;
        nextUnreadRefresh = 0;
    }

    private Map<String, RemoteIMMessage> unreadPeerHeads(ChatRooms route) {
        Map<String, RemoteIMMessage> heads = new HashMap<>();
        if (unreadByUserId.isEmpty()) return heads;
        String owner = chatState.ownerUserId();
        // One pass over the loaded messages, not one sort per unread contact.
        for (RemoteIMMessage message : chatState.messages()) {
            String peer = owner.equals(message.fromUserId()) ? message.toUserId() : message.fromUserId();
            if (unreadCount(peer) <= 0 || !route.acceptsReadId(message.remoteId())) continue;
            RemoteIMMessage old = heads.get(peer);
            if (old == null || message.createdAtMillis() >= old.createdAtMillis()) heads.put(peer, message);
        }
        return heads;
    }

    private String unreadGroupHead(ChatRooms route, String group) {
        List<RemoteIMGroupMessage> rows = groupMessagesById.get(group);
        if (rows != null) for (int i = rows.size() - 1; i >= 0; --i) {
            String id = rows.get(i).remoteId();
            if (route.acceptsReadId(id)) return id;
        }
        return "";
    }

    private void refreshUnread(ChatRooms route) {
        if (route == null || route != rooms() || !chat.ready() || requiresLogin() || roomConnectionFailed
                || refreshingUnread || (unreadByUserId.isEmpty() && unreadByGroupId.isEmpty())) return;
        long now = android.os.SystemClock.elapsedRealtime();
        if (now < nextUnreadRefresh) return;
        List<ChatRooms.Unread> targets = new ArrayList<>();
        for (Map.Entry<String, RemoteIMMessage> entry : unreadPeerHeads(route).entrySet()) {
            String peer = entry.getKey();
            targets.add(new ChatRooms.Unread(false, peer, entry.getValue().remoteId(), unreadCount(peer)));
        }
        for (Map.Entry<String, Integer> entry : unreadByGroupId.entrySet()) {
            if (entry.getValue() <= 0) continue;
            String id = unreadGroupHead(route, entry.getKey());
            if (!id.isEmpty()) targets.add(new ChatRooms.Unread(true, entry.getKey(), id, entry.getValue()));
        }
        if (targets.isEmpty()) return;
        refreshingUnread = true;
        nextUnreadRefresh = now + UNREAD_REFRESH_MS;
        long epoch = unreadEpoch;
        int generation = accountGeneration;
        java.util.function.BooleanSupplier active = () -> !destroyed && epoch == unreadEpoch
                && generation == accountGeneration && route == rooms();
        route.unreadCounts(targets, active).whenComplete((lower, failure) -> runOnMain(() -> {
            if (!active.getAsBoolean()) return;
            refreshingUnread = false;
            if (failure != null || lower.isEmpty() || !chat.ready()) return;
            // Revalidate both the local head and the original count on main.
            // A late page must not clear arrivals or recreate a locally read badge.
            Map<String, RemoteIMMessage> peers = unreadPeerHeads(route);
            boolean changed = false;
            for (Map.Entry<ChatRooms.Unread, Integer> entry : lower.entrySet()) {
                ChatRooms.Unread target = entry.getKey();
                int count = entry.getValue();
                Map<String, Integer> counts = target.group ? unreadByGroupId : unreadByUserId;
                if (count < 0 || count >= target.count || counts.getOrDefault(target.id, 0) != target.count) continue;
                RemoteIMMessage direct = peers.get(target.id);
                String head = target.group ? unreadGroupHead(route, target.id)
                        : direct == null ? "" : direct.remoteId();
                if (!target.lastId.equals(head)) continue;
                if (count == 0) counts.remove(target.id);
                else counts.put(target.id, count);
                changed = true;
            }
            if (changed) notifyStateChanged();
        }));
    }

    private boolean roomConnectionFailed;
    private final Map<String,String> historyBefore = new HashMap<>();

    private void loadRemoteGroupPage(ChatRooms route, String group, boolean initial, String owner,
            int generation, int request, java.util.concurrent.atomic.AtomicBoolean cancellation) {
        String before = initial ? "" : historyBefore.getOrDefault(group, "");
        java.util.function.BooleanSupplier current = () -> !cancellation.get() && !destroyed && route == rooms();
        route.history(group, before, current).whenComplete((page, error) -> {
            if (!current.getAsBoolean()) return;
            if (error != null) {
                loadCachedGroupMessages(group, initial, owner, generation, request, cancellation);
                return;
            }
            enqueueIO(() -> {
                try {
                    // History has no delivery_id. Never ACK it, create unread
                    // counters or resurrect a recalled row from an older page.
                    for (RemoteIMGroupMessage m : page.messages) {
                        if (!current.getAsBoolean()) return;
                        if (m.recalled()) historyStore.recallGroup(owner, group, m.remoteId(), m.senderId(), m.createdAtMillis());
                        else historyStore.insertIncomingGroup(owner, m);
                    }
                    runOnMain(() -> {
                        if (!current.getAsBoolean() || generation != accountGeneration
                                || groupPageRequests.getOrDefault(group, 0) != request) return;
                        historyBefore.put(group, page.before);
                        loadCachedGroupMessages(group, initial, owner, generation, request, cancellation);
                    });
                } catch (RuntimeException e) { failGroupPage(group, owner, generation, request, cancellation, e); }
            });
        });
    }

    boolean groupSendReady() { return productionMode && !requiresLogin() && chat.ready(); }

    public boolean groupTransportReady() {
        if (rooms() != null) return productionMode && !requiresLogin() && chat.ready();
        return productionMode && !requiresLogin()
            && connectionState == RemoteIMClient.ConnectionState.CONNECTED
            && client.isLoggedIn();
    }

    public String groupSenderName(String userId) {
        for (RemoteIMContact contact : chatState.contacts())
            if (contact.userId().equals(userId)) return contact.displayName();
        return groupSenderNames.getOrDefault(userId,userId);
    }

    private void refreshGroupSenderNames(List<RemoteIMGroupMessage> messages) {
        if (rooms() != null) return;
        if (!productionMode || connectionState != RemoteIMClient.ConnectionState.CONNECTED) return;
        List<String> missing = new ArrayList<>();
        for (RemoteIMGroupMessage message : messages) {
            String sender = message.senderId();
            if (sender.equals(chatState.ownerUserId()) || groupSenderNames.containsKey(sender)
                || !requestedGroupSenderNames.add(sender)) continue;
            boolean known = false;
            for (RemoteIMContact contact : chatState.contacts())
                if (contact.userId().equals(sender)) { known = true; break; }
            if (!known) missing.add(sender);
        }
        if (missing.isEmpty()) return;
        int generation = accountGeneration;
        client.groupSenderProfiles(missing,names -> runOnMain(() -> {
            if (generation != accountGeneration) return;
            groupSenderNames.putAll(names);
            for (String sender : missing) if (!names.containsKey(sender))
                requestedGroupSenderNames.remove(sender);
            notifyStateChanged();
        }));
    }

    public List<RemoteIMGroupMessage> groupMessages(String groupId) {
        return Collections.unmodifiableList(new ArrayList<>(
            groupMessagesById.getOrDefault(clean(groupId), Collections.emptyList())));
    }

    public RemoteIMGroupMessage latestGroupMessage(String groupId) {
        List<RemoteIMGroupMessage> messages = groupMessagesById.get(clean(groupId));
        return messages == null || messages.isEmpty() ? null : messages.get(messages.size() - 1);
    }

    public int groupUnreadCount(String groupId) {
        return unreadByGroupId.getOrDefault(clean(groupId), 0);
    }

    public boolean hasEarlierGroupMessages(String groupId) {
        return hasEarlierByGroupId.getOrDefault(clean(groupId), false);
    }

    public boolean isLoadingGroupMessages(String groupId) {
        return loadingGroupIds.contains(clean(groupId));
    }

    public void setGroupConversationVisible(String groupId, boolean visible) {
        String id = clean(groupId);
        if (visible) {
            if (!visibleGroupId.isEmpty() && !visibleGroupId.equals(id)) cancelGroupPage(visibleGroupId);
            if (!visibleConversationUserId.isEmpty()) setConversationVisible(visibleConversationUserId, false);
            if (!visibleGroupId.equals(id)) endReadVisit();
            visibleGroupId = id;
            if (rooms() == null) unreadByGroupId.remove(id);
            else readVisibleHistory();
        } else if (visibleGroupId.equals(id)) {
            endReadVisit();
            visibleGroupId = "";
            cancelGroupPage(id);
        }
        notifyStateChanged();
    }

    private void cancelGroupPage(String id) {
        java.util.concurrent.atomic.AtomicBoolean cancellation = groupPageCancellations.remove(id);
        if (cancellation != null) cancellation.set(true);
        groupPageRequests.put(id, groupPageRequests.getOrDefault(id, 0) + 1);
        loadingGroupIds.remove(id);
        finishGroupHistoryWaiters(id, "群历史读取已取消");
    }

    public void refreshJoinedGroups() {
        if (!groupTransportReady()) return;
        int generation = accountGeneration;
        int request = ++groupMembershipRequest;
        String owner = chatState.ownerUserId();
        joinedOnRoute(new RemoteIMClient.GroupsCompletion() {
            @Override public void onSuccess(List<RemoteIMGroup> groups) {
                runOnMain(() -> {
                    if (generation != accountGeneration || request != groupMembershipRequest
                        || !owner.equals(chatState.ownerUserId())) return;
                    java.util.Set<String> joined = new java.util.HashSet<>();
                    for (RemoteIMGroup group : groups) {
                        joined.add(group.groupId());
                        RemoteIMGroup existing = groupsById.get(group.groupId());
                        groupsById.put(group.groupId(), existing != null && existing.pendingActivation()
                            ? group.withPendingActivation(true) : group);
                    }
                    for (RemoteIMGroup pending : new ArrayList<>(groupsById.values()))
                        if (pending.pendingActivation()) joined.add(pending.groupId());
                    groupsById.keySet().removeIf(groupId -> !joined.contains(groupId));
                    groupMessagesById.keySet().removeIf(groupId -> !joined.contains(groupId));
                    unreadByGroupId.keySet().removeIf(groupId -> !joined.contains(groupId));
                    historyBefore.keySet().retainAll(joined);
                    for (String pending : new ArrayList<>(loadingGroupIds))
                        if (!joined.contains(pending)) cancelGroupPage(pending);
                    if (!visibleGroupId.isEmpty() && !joined.contains(visibleGroupId)) {
                        endReadVisit();
                        visibleGroupId = "";
                    }
                    List<RemoteIMGroup> snapshot = new ArrayList<>(groupsById.values());
                    enqueueIO(() -> historyStore.replaceGroups(owner, snapshot));
                    notifyStateChanged();
                    // Only opening a conversation requests history. Membership
                    // refresh itself never triggers attachment downloads.
                });
            }
            @Override public void onError(int code, String message) {
                android.util.Log.w("MaiChat.im", "joined group refresh failed: " + code);
            }
        });
    }

    public void createGroup(String name, List<String> memberUserIds,
                            GroupCreationCompletion completion) {
        if (!productionMode || groupCreation == null) {
            completion.onFinished(null,false,false,"IM 尚未连接"); return;
        }
        int generation = accountGeneration;
        String owner = chatState.ownerUserId();
        groupCreation.create(name,memberUserIds,acceptedFriendUserIds,owner,
            groupTransportReady(),
            groupsById.values(),(group,activated,newlyCreated,error) -> {
                if (generation != accountGeneration || !owner.equals(chatState.ownerUserId())) {
                    completion.onFinished(null,false,false,"账号已切换");
                    return;
                }
                if (group != null && newlyCreated) {
                    groupMembershipRequest++;
                    groupsById.put(group.groupId(),group);
                    enqueueIO(() -> historyStore.upsertGroup(owner,group));
                    notifyStateChanged();
                }
                completion.onFinished(group,activated,newlyCreated,error);
            });
    }

    public RemoteIMGroupMessage sendGroupText(String groupId, String text) {
        return sendGroupText(groupId,text,null);
    }

    public RemoteIMGroupMessage sendGroupText(String groupId, String text,
                                               GroupSendCompletion completion) {
        return sendGroup(groupId, text, null, completion);
    }

    RemoteIMGroupMessage sendGroupMedia(String groupId, RemoteIMMessage media) {
        if (rooms() == null || media == null || !media.fromUserId().equals(chatState.ownerUserId())
                || !groupId.equals(media.toUserId())) return null;
        return sendGroup(groupId, media.text(), media, null);
    }

    private RemoteIMGroupMessage sendGroup(String groupId, String text, RemoteIMMessage media,
                                             GroupSendCompletion completion) {
        String id = clean(groupId), body = clean(text);
        if (!groupsById.containsKey(id) || (media == null && body.isEmpty()) || !groupSendReady()) {
            reportError("群聊未连接或消息为空");
            if (completion != null) completion.onFinished(null,"群聊未连接或消息为空");
            return null;
        }
        int generation = accountGeneration;
        String owner = chatState.ownerUserId();
        RemoteIMGroupMessage queued = new RemoteIMGroupMessage(null, "", id, owner,
            body, System.currentTimeMillis(), RemoteIMGroupMessage.Status.PENDING).withMedia(media);
        if (completion != null) groupSendWaiters.put(queued.id(),completion);
        mergeGroupMessage(queued);
        persistGroupMessage(queued);
        notifyStateChanged();
        chat.sendMessage(queued, new RemoteIMClient.SendCompletion() {
            @Override public void onSuccess(String remoteId, long createdAtMillis) {
                runOnMain(() -> {
                    GroupSendCompletion waiter = groupSendWaiters.remove(queued.id());
                    if (generation != accountGeneration || !owner.equals(chatState.ownerUserId())) return;
                    List<RemoteIMGroupMessage> messages = groupMessagesById.get(id);
                    if (messages == null) {
                        queued.updateDelivery(remoteId,RemoteIMGroupMessage.Status.SENT);
                        if (waiter != null) enqueueIO(() -> waiter.onFinished(queued,null));
                        return;
                    }
                    if (!remoteId.isEmpty() && messages.stream().anyMatch(message ->
                        !message.id().equals(queued.id()) && remoteId.equals(message.remoteId()))) {
                        messages.removeIf(message -> message.id().equals(queued.id()));
                        enqueueIO(() -> historyStore.deleteGroupMessage(owner,queued.id()));
                    } else {
                        queued.updateDelivery(remoteId, RemoteIMGroupMessage.Status.SENT);
                        persistGroupMessage(queued);
                    }
                    RemoteIMGroup group = groupsById.get(id);
                    if (group != null && group.pendingActivation()) {
                        RemoteIMGroup activatedGroup = group.withPendingActivation(false);
                        groupsById.put(id, activatedGroup);
                        enqueueIO(() -> historyStore.upsertGroup(owner,activatedGroup));
                    }
                    notifyStateChanged();
                    if (waiter != null) {
                        RemoteIMGroupMessage delivered = queued;
                        for (RemoteIMGroupMessage message : messages)
                            if (!remoteId.isEmpty() && remoteId.equals(message.remoteId())) {
                                delivered = message; break;
                            }
                        RemoteIMGroupMessage receipt = delivered;
                        // The Agent response may end this Activity immediately. Drain the
                        // per-account DB queue before claiming the SDK-acknowledged send.
                        enqueueIO(() -> waiter.onFinished(receipt,null));
                    }
                });
            }
            @Override public void onError(int code, String message) {
                runOnMain(() -> {
                    GroupSendCompletion waiter = groupSendWaiters.remove(queued.id());
                    if (generation != accountGeneration || !owner.equals(chatState.ownerUserId())) return;
                    queued.updateDelivery("", RemoteIMGroupMessage.Status.FAILED);
                    persistGroupMessage(queued);
                    notifyStateChanged();
                    reportError(message);
                    if (waiter != null) enqueueIO(() -> waiter.onFinished(queued,message));
                });
            }
        });
        return queued;
    }

    public void loadGroupMessages(String groupId, boolean initial) {
        loadGroupMessages(groupId, initial, null);
    }

    public void loadGroupMessages(String groupId, boolean initial,
                                  GroupHistoryCompletion completion) {
        String id = clean(groupId);
        if (!groupsById.containsKey(id)) {
            if (completion != null) completion.onFinished("找不到此群聊");
            return;
        }
        if (completion != null) groupHistoryWaiters.computeIfAbsent(id,
            ignored -> new ArrayList<>()).add(completion);
        if (loadingGroupIds.contains(id)) return;
        int generation = accountGeneration;
        String owner = chatState.ownerUserId();
        int request = groupPageRequests.getOrDefault(id, 0) + 1;
        groupPageRequests.put(id, request);
        java.util.concurrent.atomic.AtomicBoolean cancellation = new java.util.concurrent.atomic.AtomicBoolean();
        groupPageCancellations.put(id, cancellation);
        loadingGroupIds.add(id);
        notifyStateChanged();
        ChatRooms route = rooms();
        if (route != null && chat.ready() && (initial || !historyBefore.getOrDefault(id, "").isEmpty()))
            loadRemoteGroupPage(route, id, initial, owner, generation, request, cancellation);
        else loadCachedGroupMessages(id, initial, owner, generation, request, cancellation);
    }

    private void loadCachedGroupMessages(String groupId, boolean initial, String owner,
            int generation, int request, java.util.concurrent.atomic.AtomicBoolean cancellation) {
        List<RemoteIMGroupMessage> loaded = groupMessagesById.getOrDefault(groupId,Collections.emptyList());
        RemoteIMGroupMessage oldest = initial || loaded.isEmpty() ? null : loaded.get(0);
        enqueueIO(() -> {
            if (cancellation.get()) return;
            List<RemoteIMGroupMessage> page;
            try {
                page = historyStore.loadGroupPage(owner,groupId,
                    oldest == null ? null : oldest.createdAtMillis(),oldest == null ? null : oldest.id(),20);
            } catch (RuntimeException failure) {
                failGroupPage(groupId, owner, generation, request, cancellation, failure); return;
            }
            runOnMain(() -> {
                if (cancellation.get() || generation != accountGeneration
                    || !owner.equals(chatState.ownerUserId()) || !groupsById.containsKey(groupId)
                    || groupPageRequests.getOrDefault(groupId,0) != request) return;
                loadingGroupIds.remove(groupId);
                groupPageCancellations.remove(groupId, cancellation);
                for (RemoteIMGroupMessage message : page) mergeGroupMessage(message);
                if (initial && groupId.equals(visibleGroupId)) readVisibleHistory();
                // Sender profiles remain metadata refreshes, independent of the
                // local page receipt and never a source of message history.
                refreshGroupSenderNames(page);
                hasEarlierByGroupId.put(groupId,page.size() == 20 || !historyBefore.getOrDefault(groupId, "").isEmpty());
                notifyStateChanged();
                finishGroupHistoryWaiters(groupId,null);
            });
        });
    }

    private void failGroupPage(String id, String owner, int generation, int request,
            java.util.concurrent.atomic.AtomicBoolean cancellation, RuntimeException failure) {
        runOnMain(() -> {
            if (cancellation.get() || generation != accountGeneration || !owner.equals(chatState.ownerUserId())
                || groupPageRequests.getOrDefault(id, 0) != request) return;
            loadingGroupIds.remove(id); groupPageCancellations.remove(id, cancellation);
            String message = "读取群历史失败：" + failure.getMessage();
            reportError(message); notifyStateChanged(); finishGroupHistoryWaiters(id, message);
        });
    }

    private void finishGroupHistoryWaiters(String groupId, String error) {
        List<GroupHistoryCompletion> waiters = groupHistoryWaiters.remove(groupId);
        if (waiters != null) for (GroupHistoryCompletion completion : waiters)
            completion.onFinished(error);
    }

    private boolean mergeGroupMessage(RemoteIMGroupMessage incoming) {
        List<RemoteIMGroupMessage> messages = groupMessagesById.computeIfAbsent(incoming.groupId(),
            ignored -> new ArrayList<>());
        for (int i = 0; i < messages.size(); i++) {
            RemoteIMGroupMessage current = messages.get(i);
            if (current.id().equals(incoming.id()) || (!incoming.remoteId().isEmpty()
                    && incoming.remoteId().equals(current.remoteId()))) {
                if (incoming.recalled()) messages.set(i,incoming);
                return false;
            }
        }
        messages.add(incoming);
        messages.sort((left,right) -> {
            int byTime = Long.compare(left.createdAtMillis(),right.createdAtMillis());
            return byTime == 0 ? left.id().compareTo(right.id()) : byTime;
        });
        return true;
    }

    private void persistGroupMessage(RemoteIMGroupMessage message) {
        if (!productionMode) return;
        String owner = chatState.ownerUserId();
        enqueueIO(() -> historyStore.upsertGroupMessage(owner,message));
    }

    public ChatState chatState() {
        return chatState;
    }

    /** Main-thread preview lookup shared by the ordinary UI and account tools. */
    public RemoteIMMessage latestMessageWith(String peer) {
        List<RemoteIMMessage> messages = chatState.messagesWith(peer);
        return messages.isEmpty() ? null : messages.get(messages.size() - 1);
    }

    public RemoteDesktopController remoteDesktop() {
        return remoteDesktop;
    }

    public RemoteIMClient.ConnectionState connectionState() {
        if (rooms() != null) return chat.ready() ? RemoteIMClient.ConnectionState.CONNECTED
            : roomConnectionFailed ? RemoteIMClient.ConnectionState.FAILED : RemoteIMClient.ConnectionState.CONNECTING;
        return connectionState;
    }

    public String connectionDetail() {
        if (rooms() != null) return chat.ready() ? "消息已连接" : "正在重连";
        return connectionDetail;
    }

    public void retryConnection() {
        if (rooms() != null && !chat.ready()) {
            roomConnectionFailed = false;
            rooms().reconnect();
            return;
        }
        if (productionMode && !requiresLogin()
            && connectionState != RemoteIMClient.ConnectionState.CONNECTING)
            connect();
    }

    // Only the main thread examines conversation state. The mailbox worker
    // checks this visit again immediately before dispatch, even after A -> B -> A.
    private volatile long readVisit;
    private boolean conversationFocused = true;
    private String reportedThrough = "";

    private void endReadVisit() {
        ++readVisit;
        reportedThrough = "";
    }

    private boolean readingRoom() {
        return appForeground && conversationFocused && !destroyed && !requiresLogin();
    }

    void setConversationFocused(boolean focused) {
        if (conversationFocused == focused) return;
        conversationFocused = focused;
        if (focused) readVisibleHistory();
        else endReadVisit();
    }

    // Restored rows and the first SQL page are already durable. Ignore drafts,
    // self echoes and identifiers from another route in a shared local history.
    private void readVisibleHistory() {
        ChatRooms route = rooms();
        if (route == null || !readingRoom()) return;
        if (!visibleGroupId.isEmpty()) {
            String group = visibleGroupId;
            if (unreadByGroupId.remove(group) != null) notifyStateChanged();
            List<RemoteIMGroupMessage> rows = groupMessagesById.get(group);
            if (rows == null) return;
            for (int i = rows.size() - 1; i >= 0; --i) {
                RemoteIMGroupMessage row = rows.get(i);
                if (row.status() == RemoteIMGroupMessage.Status.RECEIVED
                        && !row.senderId().equals(chatState.ownerUserId()) && route.acceptsReadId(row.remoteId())) {
                    reportRead(true, group, row.remoteId());
                    break;
                }
            }
        } else if (!visibleConversationUserId.isEmpty()) {
            String peer = visibleConversationUserId;
            if (unreadByUserId.remove(peer) != null) notifyStateChanged();
            List<RemoteIMMessage> rows = chatState.messagesWith(peer);
            for (int i = rows.size() - 1; i >= 0; --i) {
                RemoteIMMessage row = rows.get(i);
                if (row.direction() == RemoteIMMessage.Direction.INCOMING && peer.equals(row.fromUserId())
                        && chatState.ownerUserId().equals(row.toUserId()) && route.acceptsReadId(row.remoteId())) {
                    reportRead(false, peer, row.remoteId());
                    break;
                }
            }
        }
    }

    private void reportRead(boolean group, String id, String through) {
        ChatRooms route = rooms();
        if (route == null || !readingRoom() || !chat.ready() || id.isEmpty()
                || !id.equals(group ? visibleGroupId : visibleConversationUserId)
                || !route.acceptsReadId(through) || through.equals(reportedThrough)) return;
        long visit = readVisit;
        int generation = accountGeneration;
        reportedThrough = through;
        route.markRead(group, id, through, () -> readVisit == visit && generation == accountGeneration
                        && rooms() == route && !destroyed)
                .whenComplete((ignored, failure) -> {
                    // An unconfirmed cursor may be offered again on the next
                    // visible load or reconnect, never via a delivery ACK.
                    if (failure != null) runOnMain(() -> {
                        if (readVisit == visit && through.equals(reportedThrough)) reportedThrough = "";
                    });
                });
    }

    public void setAppForeground(boolean foreground) {
        if (!productionMode || destroyed) return;
        appForeground = foreground;
        if (foreground) readVisibleHistory();
        else endReadVisit();
        if (studio != null) studio.foreground(foreground);
        if (foreground && rooms() != null && !chat.ready()) rooms().reconnect();
        scheduleSessionValidation();
    }

    private void scheduleSessionValidation() {
        if (!productionMode) return;
        mainHandler.removeCallbacks(sessionValidation);
        if (appForeground && !destroyed && !restoringAccount && !requiresLogin())
            mainHandler.post(sessionValidation);
    }

    public boolean requiresLogin() {
        return settings.requiresLogin();
    }

    public String currentUserSig() {
        MaiChatAuthClient.Credential credential = imCredential;
        return credential != null && credential.expiresAt > System.currentTimeMillis() / 1000L + 60
            ? credential.userSig : "";
    }

    /** UI 只读身份；稳定 scope 不包含可变登录代际，登出不显示任何工具记录。 */
    public String toolCardScopeKey() {
        if (requiresLogin()) return "";
        MaiChatAuthClient.Credential credential = imCredential;
        String owner = settings.loginUserId();
        if (credential != null && credential.sdkAppId > 0 && owner.equals(credential.userId))
            return toolScope(credential.sdkAppId, owner);
        String cached = knownToolScope;
        return AndroidChatHistoryStore.isToolScopeForOwner(cached, owner) ? cached : "";
    }

    private static String toolScope(int sdk, String owner) {
        return new org.json.JSONArray().put(String.valueOf(sdk)).put(owner).toString();
    }

    private void acceptVerifiedToolCredential(MaiChatAuthClient.Credential credential) {
        imCredential = credential;
        knownToolScope = toolScope(credential.sdkAppId, credential.userId);
        historyStore.setToolScope(knownToolScope);
        chatState.retainToolCardScope(knownToolScope);
    }

    public int currentSdkAppId() {
        MaiChatAuthClient.Credential credential = imCredential;
        return credential == null ? 0 : credential.sdkAppId;
    }

    public void requestAccountCode(
        String phone, boolean ageConfirmed, CodeCompletion completion
    ) {
        ioExecutor.execute(() -> {
            String error = null;
            String challengeId = null;
            try { challengeId = authClient.requestCode(phone, ageConfirmed).id; }
            catch (Exception failure) { error = failure.getMessage(); }
            String result = error;
            String issuedId = challengeId;
            runOnMain(() -> completion.onFinished(issuedId, result));
        });
    }

    public void requestSocialBindCode(
        String phone, boolean ageConfirmed, CodeCompletion completion
    ) {
        ioExecutor.execute(() -> {
            String error = null;
            String challengeId = null;
            try { challengeId = authClient.requestSocialBindCode(phone, ageConfirmed).id; }
            catch (Exception failure) { error = failure.getMessage(); }
            String result = error;
            String issuedId = challengeId;
            runOnMain(() -> completion.onFinished(issuedId, result));
        });
    }

    public void loginWithAccountCode(
        String phone, String challengeId, String code, boolean ageConfirmed,
        AccountCompletion completion
    ) {
        loginWithAccount(() -> authClient.verifyCode(phone, challengeId, code, ageConfirmed),
            completion);
    }

    public void loginWithAccountPassword(
        String account, String password, boolean ageConfirmed, AccountCompletion completion
    ) {
        loginWithAccount(() -> authClient.loginWithPassword(account, password, ageConfirmed),
            completion);
    }

    public void loginWithSocialCredential(
        String provider, String credential, boolean ageConfirmed,
        SocialLoginCompletion completion
    ) {
        ioExecutor.execute(() -> {
            String error = null;
            MaiChatAuthClient.SocialLoginResult loginResult = null;
            try {
                loginResult = authClient.loginWithSocialCredential(provider, credential, ageConfirmed);
            } catch (Exception failure) {
                error = failure.getMessage();
            }
            String resultError = error;
            MaiChatAuthClient.SocialLoginResult result = loginResult;
            runOnMain(() -> {
                if (destroyed) return;
                if (resultError == null && result.isSignedIn())
                    switchAccount(new RemoteIMSettings(result.userId));
                completion.onFinished(result, resultError);
            });
        });
    }

    public void bindSocialPhone(
        String bindingToken, String phone, String challengeId, String code,
        boolean ageConfirmed, AccountCompletion completion
    ) {
        loginWithAccount(() -> authClient.bindSocialPhone(
            bindingToken, phone, challengeId, code, ageConfirmed), completion);
    }

    private interface AccountLogin { String perform() throws Exception; }

    private void loginWithAccount(AccountLogin login, AccountCompletion completion) {
        ioExecutor.execute(() -> {
            String error = null;
            String userId = null;
            try {
                userId = login.perform();
            } catch (Exception failure) {
                error = failure.getMessage();
            }
            String result = error;
            String signedUserId = userId;
            runOnMain(() -> {
                if (destroyed) return;
                if (result == null) switchAccount(new RemoteIMSettings(signedUserId));
                completion.onFinished(result);
            });
        });
    }

    public void login(String loginUserId) throws IOException {
        if (productionMode) throw new IOException("请使用 MaiChat 账号登录");
        saveChatState();
        settings = new RemoteIMSettings(loginUserId);
        settingsStore.save(settings);
        chatState = loadLegacyChatState();
        unreadByUserId.clear();
        selfProfileState.activate(chatState.ownerUserId(), nickname());
        presenceByUserId.clear();
        hasEarlierByUserId.clear();
        oldestLoadedCreatedAtByUserId.clear();
        oldestLoadedMessageIdByUserId.clear();
        if (productionMode) {
            connect();
        } else {
            ensureDefaultContactIfNeeded();
        }
        notifyStateChanged();
    }

    /** 仅由本地安全表单收到有效 202 回执后调用，固定原 IM owner 与认证代际。worker 调用。 */
    void rememberAcceptedAccountDeletion(String owner, String account, String authIdentity, String requestId) throws Exception {
        if (!productionMode || appContext == null) throw new IOException("Account deletion requires a production account");
        acceptedAccountDeletion = new MaiChatAcceptedAccountCleanup.Pending(owner, account, authIdentity, requestId);
        MaiChatAcceptedAccountCleanup.markPending(appContext.getNoBackupFilesDir(), owner, account, authIdentity, requestId);
    }

    /** 正常 UI 确认回执后的异步离线退出；不发送已失效账号 token 的远端 logout。 */
    public void completeAcceptedAccountDeletion() {
        MaiChatAcceptedAccountCleanup.Pending accepted = acceptedAccountDeletion;
        if (!productionMode || destroyed || accepted == null) return;
        acceptedAccountDeletion = null;
        java.util.concurrent.CompletableFuture<Void> agentStopped = AIAssistantController.stopForAcceptedAccountDeletion(accepted.owner);
        if (accepted.owner.equals(chatState.ownerUserId()) && !requiresLogin()) switchAccount(RemoteIMSettings.empty());
        // Auth 清理和所有文件/数据库 I/O 都在原串行 worker；新登录不能越过该队列。
        ioExecutor.execute(() -> {
            authClient.discardAcceptedAccountSession(accepted.account, accepted.authIdentity);
            cleanAcceptedAccount(accepted, agentStopped);
        });
        notifyStateChanged();
    }

    private void cleanAcceptedAccount(MaiChatAcceptedAccountCleanup.Pending accepted,
                                     java.util.concurrent.CompletableFuture<Void> stopped) {
        try {
            MaiChatAcceptedAccountCleanup.markPending(appContext.getNoBackupFilesDir(), accepted.owner,
                accepted.account, accepted.authIdentity, accepted.requestId);
            java.util.concurrent.CompletableFuture<Void> barrier = stopped == null
                ? AIAssistantController.stopForAcceptedAccountDeletion(accepted.owner) : stopped;
            barrier.get(35, java.util.concurrent.TimeUnit.SECONDS);
            historyStore.purgeAcceptedAccount(accepted.owner);
            MaiChatAcceptedAccountCleanup.removeWorkspace(appContext.getNoBackupFilesDir(), accepted.owner);
            MaiChatAcceptedAccountCleanup.finishPending(appContext.getNoBackupFilesDir(), accepted);
        } catch (Exception failure) {
            runOnMain(() -> { if (requiresLogin()) reportError("本机账号数据清理未完成；已保存的清理记录将在下次启动重试。"); });
        }
    }

    public void logout() throws IOException {
        if (productionMode) {
            String token = authClient.discardLocalSession();
            ioExecutor.execute(() -> MaiChatAuthClient.revokeServerSession(token));
            switchAccount(RemoteIMSettings.empty());
            return;
        }
        saveChatState();
        settings = RemoteIMSettings.empty();
        settingsStore.save(settings);
        unreadByUserId.clear();
        presenceByUserId.clear();
        hasEarlierByUserId.clear();
        oldestLoadedCreatedAtByUserId.clear();
        oldestLoadedMessageIdByUserId.clear();
        visibleConversationUserId = "";
        if (productionMode) {
            if (remoteDesktop != null) remoteDesktop.stop();
            client.disconnect(new EmptyOperationCompletion());
            connectionState = RemoteIMClient.ConnectionState.DISCONNECTED;
            connectionDetail = "未连接";
            chatState = new ChatState(FALLBACK_OWNER_USER_ID);
        } else {
            chatState = loadLegacyChatState();
        }
        selfProfileState.activate(chatState.ownerUserId(), nickname());
        notifyStateChanged();
    }

    public void saveChatState() throws IOException {
        if (!productionMode && !requiresLogin()) legacyHistoryStore.save(chatState);
    }

    public void addContact(String userId) {
        addContact(userId, null);
    }

    public void addContact(String userId, java.util.function.Consumer<Boolean> completion) {
        String cleanAccount = clean(userId);
        if (productionMode) {
            int generation = accountGeneration;
            if (cleanAccount.isEmpty() || requiresLogin()) {
                if (completion != null) completion.accept(false);
                return;
            }
            ioExecutor.execute(() -> {
                boolean sent = false;
                String error = null;
                try { authClient.requestFriend(cleanAccount); sent = true; }
                catch (Exception failure) { error = failure.getMessage(); }
                boolean result = sent;
                String message = error;
                runOnMain(() -> {
                    if (generation != accountGeneration) return;
                    if (message != null) reportError(message);
                    if (completion != null) completion.accept(result);
                });
            });
            return;
        }
        if (FriendQrPolicy.link(cleanAccount).isEmpty() || requiresLogin() ||
            cleanAccount.equals(chatState.ownerUserId())) {
            reportError("好友账号无效或不能添加自己");
            if (completion != null) completion.accept(false);
            return;
        }
        addLocalContact(cleanAccount);
        if (completion != null) completion.accept(true);
    }

    private void addLocalContact(String cleanUserId) {
        RemoteIMContact contact = new RemoteIMContact(cleanUserId, cleanUserId);
        chatState.upsertContact(contact);
        chatState.selectPeer(cleanUserId);
        if (productionMode) {
            persistContact(contact);
            refreshContactMetadata(Collections.singletonList(cleanUserId));
        } else {
            try {
                saveChatState();
            } catch (IOException ignored) {
            }
        }
        notifyStateChanged();
    }

    public void refreshAcceptedFriends() {
        if (requiresLogin() || !productionMode) return;
        int generation = accountGeneration;
        ioExecutor.execute(() -> {
            try {
                List<MaiChatAuthClient.FriendInfo> friends = authClient.friends();
                runOnMain(() -> {
                    if (generation != accountGeneration || requiresLogin()) return;
                    List<String> added = new ArrayList<>();
                    acceptedFriendUserIds.clear();
                    pendingFriendSyncUserIds.clear();
                    friendAccountByIm.clear();
                    friendDisplayByIm.clear();
                    for (MaiChatAuthClient.FriendInfo friend : friends) {
                        String userId = friend.imUserId;
                        if (userId == null || userId.isEmpty()) continue;
                        acceptedFriendUserIds.add(userId);
                        if (friend.pendingImSync) pendingFriendSyncUserIds.add(userId);
                        friendAccountByIm.put(userId, friend.accountId);
                        String displayName = friend.nickname.isEmpty()
                            ? friend.accountId : friend.nickname;
                        friendDisplayByIm.put(userId, displayName);
                        RemoteIMContact existing = null;
                        for (RemoteIMContact contact : chatState.contacts())
                            if (userId.equals(contact.userId())) { existing = contact; break; }
                        if (existing != null) {
                            if (!displayName.equals(existing.displayName())) {
                                RemoteIMContact updated = chatState.setContactDisplayName(
                                    userId, displayName);
                                if (updated != null) persistContact(updated);
                            }
                            continue;
                        }
                        RemoteIMContact contact = new RemoteIMContact(userId, displayName);
                        chatState.upsertContact(contact);
                        persistContact(contact);
                        added.add(userId);
                    }
                    if (rooms() != null || !added.isEmpty()) refreshContactMetadata(added);
                    notifyStateChanged();
                });
            } catch (Exception failure) {
                android.util.Log.w("MaiChat.account", "friend list refresh failed");
                runOnMain(() -> {
                    if (generation == accountGeneration && !requiresLogin())
                        reportError("获取好友列表失败，请稍后重试");
                });
            }
        });
    }

    public void friendRequests(
        java.util.function.BiConsumer<List<RemoteIMFriendRequest>, String> completion) {
        if (requiresLogin() || !productionMode) {
            completion.accept(Collections.emptyList(), "请先登录 MaiChat 账号");
            return;
        }
        int generation = accountGeneration;
        ioExecutor.execute(() -> {
            try {
                List<MaiChatAuthClient.FriendRequestInfo> requests = authClient.friendRequests();
                runOnMain(() -> {
                    if (generation != accountGeneration || requiresLogin()) return;
                    friendRequestIdByIm.clear();
                    List<RemoteIMFriendRequest> display = new ArrayList<>();
                    for (MaiChatAuthClient.FriendRequestInfo request : requests) {
                        friendRequestIdByIm.put(request.imUserId, request.id);
                        display.add(new RemoteIMFriendRequest(request.imUserId,
                            request.nickname.isEmpty() ? request.accountId : request.nickname,
                            "", ""));
                    }
                    completion.accept(display, null);
                });
            } catch (Exception failure) {
                runOnMain(() -> completion.accept(Collections.emptyList(),
                    "获取好友申请失败，请稍后重试"));
            }
        });
    }

    public void decideFriendRequest(String userId, boolean accept,
                                    java.util.function.Consumer<Boolean> completion) {
        if (requiresLogin() || !productionMode) { completion.accept(false); return; }
        int generation = accountGeneration;
        String requestId = friendRequestIdByIm.get(userId);
        if (requestId == null) { completion.accept(false); return; }
        ioExecutor.execute(() -> {
            boolean success = false;
            String error = null;
            try { authClient.decideFriendRequest(requestId, accept); success = true; }
            catch (Exception failure) { error = failure.getMessage(); }
            boolean decided = success;
            String message = error;
            runOnMain(() -> {
                if (generation != accountGeneration || requiresLogin()) return;
                if (decided) {
                    friendRequestIdByIm.remove(userId);
                    if (accept) refreshAcceptedFriends();
                } else reportError(message);
                completion.accept(decided);
            });
        });
    }

    public void deleteContact(String userId) {
        String cleanUserId = clean(userId);
        if (!productionMode) {
            chatState.removeContact(cleanUserId);
            try {
                saveChatState();
            } catch (IOException ignored) {
            }
            notifyStateChanged();
            return;
        }
        String accountId = friendAccountByIm.get(cleanUserId);
        if (accountId == null) { reportError("好友账号尚未同步"); return; }
        int generation = accountGeneration;
        ioExecutor.execute(() -> {
            String error = null;
            try { authClient.removeFriend(accountId); }
            catch (Exception failure) { error = failure.getMessage(); }
            String result = error;
            runOnMain(() -> {
                if (generation != accountGeneration) return;
                if (result != null) { reportError(result); return; }
                acceptedFriendUserIds.remove(cleanUserId);
                peerEpochs.put(cleanUserId, peerEpochs.getOrDefault(cleanUserId, 0) + 1);
                String owner = chatState.ownerUserId();
                enqueueIO(() -> { toolEvents.reset(); historyStore.deleteToolFrames(owner, cleanUserId); });
                pendingFriendSyncUserIds.remove(cleanUserId);
                friendAccountByIm.remove(cleanUserId);
                friendDisplayByIm.remove(cleanUserId);
                // 好友列表立即移除，但历史会话与消息仍保留。
                notifyStateChanged();
            });
        });
    }

    public boolean createContactGroup(String name) {
        String cleanName = ContactGroups.normalize(name);
        if (!ContactGroups.isAcceptableName(cleanName) || requiresLogin()) return false;
        if (!chatState.addContactGroup(cleanName)) return false;
        if (productionMode) {
            String owner = chatState.ownerUserId();
            enqueueIO(() -> historyStore.createContactGroup(owner, cleanName));
        }
        persistLegacyAndNotify();
        return true;
    }

    public boolean renameContactGroup(String from, String to) {
        String oldName = ContactGroups.normalize(from);
        String newName = ContactGroups.normalize(to);
        if (!ContactGroups.isAcceptableName(newName) || requiresLogin()) return false;
        if (!chatState.renameContactGroup(oldName, newName)) return false;
        if (productionMode) {
            String owner = chatState.ownerUserId();
            enqueueIO(() -> historyStore.renameContactGroup(owner, oldName, newName));
        }
        persistLegacyAndNotify();
        return true;
    }

    public boolean deleteContactGroup(String name) {
        String cleanName = ContactGroups.normalize(name);
        if (cleanName.isEmpty() || requiresLogin()) return false;
        if (!chatState.removeContactGroup(cleanName)) return false;
        if (productionMode) {
            String owner = chatState.ownerUserId();
            enqueueIO(() -> historyStore.deleteContactGroup(owner, cleanName));
        }
        persistLegacyAndNotify();
        return true;
    }

    public boolean setContactGroup(String userId, String groupName) {
        String cleanUserId = clean(userId);
        if (cleanUserId.isEmpty() || requiresLogin()) return false;
        if (!chatState.setContactGroup(cleanUserId, groupName)) return false;
        if (productionMode) {
            String owner = chatState.ownerUserId();
            enqueueIO(() -> historyStore.setContactGroup(owner, cleanUserId, ContactGroups.normalize(groupName)));
        }
        persistLegacyAndNotify();
        return true;
    }

    private void persistLegacyAndNotify() {
        if (!productionMode) {
            try {
                saveChatState();
            } catch (IOException ignored) {
            }
        }
        notifyStateChanged();
    }

    public void clearHistory(String userId) {
        String cleanUserId = clean(userId);
        if (!productionMode) {
            peerEpochs.put(cleanUserId, peerEpochs.getOrDefault(cleanUserId, 0) + 1);
            chatState.removeMessagesWith(cleanUserId);
            try {
                saveChatState();
            } catch (IOException ignored) {
            }
            notifyStateChanged();
            return;
        }
        String ownerUserId = chatState.ownerUserId();
        int clearGeneration = accountGeneration;
        client.clearHistory(cleanUserId, new RemoteIMClient.OperationCompletion() {
            @Override
            public void onSuccess() {
                runOnMain(() -> {
                    if (clearGeneration != accountGeneration || !ownerUserId.equals(chatState.ownerUserId())) return;
                    chatState.removeMessagesWith(cleanUserId);
                    peerEpochs.put(cleanUserId, peerEpochs.getOrDefault(cleanUserId, 0) + 1);
                    cancelConversationPage(cleanUserId);
                    enqueueIO(() -> { toolEvents.reset(); historyStore.deleteConversation(ownerUserId, cleanUserId); });
                    unreadByUserId.remove(cleanUserId);
                    hasEarlierByUserId.put(cleanUserId, false);
                    oldestLoadedCreatedAtByUserId.remove(cleanUserId);
                    oldestLoadedMessageIdByUserId.remove(cleanUserId);
                    notifyStateChanged();
                });
            }

            @Override
            public void onError(int code, String message) {
                if (!ownerUserId.equals(chatState.ownerUserId())) return;
                reportError(message == null || message.trim().isEmpty()
                    ? "清空聊天记录失败（" + code + "）"
                    : message);
            }
        });
    }

    public RemoteIMMessage sendTextMessage(String text) throws IOException {
        return sendTextMessage(text, null);
    }

    public RemoteIMMessage sendTextMessage(String text, RemoteIMQuote quote) throws IOException {
        return sendTextMessageTo(chatState.selectedPeerId(), text, quote);
    }

    public RemoteIMMessage sendTextMessageTo(String peer, String text, RemoteIMQuote quote) throws IOException {
        stopHumanTyping();
        RemoteIMMessage message = chatState.queueOutgoingTextTo(peer, text);
        message.setQuote(quote);
        if (!productionMode) {
            markMessageSentAndSave(message);
            return message;
        }
        persistMessage(message);
        notifyStateChanged();
        chat.sendMessage(message, sendCompletion(message));
        return message;
    }

    // 群发逐个收件人建立发送记录并汇总完成结果；单人失败不应中断剩余收件人。
    // 返回已接受的收件人数，最终失败明细经 completion 交付，避免把入队当成送达。
    public int broadcastText(
        List<String> rawUserIds,
        String text,
        BroadcastCompletion completion
    ) throws IOException {
        List<String> recipients = BroadcastSelectionPolicy.uniqueRecipientIds(rawUserIds);
        String cleanText = clean(text);
        if (recipients.isEmpty() || cleanText.isEmpty() || requiresLogin()) return 0;

        List<RemoteIMMessage> queued = new ArrayList<>();
        for (String userId : recipients) {
            RemoteIMMessage message = chatState.queueOutgoingTextTo(userId, cleanText);
            queued.add(message);
            if (productionMode) persistMessage(message);
        }
        notifyStateChanged();

        if (!productionMode) {
            for (RemoteIMMessage message : queued) {
                chatState.updateMessageStatus(message.id(), RemoteIMMessage.Status.SENT);
            }
            saveChatState();
            notifyStateChanged();
            if (completion != null) completion.onFinished(queued.size(), Collections.emptyList());
            return queued.size();
        }

        String ownerUserId = chatState.ownerUserId();
        int sendGeneration = accountGeneration;
        BroadcastDeliveryTracker tracker = new BroadcastDeliveryTracker(
            queued.size(),
            (total, failed) -> {
                if (completion != null) completion.onFinished(total, failed);
            }
        );
        for (RemoteIMMessage message : queued) {
            chat.sendMessage(message, new RemoteIMClient.SendCompletion() {
                    @Override
                    public void onSuccess(String remoteId, long createdAtMillis) {
                        runOnMain(() -> {
                            if (destroyed || sendGeneration != accountGeneration || !ownerUserId.equals(chatState.ownerUserId())) return;
                            chatState.updateMessageDelivery(message.id(), remoteId);
                            persistMessage(message);
                            notifyStateChanged();
                            tracker.record(message.toUserId(), true);
                        });
                    }

                    @Override
                    public void onError(int code, String description) {
                        runOnMain(() -> {
                            if (destroyed || sendGeneration != accountGeneration || !ownerUserId.equals(chatState.ownerUserId())) return;
                            chatState.updateMessageStatus(message.id(), RemoteIMMessage.Status.FAILED);
                            persistMessage(message);
                            notifyStateChanged();
                            // 不逐条 reportError；等全部回执到齐后一次列出失败的人。
                            tracker.record(message.toUserId(), false);
                        });
                    }
                }
            );
        }
        return queued.size();
    }

    public RemoteIMMessage sendApprovalDecision(
        String peerId,
        RemoteIMApprovalRequest request,
        RemoteIMApprovalAction action
    ) throws IOException {
        if (request == null || !request.allows(action)) {
            throw new IllegalArgumentException("该审批请求不允许此操作");
        }
        RemoteIMMessage message = chatState.queueOutgoingApprovalDecision(
            peerId,
            request.token(),
            action
        );
        if (!productionMode) {
            markMessageSentAndSave(message);
            return message;
        }
        persistMessage(message);
        notifyStateChanged();
        try {
            chat.sendMessage(message, sendCompletion(message));
        } catch (RuntimeException error) {
            chatState.updateMessageStatus(message.id(), RemoteIMMessage.Status.FAILED);
            persistMessage(message);
            notifyStateChanged();
            throw error;
        }
        return message;
    }

    public RemoteIMMessage sendImageMessage(
        String localPath,
        int width,
        int height,
        long sizeBytes
    ) throws IOException {
        return sendImageMessageTo(chatState.selectedPeerId(), localPath, width, height, sizeBytes);
    }

    public RemoteIMMessage sendImageMessageTo(String peer, String localPath, int width, int height, long sizeBytes)
            throws IOException {
        return sendImageMessageTo(peer, localPath, width, height, sizeBytes, null);
    }

    public RemoteIMMessage sendImageMessageTo(String peer, String localPath, int width, int height, long sizeBytes,
            RemoteIMQuote quote) throws IOException {
        RemoteIMMessage message = chatState.queueOutgoingImageTo(peer, localPath, width, height, sizeBytes);
        message.setQuote(quote);
        if (!productionMode) {
            markMessageSentAndSave(message);
            return message;
        }
        persistMessage(message);
        notifyStateChanged();
        chat.sendMessage(message, sendCompletion(message));
        return message;
    }

    public RemoteIMMessage sendVoiceMessage(String localPath, int durationSeconds) throws IOException {
        return sendVoiceMessageTo(chatState.selectedPeerId(), localPath, durationSeconds);
    }

    public RemoteIMMessage sendVoiceMessageTo(String peer, String localPath, int durationSeconds) throws IOException {
        return sendVoiceMessageTo(peer, localPath, durationSeconds, null);
    }

    public RemoteIMMessage sendVoiceMessageTo(String peer, String localPath, int durationSeconds, RemoteIMQuote quote)
            throws IOException {
        RemoteIMMessage message = chatState.queueOutgoingVoiceTo(peer, localPath, durationSeconds);
        message.setQuote(quote);
        if (!productionMode) {
            markMessageSentAndSave(message);
            return message;
        }
        persistMessage(message);
        notifyStateChanged();
        chat.sendMessage(message, sendCompletion(message));
        return message;
    }

    public RemoteIMMessage sendFileMessage(
        String localPath,
        String fileName,
        String mimeType,
        long sizeBytes
    ) throws IOException {
        return sendFileMessageTo(chatState.selectedPeerId(), localPath, fileName, mimeType, sizeBytes);
    }

    public RemoteIMMessage sendFileMessageTo(
            String peer, String localPath, String fileName, String mimeType, long sizeBytes) throws IOException {
        return sendFileMessageTo(peer, localPath, fileName, mimeType, sizeBytes, null);
    }

    public RemoteIMMessage sendFileMessageTo(String peer, String localPath, String fileName, String mimeType,
            long sizeBytes, RemoteIMQuote quote) throws IOException {
        RemoteIMMessage message = chatState.queueOutgoingFileTo(
            peer, localPath,
            fileName,
            mimeType,
            sizeBytes
        );
        message.setQuote(quote);
        if (!productionMode) {
            markMessageSentAndSave(message);
            return message;
        }
        persistMessage(message);
        notifyStateChanged();
        chat.sendMessage(message, sendCompletion(message));
        return message;
    }

    public RemoteIMMessage sendVideoMessageTo(String peer, RemoteIMVideoAttachment attachment) throws IOException {
        return sendVideoMessageTo(peer, attachment, null);
    }

    public RemoteIMMessage sendVideoMessageTo(String peer, RemoteIMVideoAttachment attachment, RemoteIMQuote quote)
            throws IOException {
        RemoteIMMessage message = chatState.queueOutgoingVideoTo(peer, attachment);
        message.setQuote(quote);
        if (!productionMode) { markMessageSentAndSave(message); return message; }
        persistMessage(message); notifyStateChanged();
        chat.sendMessage(message, sendCompletion(message));
        return message;
    }

    public static final class ForwardContentResult {
        public final List<RemoteIMMessage> accepted;
        public final String error;
        ForwardContentResult(List<RemoteIMMessage> accepted, String error) {
            this.accepted = Collections.unmodifiableList(new ArrayList<>(accepted)); this.error = error;
        }
    }
    // Ordinary forwarding of actual content from any UI source. Validation stays
    // on the existing I/O queue; the existing ordinary senders create real IDs
    // and own persistence/SDK delivery. A display ref is never an SDK identity.
    void sendForwardContentAsync(MessagePresentation.Forward content, String targetUserId,
            java.util.function.BooleanSupplier current, java.util.function.Consumer<ForwardContentResult> completed,
            java.util.function.Consumer<String> failed) {
        final int generation = accountGeneration;
        final String target = clean(targetUserId);
        if (content == null || content.parts.isEmpty() || target.isEmpty() || target.equals(chatState.ownerUserId())) {
            failed.accept("没有可转发的内容或目标无效"); return;
        }
        enqueueIO(() -> {
            Map<String, Long> sizes = new HashMap<>();
            try {
                if (!current.getAsBoolean() || generation != accountGeneration) return;
                for (MessagePresentation.ForwardPart part : content.parts) if (part.media != null) {
                    MessagePresentation.Media media = part.media;
                    if (media.local == null || media.local.resolvedPath.isEmpty()) throw new IOException("附件尚未加载，原消息已保留");
                    requireForwardingFile(media.local.resolvedPath, "附件");
                    long bytes = new File(media.local.resolvedPath).length();
                    if (bytes <= 0) throw new IOException("附件为空或已被移动，原消息已保留");
                    if (media.expectedBytes > 0 && bytes != media.expectedBytes) throw new IOException("附件已改变，原消息已保留");
                    sizes.put(media.key, bytes);
                }
                runOnMain(() -> {
                    if (generation != accountGeneration || !current.getAsBoolean()) return;
                    List<RemoteIMMessage> accepted = new ArrayList<>(); String failure = "";
                    for (MessagePresentation.ForwardPart part : content.parts) {
                        if (generation != accountGeneration || !current.getAsBoolean()) break;
                        try {
                            if (part.media == null) {
                                if (!part.rawText.trim().isEmpty()) accepted.add(sendTextMessageTo(target, part.rawText, null));
                            } else {
                                MessagePresentation.Media media = part.media; String path = media.local.resolvedPath;
                                long bytes = sizes.get(media.key);
                                switch (media.kind) {
                                    case IMAGE: accepted.add(sendImageMessageTo(target, path, media.width, media.height, bytes)); break;
                                    case VIDEO: accepted.add(sendVideoMessageTo(target, new RemoteIMVideoAttachment(path, media.coverPath,
                                        (int) Math.min(Integer.MAX_VALUE, media.durationMs / 1000), media.width, media.height, bytes))); break;
                                    case VOICE: accepted.add(sendVoiceMessageTo(target, path, (int) Math.min(Integer.MAX_VALUE, media.durationMs / 1000))); break;
                                    case AUDIO:
                                        // Generated music/audio is an ordinary file, never a
                                        // fabricated SDK voice recording or an implicit transcode.
                                    default: accepted.add(sendFileMessageTo(target, path, media.displayName,
                                        media.mimeType.isEmpty() ? "application/octet-stream" : media.mimeType, bytes));
                                }
                            }
                        } catch (IOException | RuntimeException problem) { failure = problem.getMessage() == null ? "部分内容未加入发送队列" : problem.getMessage(); break; }
                    }
                    if (generation != accountGeneration || !current.getAsBoolean()) return;
                    if (accepted.isEmpty()) failed.accept(failure.isEmpty() ? "没有内容加入发送队列" : failure);
                    else completed.accept(new ForwardContentResult(accepted, failure));
                });
            } catch (Exception failure) {
                runOnMain(() -> { if (generation == accountGeneration && current.getAsBoolean()) failed.accept(failure.getMessage()); });
            }
        });
    }

    public void forwardMessageAsync(RemoteIMMessage source, String targetUserId,
        java.util.function.Consumer<RemoteIMMessage> completed, java.util.function.Consumer<String> failed) {
        if (source == null) { failed.accept("消息不存在"); return; }
        RemoteIMMessage snapshot = source.snapshot();
        int generation = accountGeneration;
        enqueueIO(() -> {
            try {
                if (snapshot.imageAttachment() != null)
                    requireForwardingFile(snapshot.imageAttachment().localPath(), "图片");
                if (snapshot.voiceAttachment() != null)
                    requireForwardingFile(snapshot.voiceAttachment().localPath(), "语音");
                if (snapshot.videoAttachment() != null)
                    requireForwardingFile(snapshot.videoAttachment().localPath(), "视频");
                if (snapshot.fileAttachment() != null)
                    requireForwardingFile(snapshot.fileAttachment().localPath(), "文件");
                runOnMain(() -> {
                    if (generation != accountGeneration) return;
                    try { completed.accept(forwardMessage(snapshot, targetUserId, true)); }
                    catch (IOException | RuntimeException error) { failed.accept(error.getMessage()); }
                });
            } catch (Exception error) {
                runOnMain(() -> {
                    if (generation == accountGeneration)
                        failed.accept(error.getMessage());
                });
            }
        });
    }

    public RemoteIMMessage forwardMessage(RemoteIMMessage source, String targetUserId)
        throws IOException { return forwardMessage(source, targetUserId, false); }

    // 校验转发目标与原消息，再按消息类型复制正文或媒体引用并发往目标会话。
    // 只有 SDK 或本地队列确认接受后才返回新消息，失败时保留原消息不动。
    private RemoteIMMessage forwardMessage(RemoteIMMessage source, String targetUserId, boolean validated)
        throws IOException {
        if (source == null) throw new IllegalArgumentException("message is required");
        String target = clean(targetUserId);
        if (target.isEmpty() || target.equals(chatState.ownerUserId())) throw new IllegalArgumentException("target user is required");
        if (source.imageAttachment() != null) {
            RemoteIMImageAttachment item = source.imageAttachment();
            if (!validated) requireForwardingFile(item.localPath(), "图片");
            return sendImageMessageTo(target, item.localPath(), item.width(), item.height(), item.sizeBytes());
        }
        if (source.voiceAttachment() != null) {
            RemoteIMVoiceAttachment item = source.voiceAttachment();
            if (!validated) requireForwardingFile(item.localPath(), "语音");
            return sendVoiceMessageTo(target, item.localPath(), item.durationSeconds());
        }
        if (source.fileAttachment() != null) {
            RemoteIMFileAttachment item = source.fileAttachment();
            if (!validated) requireForwardingFile(item.localPath(), "文件");
            return sendFileMessageTo(target, item.localPath(), item.fileName(), item.mimeType(), item.sizeBytes());
        }
        if (source.videoAttachment() != null) {
            if (!validated) requireForwardingFile(source.videoAttachment().localPath(), "视频");
            return sendVideoMessageTo(target, source.videoAttachment());
        }
        return sendTextMessageTo(target, source.text(), null);
    }

    private static void requireForwardingFile(String path, String type) throws IOException {
        if (path == null || path.trim().isEmpty() || !new File(path).isFile()) {
            throw new IOException(type + "尚未下载完成或本地缓存已被清理");
        }
    }

    public void selectContact(String userId) {
        String previous = chatState.selectedPeerId();
        if (previous != null && !previous.equals(clean(userId))) cancelConversationPage(previous);
        chatState.selectPeer(userId);
        if (rooms() == null) unreadByUserId.remove(clean(userId));
        notifyStateChanged();
    }

    public void setConversationVisible(String userId, boolean visible) {
        if (!visible || !clean(userId).equals(visibleConversationUserId)) stopHumanTyping();
        String cleanUserId = clean(userId);
        if (visible) {
            if (!visibleConversationUserId.isEmpty() && !visibleConversationUserId.equals(cleanUserId))
                cancelConversationPage(visibleConversationUserId);
            if (!visibleGroupId.isEmpty()) setGroupConversationVisible(visibleGroupId, false);
            if (!visibleConversationUserId.equals(cleanUserId)) endReadVisit();
            visibleConversationUserId = cleanUserId;
            if (rooms() == null) unreadByUserId.remove(cleanUserId);
            else readVisibleHistory();
        } else if (visibleConversationUserId.equals(cleanUserId)) {
            endReadVisit();
            visibleConversationUserId = "";
            cancelConversationPage(cleanUserId);
            if (productionMode) chatState.retainRecentMessages(cleanUserId, 20);
        }
    }

    public int unreadCount(String userId) {
        return unreadByUserId.getOrDefault(clean(userId), 0);
    }

    public int totalUnreadCount() {
        int total = 0;
        for (int count : unreadByUserId.values()) total += count;
        for (int count : unreadByGroupId.values()) total += count;
        return total;
    }

    public RemoteIMClient.PresenceStatus presenceStatus(String userId) {
        return presenceByUserId.getOrDefault(clean(userId), RemoteIMClient.PresenceStatus.UNKNOWN);
    }

    public void loadInitialMessages(String userId) { loadMessagePage(userId, true); }

    public boolean loadEarlierMessages(String userId) {
        if (!productionMode || destroyed || requiresLogin() || clean(userId).isEmpty()
            || isLoadingMessages(userId) || !hasEarlierMessages(userId)) return false;
        loadMessagePage(userId, false);
        return true;
    }

    private void loadMessagePage(String userId, boolean initial) {
        if (!productionMode || destroyed || requiresLogin()) return;
        String peer = clean(userId), owner = chatState.ownerUserId();
        if (peer.isEmpty() || loadingPeers.contains(peer)) return;
        int generation = accountGeneration;
        int peerEpoch = conversationHistoryEpoch(peer);
        int request = pageRequests.getOrDefault(peer, 0) + 1;
        pageRequests.put(peer, request); loadingPeers.add(peer);
        java.util.concurrent.atomic.AtomicBoolean cancellation = new java.util.concurrent.atomic.AtomicBoolean();
        conversationPageCancellations.put(peer, cancellation);
        Long cursorTime = initial ? null : oldestLoadedCreatedAtByUserId.get(peer);
        String cursorId = initial ? null : oldestLoadedMessageIdByUserId.get(peer);
        enqueueIO(() -> {
            if (cancellation.get()) return;
            AndroidChatHistoryStore.Page page;
            try { page = historyStore.loadConversationPage(owner, peer, cursorTime, cursorId, 20); }
            catch (RuntimeException error) {
                runOnMain(() -> {
                    if (!cancellation.get() && generation == accountGeneration
                        && pageRequests.getOrDefault(peer, 0) == request) {
                        loadingPeers.remove(peer);
                        conversationPageCancellations.remove(peer, cancellation);
                    }
                });
                throw error;
            }
            runOnMain(() -> {
                if (cancellation.get() || generation != accountGeneration || !owner.equals(chatState.ownerUserId())
                    || peerEpoch != conversationHistoryEpoch(peer)
                    || pageRequests.getOrDefault(peer, 0) != request) return;
                loadingPeers.remove(peer);
                conversationPageCancellations.remove(peer, cancellation);
                java.util.Set<String> loadedIds = new java.util.HashSet<>();
                for (RemoteIMMessage message : chatState.messages()) loadedIds.add(message.id());
                List<RemoteIMMessage> additional = new ArrayList<>();
                for (RemoteIMMessage message : page.messages()) {
                    if (!loadedIds.contains(message.id()) && (message.remoteId().isEmpty()
                        || chatState.messageWithRemoteId(message.remoteId()) == null)) additional.add(message);
                }
                chatState.mergeMessages(additional);
                if (initial && peer.equals(visibleConversationUserId)) readVisibleHistory();
                hasEarlierByUserId.put(peer, page.hasEarlier());
                updateOldestLoadedCursor(peer, page.messages());
                notifyStateChanged();
            });
        });
    }

    private void cancelConversationPage(String peer) {
        java.util.concurrent.atomic.AtomicBoolean cancellation = conversationPageCancellations.remove(peer);
        if (cancellation != null) cancellation.set(true);
        pageRequests.put(peer, pageRequests.getOrDefault(peer, 0) + 1);
        loadingPeers.remove(peer);
    }

    int conversationHistoryEpoch(String peer) { return peerEpochs.getOrDefault(clean(peer), 0); }

    public List<RemoteIMMessageSearchHit> searchMessages(String query, int limit) {
        String cleanQuery = clean(query);
        if (cleanQuery.isEmpty() || requiresLogin()) return Collections.emptyList();
        if (productionMode) {
            return historyStore.searchMessages(chatState.ownerUserId(), cleanQuery, limit);
        }
        List<RemoteIMMessageSearchHit> hits = new ArrayList<>();
        String lowerQuery = cleanQuery.toLowerCase(java.util.Locale.ROOT);
        for (RemoteIMContact contact : chatState.contacts()) {
            for (RemoteIMMessage message : chatState.messagesWith(contact.userId())) {
                if (message.text().toLowerCase(java.util.Locale.ROOT).contains(lowerQuery)) {
                    hits.add(new RemoteIMMessageSearchHit(contact.userId(), message));
                }
            }
        }
        hits.sort((left, right) -> Long.compare(
            right.message().createdAtMillis(),
            left.message().createdAtMillis()
        ));
        return Collections.unmodifiableList(
            new ArrayList<>(hits.subList(0, Math.min(Math.max(limit, 1), hits.size())))
        );
    }

    public RemoteIMContact openMessageSearchHit(RemoteIMMessageSearchHit hit) {
        if (hit == null) return null;
        RemoteIMContact contact = null;
        for (RemoteIMContact candidate : chatState.contacts()) {
            if (candidate.userId().equals(hit.peerUserId())) {
                contact = candidate;
                break;
            }
        }
        if (contact == null) return null;
        selectContact(contact.userId());
        loadInitialMessages(contact.userId());
        chatState.mergeMessages(Collections.singletonList(hit.message()));
        return contact;
    }

    public RemoteIMMessage findQuotedMessage(String peerUserId, String remoteId) {
        String cleanPeerId = clean(peerUserId);
        String cleanRemoteId = clean(remoteId);
        if (cleanPeerId.isEmpty() || cleanRemoteId.isEmpty()) return null;
        RemoteIMMessage inMemory = chatState.messageWithRemoteId(cleanRemoteId);
        String owner = chatState.ownerUserId(), scope = toolCardScopeKey();
        if (inMemory != null && inMemory.toolCardJson().isEmpty()
                && ((owner.equals(inMemory.toUserId()) && cleanPeerId.equals(inMemory.fromUserId()))
                    || (owner.equals(inMemory.fromUserId()) && cleanPeerId.equals(inMemory.toUserId())))) return inMemory;
        for (RemoteIMMessage message : chatState.messages())
            if (AndroidChatHistoryStore.isQuotedToolCard(message, owner, cleanPeerId, cleanRemoteId, scope)) return message;
        if (!productionMode) return null;
        return null;
    }

    public void findQuotedMessage(
            String peer, String remoteId, java.util.function.Consumer<RemoteIMMessage> completion) {
        RemoteIMMessage cached = findQuotedMessage(peer, remoteId);
        if (cached != null || !productionMode) { completion.accept(cached); return; }
        String owner = chatState.ownerUserId();
        int generation = accountGeneration;
        String scope = toolCardScopeKey();
        int peerEpoch = peerEpochs.getOrDefault(clean(peer), 0);
        enqueueIO(() -> {
            RemoteIMMessage stored = historyStore.findQuotedMessage(owner, clean(peer), clean(remoteId), scope);
            runOnMain(() -> {
                if (generation != accountGeneration || peerEpoch != peerEpochs.getOrDefault(clean(peer), 0)
                        || !scope.equals(toolCardScopeKey())) return;
                if (stored != null) chatState.mergeMessages(Collections.singletonList(stored));
                completion.accept(stored);
            });
        });
    }

    private void updateOldestLoadedCursor(String peerId, List<RemoteIMMessage> pageMessages) {
        if (pageMessages == null || pageMessages.isEmpty()) return;
        RemoteIMMessage oldest = pageMessages.get(0);
        recordOldestLoadedCursor(peerId, oldest.createdAtMillis(), oldest.id());
    }

    void recordOldestLoadedCursor(String peerId, long createdAtMillis, String messageId) {
        String cleanPeerId = clean(peerId);
        String cleanMessageId = clean(messageId);
        if (cleanPeerId.isEmpty() || cleanMessageId.isEmpty()) return;
        oldestLoadedCreatedAtByUserId.put(cleanPeerId, createdAtMillis);
        oldestLoadedMessageIdByUserId.put(cleanPeerId, cleanMessageId);
    }

    Long oldestLoadedCreatedAt(String peerId) {
        return oldestLoadedCreatedAtByUserId.get(clean(peerId));
    }

    String oldestLoadedMessageId(String peerId) {
        return oldestLoadedMessageIdByUserId.get(clean(peerId));
    }

    public boolean hasEarlierMessages(String userId) {
        return hasEarlierByUserId.getOrDefault(clean(userId), false);
    }

    public void destroy() {
        if (!productionMode) return;
        retireChat();
        closeStudio();
        for (java.util.concurrent.atomic.AtomicBoolean cancellation : conversationPageCancellations.values())
            cancellation.set(true);
        for (java.util.concurrent.atomic.AtomicBoolean cancellation : groupPageCancellations.values())
            cancellation.set(true);
        conversationPageCancellations.clear(); groupPageCancellations.clear();
        cancelAccountRequests();
        selfAvatarUrl = null;
        authClient.setSessionTerminationListener(null);
        appForeground = false;
        mainHandler.removeCallbacks(sessionValidation);
        resetActivities();
        if (pendingStateNotification != null) {
            mainHandler.removeCallbacks(pendingStateNotification);
            pendingStateNotification = null;
        }
        if (remoteDesktop != null) remoteDesktop.destroy();
        destroyed = true;
        messageHistoryExecutor.shutdownNow();
        client.destroy();
        ioExecutor.execute(() -> { toolEvents.close(); historyStore.close(); });
        ioExecutor.shutdown();
    }

    private void connect() {
        if (requiresLogin() || !productionMode) return;
        String expectedUser = settings.loginUserId();
        int generation = accountGeneration;
        startChat(expectedUser);
        // Owner mail resumes even if Contacts has never been opened.
        StudioChannel channel = studio();
        if (channel != null) channel.refresh();
        connectionState = RemoteIMClient.ConnectionState.CONNECTING;
        connectionDetail = "连接中";
        notifyStateChanged();
        ioExecutor.execute(() -> {
            MaiChatAuthClient.Credential credential = null;
            String error = null;
            try {
                credential = authClient.credential();
                if (!expectedUser.equals(credential.userId))
                    throw new IOException("当前 MaiChat 账号与本机 IM 账号不一致");
                if (destroyed || generation != accountGeneration || !expectedUser.equals(settings.loginUserId())) return;
                historyStore.rememberToolScope(expectedUser, toolScope(credential.sdkAppId, expectedUser));
            } catch (Exception failure) {
                error = failure.getMessage();
            }
            MaiChatAuthClient.Credential signed = credential;
            String failureText = error;
            runOnMain(() -> {
                if (destroyed || generation != accountGeneration) return;
                if (failureText != null) {
                    if (!authClient.hasSession() || failureText.contains("不一致")) {
                        switchAccount(RemoteIMSettings.empty());
                    }
                    connectionState = RemoteIMClient.ConnectionState.FAILED;
                    connectionDetail = failureText;
                    reportError(failureText);
                    notifyStateChanged();
                    return;
                }
                acceptVerifiedToolCredential(signed);
                try {
                    client.connect(signed.sdkAppId, expectedUser, signed.userSig);
                } catch (RuntimeException failure) {
                    connectionState = RemoteIMClient.ConnectionState.FAILED;
                    connectionDetail = failure.getMessage() == null
                        ? "登录失败" : failure.getMessage();
                    reportError(connectionDetail);
                    notifyStateChanged();
                }
            });
        });
    }

    private void refreshContactMetadata() {
        if (!productionMode || requiresLogin()) return;
        List<String> userIds = new ArrayList<>();
        for (RemoteIMContact contact : chatState.contacts()) userIds.add(contact.userId());
        // 本人由 CONNECTED 的独立 getSelfProfile 加载；好友刷新不重复查询本人。
        refreshContactMetadata(userIds);
    }

    private void refreshContactMetadata(List<String> userIds) {
        if (!productionMode || userIds == null || (rooms() == null && userIds.isEmpty())) return;
        if (rooms() != null) {
            List<String> visible = new ArrayList<>();
            for (RemoteIMContact item : chatState.contacts())
                if (acceptedFriendUserIds.contains(item.userId())) visible.add(item.userId());
            rooms().observe(visible);
            return;
        }
        client.refreshProfiles(userIds);
        client.refreshAndSubscribePresence(userIds);
    }

    private RemoteIMClient.SendCompletion sendCompletion(RemoteIMMessage message) {
        int generation = accountGeneration;
        String ownerUserId = chatState.ownerUserId();
        return new RemoteIMClient.SendCompletion() {
            @Override
            public void onSuccess(String remoteId, long createdAtMillis) {
                runOnMain(() -> {
                    if (destroyed || generation != accountGeneration || !ownerUserId.equals(chatState.ownerUserId())) return;
                    chatState.updateMessageDelivery(message.id(), remoteId);
                    persistMessage(message);
                    notifyStateChanged();
                });
            }

            @Override
            public void onError(int code, String description) {
                runOnMain(() -> {
                    if (destroyed || generation != accountGeneration || !ownerUserId.equals(chatState.ownerUserId())) return;
                    chatState.updateMessageStatus(message.id(), RemoteIMMessage.Status.FAILED);
                    persistMessage(message);
                    reportError(description == null || description.trim().isEmpty()
                        ? "消息发送失败（" + code + "）"
                        : description);
                    notifyStateChanged();
                });
            }
        };
    }

    private void receive(RemoteIMMessage incoming) { receive(incoming, null); }

    private boolean toolContextCurrent(RemoteIMIngress.Scope scope, String stableScope, int generation) {
        return productionMode && !destroyed && !requiresLogin() && generation == accountGeneration
            && scope.ownerId.equals(settings.loginUserId()) && stableScope.equals(toolCardScopeKey())
            && currentSdkAppId() == scope.sdkAppId
            && client != null && client.isIngressScopeCurrent(scope);
    }

    private void receiveToolFrame(RemoteIMIngress.Scope scope, String peer, byte[] raw, String remoteId, long createdAt,
            java.util.function.BooleanSupplier admitted) {
        String stableScope = toolCardScopeKey();
        int generation = accountGeneration, peerEpoch = peerEpochs.getOrDefault(peer, 0);
        Map<String, Integer> publicationEpochs = new HashMap<>(peerEpochs);
        java.util.function.BooleanSupplier current = () -> toolContextCurrent(scope, stableScope, generation)
            && peerEpoch == peerEpochs.getOrDefault(peer, 0) && admitted.getAsBoolean();
        if (!current.getAsBoolean()) return;
        ioExecutor.execute(() -> {
            if (!current.getAsBoolean()) return;
            try {
                historyStore.setToolScope(stableScope);
                List<AndroidRemoteToolEvents.Publication> cards = toolEvents.ingest(scope.ownerId, stableScope, peer,
                    raw, remoteId, createdAt, System.currentTimeMillis(), current);
                runHistoryCompletion(() -> {
                    if (!current.getAsBoolean()) return;
                    publishToolPublications(cards, publicationEpochs);
                });
            } catch (Exception | LinkageError failure) {
                runHistoryCompletion(() -> {
                    if (current.getAsBoolean()) reportError(failure instanceof AndroidRemoteToolEvents.RestoreBudgetException
                        ? "工具详情超出本机恢复窗口，已保留原有记录" : "工具消息未能保存到本地，请检查本机存储");
                });
            }
        });
    }

    private void publishToolCard(AndroidRemoteToolEvents.Publication publication) {
        RemoteIMMessage card = publication.message;
        String peer = card.fromUserId();
        boolean known = contactExists(peer);
        if (!known) { chatState.upsertContact(new RemoteIMContact(peer, peer)); persistContact(findContact(peer)); }
        boolean replaced = chatState.enrichPersistedMessage(card);
        if (!replaced && (publication.inserted || !publication.live)) chatState.addRestoredMessage(card);
        if (publication.inserted && publication.live) {
            if (!visibleConversationUserId.equals(peer)) unreadByUserId.put(peer, unreadByUserId.getOrDefault(peer, 0) + 1);
            if (listener != null) listener.onNewIncomingMessage(card, visibleConversationUserId.equals(peer));
        }
        if (!visibleConversationUserId.equals(peer)) chatState.retainRecentMessages(peer, 20);
        if (!known) refreshContactMetadata(Collections.singletonList(peer));
        notifyStateChanged();
    }

    /** 单条入站也会首次恢复其他 peer；每个回执必须保留 writer 开始前各自的撤销边界。 */
    void publishToolPublications(List<AndroidRemoteToolEvents.Publication> publications, Map<String, Integer> epochs) {
        for (AndroidRemoteToolEvents.Publication publication : publications) {
            String peer = publication.message.fromUserId();
            if (epochs.getOrDefault(peer, 0).equals(peerEpochs.getOrDefault(peer, 0))) publishToolCard(publication);
        }
    }

    private void restoreToolHistory() {
        if (requiresLogin() || currentSdkAppId() <= 0) return;
        RemoteIMIngress.Scope scope = new RemoteIMIngress.Scope(currentSdkAppId(), settings.loginUserId(), client.ingressLoginEpoch());
        String stableScope = toolCardScopeKey(), visiblePeer = chatState.selectedPeerId();
        int generation = accountGeneration;
        Map<String, Integer> restoredPeerEpochs = new HashMap<>(peerEpochs);
        java.util.function.BooleanSupplier current = () -> toolContextCurrent(scope, stableScope, generation);
        ioExecutor.execute(() -> {
            if (!current.getAsBoolean()) return;
            try {
                historyStore.setToolScope(stableScope);
                toolEvents.reset();
                List<AndroidRemoteToolEvents.Publication> recovered = toolEvents.restore(scope.ownerId, stableScope,
                    System.currentTimeMillis(), current);
                if (!current.getAsBoolean()) return;
                List<RemoteIMMessage> summaries = historyStore.loadConversationSummaries(scope.ownerId);
                List<RemoteIMMessage> visible = visiblePeer == null || visiblePeer.isEmpty() ? Collections.emptyList()
                    : historyStore.loadConversationPage(scope.ownerId, visiblePeer, null, null, 20).messages();
                runHistoryCompletion(() -> {
                    if (!current.getAsBoolean()) return;
                    publishToolPublications(recovered, restoredPeerEpochs);
                    publishRestoredToolMessages(summaries, restoredPeerEpochs);
                    publishRestoredToolMessages(visible, restoredPeerEpochs);
                    notifyStateChanged();
                });
            } catch (Exception | LinkageError failure) {
                runHistoryCompletion(() -> { if (current.getAsBoolean()) reportError(failure instanceof AndroidRemoteToolEvents.RestoreBudgetException
                    ? "工具详情超出本机恢复窗口，已保留原有记录" : "工具历史暂时无法恢复，请检查本机存储"); });
            }
        });
    }

    /** 必须在主线程逐 peer 核对加载前的撤销代际；重连恢复不能重新插入已经清空的历史。 */
    void publishRestoredToolMessages(List<RemoteIMMessage> messages, Map<String, Integer> epochs) {
        String owner = chatState.ownerUserId();
        for (RemoteIMMessage message : messages) {
            String peer = owner.equals(message.toUserId()) ? message.fromUserId()
                : owner.equals(message.fromUserId()) ? message.toUserId() : "";
            if (peer.isEmpty() || !epochs.getOrDefault(peer, 0).equals(peerEpochs.getOrDefault(peer, 0))) continue;
            if (!contactExists(peer)) chatState.upsertContact(new RemoteIMContact(peer, peer));
            if (!chatState.enrichPersistedMessage(message)) chatState.addRestoredMessage(message);
        }
    }

    private boolean ingressCurrent(RemoteIMIngress.Metadata metadata, int generation, long authGeneration) {
        return productionMode && !destroyed && !requiresLogin() && generation == accountGeneration && authClient != null
            && authGeneration == authClient.accountSessionGeneration() && settings.loginUserId().equals(metadata.scope.ownerId)
            && currentSdkAppId() == metadata.scope.sdkAppId && client != null && client.isIngressScopeCurrent(metadata.scope);
    }

    private java.util.concurrent.CompletableFuture<RemoteIMIngress.Stored> persistRawIncoming(RemoteIMIngress.Metadata metadata) {
        java.util.concurrent.CompletableFuture<RemoteIMIngress.Stored> unavailable = new java.util.concurrent.CompletableFuture<>();
        if (ingressWriter == null || authClient == null) {
            unavailable.completeExceptionally(new IllegalStateException("本机历史 writer 不可用")); return unavailable;
        }
        int generation = accountGeneration; long authGeneration = authClient.accountSessionGeneration();
        java.util.function.BooleanSupplier current = () -> ingressCurrent(metadata, generation, authGeneration);
        java.util.concurrent.CompletableFuture<RemoteIMIngress.Stored> saved = ingressWriter.initial(metadata, current);
        saved.thenAccept(receipt -> {
            if (!receipt.inserted) return;
            runHistoryCompletion(() -> {
                if (!current.getAsBoolean() || !receipt.isCurrent()) return;
                RemoteIMMessage initial = metadata.message();
                applyIncomingMessage(initial, activities.get(initial.fromUserId()), true);
            });
        });
        return saved;
    }

    private void receiveTracked(RemoteIMMessage incoming, RemoteIMClient.IncomingTicket ticket) {
        ticket.stored.whenComplete((receipt, failure) -> {
            if (failure != null || receipt == null || ingressWriter == null) return;
            java.util.function.BooleanSupplier current = () -> !destroyed && !requiresLogin() && receipt.isCurrent()
                && client != null && client.isIngressScopeCurrent(ticket.metadata.scope)
                && settings.loginUserId().equals(ticket.metadata.scope.ownerId) && currentSdkAppId() == ticket.metadata.scope.sdkAppId;
            if (!current.getAsBoolean()) return;
            ingressWriter.enrich(ticket.metadata, receipt, incoming.snapshot(), current).whenComplete((ready, error) -> {
                if (error != null) return;
                runHistoryCompletion(() -> {
                    if (!current.getAsBoolean()) return;
                    if (chatState.enrichPersistedMessage(ready)) {
                        // Download completion can leave the planned path and all
                        // visible metadata unchanged. Wake the retained row anyway.
                        if (ready.imageAttachment() != null || ready.videoAttachment() != null) mediaRevision++;
                        notifyStateChanged();
                    }
                });
            });
        });
    }

    private void receive(RemoteIMMessage incoming, RemoteIMClient.IncomingTicket ticket) {
        if (incoming == null || !incoming.toolCardJson().isEmpty()) return;
        if (ticket != null) {
            receiveTracked(incoming, ticket);
            return;
        }
        if (requiresLogin() || !chatState.ownerUserId().equals(incoming.toUserId())) return;
        // 旧版控制帧不能进入会话或触发远控。
        if (RemoteDesktopSignal.isSignal(incoming.text())) return;
        String owner = chatState.ownerUserId();
        int generation = accountGeneration;
        int peerEpoch = peerEpochs.getOrDefault(incoming.fromUserId(), 0);
        RemoteIMActivitySignal replacedActivity = activities.get(incoming.fromUserId());
        enqueueIO(() -> {
            boolean duplicate = !incoming.remoteId().isEmpty() && historyStore.containsRemoteId(owner, incoming.remoteId());
            runOnMain(() -> {
                if (duplicate || generation != accountGeneration
                    || peerEpoch != peerEpochs.getOrDefault(incoming.fromUserId(), 0)
                    || !incoming.remoteId().isEmpty() && chatState.messageWithRemoteId(incoming.remoteId()) != null) return;
                applyIncomingMessage(incoming, replacedActivity);
            });
        });
    }

    // 作用：将入站消息与会话历史、未读数和活动状态合并。
    private void applyIncomingMessage(RemoteIMMessage incoming, RemoteIMActivitySignal replacedActivity) {
        applyIncomingMessage(incoming, replacedActivity, false);
    }
    private void applyIncomingMessage(RemoteIMMessage incoming, RemoteIMActivitySignal replacedActivity, boolean persisted) {
        RemoteIMVideoAttachment preparedVideo = pendingVideoMedia.remove(incoming.remoteId());
        if (preparedVideo != null && incoming.videoAttachment() != null)
            incoming = incoming.withVideoAttachment(preparedVideo);
        RemoteIMActivitySignal currentActivity = activities.get(incoming.fromUserId());
        if (replacedActivity != null && currentActivity != null
                && replacedActivity.activityId.equals(currentActivity.activityId)) {
            activities.clear(incoming.fromUserId());
        }
        boolean knownContact = contactExists(incoming.fromUserId());
        int previousMessageCount = chatState.messages().size();

        RemoteIMMessage message;
        if (persisted) {
            if (!knownContact) chatState.upsertContact(new RemoteIMContact(incoming.fromUserId(), incoming.fromUserId()));
            chatState.addRestoredMessage(incoming); message = incoming;
        } else if (incoming.imageAttachment() != null) {
            RemoteIMImageAttachment image = incoming.imageAttachment();
            message = chatState.receiveImage(
                image.localPath(),
                incoming.fromUserId(),
                image.width(),
                image.height(),
                image.sizeBytes(),
                incoming.remoteId(),
                incoming.createdAtMillis(),
                incoming.origin(),
                incoming.text(),
                incoming.captionAbove()
            );
        } else if (incoming.voiceAttachment() != null) {
            RemoteIMVoiceAttachment voice = incoming.voiceAttachment();
            message = chatState.receiveVoice(
                voice.localPath(),
                voice.durationSeconds(),
                incoming.fromUserId(),
                incoming.remoteId(),
                incoming.createdAtMillis(),
                incoming.origin()
            );
        } else if (incoming.videoAttachment() != null) {
            RemoteIMVideoAttachment video = incoming.videoAttachment();
            message = chatState.receiveVideo(
                video.localPath(),
                video.coverPath(),
                video.durationSeconds(),
                video.width(),
                video.height(),
                video.sizeBytes(),
                incoming.fromUserId(),
                incoming.remoteId(),
                incoming.createdAtMillis(),
                incoming.origin(),
                incoming.text(),
                incoming.captionAbove()
            );
        } else if (incoming.fileAttachment() != null) {
            RemoteIMFileAttachment file = incoming.fileAttachment();
            message = chatState.receiveFile(
                file.localPath(),
                incoming.fromUserId(),
                file.fileName(),
                file.mimeType(),
                file.sizeBytes(),
                incoming.remoteId(),
                incoming.createdAtMillis(),
                incoming.origin(),
                incoming.text(),
                incoming.captionAbove()
            );
        } else {
            message = chatState.receiveText(
                incoming.text(),
                incoming.fromUserId(),
                incoming.remoteId(),
                incoming.createdAtMillis(),
                incoming.origin(),
                incoming.approvalRequest(),
                incoming.approvalDecision()
            );
        }
        message.setQuote(incoming.quote());
        boolean wasInserted = chatState.messages().size() > previousMessageCount;
        RemoteIMContact contact = findContact(incoming.fromUserId());
        persistContact(contact);
        if (!persisted) persistMessage(message);
        boolean visible = visibleConversationUserId.equals(incoming.fromUserId())
                && (rooms() == null || readingRoom());
        if (persisted && wasInserted && visible) reportRead(false, incoming.fromUserId(), incoming.remoteId());
        if (wasInserted && !visible) {
            unreadByUserId.put(
                incoming.fromUserId(),
                unreadByUserId.getOrDefault(incoming.fromUserId(), 0) + 1
            );
        }
        if (!visibleConversationUserId.equals(incoming.fromUserId()))
            chatState.retainRecentMessages(incoming.fromUserId(), 20);
        if (!knownContact) {
            refreshContactMetadata(Collections.singletonList(incoming.fromUserId()));
        }
        if (wasInserted && !roomFlags(false, incoming.fromUserId()).muted) {
            listener.onNewIncomingMessage(
                message,
                visible
            );
        }
        notifyStateChanged();
    }

    private boolean contactExists(String userId) {
        for (RemoteIMContact contact : chatState.contacts()) {
            if (contact.userId().equals(userId)) return true;
        }
        return false;
    }

    private RemoteIMContact findContact(String userId) {
        for (RemoteIMContact contact : chatState.contacts()) {
            if (contact.userId().equals(userId)) return contact;
        }
        return new RemoteIMContact(userId, userId);
    }

    private void persistMessage(RemoteIMMessage message) {
        if (productionMode) {
            String owner = chatState.ownerUserId();
            RemoteIMMessage snapshot = message.snapshot();
            enqueueIO(() -> historyStore.upsertMessage(owner, snapshot));
        }
    }

    private void markMessageSentAndSave(RemoteIMMessage message) throws IOException {
        chatState.updateMessageStatus(message.id(), RemoteIMMessage.Status.SENT);
        saveChatState();
    }

    private RemoteIMSettings loadSettings() {
        try {
            return settingsStore.load();
        } catch (IOException error) {
            return RemoteIMSettings.empty();
        }
    }

    private ChatState loadLegacyChatState() {
        String ownerUserId = requiresLogin() ? FALLBACK_OWNER_USER_ID : settings.loginUserId();
        try {
            return legacyHistoryStore.load(ownerUserId);
        } catch (IOException error) {
            return new ChatState(ownerUserId);
        }
    }

    private ChatState readProductionChatState(RemoteIMSettings account) {
        String ownerUserId = account.requiresLogin() ? FALLBACK_OWNER_USER_ID : account.loginUserId();
        if (account.requiresLogin()) { knownToolScope = ""; historyStore.setToolScope(""); return new ChatState(ownerUserId); }
        String displayScope = historyStore.loadToolScope(ownerUserId);
        MaiChatAuthClient.Credential credential = imCredential;
        if (credential != null && credential.sdkAppId > 0 && ownerUserId.equals(credential.userId))
            displayScope = toolScope(credential.sdkAppId, ownerUserId);
        knownToolScope = displayScope;
        historyStore.setToolScope(displayScope);
        ChatState state = new ChatState(ownerUserId);
        state.setContactGroups(historyStore.loadContactGroups(ownerUserId));
        for (RemoteIMContact contact : historyStore.loadContacts(ownerUserId)) {
            state.upsertContact(contact);
        }
        state.mergeMessages(historyStore.loadConversationSummaries(ownerUserId));
        if (!state.contacts().isEmpty()) state.selectPeer(state.contacts().get(0).userId());
        return state;
    }

    private void ensureDefaultContactIfNeeded() {
        if (requiresLogin()) return;
        if (chatState.contacts().isEmpty()) {
            chatState.upsertContact(new RemoteIMContact(DEFAULT_CONTACT_USER_ID, DEFAULT_CONTACT_USER_ID));
            chatState.selectPeer(DEFAULT_CONTACT_USER_ID);
        } else if (chatState.selectedPeerId() == null) {
            chatState.selectPeer(chatState.contacts().get(0).userId());
        }
    }

    private void notifyStateChanged() {
        if (listener == null) return;
        if (mainHandler == null) {
            listener.onStateChanged();
            return;
        }
        Runnable schedule = () -> {
            if (pendingStateNotification != null) return;
            pendingStateNotification = () -> {
                pendingStateNotification = null;
                listener.onStateChanged();
            };
            mainHandler.post(pendingStateNotification);
        };
        if (Looper.myLooper() == Looper.getMainLooper()) schedule.run();
        else mainHandler.post(schedule);
    }

    private void reportError(String message) {
        if (listener == null) return;
        runOnMain(() -> listener.onError(message == null ? "操作失败" : message));
    }

    private void runOnMain(Runnable runnable) {
        if (destroyed) return;
        if (mainHandler == null || Looper.myLooper() == Looper.getMainLooper()) runnable.run();
        else mainHandler.post(() -> { if (!destroyed) runnable.run(); });
    }

    private static String clean(String value) {
        return value == null ? "" : value.trim();
    }

    private void applyGroupIncoming(String owner, RemoteIMGroupMessage message, boolean persisted) {
        if (requiresLogin() || !owner.equals(chatState.ownerUserId()) || !mergeGroupMessage(message)) return;
        if (!persisted) persistGroupMessage(message);
        refreshGroupSenderNames(Collections.singletonList(message));
        boolean visible = message.groupId().equals(visibleGroupId) && (rooms() == null || readingRoom());
        if (persisted && visible && !message.senderId().equals(owner))
            reportRead(true, message.groupId(), message.remoteId());
        if (!message.senderId().equals(owner) && !visible) {
            unreadByGroupId.put(message.groupId(), groupUnreadCount(message.groupId()) + 1);
            if (listener != null && rooms() != null && !roomFlags(true, message.groupId()).muted)
                listener.onGroupArrival(message);
        }
        if (!groupsById.containsKey(message.groupId())) refreshJoinedGroups();
        notifyStateChanged();
    }

    private final class ClientListener implements RemoteIMClient.Listener {
        @Override public void onChatConnection(ChatRooms route, boolean online) {
            runOnMain(() -> {
                if (destroyed || rooms() != route) return;
                roomConnectionFailed = !online;
                if (online) {
                    readVisibleHistory();
                    refreshUnread(route);
                    refreshAcceptedFriends();
                    refreshContactMetadata();
                    refreshJoinedGroups();
                    AvatarImageLoader.beginConnection();
                } else {
                    invalidateUnreadRefresh();
                    presenceByUserId.clear();
                }
                notifyStateChanged();
            });
        }
        @Override public void onRoomChanges(ChatRooms route) {
            runOnMain(() -> { if (!destroyed && route == rooms()) notifyStateChanged(); });
        }
        @Override public void onDirectory(ChatRooms route, Map<String,String> avatars,
                Map<String,RemoteIMClient.PresenceStatus> states) {
            runOnMain(() -> {
                if (destroyed || rooms() != route || !chat.ready()) return;
                refreshUnread(route);
                String self = chatState.ownerUserId();
                boolean changed = false;
                for (RemoteIMContact old : new ArrayList<>(chatState.contacts())) {
                    String id = old.userId();
                    if (!acceptedFriendUserIds.contains(id)) continue;
                    if (states.containsKey(id) && presenceByUserId.put(id,states.get(id)) != states.get(id))
                        changed = true;
                    if (avatars.containsKey(id) && !old.avatarUrl().equals(avatars.get(id))) {
                        RemoteIMContact update = chatState.replaceAvatar(id, avatars.get(id));
                        if (update != null) {
                            persistContact(update);
                            if (!update.avatarUrl().isEmpty()) AvatarImageLoader.prefetch(update.avatarUrl());
                            changed = true;
                        }
                    }
                }
                if (avatars.containsKey(self) && avatarRequest == null && !avatars.get(self).equals(selfAvatarUrl)) {
                    installSelfProfile(self, selfProfile().displayName(), avatars.get(self));
                    changed = true;
                }
                if (changed) notifyStateChanged();
            });
        }
        @Override public java.util.concurrent.CompletableFuture<Boolean> recall(String owner, String peer,
                String group, String id, String sender, long time, java.util.function.BooleanSupplier current) {
            return java.util.concurrent.CompletableFuture.supplyAsync(() -> {
                if (!current.getAsBoolean() || peer.isEmpty() == group.isEmpty()) return false;
                if (group.isEmpty()) {
                    RemoteIMMessage removed = historyStore.recallDirect(owner, peer, id, sender, time);
                    runOnMain(() -> {
                        if (!current.getAsBoolean() || !owner.equals(chatState.ownerUserId())) return;
                        if (!chatState.enrichPersistedMessage(removed)) chatState.addRestoredMessage(removed);
                        notifyStateChanged();
                    });
                } else {
                    RemoteIMGroupMessage removed = historyStore.recallGroup(owner,group,id,sender,time);
                    runOnMain(() -> {
                        if (!current.getAsBoolean() || !owner.equals(chatState.ownerUserId())) return;
                        mergeGroupMessage(removed);
                        notifyStateChanged();
                    });
                }
                return current.getAsBoolean();
            }, ioExecutor);
        }
        @Override public void unavailable(String message) { reportError(message); }

        @Override public java.util.concurrent.CompletableFuture<Boolean> persist(
                RemoteIMMessage message, java.util.function.BooleanSupplier current) {
            String owner = message.toUserId();
            return java.util.concurrent.CompletableFuture.supplyAsync(() -> {
                if (!current.getAsBoolean()) return false;
                RemoteIMIngress.Stored result = historyStore.insertInitialMetadata(owner, message);
                if (result.inserted) runOnMain(() -> {
                    if (current.getAsBoolean() && owner.equals(chatState.ownerUserId()))
                        applyIncomingMessage(message, activities.get(message.fromUserId()), true);
                });
                return current.getAsBoolean();
            }, ioExecutor);
        }

        @Override public java.util.concurrent.CompletableFuture<Boolean> persist(
                String owner, RemoteIMGroupMessage message, java.util.function.BooleanSupplier current) {
            return java.util.concurrent.CompletableFuture.supplyAsync(() -> {
                if (!current.getAsBoolean()) return false;
                if (historyStore.insertIncomingGroup(owner, message)) runOnMain(() -> {
                    if (current.getAsBoolean()) applyGroupIncoming(owner, message, true);
                });
                return current.getAsBoolean();
            }, ioExecutor);
        }

        @Override public java.util.concurrent.CompletableFuture<Boolean> receiveRelay(
                String owner, String sender, String payload, long created) {
            SessionRelay binding = relay;
            if (binding == null || !binding.live()) return java.util.concurrent.CompletableFuture.completedFuture(false);
            return binding.receive(owner, sender, payload, created);
        }

        @Override public boolean acceptsOrdinary() { return !destroyed && chat == client; }
        @Override public void onOrdinaryRecall(String owner, String id, java.util.function.BooleanSupplier valid) {
            int generation = accountGeneration;
            java.util.function.BooleanSupplier current = () -> valid.getAsBoolean() && acceptsOrdinary()
                && generation == accountGeneration && owner.equals(chatState.ownerUserId());
            ioExecutor.execute(() -> {
                if (!current.getAsBoolean()) return;
                try {
                    historyStore.resolveRecall(owner, id, (peer, group, sender, created) ->
                        recall(owner, peer, group, id, sender, created, current).whenComplete((ok, error) -> {
                            if (error != null && current.getAsBoolean()) reportError("撤回消息未能保存");
                        }));
                } catch (RuntimeException error) {
                    if (current.getAsBoolean()) reportError("撤回消息未能保存");
                }
            });
        }
        @Override public void onStudio(String login, String sender, StudioFrame frame, StudioInbox.Download download) {
            int generation = accountGeneration;
            runOnMain(() -> {
                if (destroyed || generation != accountGeneration || !settings.loginUserId().equals(login)) return;
                StudioChannel channel = studio();
                if (channel != null) channel.receive(login, sender, frame, download);
            });
        }

        @Override public void onSelfProfileUpdated(RemoteIMClient.SelfProfile profile) {
            if (rooms() != null) return;
            final int generation = accountGeneration;
            runOnMain(() -> {
                if (generation != accountGeneration || requiresLogin() ||
                        !settings.loginUserId().equals(profile.imUserId) ||
                        !client.isSelfProfileReadCurrent(profile)) return;
                installSelfProfile(profile.imUserId, profile.nickname, profile.avatarUrl);
                notifyStateChanged();
            });
        }
        @Override
        public void onConnectionStateChanged(
            RemoteIMClient.ConnectionState state,
            String detail
        ) {
            runOnMain(() -> {
                if (state != RemoteIMClient.ConnectionState.CONNECTED) {
                    resetActivities();
                    if (listener != null) listener.onActivityChanged(visibleConversationUserId);
                }
                connectionState = state;
                connectionDetail = detail;
                if (state == RemoteIMClient.ConnectionState.FAILED
                    && "登录凭证已过期，请重新登录".equals(detail)
                    && authClient.hasSession()) {
                    retryConnection();
                    return;
                }
                if (state == RemoteIMClient.ConnectionState.CONNECTED) {
                    restoreToolHistory();
                    final int generation = accountGeneration;
                    final String owner = settings.loginUserId();
                    if (rooms() == null) client.getSelfProfile(owner,
                        () -> !destroyed && generation == accountGeneration &&
                            owner.equals(settings.loginUserId()),
                        new RemoteIMClient.SelfProfileCompletion() {
                            @Override public void onSuccess(RemoteIMClient.SelfProfile profile) {
                                if (generation == accountGeneration) onSelfProfileUpdated(profile);
                            }
                            @Override public void onError(int code, String message) { }
                        });
                    AvatarImageLoader.beginConnection();
                    for (RemoteIMContact contact : chatState.contacts())
                        AvatarImageLoader.prefetch(contact.avatarUrl());
                    refreshContactMetadata();
                    refreshAcceptedFriends();
                    refreshJoinedGroups();
                }
                notifyStateChanged();
            });
        }

        @Override
        public void onVideoMediaUpdated(
                String sender, String recipient, String remoteId, RemoteIMVideoAttachment attachment) {
            runOnMain(() -> {
                if (requiresLogin() || !chatState.ownerUserId().equals(recipient)) return;
                pendingVideoMedia.put(remoteId, attachment);
                if (pendingVideoMedia.size() > 128)
                    pendingVideoMedia.remove(pendingVideoMedia.keySet().iterator().next());
                RemoteIMMessage current = chatState.updateVideoMedia(remoteId, attachment);
                if (current != null) {
                    pendingVideoMedia.remove(remoteId); persistMessage(current);
                } else {
                    enqueueIO(() -> {
                        RemoteIMMessage stored = historyStore.messageWithRemoteId(recipient, sender, remoteId);
                        // Never restore a video after recall has removed its attachment metadata.
                        if (stored != null && stored.videoAttachment() != null)
                            historyStore.upsertMessage(recipient, stored.withVideoAttachment(attachment));
                    });
                }
                mediaRevision++; notifyStateChanged();
            });
        }

        @Override
        public void onIncomingActivity(String sender, String recipient, RemoteIMActivitySignal signal) {
            runOnMain(() -> {
                if (requiresLogin() || !chatState.ownerUserId().equals(recipient)
                    || sender.equals(recipient) || !contactExists(sender)) return;
                if (activities.receive(sender, signal, android.os.SystemClock.elapsedRealtime()) && listener != null) {
                    listener.onActivityChanged(sender);
                }
                scheduleActivityExpiry();
            });
        }

        @Override public void onIncomingToolFrame(RemoteIMIngress.Scope scope, String peer, byte[] raw,
                String remoteId, long createdAtMillis) {
            onIncomingToolFrame(scope, peer, raw, remoteId, createdAtMillis, () -> true);
        }

        @Override public void onIncomingToolFrame(RemoteIMIngress.Scope scope, String peer, byte[] raw,
                String remoteId, long createdAtMillis, java.util.function.BooleanSupplier earliestGuard) {
            java.util.function.BooleanSupplier callbackGuard = captureToolFrameGuard(scope, peer);
            java.util.function.BooleanSupplier admitted = () -> earliestGuard != null
                && earliestGuard.getAsBoolean() && callbackGuard.getAsBoolean();
            runOnMain(() -> {
                if (admitted.getAsBoolean()) receiveToolFrame(scope, peer, raw, remoteId, createdAtMillis, admitted);
            });
        }

        @Override public java.util.function.BooleanSupplier captureToolFrameGuard(RemoteIMIngress.Scope scope, String peer) {
            String stableScope = toolCardScopeKey();
            int generation = accountGeneration, peerEpoch = peerEpochs.getOrDefault(peer, 0);
            return () -> toolContextCurrent(scope, stableScope, generation) && peerEpoch == peerEpochs.getOrDefault(peer, 0);
        }

        @Override
        public void onIncomingMessage(RemoteIMMessage message) {
            runOnMain(() -> receive(message));
        }

        @Override public java.util.concurrent.CompletableFuture<RemoteIMIngress.Stored> persistRawMetadata(RemoteIMIngress.Metadata metadata) {
            return persistRawIncoming(metadata);
        }

        @Override public void onRawPersistenceFailure(RemoteIMIngress.Scope scope) {
            if (!destroyed && !requiresLogin() && client != null && client.isIngressScopeCurrent(scope)
                    && settings.loginUserId().equals(scope.ownerId)) reportError("本机消息元数据保存失败，请检查本机存储");
        }

        @Override public void onIncomingMessage(RemoteIMMessage message, RemoteIMClient.IncomingTicket ticket) {
            runOnMain(() -> receive(message, ticket));
        }

        @Override public void onGroupMembershipChanged() {
            runOnMain(RemoteIMSessionController.this::refreshJoinedGroups);
        }

        @Override public void onIncomingGroupText(String ownerUserId, RemoteIMGroupMessage message) {
            runOnMain(() -> {
                if (acceptsOrdinary()) applyGroupIncoming(ownerUserId, message, false);
            });
        }

        @Override
        public void onProfilesUpdated(List<RemoteIMContact> contacts) {
            onProfilesUpdated(contacts, client == null ? -1 : client.selfProfileReadRevision());
        }

        @Override
        public void onProfilesUpdated(List<RemoteIMContact> contacts, long selfRevision) {
            int generation = accountGeneration;
            String owner = chatState.ownerUserId();
            runOnMain(() -> {
                // SDK 已核对请求所属账号；这里还要拒绝排队期间发生切号的回调。
                if (destroyed || requiresLogin() || generation != accountGeneration
                    || !owner.equals(chatState.ownerUserId())) return;
                selfProfileState.activate(owner, nickname());
                if (rooms() != null) return;
                for (RemoteIMContact contact : contacts) {
                    // SDK 回调排队到 main 期间也可能完成头像写入，故应用前再次核对读代际。
                    if (contact != null && owner.equals(contact.userId()) && client != null
                        && !client.isSelfProfileReadRevisionCurrent(selfRevision)) continue;
                    if (contact != null && owner.equals(contact.userId())) {
                        installSelfProfile(owner, contact.displayName(), contact.avatarUrl());
                        continue;
                    }
                    // 资料只更新现有好友，不把旧账号本人或失效查询结果变成新联系人。
                    if (contact == null || !contactExists(contact.userId())) continue;
                    chatState.upsertContact(contact);
                    String accountName = friendDisplayByIm.get(contact.userId());
                    RemoteIMContact current = accountName == null ? contact :
                        chatState.setContactDisplayName(contact.userId(), accountName);
                    persistContact(current == null ? contact : current);
                    if (connectionState == RemoteIMClient.ConnectionState.CONNECTED)
                        AvatarImageLoader.prefetch(contact.avatarUrl());
                }
                notifyStateChanged();
            });
        }

        @Override
        public void onPresenceUpdated(Map<String, RemoteIMClient.PresenceStatus> statuses) {
            runOnMain(() -> {
                if (rooms() == null) presenceByUserId.putAll(statuses);
                notifyStateChanged();
            });
        }
    }

    private static final class EmptyOperationCompletion implements RemoteIMClient.OperationCompletion {
        @Override
        public void onSuccess() {
        }

        @Override
        public void onError(int code, String message) {
        }
    }
}
