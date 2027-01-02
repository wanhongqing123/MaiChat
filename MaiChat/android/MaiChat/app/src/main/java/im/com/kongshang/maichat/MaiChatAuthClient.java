// 文件作用：Android IM 身份、消息同步与本地历史。
// MaiChatAuthClient 负责外部接口请求与结果转换，本文件给出其实现。
// 主要入口：shared、hasSession、requestCode、refresh、credential。
package com.kongshang.maichat;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;

import org.json.JSONObject;
import org.json.JSONArray;

import java.io.IOException;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.util.UUID;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.FutureTask;
import java.util.concurrent.Executors;

import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

/** MaiChat 账号协议。刷新令牌只以 Android Keystore 加密形式落盘，UserSig 由后台签发。 */
public final class MaiChatAuthClient {
    private static volatile MaiChatAuthClient shared;

    public static MaiChatAuthClient shared(Context context) {
        MaiChatAuthClient current = shared;
        if (current != null) return current;
        synchronized (MaiChatAuthClient.class) {
            if (shared == null) shared = new MaiChatAuthClient(context);
            return shared;
        }
    }

    public static final class Challenge {
        public final String id;
        public final int resendAfter;

        Challenge(String id, int resendAfter) {
            this.id = id;
            this.resendAfter = resendAfter;
        }
    }

    public static final class SocialLoginResult {
        public final String userId;
        public final String bindingToken;
        public final int expiresIn;

        private SocialLoginResult(String userId, String bindingToken, int expiresIn) {
            this.userId = userId;
            this.bindingToken = bindingToken;
            this.expiresIn = expiresIn;
        }

        public boolean isSignedIn() { return !userId.isEmpty(); }
        public boolean needsPhoneBinding() { return !bindingToken.isEmpty(); }
    }

    public static final class Credential {
        public final int sdkAppId;
        public final String userId;
        public final String userSig;
        public final long expiresAt;

        Credential(int sdkAppId, String userId, String userSig, long expiresAt) {
            this.sdkAppId = sdkAppId;
            this.userId = userId;
            this.userSig = userSig;
            this.expiresAt = expiresAt;
        }
    }

    /** 公开账号资料快照；不携带手机号原文、令牌或 IM 签名。 */
    public static final class AccountProfile {
        public final String accountId, imUserId, nickname, phoneMasked;
        private final boolean includesPhoneMasked;

        AccountProfile(JSONObject user) throws Exception {
            accountId = user.getString("id");
            imUserId = user.getString("im_user_id");
            nickname = optionalProfileString(user, "nickname");
            phoneMasked = optionalProfileString(user, "phone_masked");
            includesPhoneMasked = user.has("phone_masked");
            if (accountId.isEmpty() || imUserId.isEmpty())
                throw new IOException("账号资料无效");
        }

        private AccountProfile(String accountId, String imUserId, String nickname, String phoneMasked) {
            this.accountId = accountId;
            this.imUserId = imUserId;
            this.nickname = nickname == null || nickname.isEmpty() ? null : nickname;
            this.phoneMasked = phoneMasked == null || phoneMasked.isEmpty() ? null : phoneMasked;
            includesPhoneMasked = true;
        }
    }

    public static final class FriendInfo {
        public final String accountId;
        public final String nickname;
        public final String imUserId;
        public final boolean pendingImSync;

        FriendInfo(String accountId, String nickname, String imUserId, boolean pendingImSync) {
            this.accountId = accountId;
            this.nickname = nickname;
            this.imUserId = imUserId;
            this.pendingImSync = pendingImSync;
        }
    }

    public static final class FriendRequestInfo {
        public final String id;
        public final String accountId;
        public final String nickname;
        public final String imUserId;

        FriendRequestInfo(String id, String accountId, String nickname, String imUserId) {
            this.id = id;
            this.accountId = accountId;
            this.nickname = nickname;
            this.imUserId = imUserId;
        }
    }

    public static final class ModelCredential {
        public final String apiKey;
        public final long expiresAt;

        ModelCredential(String apiKey, long expiresAt) {
            this.apiKey = apiKey;
            this.expiresAt = expiresAt;
        }
    }

    public static final class BailianCredential {
        public final String apiKey;
        public final long expiresAt;
        public final String workspaceId;

        BailianCredential(String apiKey, long expiresAt, String workspaceId) {
            this.apiKey = apiKey;
            this.expiresAt = expiresAt;
            this.workspaceId = workspaceId;
        }
    }

    public static final class AccountModelKeys {
        public final String glm;
        public final String deepseek;
        public final String minimax;
        public final String openrouter;
        public final String openai;

        AccountModelKeys(String glm, String deepseek, String minimax, String openrouter, String openai) {
            this.glm = glm;
            this.deepseek = deepseek;
            this.minimax = minimax;
            this.openrouter = openrouter;
            this.openai = openai;
        }
    }

    public static final class RealtimeAsrTicket {
        public final String voiceId;
        public final String url;
        public final String token;
        public final long expiresAt;

        RealtimeAsrTicket(String voiceId, String url, String token, long expiresAt) {
            this.voiceId = voiceId;
            this.url = url;
            this.token = token;
            this.expiresAt = expiresAt;
        }
    }

    // 不复用一次性 voice_id/URL；只有此登录代际的短期 STS 凭据进入内存缓存。
    private static final class AsrSession {
        final String identity, bearer;
        final long accessExpiresAt;
        AsrSession(String identity, String bearer, long accessExpiresAt) {
            this.identity = identity; this.bearer = bearer; this.accessExpiresAt = accessExpiresAt;
        }
    }

    public static final class MediaServiceAccess {
        public final String baseUrl;
        public final String accountToken;

        MediaServiceAccess(String baseUrl, String accountToken) {
            this.baseUrl = baseUrl;
            this.accountToken = accountToken;
        }
    }

    public static final class VideoCircleAccess {
        public final String authBaseUrl;
        public final String mediaBaseUrl;
        public final String accountToken;

        VideoCircleAccess(String authBaseUrl, String mediaBaseUrl, String accountToken) {
            this.authBaseUrl = authBaseUrl;
            this.mediaBaseUrl = mediaBaseUrl;
            this.accountToken = accountToken;
        }
    }

    public static final class CloudDriveAccess {
        public final String authBaseUrl;
        public final String accountToken;

        CloudDriveAccess(String authBaseUrl, String accountToken) {
            this.authBaseUrl = authBaseUrl;
            this.accountToken = accountToken;
        }
    }

    public static final class DesktopRequestInfo {
        public final String deviceName;
        public final String platform;
        public final String displayCode;
        public final String status;
        public final int expiresIn;

        DesktopRequestInfo(String platform, String displayCode, String status, int expiresIn) {
            this(platform, displayCode, status, expiresIn, "");
        }

        DesktopRequestInfo(String platform, String displayCode, String status, int expiresIn, String deviceName) {
            this.deviceName = deviceName;
            this.platform = platform;
            this.displayCode = displayCode;
            this.status = status;
            this.expiresIn = expiresIn;
        }

        public boolean isAwaitingDecision() {
            return ("pending".equals(status) || "scanned".equals(status)) && expiresIn > 0;
        }
    }

    public static class SessionTerminatedException extends IOException {
        SessionTerminatedException(String message) { super(message); }
    }

    public static final class SessionReplacedException extends SessionTerminatedException {
        SessionReplacedException() { super("此设备的登录已被另一台同类设备替换，请重新登录"); }
    }

    public static final class DeviceSlotRequiredException extends SessionTerminatedException {
        DeviceSlotRequiredException() { super("请更新 App 后重新登录"); }
    }

    public interface SessionTerminationListener {
        void onSessionTerminated(String message);
    }

    // 只有显式开启的 Debug 模拟器连接本机假账号服务；普通调试和发布包使用正式地址。
    // 普通 JVM 合同测试没有 Android 设备指纹；缺失值不能触发空指针或被当作模拟器。
    // Google APIs images identify as sdk_gphone; stock API 35 AOSP images
    // identify as Android/sdk_phone64_*. Keep all test routes on the same host.
    private static boolean useLocalEmulator() {
        String build = Build.FINGERPRINT;
        return BuildConfig.DEBUG && BuildConfig.USE_LOCAL_UI_AUTH && build != null &&
            (build.startsWith("Android/sdk_phone64_") || build.contains("sdk_gphone") || build.contains("generic"));
    }
    private static final String BASE_URL = useLocalEmulator()
        ? "http://10.0.2.2:18190/v1/" : "https://ichat.life/api/v1/";
    private static final String KEY_ALIAS = "MaiChat.PhoneAuth.Refresh";
    private static final String STORED_REFRESH = "refresh";
    private static final String STORED_ACCOUNT_ID = "account_id";
    private static final String STORED_NICKNAME = "nickname";
    private static final String STORED_PHONE_MASKED = "phone_masked";
    private static final String STORED_IM_USER_ID = "im_user_id";
    private final SharedPreferences preferences;
    private String syncNodes = "";
    private volatile String accessToken = "";
    private long accessExpiresAt;
    // 刷新 access token 保持代际；退出或重新登录（包括同账号）立即使旧头像任务失效。
    private volatile long accountSessionGeneration;
    private final MaiAccountModelKeyCache modelKeyCache = new MaiAccountModelKeyCache();
    private volatile SessionTerminationListener terminationListener;
    private final boolean tablet;
    private long asrLoginGeneration;
    private volatile AsrSession asrSession;
    private volatile SpeechRecognitionProvider speechProvider = SpeechRecognitionProvider.TENCENT;
    private final RealtimeAsrCredentialCache asrCredentials = new RealtimeAsrCredentialCache(
        Executors.newCachedThreadPool(action -> {
            Thread thread = new Thread(action, "MaiChat-asr-credential");
            thread.setDaemon(true);
            return thread;
        }), () -> System.currentTimeMillis() / 1000L);
    private final AliyunAsrCredentialCache aliyunAsrCredentials = new AliyunAsrCredentialCache(
        Executors.newCachedThreadPool(action -> {
            Thread thread = new Thread(action, "MaiChat-aliyun-asr-credential");
            thread.setDaemon(true); return thread;
        }), () -> System.currentTimeMillis() / 1000L);

    public MaiChatAuthClient(Context context) {
        preferences = context.getApplicationContext()
            .getSharedPreferences("maichat-phone-auth", Context.MODE_PRIVATE);
        tablet = context.getResources().getConfiguration().smallestScreenWidthDp >= 600;
    }

    public void setSessionTerminationListener(SessionTerminationListener listener) {
        terminationListener = listener;
    }

    public String accountId() {
        return preferences.getString(STORED_ACCOUNT_ID, "");
    }

    public String nickname() {
        return preferences.getString(STORED_NICKNAME, "");
    }

    public String phoneMasked() { return preferences.getString(STORED_PHONE_MASKED, null); }
    public long accountSessionGeneration() { return accountSessionGeneration; }

    /** 纯本地快照，不刷新令牌、不请求 auth/me，也不要求网络可用。 */
    public synchronized AccountProfile currentAccountProfile(
            String expectedAccountId, long expectedGeneration) throws Exception {
        requireAccountIdentity(expectedAccountId, expectedGeneration);
        return new AccountProfile(accountId(), preferences.getString(STORED_IM_USER_ID, ""),
            nickname(), phoneMasked());
    }

    /** 上传凭据仅供普通头像服务使用，调用方不得序列化到工具结果。 */
    public synchronized MediaServiceAccess avatarServiceAccess(
            String expectedAccountId, long expectedGeneration) throws Exception {
        requireAccountSession(expectedAccountId, expectedGeneration);
        MediaServiceAccess access = mediaServiceAccess();
        requireAccountSession(expectedAccountId, expectedGeneration);
        if (access == null) throw new IOException("请先登录 MaiChat 账号");
        return access;
    }

    synchronized JSONObject desktopIce(String account, long generation, String device) throws Exception {
        requireAccountSession(account, generation);
        JSONObject ice = authenticatedRequest("remote-desktop/ice", "POST",
            new JSONObject().put("device_id", device), account);
        requireAccountSession(account, generation);
        return ice;
    }

    private void requireAccountSession(String expectedAccountId, long expectedGeneration)
            throws IOException {
        requireAccountIdentity(expectedAccountId, expectedGeneration);
        if (!hasSession()) throw new IOException("登录账号已变化，请重新操作");
    }

    private void requireAccountIdentity(String expectedAccountId, long expectedGeneration)
            throws IOException {
        if (expectedGeneration != accountSessionGeneration || expectedAccountId == null ||
                expectedAccountId.isEmpty() || !expectedAccountId.equals(accountId()))
            throw new IOException("登录账号已变化，请重新操作");
    }

    static String optionalProfileString(JSONObject user, String key) {
        Object value = user.opt(key);
        return value instanceof String && !((String) value).isEmpty() ? (String) value : null;
    }

    private void cacheAccountProfile(AccountProfile profile) {
        cacheAccountProfile(profile, false);
    }

    // 仅接收已鉴权响应中的公开字段。refresh 的 publicUser 不含 phone_masked，不应删除
    // auth/me 已同步的遮罩；显式 null、新登录或账号/IM 身份变化则清除上一份缓存。
    synchronized void cacheAccountProfile(AccountProfile profile, boolean newLogin) {
        String previousImUserId = preferences.getString(STORED_IM_USER_ID, "");
        boolean sameOwner = profile.accountId.equals(accountId()) &&
            (previousImUserId.isEmpty() || profile.imUserId.equals(previousImUserId));
        String phoneMasked = !newLogin && sameOwner && !profile.includesPhoneMasked
            ? phoneMasked() : profile.phoneMasked;
        preferences.edit().putString(STORED_ACCOUNT_ID, profile.accountId)
            .putString(STORED_IM_USER_ID, profile.imUserId)
            .putString(STORED_NICKNAME, profile.nickname == null ? "" : profile.nickname)
            .putString(STORED_PHONE_MASKED, phoneMasked).apply();
    }

    public synchronized String refreshAccountId() throws Exception {
        JSONObject response = authenticatedRequest("auth/me", "GET", null);
        String id = response.getJSONObject("user").getString("id");
        if (id.isEmpty()) throw new IOException("MaiChat 账号 ID 不可用");
        cacheAccountProfile(new AccountProfile(response.getJSONObject("user")));
        return id;
    }

    public synchronized String updateNickname(String nickname) throws Exception {
        JSONObject response = authenticatedRequest("auth/profile", "POST",
            new JSONObject().put("nickname", nickname));
        JSONObject user = response.getJSONObject("user");
        String value = nicknameFromUser(user);
        preferences.edit().putString(STORED_NICKNAME, value).apply();
        return value;
    }

    private static String nicknameFromUser(JSONObject user) {
        return user.isNull("nickname") ? "" : user.optString("nickname", "");
    }

    private JSONObject addDevice(JSONObject body) throws Exception {
        body.put("device_slot", tablet ? "tablet" : "android_phone");
        body.put("device_platform", "android");
        return body;
    }

    public synchronized boolean hasSession() {
        try { return !readRefreshToken().isEmpty(); }
        catch (Exception error) { return false; }
    }

    public Challenge requestCode(String phone, boolean ageConfirmed) throws Exception {
        JSONObject body = new JSONObject().put("phone", phone).put("purpose", "login")
            .put("age_confirmed_14_plus", ageConfirmed);
        JSONObject response = request("auth/sms/challenge", "POST", body, "");
        return new Challenge(response.getString("challenge_id"), response.getInt("resend_after"));
    }

    public Challenge requestSocialBindCode(String phone, boolean ageConfirmed) throws Exception {
        JSONObject body = new JSONObject().put("phone", phone).put("purpose", "social_bind")
            .put("age_confirmed_14_plus", ageConfirmed);
        JSONObject response = request("auth/sms/challenge", "POST", body, "");
        return new Challenge(response.getString("challenge_id"), response.getInt("resend_after"));
    }

    public synchronized String verifyCode(
        String phone, String challengeId, String code, boolean ageConfirmed)
        throws Exception {
        JSONObject body = addDevice(new JSONObject().put("phone", phone)
            .put("challenge_id", challengeId).put("code", code)
            .put("age_confirmed_14_plus", ageConfirmed));
        return adopt(request("auth/sms/verify", "POST", body, ""));
    }

    public synchronized String loginWithPassword(
        String account, String password, boolean ageConfirmed)
        throws Exception {
        String cleanAccount = account == null ? "" : account.trim();
        String phoneCandidate = cleanAccount.replaceAll("[ -]", "");
        boolean isPhone = phoneCandidate.matches("(?:\\+86)?1[3-9][0-9]{9}");
        JSONObject body = addDevice(new JSONObject()
            .put(isPhone ? "phone" : "account_id", isPhone ? phoneCandidate : cleanAccount)
            .put("password", password).put("age_confirmed_14_plus", ageConfirmed));
        return adopt(request("auth/password/login", "POST", body, ""));
    }

    public synchronized SocialLoginResult loginWithSocialCredential(
        String provider, String credential, boolean ageConfirmed) throws Exception {
        String path;
        String credentialKey;
        if ("wechat".equals(provider)) {
            path = "auth/social/wechat/login";
            credentialKey = "code";
        } else if ("qq".equals(provider)) {
            path = "auth/social/qq/login";
            credentialKey = "access_token";
        } else {
            throw new IllegalArgumentException("不支持的登录方式");
        }
        JSONObject body = addDevice(new JSONObject().put(credentialKey, credential)
            .put("age_confirmed_14_plus", ageConfirmed));
        HttpResponse response = requestWithStatus(path, "POST", body, "");
        if (response.status == 200)
            return new SocialLoginResult(adopt(response.body), "", 0);
        if (response.status == 202) {
            String token = response.body.optString("binding_token");
            int expiresIn = response.body.optInt("expires_in");
            if (!response.body.optBoolean("phone_binding_required") || token.isEmpty()
                || expiresIn <= 0)
                throw new IOException("登录服务返回的手机绑定数据无效");
            return new SocialLoginResult("", token, expiresIn);
        }
        throw new IOException("登录服务返回的社交登录状态无效");
    }

    public synchronized String bindSocialPhone(
        String bindingToken, String phone, String challengeId, String code,
        boolean ageConfirmed) throws Exception {
        JSONObject body = new JSONObject().put("binding_token", bindingToken)
            .put("phone", phone).put("challenge_id", challengeId).put("code", code)
            .put("age_confirmed_14_plus", ageConfirmed);
        return adopt(request("auth/social/bind", "POST", body, ""));
    }

    public synchronized String resetPassword(
        String phone, String challengeId, String code, String newPassword,
        boolean ageConfirmed) throws Exception {
        JSONObject body = addDevice(new JSONObject().put("phone", phone)
            .put("challenge_id", challengeId).put("code", code)
            .put("new_password", newPassword)
            .put("age_confirmed_14_plus", ageConfirmed));
        return adopt(request("auth/password/reset", "POST", body, ""));
    }

    /** 普通鉴权入口；密码仅由本地安全表单传入，不经过 Agent 参数、输出或日志。 */
    public synchronized void setPassword(String password, String expectedAccountId) throws Exception {
        if (expectedAccountId == null || expectedAccountId.isEmpty() ||
            !expectedAccountId.equals(accountId()))
            throw new IOException("登录账号已变化，请重新打开密码页");
        JSONObject result = authenticatedRequest("auth/password/set", "POST",
            new JSONObject().put("new_password", password), expectedAccountId);
        // 服务端明确确认才算完成，防止 2xx 空结果被工具误报成密码已修改。
        if (!expectedAccountId.equals(accountId()) || !passwordSetConfirmed(result))
            throw new IOException("密码修改未获确认，请重试");
    }

    static boolean passwordSetConfirmed(JSONObject result) {
        // optBoolean 会把字符串 "true" 也转成成功；鉴权写入必须得到真正的 JSON 布尔确认。
        return Boolean.TRUE.equals(result.opt("password_set"));
    }

    // One rotation per login, including settings requests that release the
    // monitor during HTTP. Replaying the same refresh token revokes the login.
    private FutureTask<JSONObject> rotation;
    private String refreshAttempt;

    String accountSettingsIdentitySnapshot() {
        AsrSession snapshot = asrSession;
        return snapshot == null ? "" : snapshot.identity;
    }

    /** 202 已停用服务端会话，只清除匹配认证代际的本地 token，不发送远端 logout。 */
    synchronized void discardAcceptedAccountSession(String account, String expectedIdentity) {
        if (account.equals(accountId()) && expectedIdentity.equals(accountSettingsIdentitySnapshot())) clearLocalSession();
    }

    /** 固定设置合同；表单的认证代际在每次真正发送前核对，网络期间不持 Auth monitor。 */
    public JSONObject accountSettingsRequest(String path, String method, JSONObject body,
        String expectedAccountId, java.util.function.BooleanSupplier current) throws Exception {
        boolean receipt = "auth/account/deletion/status".equals(path) && "POST".equals(method);
        boolean read = "GET".equals(method) && ("auth/account/deletion/options".equals(path)
            || "safety/reports".equals(path));
        boolean write = "POST".equals(method) && ("auth/account/deletion/challenge".equals(path)
            || "auth/account/deletion".equals(path));
        if (!receipt && !read && !write) throw new IOException("不支持的账号设置请求");
        if (receipt) return request(path, method, body, "");
        requireSettingsIdentity(expectedAccountId, current);
        String bearer = settingsAccessToken(expectedAccountId, current, null);
        requireSettingsIdentity(expectedAccountId, current);
        HttpResponse response;
        try { response = requestWithStatus(path, method, body, bearer); }
        catch (SessionTerminatedException terminated) {
            synchronized (this) {
                if (current.getAsBoolean() && expectedAccountId.equals(accountId())) handleSessionTerminated(terminated);
            }
            throw terminated;
        }
        catch (IOException failure) {
            if (!String.valueOf(failure.getMessage()).startsWith("登录已过期")) throw failure;
            bearer = settingsAccessToken(expectedAccountId, current, bearer);
            requireSettingsIdentity(expectedAccountId, current);
            try { response = requestWithStatus(path, method, body, bearer); }
            catch (SessionTerminatedException terminated) {
                synchronized (this) {
                    if (current.getAsBoolean() && expectedAccountId.equals(accountId())) handleSessionTerminated(terminated);
                }
                throw terminated;
            }
        }
        if ("auth/account/deletion".equals(path)) {
            // 202 仅表示申请受理；收到回执后由表单保存并按既有退出流程处理本地会话。
            if (response.status != 202) throw new IOException("注销申请未获确认，请重试");
        } else requireSettingsIdentity(expectedAccountId, current);
        return response.body;
    }

    private void requireSettingsIdentity(String account, java.util.function.BooleanSupplier current) throws IOException {
        if (account == null || account.isEmpty() || current == null || !current.getAsBoolean()
            || !account.equals(accountId())) throw new IOException("登录账号已变化，请重新打开设置页");
    }

    private String settingsAccessToken(String account, java.util.function.BooleanSupplier current,
                                      String rejectedBearer) throws Exception {
        requireSettingsIdentity(account, current);
        String token = accessForRequest(account, rejectedBearer);
        requireSettingsIdentity(account, current);
        return token;
    }

    // A Studio approval never issues or replaces the phone's desktop session.
    StudioPhone studioPhone(String owner, long generation) {
        return new StudioPhone((path, method, body) -> {
            synchronized (MaiChatAuthClient.this) {
                requireAccountSession(owner, generation);
                JSONObject response = authenticatedRequest(path, method, body, owner);
                requireAccountSession(owner, generation);
                return response;
            }
        }, new StudioPhone.Mail() {
            @Override public StudioPhone.Reply post(String operation, JSONObject body) throws Exception {
                return studioPost(owner, generation, operation, body);
            }
            @Override public StudioPhone.Reply postWhileCurrent(String operation, JSONObject body,
                    java.util.function.BooleanSupplier current) throws Exception {
                // Check the original prompt again after token refresh, including a 401 retry.
                if ("send".equals(operation)) return postIM(owner, generation, "auth/studio/maiim/send", body, current);
                if (!"detail".equals(operation)) return StudioPhone.Mail.super.postWhileCurrent(operation, body, current);
                // A detail request belongs to this phone login and the explicit
                // disclosure. A 401 here must not automatically replay a read.
                synchronized (MaiChatAuthClient.this) { requireAccountSession(owner, generation); }
                if (!current.getAsBoolean()) throw new IOException();
                String token = accessForRequest(owner, null);
                synchronized (MaiChatAuthClient.this) { requireAccountSession(owner, generation); }
                if (!current.getAsBoolean()) throw new IOException();
                MaiChatHttpTransport.Result raw = MaiChatHttpTransport.studioDetail(
                    new URL(BASE_URL + "auth/studio/maiim/detail"), body.toString().getBytes(StandardCharsets.UTF_8), token);
                synchronized (MaiChatAuthClient.this) { requireAccountSession(owner, generation); }
                if (!current.getAsBoolean()) throw new IOException();
                return StudioToolDetail.decode(raw.status, raw.body);
            }
        });
    }

    // Auth refresh is scoped to this login. No slow poll holds the UI's
    // account lock and no failed write is retried on another transport.
    private StudioPhone.Reply studioPost(String owner, long generation, String operation, JSONObject body)
            throws Exception {
        if (!operation.matches("roster|directory|history|send|poll|ack|defer|upload|download")) throw new IOException("不支持的消息操作");
        return postIM(owner, generation, "auth/studio/maiim/" + operation, body);
    }

    // Bind every request, including acknowledgements, to the originating login.
    StudioPhone.Mail ordinaryMail(String owner, long generation) {
        return new StudioPhone.Mail() {
            @Override public StudioPhone.Reply post(String operation, JSONObject body) throws Exception {
                return postWhileCurrent(operation, body, () -> true);
            }

            @Override public StudioPhone.Reply postWhileCurrent(String operation, JSONObject body,
                    java.util.function.BooleanSupplier current) throws Exception {
                // Studio and relay have separate namespaces.
                if (!operation.matches("send|poll|ack|defer|upload|download|connect|disconnect|watch|profiles|user-status"
                        + "|set-avatar|groups|create-group|group-members|invite-members|mute-member|dismiss-group"
                        + "|preferences|set-preferences|history|conversations|mark-read|recall")) throw new IOException("不支持的消息操作");
                return postIM(owner, generation, "session-sync/im/" + operation, body, current);
            }
        };
    }

    StudioPhone.Mail sessionRelay(String account, long generation) {
        return (action, body) -> {
            if (!action.matches("list|grant|revoke|prepare|receive|pending|confirm"))
                throw new IOException("不支持的会话转交操作");
            return postIM(account, generation, "session-sync/im/relay/" + action, body);
        };
    }

    private StudioPhone.Reply postIM(String owner, long generation, String path, JSONObject body) throws Exception {
        return postIM(owner, generation, path, body, () -> true);
    }

    private StudioPhone.Reply postIM(String owner, long generation, String path, JSONObject body,
                                      java.util.function.BooleanSupplier current) throws Exception {
        URL endpoint = new URL(BASE_URL + path);
        byte[] payload = body.toString().getBytes(StandardCharsets.UTF_8);
        String rejected = null;
        for (int attempt = 0; attempt < 2; attempt++) {
            synchronized (this) { requireAccountSession(owner, generation); }
            String bearer = accessForRequest(owner, rejected);
            synchronized (this) { requireAccountSession(owner, generation); }
            // Recheck visibility after a token refresh, including a 401 retry.
            if (!current.getAsBoolean()) throw new IOException();
            MaiChatAuthTransport.Result raw = MaiChatAuthTransport.perform(endpoint, "POST", payload, bearer);
            synchronized (this) { requireAccountSession(owner, generation); }
            JSONObject result = new JSONObject();
            try { result = new JSONObject(new String(raw.body, StandardCharsets.UTF_8)); }
            catch (org.json.JSONException malformed) {
                if (raw.status >= 200 && raw.status < 300) throw malformed;
            }
            SessionTerminatedException terminated = terminalSessionError(raw.status, result.optString("code"));
            if (terminated != null) {
                synchronized (this) {
                    requireAccountSession(owner, generation);
                    handleSessionTerminated(terminated);
                }
                throw terminated;
            }
            if (raw.status != 401 || attempt != 0) return new StudioPhone.Reply(raw.status, result);
            rejected = bearer;
        }
        throw new IOException("登录已过期");
    }

    public synchronized DesktopRequestInfo desktopRequestInfo(String requestId) throws Exception {
        String id = canonicalRequestId(requestId);
        JSONObject response = authenticatedRequest("auth/desktop/request/" + id, "GET", null);
        if (response.has("app_id")) throw new IOException("电脑登录请求类型不匹配");
        DesktopRequestInfo info = new DesktopRequestInfo(response.getString("platform"),
            response.getString("display_code"), response.getString("status"),
            response.getInt("expires_in"));
        if (!(info.platform.equals("mac") || info.platform.equals("windows"))
            || !info.displayCode.matches("[0-9]{6}") || info.expiresIn < 0)
            throw new IOException("桌面登录请求数据无效");
        return info;
    }

    public synchronized void decideDesktopRequest(
        String requestId, String expectedCode, boolean approve) throws Exception {
        String id = canonicalRequestId(requestId);
        DesktopRequestInfo info = desktopRequestInfo(id);
        if (!info.displayCode.equals(expectedCode))
            throw new IOException("电脑上的核对码已变化，请重新扫码");
        if (!info.isAwaitingDecision())
            throw new IOException("该二维码已过期或已处理，请在电脑上刷新");
        JSONObject result = authenticatedRequest(approve ? "auth/desktop/approve" :
            "auth/desktop/deny", "POST", new JSONObject().put("request_id", id));
        if (!result.optString("status").equals(approve ? "approved" : "denied"))
            throw new IOException("桌面登录结果无效，请重试");
    }

    static String canonicalRequestId(String requestId) throws IOException {
        if (requestId == null || !requestId.matches(
            "[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}"))
            throw new IOException("不是有效的桌面登录二维码");
        return UUID.fromString(requestId).toString();
    }

    public synchronized Credential credential() throws Exception {
        JSONObject response;
        try {
            response = authenticatedRequest("im/credential", "GET", null);
        } catch (IOException failure) {
            if (!String.valueOf(failure.getMessage()).startsWith("登录已过期")) throw failure;
            accessToken = "";
            response = authenticatedRequest("im/credential", "GET", null);
        }
        Credential result = new Credential(
            response.getInt("sdk_app_id"), response.getString("user_id"),
            response.getString("user_sig"), response.getLong("expires_at"));
        if (result.sdkAppId <= 0 || result.userId.isEmpty() || result.userSig.isEmpty())
            throw new IOException("登录服务返回的 IM 凭证无效");
        // 恢复凭证已由服务端验证；异步领取 STS，不让语音网络阻塞账号恢复。
        prefetchRealtimeAsrCredential();
        return result;
    }

    public synchronized String resolveFriendPhone(String phone) throws Exception {
        JSONObject response = authenticatedRequest("friend/resolve", "POST",
            new JSONObject().put("phone", phone));
        String userId = response.optString("user_id");
        if (!userId.matches("[A-Za-z0-9_-]{1,128}"))
            throw new IOException("好友账号资料无效");
        return userId;
    }

    public synchronized List<FriendInfo> friends() throws Exception {
        JSONArray array = authenticatedRequest("friends", "GET", null).getJSONArray("friends");
        List<FriendInfo> result = new ArrayList<>();
        for (int index = 0; index < array.length(); index++) {
            JSONObject row = array.getJSONObject(index);
            result.add(new FriendInfo(row.getString("account_id"), nicknameFromUser(row),
                row.getString("im_user_id"),
                "add".equals(row.optString("pending_im_action"))));
        }
        return result;
    }

    public synchronized List<FriendRequestInfo> friendRequests() throws Exception {
        JSONArray array = authenticatedRequest("friends/requests", "GET", null)
            .getJSONArray("incoming");
        List<FriendRequestInfo> result = new ArrayList<>();
        for (int index = 0; index < array.length(); index++) {
            JSONObject row = array.getJSONObject(index);
            result.add(new FriendRequestInfo(row.getString("id"), row.getString("account_id"),
                nicknameFromUser(row),
                row.getString("im_user_id")));
        }
        return result;
    }

    public synchronized void requestFriend(String account) throws Exception {
        authenticatedRequest("friends/requests", "POST", new JSONObject().put("account", account));
    }

    public synchronized void decideFriendRequest(String id, boolean accept) throws Exception {
        String action = accept ? "accept" : "reject";
        authenticatedRequest("friends/requests/" + id + "/" + action, "POST", new JSONObject());
    }

    public synchronized void removeFriend(String account) throws Exception {
        authenticatedRequest("friends/remove", "POST", new JSONObject().put("account", account));
    }

    public synchronized ModelCredential seedanceCredential() throws Exception {
        if (!hasSession()) return null;
        JSONObject response;
        try {
            response = authenticatedRequest("model/seedance-credential", "GET", null);
        } catch (IOException failure) {
            if (!String.valueOf(failure.getMessage()).startsWith("登录已过期")) throw failure;
            accessToken = "";
            response = authenticatedRequest("model/seedance-credential", "GET", null);
        }
        ModelCredential result = new ModelCredential(
            response.getString("api_key"), response.getLong("expires_at"));
        long now = System.currentTimeMillis() / 1000L;
        if (result.apiKey.length() < 16 || result.expiresAt <= now + 30 ||
            result.expiresAt > now + 360)
            throw new IOException("Seedance 临时凭据无效");
        return result;
    }

    public synchronized BailianCredential bailianCredential() throws Exception {
        if (!hasSession()) return null;
        JSONObject response;
        try {
            response = authenticatedRequest("model/bailian-credential", "GET", null);
        } catch (IOException failure) {
            if (!String.valueOf(failure.getMessage()).startsWith("登录已过期")) throw failure;
            accessToken = "";
            response = authenticatedRequest("model/bailian-credential", "GET", null);
        }
        BailianCredential result = new BailianCredential(
            response.getString("api_key"), response.getLong("expires_at"),
            response.getString("wan_workspace_id"));
        long now = System.currentTimeMillis() / 1000L;
        if (!result.apiKey.matches("st-[A-Za-z0-9._~+/-]{8,4093}={0,2}") ||
            result.expiresAt <= now + 30 || result.expiresAt > now + 360 ||
            !result.workspaceId.matches("(?:ws|llm)-[A-Za-z0-9_-]{1,120}"))
            throw new IOException("百炼临时凭据无效");
        return result;
    }

    public synchronized AccountModelKeys accountModelKeys() throws Exception {
        if (!hasSession()) return null;
        JSONObject keys = authenticatedRequest("model/api-keys", "GET", null)
            .getJSONObject("api_keys");
        return parseAccountModelKeys(keys);
    }

    // Worker-only acquisition shared by both in-process backends. Identity is
    // captured by the original owner, never rebound to whichever account is new.
    AccountModelKeys sharedAccountModelKeys(String owner, long generation, boolean force) throws Exception {
        return modelKeyCache.acquire(owner, generation, force,
            () -> generation == accountSessionGeneration && owner.equals(accountId()), this::accountModelKeys);
    }
    String cachedAccountModelKey(String owner, long generation, String provider) {
        return modelKeyCache.peek(owner, generation, provider,
            () -> generation == accountSessionGeneration && owner.equals(accountId()));
    }

    // Missing optional providers mean unavailable. Never coerce another JSON type into
    // a credential or reject an account just because its only enabled route is OpenRouter or OpenAI.
    static AccountModelKeys parseAccountModelKeys(JSONObject keys) throws Exception {
        if (!(keys.opt("glm") instanceof String) || !(keys.opt("deepseek") instanceof String) ||
                (keys.has("minimax") && !(keys.opt("minimax") instanceof String)) ||
                (keys.has("openrouter") && !(keys.opt("openrouter") instanceof String)) ||
                (keys.has("openai") && !(keys.opt("openai") instanceof String)))
            throw new IOException("主聊天模型凭据无效");
        String glm = keys.getString("glm");
        String deepseek = keys.getString("deepseek");
        String minimax = keys.has("minimax") ? keys.getString("minimax") : "";
        String openrouter = keys.has("openrouter") ? keys.getString("openrouter") : "";
        String openai = keys.has("openai") ? keys.getString("openai") : "";
        if ((glm.isEmpty() && deepseek.isEmpty() && minimax.isEmpty() && openrouter.isEmpty() && openai.isEmpty()) ||
            !validModelKey(glm) || !validModelKey(deepseek) || !validModelKey(minimax) || !validModelKey(openrouter) || !validModelKey(openai))
            throw new IOException("主聊天模型凭据无效");
        return new AccountModelKeys(glm, deepseek, minimax, openrouter, openai);
    }

    // 调用者在录音工作线程等待预取中的同一个 Future；每次取用都生成新的流标识和 URL。
    public RealtimeAsrTicket realtimeAsrTicket() throws Exception {
        AsrSession session = activeAsrSession();
        RealtimeAsrCredential credential;
        try {
            credential = realtimeAsrCredential(session).get();
        } catch (InterruptedException error) {
            Thread.currentThread().interrupt();
            throw new IOException("语音识别凭据领取已取消");
        } catch (ExecutionException error) {
            // 不把底层响应或临时密钥带进界面错误/日志。
            throw new IOException("语音识别临时凭据领取失败");
        }
        if (!currentAsrSession(session)) throw new IOException("登录账号已变化，请重试语音输入");
        return credential.newTicket(System.currentTimeMillis() / 1000L);
    }

    public SpeechRecognitionProvider speechRecognitionProvider() { return speechProvider; }
    public void setSpeechRecognitionProvider(SpeechRecognitionProvider provider) {
        speechProvider = provider == null ? SpeechRecognitionProvider.TENCENT : provider;
        prefetchRealtimeAsrCredential();
    }
    public AliyunAsrCredential aliyunAsrCredential() throws Exception {
        AsrSession session = activeAsrSession();
        AliyunAsrCredential credential;
        try { credential = aliyunAsrCredential(session).get(); }
        catch (InterruptedException error) {
            Thread.currentThread().interrupt();
            throw new IOException("阿里云语音识别凭据领取已取消");
        } catch (ExecutionException error) {
            throw new IOException("阿里云语音识别临时凭据领取失败");
        }
        if (!currentAsrSession(session)) throw new IOException("登录账号已变化，请重试语音输入");
        return credential;
    }
    private AsrSession activeAsrSession() throws Exception {
        AsrSession session = asrSession;
        if (session == null || session.accessExpiresAt <= System.currentTimeMillis()) {
            // 只在用户主动开始录音且账号 token 需要刷新时走已有刷新流程。
            // 登录预取不会调用此分支，也不会持有 AuthClient 锁进行 STS 网络请求。
            synchronized (this) {
                if (!hasSession()) throw new IOException("请先登录后使用语音转文字");
                currentAccessToken();
                session = asrSession;
            }
        }
        if (session == null) throw new IOException("请先登录后使用语音转文字");
        return session;
    }

    private boolean currentAsrSession(AsrSession expected) {
        AsrSession current = asrSession;
        return current != null && current.identity.equals(expected.identity);
    }

    private void prefetchRealtimeAsrCredential() {
        AsrSession session = asrSession;
        if (session != null && session.accessExpiresAt > System.currentTimeMillis()) {
            // 只预取设置选中的服务；不等网络、不改变登录成功状态或另一家缓存。
            if (speechProvider == SpeechRecognitionProvider.ALIYUN) aliyunAsrCredential(session);
            else realtimeAsrCredential(session);
        }
    }

    private CompletableFuture<RealtimeAsrCredential> realtimeAsrCredential(AsrSession session) {
        return asrCredentials.get(session.identity, () -> {
            if (!currentAsrSession(session)) throw new IOException("登录账号已变化");
            JSONObject issued;
            try {
                // bearer 是登录/有效恢复时的内存快照；网络期间不持有账号锁。
                issued = request("asr/credential", "POST", new JSONObject(), session.bearer);
            } catch (SessionTerminatedException error) {
                synchronized (this) {
                    if (currentAsrSession(session)) handleSessionTerminated(error);
                }
                throw error;
            }
            if (!currentAsrSession(session)) throw new IOException("登录账号已变化");
            return RealtimeAsrCredential.parse(issued, System.currentTimeMillis() / 1000L);
        });
    }
    private CompletableFuture<AliyunAsrCredential> aliyunAsrCredential(AsrSession session) {
        return aliyunAsrCredentials.get(session.identity, () -> {
            if (!currentAsrSession(session)) throw new IOException("登录账号已变化");
            JSONObject issued;
            try { issued = request("asr/aliyun-credential", "POST", new JSONObject(), session.bearer); }
            catch (SessionTerminatedException error) {
                synchronized (this) { if (currentAsrSession(session)) handleSessionTerminated(error); }
                throw error;
            }
            if (!currentAsrSession(session)) throw new IOException("登录账号已变化");
            return AliyunAsrCredential.parse(issued, System.currentTimeMillis() / 1000L);
        });
    }

    // The explicit local-auth debug build must keep its session-sync transport
    // with the same local fixture, rather than sending its fake account to production.
    synchronized String sessionSyncRoutes(String token) {
        return !token.isEmpty() && token.equals(accessToken) ? syncNodes : "";
    }

    String sessionSyncWebSocketUrl() {
        if (useLocalEmulator())
            return "wss://localhost:18191/v1/session-sync/ws";
        return "wss://ichat.life/api/v1/session-sync/ws";
    }

    public synchronized MediaServiceAccess mediaServiceAccess() throws Exception {
        if (!hasSession()) return null;
        String token = currentAccessToken();
        String baseUrl = new URL(new URL(BASE_URL), "/maichat").toString();
        return new MediaServiceAccess(baseUrl, token);
    }

    public synchronized VideoCircleAccess videoCircleAccess() throws Exception {
        if (!hasSession()) return null;
        String token = currentAccessToken();
        if (useLocalEmulator())
            return new VideoCircleAccess("https://localhost:18444",
                "https://localhost:18444", token);
        return new VideoCircleAccess("https://ichat.life/api",
            "https://ichat.life/maichat", token);
    }

    public synchronized CloudDriveAccess cloudDriveAccess() throws Exception {
        if (!hasSession()) return null;
        String token = currentAccessToken();
        if (useLocalEmulator())
            return new CloudDriveAccess("https://localhost:18444", token);
        return new CloudDriveAccess("https://ichat.life/api", token);
    }

    private static boolean validModelKey(String key) {
        if (key.length() > 4096) return false;
        for (int index = 0; index < key.length(); index++) {
            char character = key.charAt(index);
            if (character < 32 || character == 127) return false;
        }
        return true;
    }

    /** 先同步撤销本机登录状态，避免用户点退出后进程立即结束又自动登录。 */
    public synchronized String discardLocalSession() {
        String token = accessToken;
        clearLocalSession();
        return token;
    }

    public static void revokeServerSession(String accessToken) {
        if (accessToken == null || accessToken.isEmpty()) return;
        try {
            request("auth/logout", "POST", new JSONObject(), accessToken);
        } catch (Exception ignored) {
            // 断网时本机已退出，服务端会话按自身过期时间回收。
        }
    }

    private void clearLocalSession() {
        rotation = null;
        refreshAttempt = null;
        accountSessionGeneration++;
        modelKeyCache.clear();
        asrSession = null;
        asrLoginGeneration++;
        asrCredentials.activate("");
        aliyunAsrCredentials.activate("");
        accessToken = "";
        accessExpiresAt = 0;
        preferences.edit().remove(STORED_REFRESH).remove(STORED_ACCOUNT_ID)
            .remove(STORED_NICKNAME).remove(STORED_PHONE_MASKED).remove(STORED_IM_USER_ID).commit();
    }

    private String adopt(JSONObject session) throws Exception {
        return adopt(session, true);
    }

    private String adopt(JSONObject session, boolean newLogin) throws Exception {
        String refresh = session.getString("refresh_token");
        String access = session.getString("access_token");
        JSONObject user = session.getJSONObject("user");
        String userId = user.getString("im_user_id");
        String accountId = user.getString("id");
        if (refresh.isEmpty() || access.isEmpty() || userId.isEmpty() || accountId.isEmpty())
            throw new IOException("登录服务返回的账号数据无效");
        if (newLogin || !accountId.equals(accountId())) {
            rotation = null;
            accountSessionGeneration++;
            modelKeyCache.clear();
        }
        long refreshIn = accessRenewalDelayMillis(session.getLong("expires_in"));
        writeRefreshToken(refresh);
        refreshAttempt = null;
        // A renewed profile affects only future connections.
        JSONArray endpoints = session.optJSONArray("maiim_nodes");
        syncNodes = endpoints == null ? "" : endpoints.toString();
        accessToken = access;
        accessExpiresAt = System.currentTimeMillis() + refreshIn;
        cacheAccountProfile(new AccountProfile(user), newLogin);
        AsrSession previous = asrSession;
        boolean changed = newLogin || previous == null ||
            !previous.identity.startsWith(accountId + ":");
        String identity = changed ? accountId + ":" + (++asrLoginGeneration) : previous.identity;
        asrSession = new AsrSession(identity, access, accessExpiresAt);
        if (changed) {
            asrCredentials.activate(identity);
            aliyunAsrCredentials.activate(identity);
        }
        // 真实登录每次推进代际；普通 access token 刷新保留同一 STS 缓存。
        if (newLogin) prefetchRealtimeAsrCredential();
        return userId;
    }

    static long accessRenewalDelayMillis(long lifetime) throws IOException {
        if (lifetime <= 0 || lifetime > Integer.MAX_VALUE)
            throw new IOException("登录服务返回的有效期无效");
        return (lifetime - Math.min(600L, lifetime / 2)) * 1000L;
    }

    private String currentAccessToken() throws Exception {
        return accessForRequest(null, null);
    }

    private String accessForRequest(String expectedAccount, String rejectedBearer) throws Exception {
        final FutureTask<JSONObject> flight;
        final long generation;
        final String owner;
        synchronized (this) {
            requireExpectedAccount(expectedAccount);
            if (accessToken.equals(rejectedBearer)) accessToken = "";
            if (!accessToken.isEmpty() && System.currentTimeMillis() < accessExpiresAt)
                return accessToken;
            generation = accountSessionGeneration;
            owner = accountId();
            if (rotation == null) {
                String refresh = readRefreshToken();
                if (refresh.isEmpty()) throw new IOException("登录已过期，请重新登录");
                // Preserve the attempt across IO failures, but never reuse it
                // after adopting new credentials or changing accounts.
                if (refreshAttempt == null) refreshAttempt = java.util.UUID.randomUUID().toString();
                String attempt = refreshAttempt;
                rotation = new FutureTask<>(() -> rotate(refresh, attempt, generation));
            }
            flight = rotation;
        }
        // run() is idempotent. The task only performs HTTP, so a synchronized
        // caller may wait for a settings worker without blocking its completion.
        flight.run();
        JSONObject response;
        try {
            response = flight.get();
        } catch (ExecutionException error) {
            Throwable failure = error.getCause();
            synchronized (this) {
                if (rotation == flight) {
                    rotation = null;
                    if (failure instanceof SessionTerminatedException)
                        handleSessionTerminated((SessionTerminatedException) failure);
                    else if (failure instanceof IOException &&
                        String.valueOf(failure.getMessage()).startsWith("登录已过期")) clearLocalSession();
                }
            }
            if (failure instanceof Exception) throw (Exception) failure;
            throw error;
        }
        synchronized (this) {
            if (generation != accountSessionGeneration) throw new IOException("登录账号已变化，请重试");
            if (rotation == flight) {
                rotation = null;
                if (!owner.isEmpty() && !owner.equals(response.getJSONObject("user").getString("id")))
                    throw new IOException("登录账号已变化，请重新登录");
                adopt(response, false);
            }
            if (accessToken.isEmpty()) throw new IOException("登录状态已变化，请重试");
            return accessToken;
        }
    }

    private JSONObject authenticatedRequest(String path, String method, JSONObject body)
        throws Exception {
        return authenticatedRequest(path, method, body, null);
    }

    private JSONObject authenticatedRequest(String path, String method, JSONObject body,
        String expectedAccountId) throws Exception {
        String bearer = currentAccessToken();
        // 敏感写入在刷新令牌之后、每次实际发送之前仍校验原账号，不能只在表单打开时检查。
        requireExpectedAccount(expectedAccountId);
        try { return request(path, method, body, bearer); }
        catch (SessionTerminatedException failure) {
            handleSessionTerminated(failure);
            throw failure;
        } catch (IOException failure) {
            if (!String.valueOf(failure.getMessage()).startsWith("登录已过期")) throw failure;
            accessToken = "";
            bearer = currentAccessToken();
            requireExpectedAccount(expectedAccountId);
            try { return request(path, method, body, bearer); }
            catch (SessionTerminatedException terminated) {
                handleSessionTerminated(terminated);
                throw terminated;
            }
        }
    }

    private void requireExpectedAccount(String expectedAccountId) throws IOException {
        if (expectedAccountId != null && !expectedAccountId.equals(accountId()))
            throw new IOException("登录账号已变化，请重新打开密码页");
    }

    // Never start network activity or wait for the auth monitor while the
    // Session transport compares its live authorization before a send.
    String sessionSyncBearerSnapshot() { return accessToken; }

    synchronized String sessionSyncAccessToken() throws Exception {
        return currentAccessToken();
    }

    public synchronized void validateSession() throws Exception {
        JSONObject user = authenticatedRequest("auth/me", "GET", null).getJSONObject("user");
        cacheAccountProfile(new AccountProfile(user));
        prefetchRealtimeAsrCredential();
    }

    private void handleSessionTerminated(SessionTerminatedException failure) {
        clearLocalSession();
        SessionTerminationListener listener = terminationListener;
        if (listener != null) listener.onSessionTerminated(failure.getMessage());
    }

    private SecretKey encryptionKey() throws Exception {
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        if (store.containsAlias(KEY_ALIAS))
            return ((KeyStore.SecretKeyEntry) store.getEntry(KEY_ALIAS, null)).getSecretKey();
        KeyGenerator generator = KeyGenerator.getInstance(
            KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore");
        generator.init(new KeyGenParameterSpec.Builder(
            KEY_ALIAS, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .build());
        return generator.generateKey();
    }

    private void writeRefreshToken(String value) throws Exception {
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.ENCRYPT_MODE, encryptionKey());
        byte[] iv = cipher.getIV();
        byte[] encoded = cipher.doFinal(value.getBytes(StandardCharsets.UTF_8));
        byte[] packed = new byte[iv.length + encoded.length];
        System.arraycopy(iv, 0, packed, 0, iv.length);
        System.arraycopy(encoded, 0, packed, iv.length, encoded.length);
        if (!preferences.edit().putString(STORED_REFRESH,
                Base64.encodeToString(packed, Base64.NO_WRAP)).commit())
            throw new IOException("登录状态保存失败");
    }

    private String readRefreshToken() throws Exception {
        String raw = preferences.getString(STORED_REFRESH, "");
        if (raw == null || raw.isEmpty()) return "";
        byte[] packed = Base64.decode(raw, Base64.NO_WRAP);
        if (packed.length <= 12) throw new IOException("登录状态无效");
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.DECRYPT_MODE, encryptionKey(),
            new GCMParameterSpec(128, packed, 0, 12));
        return new String(cipher.doFinal(packed, 12, packed.length - 12), StandardCharsets.UTF_8);
    }

    private static final class HttpResponse {
        final int status;
        final JSONObject body;

        HttpResponse(int status, JSONObject body) {
            this.status = status;
            this.body = body;
        }
    }

    private static JSONObject request(String path, String method, JSONObject body, String bearer)
        throws Exception {
        return requestWithStatus(path, method, body, bearer).body;
    }

    private static HttpResponse requestWithStatus(
        String path, String method, JSONObject body, String bearer)
        throws Exception {
        URL requestUrl = new URL(BASE_URL + path);
        byte[] requestBody = body == null ? null : body.toString().getBytes(StandardCharsets.UTF_8);
        return executeRequest(requestUrl, method, requestBody, bearer);
    }

    private static HttpResponse executeRequest(
        URL requestUrl, String method, byte[] requestBody, String bearer)
        throws Exception {
        MaiChatAuthTransport.Result response =
            MaiChatAuthTransport.perform(requestUrl, method, requestBody, bearer);
        return parseResponse(response);
    }

    // A numbered rotation can retry once after transport loss. Keep this out
    // of the generic POST path so that no account commands can be duplicated.
    private JSONObject rotate(String refresh, String attempt, long generation) throws Exception {
        URL url = new URL(BASE_URL + "auth/refresh");
        byte[] body = new JSONObject().put("refresh_token", refresh).put("request_id", attempt)
            .toString().getBytes(StandardCharsets.UTF_8);
        MaiChatAuthTransport.Result response = null;
        try {
            response = MaiChatAuthTransport.perform(url, "POST", body, "");
        } catch (IOException error) {
            if (Thread.currentThread().isInterrupted()) throw error;
        }
        if (response == null || response.status == 502 || response.status == 503 || response.status == 504) {
            Thread.sleep(1000);
            if (generation != accountSessionGeneration) throw new IOException("登录账号已变化，请重试");
            response = MaiChatAuthTransport.perform(url, "POST", body, "");
        }
        return parseResponse(response).body;
    }

    private static HttpResponse parseResponse(MaiChatAuthTransport.Result response) throws Exception {
        JSONObject result = new JSONObject(new String(response.body, StandardCharsets.UTF_8));
        SessionTerminatedException terminated = terminalSessionError(
            response.status, result.optString("code"));
        if (terminated != null) throw terminated;
        if (response.status < 200 || response.status >= 300)
            throw new IOException(errorText(result.optString("error"),
                result.optString("code"), response.status));
        return new HttpResponse(response.status, result);
    }

    static SessionTerminatedException terminalSessionError(int status, String code) {
        if (status != 401) return null;
        if ("SESSION_REPLACED".equals(code)) return new SessionReplacedException();
        if ("DEVICE_SLOT_REQUIRED".equals(code)) return new DeviceSlotRequiredException();
        return null;
    }

    static String errorText(String error, String code, int status) {
        if ("MOBILE_SESSION_REQUIRED".equals(code)) return "请在手机上重新登录后扫码";
        if ("SOCIAL_PROVIDER_UNAVAILABLE".equals(code)) return "社交登录暂时不可用，请稍后再试";
        if ("SOCIAL_CREDENTIAL_INVALID".equals(code)) return "授权已失效，请重新授权";
        if ("SOCIAL_BINDING_EXPIRED".equals(code)) return "绑定已过期，请重新授权";
        if ("SOCIAL_IDENTITY_ALREADY_BOUND".equals(code)) return "该社交账号已绑定其他手机号";
        if ("SOCIAL_PROVIDER_ALREADY_BOUND".equals(code)) return "该手机号已绑定其他同类社交账号";
        switch (error) {
            case "Invalid phone or purpose": return "手机号格式不正确";
            case "Please wait before requesting another code": return "请求太频繁，请稍后再试";
            case "Verification code could not be sent": return "验证码发送失败，请稍后再试";
            case "Invalid or expired verification code": return "验证码错误或已过期";
            case "Phone or password is incorrect": return "手机号或密码错误";
            case "Account or password is incorrect": return "账号或密码错误";
            case "Invalid login request": return "账号或密码格式不正确";
            // 兼容仍在使用旧长度策略的服务端。
            case "Password must be 6-32 characters": return "密码须为 6–32 个字符";
            case "Password must be 15-128 characters": return "当前服务要求密码为 15–128 个字符";
            case "Sign in again before changing the password": return "请重新登录后再修改密码";
            case "Invalid nickname": return "昵称格式不符合要求";
            case "Please wait before trying again": return "登录尝试过多，请稍后再试";
            case "Authentication required": return "登录已过期，请重新登录";
            case "Invalid session": return "登录已过期，请重新登录";
            case "Model access is not enabled for this account":
                return "当前账号未开通模型使用权限";
            case "Invalid friend phone number": return "手机号格式不正确";
            case "Cannot add your own account": return "不能添加自己为好友";
            case "MaiChat account not found": return "未找到这个 MaiChat 账号";
            case "Friend lookup requests are too frequent": return "查找好友过于频繁，请稍后再试";
            case "Friend requests are too frequent": return "发送好友申请过于频繁，请稍后再试";
            case "Already friends": return "你们已经是好友";
            case "Accept the existing incoming request": return "请先处理对方发来的好友申请";
            case "Friend request not found": return "好友申请不存在或已失效";
            case "Friend request already decided": return "这条好友申请已经处理";
            case "Friend not found": return "好友关系不存在";
            case "Desktop login request not found":
                return "未找到桌面登录请求，请在电脑上刷新二维码";
            case "Desktop login request expired": return "二维码已过期，请在电脑上刷新";
            case "Desktop login request already decided": return "该桌面登录请求已处理";
            case "Invalid social login request": return "授权数据无效，请重新授权";
            case "Invalid social binding request": return "绑定数据无效，请重新授权";
            case "Account unavailable": return "该账号暂时无法登录";
            case "Minimum age confirmation required": return "请先确认已年满 14 周岁";
            default: return "登录服务暂时不可用（" + status + "）";
        }
    }
}
