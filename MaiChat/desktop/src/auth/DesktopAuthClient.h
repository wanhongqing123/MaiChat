// 文件作用：桌面端账号服务客户端，负责扫码、会话续期、前台校验及 IM/模型临时凭据。
// 类型关系：DesktopAuthClient 继承 QObject；DesktopLoginRequest 和 DesktopImCredential 是只承载结果的数据结构。
// 对外边界：刷新令牌交给系统安全存储；访问令牌、verifier、UserSig 和模型密钥只在进程内使用。
// 直接依赖：DesktopCurlAuthTransport、SecureRefreshTokenStore；不依赖登录窗口或 IM SDK。
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QMutex>
#include <QPair>
#include <QTimer>
#include <QUrl>
#include <functional>
#include <atomic>
#include <memory>
#include <vector>

#include "auth/SecureRefreshTokenStore.h"
#include "voice/DesktopSpeech.h"
#include "auth/DesktopVideoCircleAccess.h"

struct DesktopLoginRequest {
    QString requestId;
    QString verifier;
    QString displayCode;
    QByteArray qrPng;
    int expiresIn = 0;
};

struct DesktopImCredential {
    int sdkAppId = 0;
    QString userId;
    QString userSig;
    QDateTime expiresAt;
    bool isValid() const {
        return sdkAppId > 0 && !userId.isEmpty() && !userSig.isEmpty() &&
               expiresAt > QDateTime::currentDateTimeUtc();
    }
};

struct DesktopFriend {
    QString accountId;
    QString nickname;
    QString imUserId;
};

struct DesktopFriendRequest {
    QString id;
    QString accountId;
    QString nickname;
    QString imUserId;
};

class DesktopAuthClient final : public QObject {
public:
    enum class ClaimStatus { Pending, Scanned, Denied, ApprovalRevoked, Expired,
                             Approved, Failed };
    struct ClaimResult {
        ClaimStatus status = ClaimStatus::Failed;
        QJsonObject session;
        QString error;
    };
    using Completion = std::function<void(bool, const QString&)>;

    explicit DesktopAuthClient(QObject* parent = nullptr,
                               QUrl baseUrl = QUrl(QStringLiteral("https://ichat.life/api/v1/")),
                               bool useSecureStore = false);
    ~DesktopAuthClient() override;

    void restore(Completion completion);
    bool hasRestorableSession() const;
    void prepareForQrLogin();
    void createLoginRequest(std::function<void(const DesktopLoginRequest&, const QString&)> completion);
    void claim(const QString& requestId, const QString& verifier,
               std::function<void(const ClaimResult&)> completion);
    void cancelLoginRequest(const QString& requestId, const QString& verifier,
                            std::function<void()> completion = {});
    void revokeUnwantedClaim(const QJsonObject& session,
                             std::function<void()> completion = {});
    void adoptApprovedSession(const QJsonObject& session, Completion completion);
    void loginWithPassword(const QString& accountId, const QString& password,
                           Completion completion);
    // 密码只交给普通鉴权请求；回调仅返回固定错误码，不能带回密码或服务端原文。
    // 仅设置新密码时限制长度，登录仍接受旧版已保存的长密码。
    static bool validNewPassword(const QString& password);
    using PasswordCompletion = std::function<void(const QString& errorCode)>;
    void setPassword(const QString& password, PasswordCompletion completion);
    void updateNickname(const QString& nickname, Completion completion);
    using FriendsCompletion =
        std::function<void(const QList<DesktopFriend>&, const QString&)>;
    using FriendRequestsCompletion =
        std::function<void(const QList<DesktopFriendRequest>&, const QString&)>;
    void chatRequest(QString action, QJsonObject body, std::function<void(int,QJsonObject)> done);
    void chatFriendRequest(QByteArray method, QString path, QJsonObject body,
                           std::function<void(int,QJsonObject)> done);
    void studioRequest(QString path, QJsonObject body, std::function<void(int,QJsonObject)> done);
    void fetchStudioDevices(std::function<void(QJsonObject, QString)> completion);
    void fetchFriends(FriendsCompletion completion);
    void fetchFriendRequests(FriendRequestsCompletion completion);
    void requestFriend(const QString& account, Completion completion);
    void decideFriendRequest(const QString& requestId, bool accept, Completion completion);
    void removeFriend(const QString& account, Completion completion);
    void fetchImCredential(Completion completion);
    void transcribeVoice(QByteArray pcm, DesktopSpeech::Cancel cancelled, DesktopSpeech::Reply done);
    // Per-installation media access is never an IM login credential.
    struct RemoteMediaCredential {
        QString userId;
        QString access;
        QDateTime expiresAt;
    };
    using RemoteDesktopCredentialCompletion =
        std::function<void(const RemoteMediaCredential &, const QString &)>;
    void fetchRemoteDesktopCredential(const QString &deviceId,
                                      RemoteDesktopCredentialCompletion completion);
    // 账号鉴权 GET：各供应商 Key 只交给调用方内存；可选 OpenRouter 缺省为空，不写本机存储。
    using AccountModelKeysCompletion =
        std::function<void(const QHash<QString, QString>&, const QString&)>;
    void fetchAccountModelKeys(AccountModelKeysCompletion completion);
    // An unsuccessful control-plane refresh is not proof that an already
    // available provider key was revoked. Consumers apply this typed outcome
    // only to the login identity that started it; keys never leave memory.
    enum class AccountModelKeysStatus { Success, Denied, Transient, SessionInvalid, Malformed };
    struct AccountModelKeysResult {
        AccountModelKeysStatus status = AccountModelKeysStatus::Transient;
        QHash<QString, QString> keys;
        QString error;
        QString sessionIdentity;
    };
    using AccountModelKeysResultCompletion = std::function<void(const AccountModelKeysResult&)>;
    using AccountModelKeyProvider = std::function<QString(const QString&)>;
    using AccountModelCredentialAcquirer = std::function<bool(const QString&, const std::atomic<bool>&)>;
    void fetchAccountModelKeysResult(AccountModelKeysResultCompletion completion);
    // Worker-only acquisition before this request's first provider transport.
    // The provider remains a pure read of the host's ONE existing key cache.
    // forceRefresh bypasses a cached key and requires a fresh successful result;
    // it reuses this same request/owner/cancellation path for third-party engines.
    // Publish runs on the auth thread before waking waiters; each waiter owns
    // its own cancellation. Destruction/login change retires all waiting work.
    AccountModelCredentialAcquirer accountModelCredentialAcquirer(
        AccountModelKeyProvider provider, AccountModelKeysResultCompletion publish,
        bool forceRefresh = false);
    using FriendQrCompletion = std::function<void(const QString&, const QByteArray&, const QString&)>;
    void fetchFriendQr(FriendQrCompletion completion);
    QUrl sessionSyncSocketUrl() const;
    QByteArray sessionSyncNodes() const;
    std::function<QString()> sessionSyncAccessTokenProvider() const;
    using FriendResolveCompletion = std::function<void(const QString&, const QString&)>;
    void resolveFriendPhone(const QString& phone, FriendResolveCompletion completion);
    void startSessionMonitoring();
    void checkSessionNow();
    void logout(Completion completion);
    void startModelCredentialMonitoring();
    void refreshModelCredentialsNow(bool force = false);
    std::function<QString()> arkApiKeyProvider() const;
    std::function<QPair<QString, QString>()> bailianCredentialProvider() const;
    std::function<QPair<QString, QString>()> mediaServiceAccessProvider() const;
    std::function<DesktopVideoCircleAccess()> videoCircleAccessProvider() const;
    DesktopImCredential imCredential() const { return imCredential_; }
    QString authenticatedUserId() const { return userId_; }
    QString maiChatAccountId() const { return accountId_; }
    QString authenticatedSessionIdentity() const;
    QString nickname() const { return nickname_; }
    QString phoneMasked() const { return phoneMasked_; }
    void setCredentialUpdatedHandler(std::function<void(const DesktopImCredential&)> handler);
    void setSessionInvalidatedHandler(std::function<void(const QString&)> handler);

private:
    friend class LoginDialogTest;  // Drive expiry and concurrent HTTP completions without waiting a day.
    struct HttpResult {
        int status = 0;
        QJsonObject body;
        QString error;
        QString code;
    };
    void request(const QString& path, const QByteArray& method, const QJsonObject& body,
                 const QString& bearer, std::function<void(const HttpResult&)> completion);
    void authorizedRequest(const QString& path, const QByteArray& method,
                           const QJsonObject& body,
                           std::function<void(const HttpResult&)> completion,
                           bool retryAfterUnauthorized = true,
                           quint64 expectedAccountGeneration = 0);
    void refresh(Completion completion);
    void fetchImCredentialImpl(Completion completion, bool retryAfterUnauthorized);
    void fetchAccountModelKeysImpl(quint64 flight, quint64 generation, bool retryAfterUnauthorized);
    void finishAccountModelKeys(quint64 flight, AccountModelKeysStatus status,
                                QHash<QString, QString> keys = {}, const QString& error = {});
    void advanceAccountGeneration();
    void fetchFriendQrImpl(FriendQrCompletion completion, bool retryAfterUnauthorized);
    void resolveFriendPhoneImpl(const QString& phone, FriendResolveCompletion completion,
                                bool retryAfterUnauthorized);
    bool adoptSession(const QJsonObject& body, QString* error);
    void scheduleRefresh();
    void scheduleCredentialRefresh();
    void invalidateSession(const QString& reason);
    void clearLocalSession();
    void fetchModelCredential(bool bailian, bool retryAfterUnauthorized);
    void clearModelCredentials();
    QString responseError(const HttpResult& result) const;

    std::vector<std::shared_ptr<std::atomic_bool>> pendingRequests_;
    SecureRefreshTokenStore secureStore_;
    bool useSecureStore_ = true;
    QUrl baseUrl_;
    QString accessToken_;
    QString refreshToken_;
    QString refreshAttempt_;
    QString userId_;
    QString accountId_;
    QString nickname_;
    QString phoneMasked_;
    // 登录/退出推进代次；刷新同一登录不推进，密码请求不能随重试切到另一登录。
    quint64 accountGeneration_ = 1;
    QDateTime accessRefreshAt_;
    DesktopImCredential imCredential_;
    QJsonObject speechTicket_;
    QTimer refreshTimer_;
    QTimer credentialTimer_;
    QTimer livenessTimer_;
    QTimer modelCredentialTimer_;
    bool refreshInFlight_ = false;
    bool livenessInFlight_ = false;
    // 旧 /auth/me 回复不能清除另一登录正在执行的检查，也不能回填旧号码。
    quint64 livenessAccountGeneration_ = 0;
    bool monitoringSession_ = false;
    bool foregroundHookInstalled_ = false;
    bool loggingOut_ = false;
    bool monitoringModelCredentials_ = false;
    bool arkRequestInFlight_ = false;
    bool bailianRequestInFlight_ = false;
    bool arkAccessDenied_ = false;
    bool bailianAccessDenied_ = false;
    struct ModelCredentialCache {
        QMutex mutex;
        QString arkKey;
        qint64 arkExpiresAt = 0;
        QString bailianKey;
        QString wanWorkspaceId;
        qint64 bailianExpiresAt = 0;
    };
    std::shared_ptr<ModelCredentialCache> modelCredentials_ =
        std::make_shared<ModelCredentialCache>();
    QByteArray sessionSyncNodes_;
    struct AccountAccessCache {
        QMutex mutex;
        quint64 generation = 0;
        QString token;
        QString accountId;
        qint64 expiresAt = 0;
    };
    std::shared_ptr<AccountAccessCache> accountAccess_ =
        std::make_shared<AccountAccessCache>();
    std::vector<Completion> refreshCallbacks_;
    // The auth QObject owns only this flight, not a second provider-key cache.
    bool accountModelKeysInFlight_ = false;
    quint64 accountModelKeysFlight_ = 0;
    QString accountModelKeysIdentity_;
    std::vector<AccountModelKeysResultCompletion> accountModelKeysCallbacks_;
    struct ModelKeyDispatchLifetime {
        QMutex mutex;
        DesktopAuthClient* owner = nullptr;
        quint64 generation = 1;
        bool alive = true;
    };
    std::shared_ptr<ModelKeyDispatchLifetime> modelKeyDispatch_ = std::make_shared<ModelKeyDispatchLifetime>();
    std::function<void(const DesktopImCredential&)> credentialUpdated_;
    std::function<void(const QString&)> sessionInvalidated_;
};
