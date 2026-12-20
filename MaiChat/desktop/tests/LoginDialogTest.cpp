// 文件作用：验证桌面端扫码与 MaiChat 账号密码登录及会话安全。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include "MaiCodexCredentialBridge.h"
#include "MaiMemoryStore.h"
#include "MaiSessionStore.h"
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QSettings>
#include <QUuid>
#include <array>
#include <httplib.h>

#include <QLabel>
#include <QApplication>
#include <QFont>
#include <QLineEdit>
#include <QCheckBox>
#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QTest>
#include <QTimer>
#include <QWidget>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "ui/LoginDialog.h"
#include "ui/MainWindow.h"
#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "auth/DesktopCurlAuthTransport.h"

namespace {

QString testPlatformName() {
#ifdef Q_OS_MACOS
    return QStringLiteral("mac");
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows");
#else
    return {};
#endif
}

// 真正 HTTP handler 等待此回复；Qt 线程只处理测试字段和决定回复内容。
// 延迟 claim/改密和不回复的超时场景均保留连接，关闭夹具时统一唤醒等待者。
struct DeferredHttpReply {
    std::mutex mutex;
    std::condition_variable changed;
    bool completed = false;
    bool canceled = false;
    int status = 200;
    std::string body;

    void finish(int value, const QByteArray& payload) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (canceled) return;
            status = value;
            body = payload.toStdString();
            completed = true;
        }
        changed.notify_all();
    }

    void cancel() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            canceled = true;
        }
        changed.notify_all();
    }
};

class FakeQrServer : public QObject {
public:
    // 用一个本地 HTTP 服务覆盖扫码、会话、IM 和模型端点；测试可以延迟 claim
    // 回复来固定“用户更换/关闭二维码时服务器刚好批准”的并发顺序。
    FakeQrServer() {
        const QString qrFixture = qEnvironmentVariable("MAICHAT_TEST_QR_PNG");
        if (!qrFixture.isEmpty()) {
            QFile file(qrFixture);
            if (file.open(QIODevice::ReadOnly)) png_ = file.readAll();
        }
        if (png_.isEmpty()) {
            QImage image(220, 220, QImage::Format_RGB32);
            image.fill(Qt::white);
            for (int y = 0; y < 11; ++y)
                for (int x = 0; x < 11; ++x)
                    if ((x * 7 + y * 3) % 5 < 2)
                        for (int dy = 0; dy < 20; ++dy)
                            for (int dx = 0; dx < 20; ++dx) image.setPixelColor(x * 20 + dx, y * 20 + dy, Qt::black);
            QBuffer buffer(&png_);
            buffer.open(QIODevice::WriteOnly);
            image.save(&buffer, "PNG");
        }
        const auto handler = [this](const httplib::Request& request, httplib::Response& result) {
            const auto reply = std::make_shared<DeferredHttpReply>();
            {
                std::lock_guard<std::mutex> lock(pendingMutex_);
                if (stopping_.load()) {
                    result.status = 503;
                    return;
                }
                pending_.push_back(reply);
            }
            QByteArray headers = QByteArray::fromStdString(request.method + " " + request.target + " HTTP/1.1\r\n");
            for (const auto& header : request.headers)
                headers += QByteArray::fromStdString(header.first + ": " + header.second + "\r\n");
            headers = headers.toLower();
            const QByteArray requestBody = QByteArray::fromStdString(request.body);
            // 不在 HTTP worker 上读写 GUI 测试字段，也不用 BlockingQueuedConnection，
            // 以免析构 join 与等待 Qt 的 handler 互相等待。
            if (!QMetaObject::invokeMethod(
                    this,
                    [this, reply, headers, requestBody] {
                        if (stopping_.load()) return;
                        const QJsonObject body = QJsonDocument::fromJson(requestBody).object();
                        QJsonObject response;
                        int status = 200;
                        if (headers.startsWith("post /v1/auth/desktop/request ")) {
                            ++qrRequestCount;
                            // 保持连接不响应，复现账号服务长时间无响应时的超时界面。
                            if (holdQrResponse) return;
                            challenge = body.value(QStringLiteral("code_challenge")).toString();
                            platform = body.value(QStringLiteral("platform")).toString();
                            response = {{QStringLiteral("request_id"), requestId},
                                        {QStringLiteral("qr_uri"),
                                         QStringLiteral("maichat://auth/desktop?request_id=") + requestId},
                                        {QStringLiteral("qr_png_base64"), QString::fromLatin1(png_.toBase64())},
                                        {QStringLiteral("display_code"), QStringLiteral("123456")},
                                        {QStringLiteral("expires_in"), 120}};
                            if (oversizeQrResponse)
                                response.insert(QStringLiteral("padding"), QString(2 * 1024 * 1024, QLatin1Char('x')));
                        } else if (headers.startsWith("post /v1/auth/desktop/claim ")) {
                            const QByteArray verifier =
                                QByteArray::fromBase64(body.value(QStringLiteral("verifier")).toString().toLatin1(),
                                                       QByteArray::Base64UrlEncoding);
                            const QByteArray expected =
                                QCryptographicHash::hash(verifier, QCryptographicHash::Sha256)
                                    .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
                            verifierValid = verifier.size() == 32 &&
                                            body.value(QStringLiteral("request_id")).toString() == requestId &&
                                            expected == challenge.toLatin1();
                            if (deferClaimResponse) {
                                deferredClaimSocket = reply;
                                return;
                            }
                            status = claimStatus;
                            if (status == 200) {
                                response = approvedSession();
                            } else if (status == 202) {
                                response = {{QStringLiteral("status"), QStringLiteral("pending")},
                                            {QStringLiteral("retry_after"), 2}};
                            } else {
                                response = {{QStringLiteral("error"),
                                             status == 403
                                                 ? (approvalRevoked ? QStringLiteral("Desktop login approval revoked")
                                                                    : QStringLiteral("Desktop login request denied"))
                                                 : QStringLiteral("test claim failure")}};
                            }
                        } else if (headers.startsWith("post /v1/auth/password/login ")) {
                            ++passwordLoginCount;
                            passwordLoginPhone = body.value(QStringLiteral("phone")).toString();
                            passwordLoginAccount = body.value(QStringLiteral("account_id")).toString();
                            passwordLoginAgeConfirmed = body.value(QStringLiteral("age_confirmed_14_plus")).toBool();
                            status = body.value(QStringLiteral("password")).toString() ==
                                             QStringLiteral("test-account-password-123456")
                                         ? 200
                                         : 401;
                            response = status == 200
                                           ? approvedSession()
                                           : QJsonObject{{QStringLiteral("error"),
                                                          QStringLiteral("Account or password is incorrect")}};
                            if (passwordLoginAccount == QStringLiteral("invalid format")) {
                                status = 400;
                                response = {{QStringLiteral("error"), QStringLiteral("Invalid login request")}};
                            }
                        } else if (headers.startsWith("post /v1/auth/password/set ")) {
                            ++passwordSetCount;
                            passwordSetPayloadValid =
                                body.size() == 1 && body.value(QStringLiteral("new_password")).toString() ==
                                                        QStringLiteral("new-password-safe-test-123");
                            if (deferPasswordSet) {
                                deferredPasswordSocket = reply;
                                return;
                            }
                            status = passwordSetStatus;
                            response =
                                status == 200
                                    ? QJsonObject{{QStringLiteral("password_set"), passwordSetConfirmation}}
                                    : QJsonObject{{QStringLiteral("error"),
                                                   QStringLiteral("Sign in again before changing the password")}};
                        } else if (headers.startsWith("post /v1/auth/profile ")) {
                            ++profileUpdateCount;
                            profileNickname = body.value(QStringLiteral("nickname")).toString();
                            response = {{QStringLiteral("user"),
                                         QJsonObject{{QStringLiteral("id"), QStringLiteral("m-auth-test")},
                                                     {QStringLiteral("nickname"), profileNickname},
                                                     {QStringLiteral("im_user_id"), QStringLiteral("im-auth-test")}}}};
                        } else if (headers.startsWith("post /v1/auth/refresh ")) {
                            refreshAttempts.append(body.value(QStringLiteral("request_id")).toString());
                            ++refreshCount;
                            validRefreshToken =
                                body.value(QStringLiteral("refresh_token")).toString() == QString(43, QLatin1Char('R'));
                            status = refreshStatus;
                            if (status == 200) {
                                response = {
                                    {QStringLiteral("access_token"), QString(43, QLatin1Char('B'))},
                                    {QStringLiteral("refresh_token"), QString(43, QLatin1Char('S'))},
                                    {QStringLiteral("expires_in"), 900},
                                    {QStringLiteral("device_slot"), testPlatformName()},
                                    {QStringLiteral("user"),
                                     QJsonObject{{QStringLiteral("id"), refreshAccount},
                                                 {QStringLiteral("nickname"), profileNickname},
                                                 {QStringLiteral("im_user_id"), QStringLiteral("im-auth-test")}}}};
                            } else {
                                response = {{QStringLiteral("error"), QStringLiteral("temporary network failure")}};
                            }
                        } else if (headers.startsWith("get /v1/im/credential ")) {
                            ++credentialRequestCount;
                            lastCredentialBearer = headers.contains("authorization: bearer " +
                                                                    QByteArray(43, refreshCount > 0 ? 'b' : 'a'));
                            if ((firstCredentialUnauthorized && refreshCount == 0) || imCredentialStatus != 200) {
                                status = imCredentialStatus == 200 ? 401 : imCredentialStatus;
                                response = {{QStringLiteral("error"), QStringLiteral("IM unavailable")}};
                            } else {
                                response = {{QStringLiteral("sdk_app_id"), 1600148979},
                                            {QStringLiteral("user_id"), credentialUserMismatch
                                                                            ? QStringLiteral("wrong-user")
                                                                            : QStringLiteral("im-auth-test")},
                                            {QStringLiteral("user_sig"), QStringLiteral("server-signed-user-sig")},
                                            {QStringLiteral("expires_at"),
                                             double(QDateTime::currentDateTimeUtc().addDays(7).toSecsSinceEpoch())}};
                            }
                        } else if (headers.startsWith("get /v1/auth/me ")) {
                            ++meRequestCount;
                            meRequestNoStore = headers.contains("cache-control: no-store");
                            status = meStatus;
                            if (status == 200) {
                                response = {
                                    {QStringLiteral("user"),
                                     QJsonObject{{QStringLiteral("id"), QStringLiteral("m-auth-test")},
                                                 {QStringLiteral("nickname"), profileNickname},
                                                 {QStringLiteral("im_user_id"), QStringLiteral("im-auth-test")}}},
                                    {QStringLiteral("device_slot"), testPlatformName()}};
                                if (!mePhoneMasked.isUndefined()) {
                                    QJsonObject user = response.value(QStringLiteral("user")).toObject();
                                    user.insert(QStringLiteral("phone_masked"), mePhoneMasked);
                                    response.insert(QStringLiteral("user"), user);
                                }
                            } else if (status == 401 && genericMeUnauthorized) {
                                response = {{QStringLiteral("error"), QStringLiteral("Authentication required")}};
                            } else if (status == 401) {
                                response = {
                                    {QStringLiteral("error"), QStringLiteral("Session replaced by another device")},
                                    {QStringLiteral("code"), QStringLiteral("SESSION_REPLACED")}};
                            }
                        } else if (headers.startsWith("post /v1/auth/logout ")) {
                            ++logoutRequestCount;
                            response = {{QStringLiteral("logged_out"), true}};
                        } else if (headers.startsWith("post /v1/auth/desktop/cancel ")) {
                            ++cancelRequestCount;
                            cancelHadProof = body.value(QStringLiteral("request_id")).toString() == requestId &&
                                             body.value(QStringLiteral("verifier")).toString().size() == 43;
                            response = {{QStringLiteral("status"), QStringLiteral("canceled")}};
                        } else if (headers.startsWith("get /v1/model/seedance-credential ")) {
                            ++arkCredentialRequestCount;
                            if (modelAccessDenied) {
                                status = 403;
                                response = {{QStringLiteral("error"),
                                             QStringLiteral("Model access is not enabled for this account")}};
                            } else {
                                response = {{QStringLiteral("api_key"),
                                             QStringLiteral("ark-temporary-key-%1").arg(arkCredentialRequestCount)},
                                            {QStringLiteral("expires_at"), double(QDateTime::currentDateTimeUtc()
                                                                                      .addSecs(modelCredentialExpiresIn)
                                                                                      .toSecsSinceEpoch())}};
                            }
                        } else if (headers.startsWith("get /v1/model/api-keys ")) {
                            ++mainModelRequestCount;
                            if (deferMainModelKeys) {
                                deferredMainModelSocket = reply;
                                return;
                            }
                            mainModelBearer = headers.contains("authorization: bearer " +
                                                               QByteArray(43, refreshCount > 0 ? 'b' : 'a'));
                            if (mainModelStatus != 200) {
                                status = mainModelStatus;
                                response = {{QStringLiteral("error"), QStringLiteral("Owned temporary outage")}};
                            } else if (modelAccessDenied) {
                                status = 403;
                                response = {{QStringLiteral("error"),
                                             QStringLiteral("Model access is not enabled for this account")}};
                            } else {
                                response = {
                                    {QStringLiteral("api_keys"),
                                     QJsonObject{
                                         {QStringLiteral("glm"),
                                          invalidMainModelShape
                                              ? QJsonValue(42)
                                              : QJsonValue(missingGlmKey ? QString() : QString(40, QLatin1Char('G')))},
                                         {QStringLiteral("deepseek"), invalidMainModelKey
                                                                          ? QStringLiteral("bad\nkey")
                                                                          : QString(40, QLatin1Char('D'))},
                                         {QStringLiteral("minimax"), QString(40, QLatin1Char('M'))}}}};
                                if (!mainModelKeysOverride.isEmpty())
                                    response.insert(QStringLiteral("api_keys"), mainModelKeysOverride);
                            }
                        } else if (headers.startsWith("get /v1/model/bailian-credential ")) {
                            ++bailianCredentialRequestCount;
                            if (modelAccessDenied) {
                                status = 403;
                                response = {{QStringLiteral("error"),
                                             QStringLiteral("Model access is not enabled for this account")}};
                            } else {
                                response = {
                                    {QStringLiteral("api_key"),
                                     invalidBailianKey
                                         ? QStringLiteral("wrong-key")
                                         : QStringLiteral("st-temporary-key-%1").arg(bailianCredentialRequestCount)},
                                    {QStringLiteral("wan_workspace_id"),
                                     invalidWorkspace ? QStringLiteral("bad-space") : QStringLiteral("ws-test")},
                                    {QStringLiteral("expires_at"), double(QDateTime::currentDateTimeUtc()
                                                                              .addSecs(modelCredentialExpiresIn)
                                                                              .toSecsSinceEpoch())}};
                            }
                        } else {
                            status = 404;
                        }
                        const QByteArray payload = QJsonDocument(response).toJson(QJsonDocument::Compact);
                        if (deferRefresh && headers.startsWith("post /v1/auth/refresh ")) {
                            releaseRefresh = [reply, status, payload] { reply->finish(status, payload); };
                            return;
                        }
                        reply->finish(status, payload);
                    },
                    Qt::QueuedConnection))
                reply->cancel();
            std::unique_lock<std::mutex> lock(reply->mutex);
            reply->changed.wait(lock, [&] { return reply->completed || reply->canceled; });
            if (reply->canceled) {
                result.status = 503;
                return;
            }
            result.status = reply->status;
            result.set_content(reply->body, "application/json");
            if (result.status == 302) result.set_header("Location", "/v1/im/credential");
            result.set_header("Connection", "close");
        };
        server_.Get(".*", handler);
        server_.Post(".*", handler);
        server_.set_read_timeout(2);
        server_.set_write_timeout(2);
        port_ = server_.bind_to_any_port("127.0.0.1");
        if (port_ <= 0) qFatal("Cannot bind account HTTP fixture");
        worker_ = std::thread([this] {
            server_.listen_after_bind();
            listenerExited_ = true;
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!server_.is_running() && !listenerExited_.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!server_.is_running()) qFatal("Cannot start account HTTP fixture");
    }

    ~FakeQrServer() override {
        {
            std::lock_guard<std::mutex> lock(pendingMutex_);
            stopping_ = true;
            for (const auto& pending : pending_)
                if (const auto reply = pending.lock()) reply->cancel();
        }
        server_.stop();
        if (worker_.joinable()) worker_.join();
    }

    QUrl url() const {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/v1/").arg(port_));
    }
    QJsonObject approvedSession() const {
        return {{QStringLiteral("access_token"), QString(43, QLatin1Char('A'))},
                {QStringLiteral("refresh_token"), QString(43, QLatin1Char('R'))},
                {QStringLiteral("expires_in"), initialAccessExpiresIn},
                {QStringLiteral("device_slot"), testPlatformName()},
                {QStringLiteral("user"), QJsonObject{{QStringLiteral("id"), QStringLiteral("m-auth-test")},
                                                     {QStringLiteral("nickname"), profileNickname},
                                                     {QStringLiteral("im_user_id"), QStringLiteral("im-auth-test")}}}};
    }
    void approveDeferredClaim() {
        if (!deferredClaimSocket) return;
        const QByteArray payload = QJsonDocument(approvedSession()).toJson(QJsonDocument::Compact);
        deferredClaimSocket->finish(200, payload);
        deferredClaimSocket = nullptr;
        deferClaimResponse = false;
    }
    void finishDeferredPasswordSet() {
        if (!deferredPasswordSocket) return;
        const QByteArray payload = "{\"password_set\":true}";
        deferredPasswordSocket->finish(200, payload);
        deferredPasswordSocket = nullptr;
    }
    QString challenge;
    QString platform;
    int qrRequestCount = 0;
    bool holdQrResponse = false;
    bool verifierValid = false;
    int claimStatus = 202;
    bool approvalRevoked = false;
    bool credentialUserMismatch = false;
    bool firstCredentialUnauthorized = false;
    int imCredentialStatus = 200;
    bool deferClaimResponse = false;
    std::shared_ptr<DeferredHttpReply> deferredClaimSocket;
    int initialAccessExpiresIn = 900;
    bool genericMeUnauthorized = false;
    bool deferRefresh = false;
    std::function<void()> releaseRefresh;
    QStringList refreshAttempts;
    int refreshCount = 0;
    int passwordLoginCount = 0;
    int passwordSetCount = 0;
    int passwordSetStatus = 200;
    QJsonValue passwordSetConfirmation = true;
    bool passwordSetPayloadValid = false;
    bool deferPasswordSet = false;
    std::shared_ptr<DeferredHttpReply> deferredPasswordSocket;
    int profileUpdateCount = 0;
    QString profileNickname;
    QString passwordLoginAccount;
    QString passwordLoginPhone;
    bool passwordLoginAgeConfirmed = false;
    int refreshStatus = 200;
    QString refreshAccount = QStringLiteral("m-auth-test");
    bool validRefreshToken = false;
    bool lastCredentialBearer = false;
    bool oversizeQrResponse = false;
    int credentialRequestCount = 0;
    int meStatus = 200;
    int meRequestCount = 0;
    QJsonValue mePhoneMasked = QJsonValue(QJsonValue::Undefined);
    bool meRequestNoStore = false;
    int logoutRequestCount = 0;
    int cancelRequestCount = 0;
    bool cancelHadProof = false;
    int arkCredentialRequestCount = 0;
    int mainModelRequestCount = 0;
    int mainModelStatus = 200;
    bool mainModelBearer = false;
    bool invalidMainModelKey = false;
    bool missingGlmKey = false;
    bool invalidMainModelShape = false;
    QJsonObject mainModelKeysOverride;
    bool deferMainModelKeys = false;
    std::shared_ptr<DeferredHttpReply> deferredMainModelSocket;
    int bailianCredentialRequestCount = 0;
    bool modelAccessDenied = false;
    int modelCredentialExpiresIn = 300;
    bool invalidBailianKey = false;
    bool invalidWorkspace = false;
    const QString requestId = QStringLiteral("12345678-1234-1234-1234-123456789abc");

private:
    httplib::Server server_;
    std::thread worker_;
    int port_ = 0;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> listenerExited_{false};
    std::mutex pendingMutex_;
    std::vector<std::weak_ptr<DeferredHttpReply>> pending_;
    QByteArray png_;
};

}  // namespace

class LoginDialogTest : public QObject {
    Q_OBJECT

private slots:
    void cachesMaskedPhoneAcrossMeRefreshAndAccountChanges();
    void liveProductionAuthHealthCheck();
    void liveProductionAccountPasswordLogin();
    void liveProductionMainModelKeyGate();
    void liveProductionQrCreationAndCancellation();
    void liveProductionQrDialog();
    void usesCompactDesktopSize();
    void defaultDesktopLoginStartsQrWithoutStoredToken();
    void qrTimeoutShowsRetryAndDoesNotRepeatRequest();
    void showsQrAndMaiChatPasswordLoginHierarchy();
    void switchingToPasswordCancelsQrAndKeepsAccountDraft();
    void passwordLoginReportsInputErrors();
    void accountPasswordLoginUsesServerSignedCredential_data();
    void accountPasswordLoginUsesServerSignedCredential();
    void updatesMaiChatNicknameAndAllowsClearingIt();
    void passwordChangeRequiresServerConfirmationAndRecentLogin();
    void passwordChangeRejectsResponseFromPreviousLoginGeneration();
    void displaysServerQrAndSendsMatchingVerifier();
    void replacingQrCancelsPreviousRequest();
    void approvedQrUsesServerSignedCredential();
    void approvedQrShowsMainWindow();
    void rejectsMismatchedServerCredential();
    void refreshesShortLivedAccessToken();
    void rejectsCloudAccountSwitchDuringRefresh();
    void retriesCredentialAfterAccessIsRejected();
    void showsDeniedAndExpiredStates();
    void distinguishesRevokedApprovalFromExplicitDenial();
    void restoresAfterTemporaryOutageWithoutScanning();
    void checksDeadlineBeforeScheduledRotation();
    void foregroundCheckDuringRotation_data();
    void foregroundCheckDuringRotation();
    void detectsReplacedSessionDuringForegroundCheck();
    void logoutRevokesServerSessionAndClearsMemory();
    void refusesOversizedQrResponseAndAuthRedirect();
    void refreshesTemporaryModelCredentialsThroughLiveProviders();
    void fetchesAccountModelKeysThroughAccountSession();
    void rejectsModelKeysAfterSameAccountLoginGenerationChanges();
    void modelKeyResultsDistinguishTransientFailureAndRevocation();
    void concurrentCredentialWaitersShareRefreshAndCancelIndependently();
    void forceCredentialRefreshDoesNotReuseCachedKeyOnFailure();
    void windowCodexBridgeCannotAdoptReplacementLoginAcquirer();
    void destroyedAuthUnblocksCredentialWaiters();
    void oldCredentialAcquirerRejectsSameAccountReloginWithCachedKey();
    void staleAccessRefreshFailureIsTransientForModelKeys();
    void terminalModelKeyUnauthorizedCompletionCanDestroyAuth();
    void openAiAccountModelCredentialsStayOptionalAndValidated_data();
    void openAiAccountModelCredentialsStayOptionalAndValidated();
    void refusesMalformedTemporaryModelCredentials();
    void retriesStoredSessionAfterTransientRestoreFailure();
    void sessionSyncSocketReusesMaiChatAccount();
    void revokesLateApprovedClaimBeforeReplacingQr();
    void waitsForLateClaimBeforeClosing();
    void cancelAfterApprovalRevokesAdoptedSession();
};

// 显式启用时，用正式账号的无凭据只读端点验收最终链接的 curl/OpenSSL。
// 不创建二维码、不修改账号状态，也不触发模型或付费任务。
void LoginDialogTest::liveProductionAuthHealthCheck() {
    if (!qEnvironmentVariableIsSet("MAICHAT_AUTH_LIVE_PROBE")) QSKIP("Live probe is opt-in");
    const auto cancelled = std::make_shared<std::atomic_bool>(false);
    const DesktopCurlAuthResult result = DesktopCurlAuthTransport::perform(
        QUrl(QStringLiteral("https://ichat.life/api/v1/auth/me")), "GET", {}, {}, cancelled);
    QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
    QCOMPARE(result.status, 401);
    QVERIFY(!result.body.isEmpty());
}

void LoginDialogTest::liveProductionAccountPasswordLogin() {
    const QString accountId = qEnvironmentVariable("MAICHAT_TEST_B_ID");
    const QString password = qEnvironmentVariable("MAICHAT_TEST_B_PASSWORD");
    if (accountId.isEmpty() || password.isEmpty()) QSKIP("Temporary account not configured");
    DesktopAuthClient auth(nullptr, QUrl(QStringLiteral("https://ichat.life/api/v1/")), false);
    LoginDialog dialog(&auth);
    auto* account = dialog.findChild<QLineEdit*>(QStringLiteral("accountLoginId"));
    auto* secret = dialog.findChild<QLineEdit*>(QStringLiteral("accountLoginPassword"));
    auto* agreement = dialog.findChild<QCheckBox*>(QStringLiteral("accountLoginAgreement"));
    auto* submit = dialog.findChild<QPushButton*>(QStringLiteral("accountLoginButton"));
    auto* mode = dialog.findChild<QPushButton*>(QStringLiteral("loginModeButton"));
    QVERIFY(account && secret && agreement && submit);
    QVERIFY(mode);
    mode->click();
    account->setText(accountId);
    secret->setText(password);
    agreement->setChecked(true);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    submit->click();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 30000);
    QCOMPARE(auth.maiChatAccountId(), accountId);
    QCOMPARE(auth.imCredential().userId, accountId);
    bool loggedOut = false;
    auth.logout([&loggedOut](bool ok, const QString&) { loggedOut = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(loggedOut, 20000);
}

// Opt-in production check: create one QR request, validate its PNG, then cancel
// that request before asserting the returned content. Never log the verifier or QR.
void LoginDialogTest::liveProductionQrCreationAndCancellation() {
    if (!qEnvironmentVariableIsSet("MAICHAT_AUTH_LIVE_QR")) QSKIP("Live QR probe is opt-in");
    DesktopAuthClient auth(nullptr, QUrl(QStringLiteral("https://ichat.life/api/v1/")), false);
    DesktopLoginRequest login;
    QString error;
    bool completed = false;
    auth.createLoginRequest([&](const DesktopLoginRequest& result, const QString& failure) {
        login = result;
        error = failure;
        completed = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(completed, 20000);
    if (!login.requestId.isEmpty()) {
        bool cancelled = false;
        auth.cancelLoginRequest(login.requestId, login.verifier, [&] { cancelled = true; });
        QTRY_VERIFY_WITH_TIMEOUT(cancelled, 20000);
    }
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!login.requestId.isEmpty());
    QVERIFY(!login.verifier.isEmpty());
    QVERIFY(login.expiresIn > 0);
    QImage qr;
    QVERIFY(qr.loadFromData(login.qrPng, "PNG"));
    QVERIFY(qr.width() > 0 && qr.height() > 0);
}

// 只用于显式验收：以无账号的真实登录窗创建一次二维码，关闭时撤销请求。
void LoginDialogTest::liveProductionQrDialog() {
    if (!qEnvironmentVariableIsSet("MAICHAT_AUTH_LIVE_QR_DIALOG")) QSKIP("Live QR dialog is opt-in");
    DesktopAuthClient auth(nullptr, QUrl(QStringLiteral("https://ichat.life/api/v1/")), false);
    LoginDialog dialog(&auth);
    auto* qr = dialog.findChild<QLabel*>(QStringLiteral("loginQr"));
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    dialog.show();
    dialog.start();
    QTRY_VERIFY_WITH_TIMEOUT(!qr->pixmap().isNull(), 20000);
    const QString screenshot = qEnvironmentVariable("MAICHAT_AUTH_QR_CAPTURE");
    if (!screenshot.isEmpty()) QVERIFY(dialog.grab().save(screenshot));
    dialog.reject();
    QTRY_COMPARE_WITH_TIMEOUT(rejected.size(), 1, 20000);
}

void LoginDialogTest::usesCompactDesktopSize() {
    LoginDialog dialog;
    dialog.show();
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("MAICHAT_CAPTURE_LOGIN")) {
        dialog.grab().save(qEnvironmentVariable("MAICHAT_CAPTURE_LOGIN"));
    }
    QVERIFY2(dialog.width() <= 560, "Login window is wider than the QR flow needs");
    QVERIFY2(dialog.height() <= 760, "Login window exceeds the two login modes");
    auto* qr = dialog.findChild<QLabel*>(QStringLiteral("loginQr"));
    QVERIFY(qr != nullptr);
    QVERIFY(dialog.rect().contains(qr->mapTo(&dialog, qr->rect().bottomRight())));
}

void LoginDialogTest::defaultDesktopLoginStartsQrWithoutStoredToken() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url());
    LoginDialog dialog(&auth);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(server.qrRequestCount, 1, 5000);
    QCOMPARE(server.refreshCount, 0);
}

// 超时后必须显示可恢复的状态；只有用户点击重试后才再次创建二维码。
void LoginDialogTest::qrTimeoutShowsRetryAndDoesNotRepeatRequest() {
    FakeQrServer server;
    server.holdQrResponse = true;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    auto* qr = dialog.findChild<QLabel*>(QStringLiteral("loginQr"));
    auto* retry = dialog.findChild<QPushButton*>(QStringLiteral("loginRetryButton"));
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(server.qrRequestCount, 1, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(qr->text(), QStringLiteral("网络连接失败"), 22000);
    QVERIFY(retry->isVisible());
    QCOMPARE(server.qrRequestCount, 1);
    server.holdQrResponse = false;
    retry->click();
    QTRY_COMPARE_WITH_TIMEOUT(server.qrRequestCount, 2, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!qr->pixmap().isNull(), 5000);
    dialog.reject();
}

void LoginDialogTest::showsQrAndMaiChatPasswordLoginHierarchy() {
    LoginDialog dialog;
    dialog.show();
    QCoreApplication::processEvents();

    auto* loginPanel = dialog.findChild<QWidget*>(QStringLiteral("loginPanel"));
    auto* logo = dialog.findChild<QLabel*>(QStringLiteral("loginLogo"));
    auto* qr = dialog.findChild<QLabel*>(QStringLiteral("loginQr"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    auto* retryButton = dialog.findChild<QPushButton*>(QStringLiteral("loginRetryButton"));
    auto* modeButton = dialog.findChild<QPushButton*>(QStringLiteral("loginModeButton"));
    auto* qrPane = dialog.findChild<QWidget*>(QStringLiteral("loginQrPane"));
    auto* passwordPane = dialog.findChild<QWidget*>(QStringLiteral("loginPasswordPane"));

    QVERIFY(loginPanel != nullptr);
    QVERIFY(logo != nullptr);
    QVERIFY(qr != nullptr);
    QVERIFY(status != nullptr);
    QVERIFY(retryButton != nullptr);
    QVERIFY(modeButton && qrPane && passwordPane);
    QVERIFY(dialog.findChild<QWidget*>(QStringLiteral("introPane")) == nullptr);
    QCOMPARE(dialog.windowTitle(), QStringLiteral("MaiChat"));
    const QPixmap logoPixmap = logo->pixmap();
    QVERIFY(!logoPixmap.isNull());
    QVERIFY(dialog.findChild<QLabel*>(QStringLiteral("welcomeTitle")) == nullptr);
    QVERIFY(dialog.findChild<QLabel*>(QStringLiteral("loginSubtitle")) == nullptr);
    QCOMPARE(status->text(), QStringLiteral("正在生成二维码"));
    QCOMPARE(qr->text(), status->text());
    QVERIFY(!status->isVisible());
    QVERIFY(!retryButton->isVisible());
    QVERIFY(dialog.findChild<QPushButton*>(QStringLiteral("loginCancelButton")) == nullptr);
    QCOMPARE(modeButton->text(), QStringLiteral("账号密码登录"));
    QVERIFY(qrPane->isVisible());
    QVERIFY(!passwordPane->isVisible());
    QVERIFY(dialog.findChild<QLineEdit*>(QStringLiteral("accountLoginId")) != nullptr);
    QVERIFY(dialog.findChild<QLineEdit*>(QStringLiteral("accountLoginPassword")) != nullptr);
    QVERIFY(dialog.findChild<QPushButton*>(QStringLiteral("accountLoginButton")) != nullptr);
    modeButton->click();
    QCOMPARE(modeButton->text(), QStringLiteral("扫码登录"));
    QVERIFY(!qrPane->isVisible());
    QVERIFY(passwordPane->isVisible());
    if (qEnvironmentVariableIsSet("MAICHAT_CAPTURE_PASSWORD_LOGIN"))
        QVERIFY(dialog.grab().save(qEnvironmentVariable("MAICHAT_CAPTURE_PASSWORD_LOGIN")));
    modeButton->click();
    QCOMPARE(modeButton->text(), QStringLiteral("账号密码登录"));
    QVERIFY(qrPane->isVisible());
    QVERIFY(!passwordPane->isVisible());
}

// A rejected format is actionable. A valid identity with the wrong password
// must not reveal registration status.
void LoginDialogTest::passwordLoginReportsInputErrors() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    QString message;
    auto capture = [&](bool ok, const QString& error) {
        QVERIFY(!ok);
        message = error;
    };
    auth.loginWithPassword(QStringLiteral("invalid format"), QStringLiteral("wrong"), capture);
    QTRY_COMPARE_WITH_TIMEOUT(message, QStringLiteral("请检查手机号或 MaiChat 账号 ID 的格式"), 5000);
    message.clear();
    auth.loginWithPassword(QStringLiteral("13900000001"), QStringLiteral("wrong"), capture);
    QTRY_COMPARE_WITH_TIMEOUT(message, QStringLiteral("账号或密码错误"), 5000);
}

void LoginDialogTest::accountPasswordLoginUsesServerSignedCredential_data() {
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("accountId");
    QTest::addColumn<QString>("phone");
    QTest::newRow("account") << QStringLiteral("test_account") << QStringLiteral("test_account") << QString();
    QTest::newRow("hyphenated") << QStringLiteral("test-account") << QStringLiteral("test-account") << QString();
    QTest::newRow("phone") << QStringLiteral("13900000001") << QString() << QStringLiteral("13900000001");
    QTest::newRow("formatted phone") << QStringLiteral(" +86 139-0000-0001 ") << QString() << QStringLiteral("+8613900000001");
}

void LoginDialogTest::accountPasswordLoginUsesServerSignedCredential() {
    QFETCH(QString, input);
    QFETCH(QString, accountId);
    QFETCH(QString, phone);
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    dialog.show();
    auto* account = dialog.findChild<QLineEdit*>(QStringLiteral("accountLoginId"));
    auto* password = dialog.findChild<QLineEdit*>(QStringLiteral("accountLoginPassword"));
    auto* agreement = dialog.findChild<QCheckBox*>(QStringLiteral("accountLoginAgreement"));
    auto* submit = dialog.findChild<QPushButton*>(QStringLiteral("accountLoginButton"));
    auto* mode = dialog.findChild<QPushButton*>(QStringLiteral("loginModeButton"));
    QVERIFY(account && password && agreement && submit);
    QVERIFY(mode);
    mode->click();
    account->setText(input);
    password->setText(QStringLiteral("test-account-password-123456"));
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    submit->click();
    QCOMPARE(server.passwordLoginCount, 0);
    agreement->setChecked(true);
    submit->click();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);
    QCOMPARE(server.passwordLoginCount, 1);
    QCOMPARE(server.passwordLoginAccount, accountId);
    QCOMPARE(server.passwordLoginPhone, phone);
    QVERIFY(server.passwordLoginAgeConfirmed);
    QCOMPARE(auth.maiChatAccountId(), QStringLiteral("m-auth-test"));
    QCOMPARE(auth.authenticatedUserId(), QStringLiteral("im-auth-test"));
}

// 普通鉴权 API 只把服务端布尔 true 当成功；密码不经工具，也不把服务端原文当结果。
void LoginDialogTest::passwordChangeRequiresServerConfirmationAndRecentLogin() {
    const auto emoji = QString::fromUcs4(U"🙂");
    QVERIFY(!DesktopAuthClient::validNewPassword(emoji.repeated(5)));
    QVERIFY(DesktopAuthClient::validNewPassword(emoji.repeated(6)));
    QVERIFY(DesktopAuthClient::validNewPassword(emoji.repeated(32)));
    QVERIFY(!DesktopAuthClient::validNewPassword(emoji.repeated(33)));
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool signedIn = false;
    auth.loginWithPassword(QStringLiteral("test_account"), QStringLiteral("test-account-password-123456"),
        [&](bool ok, const QString&) { signedIn = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(signedIn, 5000);
    int replies = 0;
    QString error;
    auto change = [&] {
        auth.setPassword(QStringLiteral("new-password-safe-test-123"), [&](const QString& code) {
            error = code;
            ++replies;
        });
    };
    server.passwordSetConfirmation = false;
    change();
    QTRY_COMPARE_WITH_TIMEOUT(replies, 1, 5000);
    QCOMPARE(error, QStringLiteral("failed"));
    QVERIFY(server.passwordSetPayloadValid);
    server.passwordSetConfirmation = QStringLiteral("true");
    change();
    QTRY_COMPARE_WITH_TIMEOUT(replies, 2, 5000);
    QCOMPARE(error, QStringLiteral("failed"));
    server.passwordSetConfirmation = true;
    change();
    QTRY_COMPARE_WITH_TIMEOUT(replies, 3, 5000);
    QVERIFY(error.isEmpty());
    server.passwordSetStatus = 403;
    change();
    QTRY_COMPARE_WITH_TIMEOUT(replies, 4, 5000);
    QCOMPARE(error, QStringLiteral("reauth_required"));
}

void LoginDialogTest::passwordChangeRejectsResponseFromPreviousLoginGeneration() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    int logins = 0;
    auto login = [&] {
        auth.loginWithPassword(QStringLiteral("test_account"), QStringLiteral("test-account-password-123456"),
            [&](bool ok, const QString&) { if (ok) ++logins; });
    };
    login();
    QTRY_COMPARE_WITH_TIMEOUT(logins, 1, 5000);
    const QString firstIdentity = auth.authenticatedSessionIdentity();
    server.deferPasswordSet = true;
    bool replied = false;
    QString error;
    auth.setPassword(QStringLiteral("new-password-safe-test-123"), [&](const QString& code) {
        replied = true; error = code;
    });
    QTRY_COMPARE_WITH_TIMEOUT(server.passwordSetCount, 1, 5000);
    login();
    QTRY_COMPARE_WITH_TIMEOUT(logins, 2, 5000);
    QVERIFY(auth.authenticatedSessionIdentity() != firstIdentity);
    server.finishDeferredPasswordSet();
    QTRY_VERIFY_WITH_TIMEOUT(replied, 5000);
    QCOMPARE(error, QStringLiteral("identity_changed"));
    QCOMPARE(server.passwordSetCount, 1);
}

void LoginDialogTest::switchingToPasswordCancelsQrAndKeepsAccountDraft() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(server.qrRequestCount, 1, 5000);
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    QVERIFY(status);
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("等待手机扫码并确认"), 5000);
    auto* mode = dialog.findChild<QPushButton*>(QStringLiteral("loginModeButton"));
    auto* account = dialog.findChild<QLineEdit*>(QStringLiteral("accountLoginId"));
    QVERIFY(mode && account);
    mode->click();
    QTRY_COMPARE_WITH_TIMEOUT(server.cancelRequestCount, 1, 5000);
    account->setText(QStringLiteral("test_account"));
    mode->click();
    QTRY_COMPARE_WITH_TIMEOUT(server.qrRequestCount, 2, 5000);
    mode->click();
    QCOMPARE(account->text(), QStringLiteral("test_account"));
}

void LoginDialogTest::updatesMaiChatNicknameAndAllowsClearingIt() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool loggedIn = false;
    auth.loginWithPassword(QStringLiteral("test_account"),
        QStringLiteral("test-account-password-123456"),
        [&loggedIn](bool ok, const QString&) { loggedIn = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(loggedIn, 5000);
    bool updated = false;
    QString error;
    auth.updateNickname(QStringLiteral("昵称测试"),
        [&updated, &error](bool ok, const QString& result) {
            updated = ok;
            error = result;
        });
    QTRY_VERIFY_WITH_TIMEOUT(updated, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(server.profileUpdateCount, 1);
    QCOMPARE(server.profileNickname, QStringLiteral("昵称测试"));
    QCOMPARE(auth.nickname(), QStringLiteral("昵称测试"));
    bool cleared = false;
    auth.updateNickname({}, [&cleared](bool ok, const QString&) { cleared = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(cleared, 5000);
    QCOMPARE(server.profileUpdateCount, 2);
    QVERIFY(server.profileNickname.isEmpty());
    QVERIFY(auth.nickname().isEmpty());
    auth.updateNickname(QStringLiteral("工具调用昵称"), {});
    QTRY_COMPARE_WITH_TIMEOUT(server.profileUpdateCount, 3, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(auth.nickname(), QStringLiteral("工具调用昵称"), 5000);
}

void LoginDialogTest::sessionSyncSocketReusesMaiChatAccount() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool loggedIn = false;
    auth.loginWithPassword(QStringLiteral("test_account"),
        QStringLiteral("test-account-password-123456"),
        [&loggedIn](bool ok, const QString&) { loggedIn = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(loggedIn, 5000);
    const QUrl socketUrl = auth.sessionSyncSocketUrl();
    QCOMPARE(socketUrl.scheme(), QStringLiteral("ws"));
    QCOMPARE(socketUrl.path(), QStringLiteral("/v1/session-sync/ws"));
    QCOMPARE(auth.sessionSyncAccessTokenProvider()(), QString(43, QLatin1Char('A')));
}

void LoginDialogTest::displaysServerQrAndSendsMatchingVerifier() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    auto* code = dialog.findChild<QLabel*>(QStringLiteral("loginCode"));
    auto* qr = dialog.findChild<QLabel*>(QStringLiteral("loginQr"));
    auto* detail = dialog.findChild<QLabel*>(QStringLiteral("loginDetail"));
    auto* retry = dialog.findChild<QPushButton*>(QStringLiteral("loginRetryButton"));
    auto* countdown = dialog.findChild<QLabel*>(QStringLiteral("loginCountdown"));
    QSignalSpy rejected(&dialog, &QDialog::rejected);

    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("等待手机扫码并确认"), 5000);
    QCOMPARE(server.platform, testPlatformName());
    QCOMPARE(server.challenge.size(), 43);
    QCOMPARE(code->text(), QStringLiteral("核对码  123456"));
    QVERIFY(!qr->pixmap().isNull());
    QVERIFY(!status->isVisible());
    QVERIFY(!detail->isVisible());
    QVERIFY(!countdown->isVisible());
    QVERIFY(!retry->isVisible());
    if (qEnvironmentVariableIsSet("MAICHAT_CAPTURE_QR_LOGIN"))
        dialog.grab().save(qEnvironmentVariable("MAICHAT_CAPTURE_QR_LOGIN"));
    QTRY_VERIFY_WITH_TIMEOUT(server.verifierValid, 5000);
    dialog.reject();
    QTRY_COMPARE_WITH_TIMEOUT(rejected.size(), 1, 5000);
    QCOMPARE(server.cancelRequestCount, 1);
    QVERIFY(server.cancelHadProof);
}

void LoginDialogTest::replacingQrCancelsPreviousRequest() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    auto* mode = dialog.findChild<QPushButton*>(QStringLiteral("loginModeButton"));
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("等待手机扫码并确认"), 5000);
    mode->click();
    QTRY_VERIFY_WITH_TIMEOUT(server.cancelRequestCount >= 1, 5000);
    QVERIFY(server.cancelHadProof);
    mode->click();
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("等待手机扫码并确认"), 5000);
    dialog.reject();
    QTRY_VERIFY_WITH_TIMEOUT(server.cancelRequestCount >= 2, 5000);
}

void LoginDialogTest::approvedQrUsesServerSignedCredential() {
    FakeQrServer server;
    server.claimStatus = 200;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);
    QVERIFY(server.verifierValid);
    QCOMPARE(auth.authenticatedUserId(), QStringLiteral("im-auth-test"));
    QCOMPARE(auth.imCredential().userSig, QStringLiteral("server-signed-user-sig"));
}

void LoginDialogTest::approvedQrShowsMainWindow() {
    FakeQrServer server;
    server.claimStatus = 200;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QTimer deadline;
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, &dialog, &QDialog::reject);
    deadline.start(5000);
    QTimer::singleShot(0, &dialog, &LoginDialog::start);
    QCOMPARE(dialog.exec(), int(QDialog::Accepted));
    deadline.stop();
    QVERIFY(!dialog.isVisible());

    // Login-only smoke tests missed an ABI mismatch in MainWindow's allocation
    // of DesktopScreenCaptureControl. Exercise the actual post-login widgets,
    // using owned HTTP/IM fixtures instead of real credentials or user data.
    const QFont previousFont = QApplication::font();
    const auto restoreFont = qScopeGuard([previousFont] { QApplication::setFont(previousFont); });
    RemoteIMApplication remoteIM(auth.authenticatedUserId(), std::make_unique<FakeRemoteIMClient>());
    MainWindow window(remoteIM);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("contentStack")));
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("agentPage")));
    if (qEnvironmentVariableIsSet("MAICHAT_CAPTURE_LOGIN_HANDOFF"))
        QVERIFY(window.grab().save(qEnvironmentVariable("MAICHAT_CAPTURE_LOGIN_HANDOFF")));
}

void LoginDialogTest::rejectsMismatchedServerCredential() {
    FakeQrServer server;
    server.claimStatus = 200;
    server.credentialUserMismatch = true;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("连接聊天服务失败"), 5000);
    QCOMPARE(accepted.size(), 0);
    QVERIFY(!auth.imCredential().isValid());
}

void LoginDialogTest::rejectsCloudAccountSwitchDuringRefresh() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool done = false, ok = false;
    const auto complete = [&](bool success, const QString&) { ok = success; done = true; };
    auth.adoptApprovedSession(server.approvedSession(), complete);
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(ok);
    QCOMPARE(auth.maiChatAccountId(), QString("m-auth-test"));
    // Keep the IM route unchanged but return another cloud identity on 401.
    server.firstCredentialUnauthorized = true;
    server.refreshAccount = QStringLiteral("other-cloud");
    done = false;
    auth.fetchImCredential(complete);
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QCOMPARE(server.refreshCount, 1);
    QVERIFY(!ok);
    QVERIFY(auth.maiChatAccountId().isEmpty());
    QVERIFY(!auth.imCredential().isValid());
}

void LoginDialogTest::refreshesShortLivedAccessToken() {
    FakeQrServer server;
    server.claimStatus = 200;
    server.initialAccessExpiresIn = 2;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 7000);
    QTRY_COMPARE_WITH_TIMEOUT(server.refreshCount, 1, 5000);
    QVERIFY(server.validRefreshToken);
    bool completed = false;
    auth.fetchImCredential([&completed](bool ok, const QString&) { completed = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(completed, 5000);
    QVERIFY(server.lastCredentialBearer);
}

void LoginDialogTest::retriesCredentialAfterAccessIsRejected() {
    FakeQrServer server;
    server.claimStatus = 200;
    server.firstCredentialUnauthorized = true;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);
    QCOMPARE(server.refreshCount, 1);
    QVERIFY(server.validRefreshToken);
    QVERIFY(server.lastCredentialBearer);
}

void LoginDialogTest::showsDeniedAndExpiredStates() {
    for (const auto& expected : {
             qMakePair(403, QStringLiteral("手机拒绝了这次登录")),
             qMakePair(410, QStringLiteral("二维码已过期")),
             qMakePair(503, QStringLiteral("网络连接失败"))}) {
        FakeQrServer server;
        server.claimStatus = expected.first;
        DesktopAuthClient auth(nullptr, server.url(), false);
        LoginDialog dialog(&auth);
        auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
        auto* qr = dialog.findChild<QLabel*>(QStringLiteral("loginQr"));
        auto* detail = dialog.findChild<QLabel*>(QStringLiteral("loginDetail"));
        dialog.show();
        dialog.start();
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), expected.second, 5000);
        if (expected.first == 410) {
            QCOMPARE(qr->text(), expected.second);
            QVERIFY(!status->isVisible());
            QVERIFY(!detail->isVisible());
            if (qEnvironmentVariableIsSet("MAICHAT_CAPTURE_EXPIRED_LOGIN"))
                dialog.grab().save(qEnvironmentVariable("MAICHAT_CAPTURE_EXPIRED_LOGIN"));
        }
    }
}

void LoginDialogTest::distinguishesRevokedApprovalFromExplicitDenial() {
    FakeQrServer server;
    server.claimStatus = 403;
    server.approvalRevoked = true;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("手机授权已失效"), 5000);
}

void LoginDialogTest::cachesMaskedPhoneAcrossMeRefreshAndAccountChanges() {
    FakeQrServer server;
    // 明确禁用安全存储；只访问回环假服务，不读取或覆盖真实登录/Keychain。
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool done = false;
    bool ok = false;
    auto adopted = [&](bool success, const QString &) {
        done = true;
        ok = success;
    };
    auth.adoptApprovedSession(server.approvedSession(), adopted);
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(ok);
    QVERIFY(auth.phoneMasked().isEmpty());
    server.mePhoneMasked = QStringLiteral("138****0000");
    auth.startSessionMonitoring();
    auth.checkSessionNow();
    QTRY_COMPARE_WITH_TIMEOUT(auth.phoneMasked(), QStringLiteral("138****0000"), 5000);

    // 真实 401→refresh→adoptSession 路径：refresh 的精简 user 没有 phone_masked。
    server.firstCredentialUnauthorized = true;
    done = false;
    auth.fetchImCredential(adopted);
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(ok);
    QCOMPARE(server.refreshCount, 1);
    QCOMPARE(auth.phoneMasked(), QStringLiteral("138****0000"));

    server.mePhoneMasked = QStringLiteral("12345678901");
    auth.checkSessionNow();
    QTRY_VERIFY_WITH_TIMEOUT(auth.phoneMasked().isEmpty(), 5000);
    server.mePhoneMasked = QStringLiteral("138****0000");
    auth.checkSessionNow();
    QTRY_COMPARE_WITH_TIMEOUT(auth.phoneMasked(), QStringLiteral("138****0000"), 5000);
    server.mePhoneMasked = QJsonValue(QJsonValue::Null);
    auth.checkSessionNow();
    QTRY_VERIFY_WITH_TIMEOUT(auth.phoneMasked().isEmpty(), 5000);
    server.mePhoneMasked = QStringLiteral("138****0000");
    auth.checkSessionNow();
    QTRY_COMPARE_WITH_TIMEOUT(auth.phoneMasked(), QStringLiteral("138****0000"), 5000);
    done = false;
    auth.logout(adopted);
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(ok);
    QVERIFY(auth.phoneMasked().isEmpty());

    // 正式 App 退出登录后结束 AuthClient 生命周期；新登录使用新的普通客户端。
    DesktopAuthClient replacement(nullptr, server.url(), false);
    QJsonObject session = server.approvedSession();
    QJsonObject user = session.value(QStringLiteral("user")).toObject();
    user.insert(QStringLiteral("phone_masked"), QStringLiteral("139****1111"));
    session.insert(QStringLiteral("user"), user);
    done = false;
    replacement.adoptApprovedSession(session, adopted);
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(ok);
    QCOMPARE(replacement.phoneMasked(), QStringLiteral("139****1111"));
    user.insert(QStringLiteral("phone_masked"), QJsonValue(QJsonValue::Null));
    session.insert(QStringLiteral("user"), user);
    done = false;
    replacement.adoptApprovedSession(session, adopted);
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(replacement.phoneMasked().isEmpty());
    user.insert(QStringLiteral("phone_masked"), QStringLiteral("139****1111"));
    session.insert(QStringLiteral("user"), user);
    done = false;
    replacement.adoptApprovedSession(session, adopted);
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QCOMPARE(replacement.phoneMasked(), QStringLiteral("139****1111"));
    user.remove(QStringLiteral("phone_masked"));
    user.insert(QStringLiteral("id"), QStringLiteral("m-another-test"));
    session.insert(QStringLiteral("user"), user);
    done = false;
    replacement.adoptApprovedSession(session, adopted);
    QVERIFY(replacement.phoneMasked().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QVERIFY(ok);
    QCOMPARE(replacement.maiChatAccountId(), QStringLiteral("m-another-test"));
}

void LoginDialogTest::restoresAfterTemporaryOutageWithoutScanning() {
    FakeQrServer server;
    server.refreshStatus = 503;
    DesktopAuthClient auth(nullptr, server.url(), false);
    auth.refreshToken_ = QString(43, QLatin1Char('R'));
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_VERIFY_WITH_TIMEOUT(server.refreshCount == 1 && !auth.refreshInFlight_, 5000);
    QVERIFY(auth.hasRestorableSession());
    server.refreshStatus = 200;
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 15000);
    QCOMPARE(server.refreshCount, 2);
    QVERIFY(!server.refreshAttempts.first().isEmpty());
    QCOMPARE(server.refreshAttempts.first(), server.refreshAttempts.last());
    QVERIFY(auth.refreshAttempt_.isEmpty());
    QVERIFY(server.validRefreshToken);
    QVERIFY(auth.imCredential().isValid());
}

void LoginDialogTest::checksDeadlineBeforeScheduledRotation() {
    FakeQrServer server;
    server.initialAccessExpiresIn = 86400;
    DesktopAuthClient auth(nullptr, server.url(), false);
    QString error;
    QVERIFY(auth.adoptSession(server.approvedSession(), &error));
    // Simulate the first bounded timer wakeup with hours left on the token.
    QVERIFY(QMetaObject::invokeMethod(&auth.refreshTimer_, "timeout"));
    QVERIFY(!auth.refreshInFlight_);
    QVERIFY(auth.refreshTimer_.isActive());
    // The 24-hour access token must enter its renewal window ten minutes early.
    const auto remaining = QDateTime::currentDateTimeUtc().secsTo(auth.accessRefreshAt_);
    QVERIFY(remaining >= 85795 && remaining <= 85800);
    auth.accessRefreshAt_ = QDateTime::currentDateTimeUtc().addSecs(-1);
    QVERIFY(QMetaObject::invokeMethod(&auth.refreshTimer_, "timeout"));
    QTRY_COMPARE_WITH_TIMEOUT(server.refreshCount, 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!auth.refreshInFlight_, 5000);
    QVERIFY(server.validRefreshToken);
}

void LoginDialogTest::foregroundCheckDuringRotation_data() {
    QTest::addColumn<int>("refreshStatus");
    QTest::addColumn<bool>("replaced");
    QTest::newRow("rotated") << 200 << false;
    QTest::newRow("revoked") << 401 << false;
    QTest::newRow("unavailable") << 503 << false;
    QTest::newRow("explicit-replacement") << 200 << true;
}

void LoginDialogTest::foregroundCheckDuringRotation() {
    QFETCH(int, refreshStatus);
    QFETCH(bool, replaced);
    FakeQrServer server;
    server.genericMeUnauthorized = !replaced;
    server.refreshStatus = refreshStatus;
    server.deferRefresh = true;
    server.meStatus = 401;
    DesktopAuthClient auth(nullptr, server.url(), false);
    QString error;
    QVERIFY(auth.adoptSession(server.approvedSession(), &error));
    int invalidations = 0;
    auth.setSessionInvalidatedHandler([&](const QString&) { ++invalidations; });
    auth.monitoringSession_ = true;
    auth.checkSessionNow();
    // /me is already in flight. The server rotates before the client receives
    // the successful refresh, so the old access hash no longer exists.
    auth.refresh({});
    QTRY_VERIFY_WITH_TIMEOUT(server.releaseRefresh && !auth.livenessInFlight_, 5000);
    QCOMPARE(invalidations, replaced ? 1 : 0);
    if (!replaced) {
        auth.checkSessionNow();
        QVERIFY(!auth.livenessInFlight_);
    }
    server.meStatus = 200;
    server.releaseRefresh();
    QTRY_VERIFY_WITH_TIMEOUT(!auth.refreshInFlight_, 5000);
    QCOMPARE(server.meRequestCount, 1);
    if (replaced || refreshStatus == 401) {
        QCOMPARE(invalidations, 1);
        QVERIFY(!auth.hasRestorableSession());
        return;
    }
    if (refreshStatus == 503) {
        // The old access token may already be invalid. Recover the original
        // rotation before sending another /me on a restored network.
        QVERIFY(auth.refreshTimer_.isActive());
        server.deferRefresh = false;
        server.refreshStatus = 200;
    }
    auth.checkSessionNow();
    QTRY_VERIFY_WITH_TIMEOUT(server.meRequestCount >= 2 && !auth.livenessInFlight_, 5000);
    QCOMPARE(invalidations, 0);
    QCOMPARE(server.refreshCount, refreshStatus == 503 ? 2 : 1);
    QCOMPARE(server.refreshAttempts.first(), server.refreshAttempts.last());
    QVERIFY(auth.hasRestorableSession());
}

void LoginDialogTest::detectsReplacedSessionDuringForegroundCheck() {
    FakeQrServer server;
    server.claimStatus = 200;
    server.meStatus = 401;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);

    QString invalidationReason;
    auth.setSessionInvalidatedHandler([&invalidationReason](const QString& reason) {
        invalidationReason = reason;
    });
    auth.startSessionMonitoring();
    auth.checkSessionNow();
    QTRY_VERIFY_WITH_TIMEOUT(!invalidationReason.isEmpty(), 5000);
    QVERIFY(invalidationReason.contains(QStringLiteral("替换")));
    QVERIFY(server.meRequestNoStore);
    QVERIFY(auth.authenticatedUserId().isEmpty());
    QVERIFY(!auth.imCredential().isValid());
}

void LoginDialogTest::logoutRevokesServerSessionAndClearsMemory() {
    FakeQrServer server;
    server.claimStatus = 200;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);

    bool finished = false;
    bool revoked = false;
    auth.logout([&](bool ok, const QString&) {
        revoked = ok;
        finished = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    QVERIFY(revoked);
    QCOMPARE(server.logoutRequestCount, 1);
    QVERIFY(auth.authenticatedUserId().isEmpty());
    QVERIFY(!auth.imCredential().isValid());
}

void LoginDialogTest::refusesOversizedQrResponseAndAuthRedirect() {
    FakeQrServer oversize;
    oversize.oversizeQrResponse = true;
    DesktopAuthClient requestClient(nullptr, oversize.url(), false);
    bool requestDone = false;
    QString requestError;
    requestClient.createLoginRequest([&](const DesktopLoginRequest&, const QString& error) {
        requestError = error;
        requestDone = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(requestDone, 5000);
    QVERIFY(requestError.contains(QStringLiteral("数据过大")));

    FakeQrServer redirected;
    redirected.claimStatus = 200;
    redirected.meStatus = 302;
    DesktopAuthClient auth(nullptr, redirected.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);
    const int credentialRequests = redirected.credentialRequestCount;
    auth.startSessionMonitoring();
    auth.checkSessionNow();
    QTRY_VERIFY_WITH_TIMEOUT(redirected.meRequestCount > 0, 5000);
    QTest::qWait(100);
    QCOMPARE(redirected.credentialRequestCount, credentialRequests);
    QCOMPARE(auth.authenticatedUserId(), QStringLiteral("im-auth-test"));
}

void LoginDialogTest::refreshesTemporaryModelCredentialsThroughLiveProviders() {
    FakeQrServer server;
    server.claimStatus = 200;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);

    const auto arkProvider = auth.arkApiKeyProvider();
    const auto bailianProvider = auth.bailianCredentialProvider();
    auth.startModelCredentialMonitoring();
    QTRY_COMPARE_WITH_TIMEOUT(arkProvider(), QStringLiteral("ark-temporary-key-1"), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(bailianProvider().first,
                              QStringLiteral("st-temporary-key-1"), 5000);
    QCOMPARE(bailianProvider().second, QStringLiteral("ws-test"));
    auth.refreshModelCredentialsNow(true);
    QTRY_COMPARE_WITH_TIMEOUT(arkProvider(), QStringLiteral("ark-temporary-key-2"), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(bailianProvider().first,
                              QStringLiteral("st-temporary-key-2"), 5000);

    server.modelAccessDenied = true;
    auth.refreshModelCredentialsNow(true);
    QTRY_VERIFY_WITH_TIMEOUT(arkProvider().isEmpty() &&
                              bailianProvider().first.isEmpty(), 5000);

    bool finished = false;
    auth.logout([&finished](bool, const QString&) { finished = true; });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    QVERIFY(arkProvider().isEmpty());
    QVERIFY(bailianProvider().first.isEmpty());
}

void LoginDialogTest::liveProductionMainModelKeyGate() {
    if (!qEnvironmentVariableIsSet("MAICHAT_AUTH_LIVE_MODEL_KEYS"))
        QSKIP("Live model key gate is opt-in");
    const auto cancelled = std::make_shared<std::atomic_bool>(false);
    const DesktopCurlAuthResult result = DesktopCurlAuthTransport::perform(
        QUrl(QStringLiteral("https://ichat.life/api/v1/model/api-keys")),
        "GET", {}, {}, cancelled);
    QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
    QCOMPARE(result.status, 401);
    QVERIFY(!result.body.isEmpty());
}

void LoginDialogTest::fetchesAccountModelKeysThroughAccountSession() {
    FakeQrServer server;
    server.claimStatus = 200;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);

    bool finished = false;
    QHash<QString, QString> keys;
    QString error;
    auth.fetchAccountModelKeys([&](const QHash<QString, QString>& received,
                                const QString& failure) {
        keys = received;
        error = failure;
        finished = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    QVERIFY(error.isEmpty());
    QVERIFY(server.mainModelBearer);
    QCOMPARE(server.mainModelRequestCount, 1);
    QCOMPARE(keys.value(QStringLiteral("glm")), QString(40, QLatin1Char('G')));
    QCOMPARE(keys.value(QStringLiteral("deepseek")), QString(40, QLatin1Char('D')));
    QCOMPARE(keys.value(QStringLiteral("minimax")), QString(40, QLatin1Char('M')));
    QVERIFY(!keys.contains(QStringLiteral("openrouter")));
    const auto mediaAccess = auth.mediaServiceAccessProvider()();
    QUrl expectedMediaUrl = server.url();
    expectedMediaUrl.setPath(QStringLiteral("/maichat"));
    QCOMPARE(mediaAccess.first, expectedMediaUrl.toString(QUrl::FullyEncoded));
    QCOMPARE(mediaAccess.second.size(), 43);

    server.modelAccessDenied = true;
    finished = false;
    auth.fetchAccountModelKeys([&](const QHash<QString, QString>& received,
                                const QString& failure) {
        keys = received;
        error = failure;
        finished = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    QVERIFY(keys.isEmpty());
    QVERIFY(!error.isEmpty());
    QCOMPARE(server.mainModelRequestCount, 2);

    server.modelAccessDenied = false;
    server.invalidMainModelKey = true;
    finished = false;
    auth.fetchAccountModelKeys([&](const QHash<QString, QString>& received,
                                const QString& failure) {
        keys = received;
        error = failure;
        finished = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    QVERIFY(keys.isEmpty());
    QVERIFY(!error.isEmpty());
    QCOMPARE(server.mainModelRequestCount, 3);

    server.invalidMainModelKey = false;
    server.missingGlmKey = true;
    finished = false;
    auth.fetchAccountModelKeys([&](const QHash<QString, QString>& received,
                                const QString& failure) {
        keys = received;
        error = failure;
        finished = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    QVERIFY(error.isEmpty());
    QVERIFY(keys.value(QStringLiteral("glm")).isEmpty());
    QCOMPARE(keys.value(QStringLiteral("deepseek")), QString(40, QLatin1Char('D')));
    QCOMPARE(server.mainModelRequestCount, 4);

    server.missingGlmKey = false;
    server.invalidMainModelShape = true;
    finished = false;
    auth.fetchAccountModelKeys([&](const QHash<QString, QString>& received,
                                const QString& failure) {
        keys = received;
        error = failure;
        finished = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    QVERIFY(keys.isEmpty());
    QVERIFY(!error.isEmpty());
    QCOMPARE(server.mainModelRequestCount, 5);

    // Optional OpenRouter credentials can be the account's only enabled route.
    // Invalid optional fields reject the whole response instead of being coerced.
    const QJsonObject openRouterOnly{{QStringLiteral("glm"), QString()},
                                     {QStringLiteral("deepseek"), QString()},
                                     {QStringLiteral("minimax"), QString()},
                                     {QStringLiteral("openrouter"), QStringLiteral("synthetic-openrouter-key")}};
    for (const QJsonValue& value :
         {QJsonValue(QStringLiteral("synthetic-openrouter-key")), QJsonValue(QString()), QJsonValue(42),
          QJsonValue(QJsonValue::Null), QJsonValue(QStringLiteral("bad\nkey"))}) {
        server.mainModelKeysOverride = openRouterOnly;
        server.mainModelKeysOverride.insert(QStringLiteral("openrouter"), value);
        finished = false;
        auth.fetchAccountModelKeys([&](const QHash<QString, QString>& received, const QString& failure) {
            keys = received;
            error = failure;
            finished = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
        if (value.isString() && !value.toString().isEmpty() && !value.toString().contains(QLatin1Char('\n'))) {
            QVERIFY(error.isEmpty());
            QCOMPARE(keys.size(), 1);
            QCOMPARE(keys.value(QStringLiteral("openrouter")), value.toString());
        } else {
            QVERIFY(!error.isEmpty());
            QVERIFY(keys.isEmpty());
        }
    }
}

void LoginDialogTest::rejectsModelKeysAfterSameAccountLoginGenerationChanges() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    const QString originalIdentity = auth.authenticatedSessionIdentity();
    server.deferMainModelKeys = true;
    bool completed = false;
    QHash<QString, QString> keys;
    QString error;
    auth.fetchAccountModelKeys([&](const QHash<QString, QString>& received, const QString& failure) {
        keys = received;
        error = failure;
        completed = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(server.deferredMainModelSocket != nullptr, 5000);
    // Returning to the same account is a new login, even when its account ID
    // matches. An earlier request cannot supply credentials to this generation.
    adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    QVERIFY(auth.authenticatedSessionIdentity() != originalIdentity);
    server.deferredMainModelSocket->finish(200, QJsonDocument(QJsonObject{
        {QStringLiteral("api_keys"), QJsonObject{
            {QStringLiteral("deepseek"), QStringLiteral("synthetic-stale-account-key")}}}}).toJson());
    QTRY_VERIFY_WITH_TIMEOUT(completed, 5000);
    QVERIFY2(keys.isEmpty(), "A late key response must not cross the login generation");
    QVERIFY(!error.isEmpty());
}

void LoginDialogTest::modelKeyResultsDistinguishTransientFailureAndRevocation() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    using Status = DesktopAuthClient::AccountModelKeysStatus;
    DesktopAuthClient::AccountModelKeysResult result;
    auto fetch = [&] {
        bool done = false;
        auth.fetchAccountModelKeysResult([&](const auto& received) { result = received; done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    };
    fetch();
    QCOMPARE(result.status, Status::Success);
    QVERIFY(result.keys.contains(QStringLiteral("deepseek")));
    QCOMPARE(result.sessionIdentity, auth.authenticatedSessionIdentity());
    server.mainModelStatus = 503;
    fetch();
    QCOMPARE(result.status, Status::Transient);
    QVERIFY(!result.error.isEmpty());
    server.mainModelStatus = 200;
    server.modelAccessDenied = true;
    fetch();
    QCOMPARE(result.status, Status::Denied);
    QVERIFY(result.keys.isEmpty());
    server.modelAccessDenied = false;
    server.invalidMainModelShape = true;
    fetch();
    QCOMPARE(result.status, Status::Malformed);
    server.invalidMainModelShape = false;
    server.mainModelKeysOverride = {{QStringLiteral("openai"), QStringLiteral("synthetic-only-openai")}};
    fetch();
    QCOMPARE(result.status, Status::Success);
    QVERIFY(!result.keys.contains(QStringLiteral("deepseek")));
}

void LoginDialogTest::concurrentCredentialWaitersShareRefreshAndCancelIndependently() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    std::mutex keyMutex;
    QHash<QString, QString> keys;
    auto provider = [&](const QString& name) { std::lock_guard<std::mutex> lock(keyMutex); return keys.value(name); };
    auto acquire = auth.accountModelCredentialAcquirer(provider, [&](const auto& result) {
        if (result.sessionIdentity == auth.authenticatedSessionIdentity() &&
            result.status == DesktopAuthClient::AccountModelKeysStatus::Success) {
            std::lock_guard<std::mutex> lock(keyMutex);
            keys = result.keys;
        }
    });
    server.deferMainModelKeys = true;
    std::atomic<bool> cancelFirst{false}, cancelSecond{false}, firstDone{false}, secondDone{false};
    bool firstResult = true, secondResult = false;
    std::thread first([&] { firstResult = acquire(QStringLiteral("deepseek"), cancelFirst); firstDone.store(true); });
    std::thread second([&] { secondResult = acquire(QStringLiteral("deepseek"), cancelSecond); secondDone.store(true); });
    const auto join = qScopeGuard([&] {
        cancelFirst.store(true); cancelSecond.store(true);
        first.join(); second.join();
    });
    QTRY_VERIFY_WITH_TIMEOUT(server.deferredMainModelSocket != nullptr, 5000);
    // Both queued workers join one auth flight. Canceling one never cancels
    // another caller's acquisition or starts a second endpoint request.
    QTest::qWait(80);
    QCOMPARE(server.mainModelRequestCount, 1);
    cancelFirst.store(true);
    QTRY_VERIFY_WITH_TIMEOUT(firstDone.load(), 500);
    QVERIFY(!firstResult);
    QVERIFY(!secondDone.load());
    server.deferredMainModelSocket->finish(200, QJsonDocument(QJsonObject{
        {QStringLiteral("api_keys"), QJsonObject{
            {QStringLiteral("deepseek"), QStringLiteral("synthetic-shared-key")}}}}).toJson());
    QTRY_VERIFY_WITH_TIMEOUT(secondDone.load(), 5000);
    QVERIFY(secondResult);
    QCOMPARE(server.mainModelRequestCount, 1);
    QCOMPARE(provider(QStringLiteral("deepseek")), QStringLiteral("synthetic-shared-key"));
}

void LoginDialogTest::forceCredentialRefreshDoesNotReuseCachedKeyOnFailure() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    std::mutex keyMutex;
    QHash<QString, QString> keys{{QStringLiteral("deepseek"), QStringLiteral("synthetic-cached-key")}};
    auto provider = [&](const QString& name) { std::lock_guard<std::mutex> lock(keyMutex); return keys.value(name); };
    auto publish = [&](const auto& result) {
        if (result.sessionIdentity == auth.authenticatedSessionIdentity() &&
            result.status == DesktopAuthClient::AccountModelKeysStatus::Success) {
            std::lock_guard<std::mutex> lock(keyMutex); keys = result.keys;
        }
    };
    auto cached = auth.accountModelCredentialAcquirer(provider, publish);
    auto force = auth.accountModelCredentialAcquirer(provider, publish, true);
    MaiCodexCredentialBridge bridge(17,
        [&] { return provider(QStringLiteral("deepseek")).toUtf8().toStdString(); },
        [&](bool refresh, const std::atomic<bool>& cancel) {
            return (refresh ? force : cached)(QStringLiteral("deepseek"), cancel);
        });
    std::array<std::uint8_t, 128> output{};
    std::size_t written = 0;
    const auto invoke = [&](bool refresh) {
        std::atomic<bool> done{false};
        int status = -1;
        std::thread worker([&] {
            status = bridge.nativeCallback()(17, refresh ? 1 : 0, output.data(), output.size(), &written, &bridge);
            done.store(true);
        });
        QElapsedTimer deadline; deadline.start();
        while (!done.load() && deadline.elapsed() < 5000) QTest::qWait(5);
        if (!done.load()) bridge.cancel();
        worker.join();
        return done.load() && status == 0;
    };
    QVERIFY(invoke(false));
    QCOMPARE(server.mainModelRequestCount, 0);
    QCOMPARE(QByteArray(reinterpret_cast<const char*>(output.data()), written), QByteArray("synthetic-cached-key"));
    server.mainModelKeysOverride = {{QStringLiteral("deepseek"), QStringLiteral("synthetic-refreshed-key")}};
    QVERIFY(invoke(true));
    QCOMPARE(server.mainModelRequestCount, 1);
    QCOMPARE(provider(QStringLiteral("deepseek")), QStringLiteral("synthetic-refreshed-key"));
    server.mainModelStatus = 503;
    QVERIFY(!invoke(true));
    QCOMPARE(server.mainModelRequestCount, 2);
    QCOMPARE(written, std::size_t(0));
    // A refresh failure preserves the ONE host cache for ordinary consumers,
    // but does not let the requesting Codex refresh claim fresh credentials.
    QCOMPARE(provider(QStringLiteral("deepseek")), QStringLiteral("synthetic-refreshed-key"));
    adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    QVERIFY(!invoke(false));
    QCOMPARE(written, std::size_t(0));
    QCOMPARE(server.mainModelRequestCount, 2);
}

void LoginDialogTest::windowCodexBridgeCannotAdoptReplacementLoginAcquirer() {
    QTemporaryDir settings;
    QVERIFY(settings.isValid());
    const auto organization = QCoreApplication::organizationName();
    const auto application = QCoreApplication::applicationName();
    const auto format = QSettings::defaultFormat();
    const bool testMode = QStandardPaths::isTestModeEnabled();
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("MaiChatOwnedCodexAuth");
    QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    const auto restore = qScopeGuard([&] {
        QSettings::setDefaultFormat(format);
        QCoreApplication::setOrganizationName(organization);
        QCoreApplication::setApplicationName(application);
        QStandardPaths::setTestModeEnabled(testMode);
    });
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    RemoteIMApplication remote(auth.authenticatedUserId(), std::make_unique<FakeRemoteIMClient>());
    MainWindow window(remote);
    QVERIFY(!window.createCodexCredentialBridge("deepseek", 17));
    const auto publish = [&](const DesktopAuthClient::AccountModelKeysResult& result) {
        if (result.sessionIdentity == auth.authenticatedSessionIdentity()) window.setAccountModelKeysResult(result);
    };
    const auto install = [&] {
        window.setAccountModelCredentialAcquirer(
            auth.accountModelCredentialAcquirer(window.accountModelKeyProvider(), publish),
            auth.accountModelCredentialAcquirer(window.accountModelKeyProvider(), publish, true));
    };
    install();
    window.setAccountModelKeys({{"deepseek", "owned-previous-login-key"}});
    auto previous = window.createCodexCredentialBridge("deepseek", 17);
    QVERIFY(previous);
    const auto invoke = [&](const std::shared_ptr<MaiCodexCredentialBridge>& bridge, quint64 generation, bool refresh,
                            std::string* value) {
        std::array<std::uint8_t, 128> output{};
        std::size_t written = 999;
        std::atomic<bool> done{false};
        int status = -1;
        std::thread worker([&] {
            status = bridge->nativeCallback()(generation, refresh ? 1 : 0, output.data(), output.size(), &written,
                                              bridge.get());
            done.store(true);
        });
        QElapsedTimer deadline;
        deadline.start();
        while (!done.load() && deadline.elapsed() < 5000) QTest::qWait(5);
        if (!done.load()) bridge->cancel();
        worker.join();
        if (status == 0)
            *value = std::string(reinterpret_cast<const char*>(output.data()), written);
        else if (written != 0)
            return false;
        return status == 0;
    };
    std::string value;
    QVERIFY(invoke(previous, 17, false, &value));
    QCOMPARE(value, std::string("owned-previous-login-key"));
    adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    install();
    window.setAccountModelKeys({{"deepseek", "owned-replacement-login-key"}});
    // Reinstalling the current host provider must not retag an old engine's
    // credential bridge into the replacement login, including same-account ABA.
    QVERIFY(!invoke(previous, 17, false, &value));
    QVERIFY(!invoke(previous, 17, true, &value));
    QCOMPARE(server.mainModelRequestCount, 0);
    auto current = window.createCodexCredentialBridge("deepseek", 18);
    QVERIFY(current);
    QVERIFY(invoke(current, 18, false, &value));
    QCOMPARE(value, std::string("owned-replacement-login-key"));
    window.setAccountModelKeys({{"deepseek", "owned-same-login-rotated-key"}});
    QVERIFY(invoke(current, 18, false, &value));
    QCOMPARE(value, std::string("owned-same-login-rotated-key"));
    window.setAccountModelCredentialAcquirer({}, {});
    QVERIFY(!invoke(current, 18, false, &value));
    QVERIFY(!window.createCodexCredentialBridge("deepseek", 19));
    QCOMPARE(window.accountModelKeyProvider()("deepseek"), QString("owned-same-login-rotated-key"));
}

void LoginDialogTest::destroyedAuthUnblocksCredentialWaiters() {
    FakeQrServer server;
    auto auth = std::make_unique<DesktopAuthClient>(nullptr, server.url(), false);
    bool adopted = false;
    auth->adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    auto acquire = auth->accountModelCredentialAcquirer([](const QString&) { return QString(); }, {});
    server.deferMainModelKeys = true;
    std::atomic<bool> cancel{false}, done{false};
    bool accepted = true;
    std::thread worker([&] { accepted = acquire(QStringLiteral("deepseek"), cancel); done.store(true); });
    const auto join = qScopeGuard([&] { cancel.store(true); worker.join(); });
    QTRY_VERIFY_WITH_TIMEOUT(server.deferredMainModelSocket != nullptr, 5000);
    auth.reset();
    QTRY_VERIFY_WITH_TIMEOUT(done.load(), 500);
    QVERIFY(!accepted);
}

void LoginDialogTest::oldCredentialAcquirerRejectsSameAccountReloginWithCachedKey() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    auto acquire = auth.accountModelCredentialAcquirer(
        [](const QString&) { return QStringLiteral("synthetic-previous-login-key"); }, {});
    adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    const std::atomic<bool> cancel{false};
    bool accepted = true;
    std::thread worker([&] { accepted = acquire(QStringLiteral("deepseek"), cancel); });
    worker.join();
    QVERIFY(!accepted);
    QCOMPARE(server.mainModelRequestCount, 0);
}

void LoginDialogTest::staleAccessRefreshFailureIsTransientForModelKeys() {
    FakeQrServer server;
    server.initialAccessExpiresIn = 10;  // Short TTL renews at its midpoint.
    DesktopAuthClient auth(nullptr, server.url(), false);
    bool adopted = false;
    auth.adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    using Status = DesktopAuthClient::AccountModelKeysStatus;
    DesktopAuthClient::AccountModelKeysResult result;
    bool done = false;
    auth.fetchAccountModelKeysResult([&](const auto& received) { result = received; done = true; });
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QCOMPARE(result.status, Status::Success);
    const QString identity = auth.authenticatedSessionIdentity();
    server.refreshStatus = 503;
    // The existing expiry timer reaches the real stale-access path; a failed
    // login-token renewal does not establish provider-key revocation.
    QTRY_VERIFY_WITH_TIMEOUT(server.refreshCount > 0, 8000);
    done = false;
    auth.fetchAccountModelKeysResult([&](const auto& received) { result = received; done = true; });
    QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
    QCOMPARE(result.status, Status::Transient);
    QCOMPARE(auth.authenticatedSessionIdentity(), identity);
    QCOMPARE(server.mainModelRequestCount, 1);
}

void LoginDialogTest::terminalModelKeyUnauthorizedCompletionCanDestroyAuth() {
    FakeQrServer server;
    auto auth = std::make_unique<DesktopAuthClient>(nullptr, server.url(), false);
    bool adopted = false;
    auth->adoptApprovedSession(server.approvedSession(), [&](bool ok, const QString&) { adopted = ok; });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);
    const QPointer<DesktopAuthClient> lifetime(auth.get());
    const int originalRefreshes = server.refreshCount;
    server.mainModelStatus = 401;
    int completions = 0;
    bool returnedFromDestruction = false;
    DesktopAuthClient::AccountModelKeysStatus status = DesktopAuthClient::AccountModelKeysStatus::Success;
    QHash<QString, QString> receivedKeys;
    auth->fetchAccountModelKeysResult([&](const auto& result) {
        ++completions;
        status = result.status;
        receivedKeys = result.keys;
        // The public completion is synchronous and may destroy its owner.
        // After it returns, the terminal-401 handler must not read that owner
        // merely to invalidate the login it has already reported as invalid.
        auth.reset();
        returnedFromDestruction = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(returnedFromDestruction, 5000);
    QVERIFY(lifetime.isNull());
    QVERIFY(!auth);
    QCOMPARE(completions, 1);
    QCOMPARE(status, DesktopAuthClient::AccountModelKeysStatus::SessionInvalid);
    QVERIFY(receivedKeys.isEmpty());
    QCOMPARE(server.mainModelRequestCount, 2);
    QCOMPARE(server.refreshCount, originalRefreshes + 1);
    // Also let any queued reply cleanup run after the unique_ptr is gone.
    QCoreApplication::processEvents();
    QCOMPARE(completions, 1);
}

void LoginDialogTest::openAiAccountModelCredentialsStayOptionalAndValidated_data() {
    QTest::addColumn<QJsonObject>("providers");
    QTest::addColumn<bool>("accepted");
    QTest::addColumn<bool>("hasOpenAi");
    const QJsonObject legacy{{QStringLiteral("glm"), QStringLiteral("synthetic-glm")},
                              {QStringLiteral("deepseek"), QString()}};
    QTest::newRow("legacy-missing-openai") << legacy << true << false;
    auto empty = legacy;
    empty.insert(QStringLiteral("openai"), QString());
    QTest::newRow("legacy-empty-openai") << empty << true << false;
    QTest::newRow("openai-only")
        << QJsonObject{{QStringLiteral("openai"), QStringLiteral("synthetic-openai")}} << true << true;
    // No real provider credentials enter this fixture. Invalid optional values
    // reject the complete response even when a legacy provider remains valid.
    for (const auto& value : {QJsonValue(QJsonValue::Null), QJsonValue(QJsonObject{}), QJsonValue(42),
                              QJsonValue(QStringLiteral("bad\nkey")), QJsonValue(QString(4097, QLatin1Char('X')))}) {
        auto invalid = legacy;
        invalid.insert(QStringLiteral("openai"), value);
        const auto row = QByteArray("invalid-openai-") + QByteArray::number(int(value.type())) +
                         QByteArray::number(value.toString().size());
        QTest::newRow(row.constData()) << invalid << false << false;
    }
    QTest::newRow("only-empty-openai") << QJsonObject{{QStringLiteral("openai"), QString()}} << false << false;
}

void LoginDialogTest::openAiAccountModelCredentialsStayOptionalAndValidated() {
    QFETCH(QJsonObject, providers);
    QFETCH(bool, accepted);
    QFETCH(bool, hasOpenAi);
    FakeQrServer server;
    server.claimStatus = 200;
    server.mainModelKeysOverride = providers;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy loggedIn(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(loggedIn.size(), 1, 5000);
    bool finished = false;
    QHash<QString, QString> keys;
    QString error;
    auth.fetchAccountModelKeys([&](const QHash<QString, QString>& received, const QString& failure) {
        keys = received;
        error = failure;
        finished = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    QCOMPARE(error.isEmpty(), accepted);
    QCOMPARE(keys.contains(QStringLiteral("openai")), hasOpenAi);
    if (!accepted) QVERIFY(keys.isEmpty());
    if (hasOpenAi) {
        QCOMPARE(keys.size(), 1);
        QCOMPARE(keys.value(QStringLiteral("openai")), QStringLiteral("synthetic-openai"));
    }
    QVERIFY(server.mainModelBearer);
}

void LoginDialogTest::refusesMalformedTemporaryModelCredentials() {
    FakeQrServer server;
    server.claimStatus = 200;
    server.modelCredentialExpiresIn = 600;
    server.invalidBailianKey = true;
    server.invalidWorkspace = true;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(server.arkCredentialRequestCount > 0 &&
                              server.bailianCredentialRequestCount > 0, 5000);
    QTest::qWait(200);
    QVERIFY(auth.arkApiKeyProvider()().isEmpty());
    QVERIFY(auth.bailianCredentialProvider()().first.isEmpty());

    server.modelCredentialExpiresIn = 300;
    server.invalidBailianKey = false;
    server.invalidWorkspace = false;
    auth.refreshModelCredentialsNow(true);
    QTRY_VERIFY_WITH_TIMEOUT(!auth.arkApiKeyProvider()().isEmpty(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!auth.bailianCredentialProvider()().first.isEmpty(), 5000);
}

void LoginDialogTest::retriesStoredSessionAfterTransientRestoreFailure() {
    FakeQrServer server;
    DesktopAuthClient auth(nullptr, server.url(), false);
    const QJsonObject session = {
        {QStringLiteral("access_token"), QString(43, QLatin1Char('A'))},
        {QStringLiteral("refresh_token"), QString(43, QLatin1Char('R'))},
        {QStringLiteral("expires_in"), 900},
        {QStringLiteral("device_slot"), testPlatformName()},
        {QStringLiteral("user"), QJsonObject{
            {QStringLiteral("id"), QStringLiteral("m-auth-test")},
            {QStringLiteral("im_user_id"), QStringLiteral("im-auth-test")}}}
    };
    bool adopted = false;
    auth.adoptApprovedSession(session, [&adopted](bool ok, const QString&) {
        adopted = ok;
    });
    QTRY_VERIFY_WITH_TIMEOUT(adopted, 5000);

    server.refreshStatus = 503;
    LoginDialog dialog(&auth);
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    auto* retry = dialog.findChild<QPushButton*>(QStringLiteral("loginRetryButton"));
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("恢复登录失败"), 5000);
    QCOMPARE(retry->text(), QStringLiteral("重试恢复登录"));
    QCOMPARE(server.qrRequestCount, 0);
    QVERIFY(auth.hasRestorableSession());

    server.refreshStatus = 200;
    retry->click();
    QTRY_COMPARE_WITH_TIMEOUT(accepted.size(), 1, 5000);
    QCOMPARE(server.qrRequestCount, 0);
}

void LoginDialogTest::revokesLateApprovedClaimBeforeReplacingQr() {
    FakeQrServer server;
    server.claimStatus = 200;
    server.deferClaimResponse = true;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    auto* mode = dialog.findChild<QPushButton*>(QStringLiteral("loginModeButton"));
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("等待手机扫码并确认"), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(server.deferredClaimSocket != nullptr, 5000);

    mode->click();
    mode->click();
    QCOMPARE(server.qrRequestCount, 1);
    server.approveDeferredClaim();
    QTRY_COMPARE_WITH_TIMEOUT(server.logoutRequestCount, 1, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(server.qrRequestCount, 2, 5000);
    QVERIFY(auth.authenticatedUserId().isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("等待手机扫码并确认"), 5000);
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    dialog.reject();
    QTRY_COMPARE_WITH_TIMEOUT(rejected.size(), 1, 5000);
}

void LoginDialogTest::waitsForLateClaimBeforeClosing() {
    FakeQrServer server;
    server.claimStatus = 200;
    server.deferClaimResponse = true;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("等待手机扫码并确认"), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(server.deferredClaimSocket != nullptr, 5000);

    dialog.reject();
    QCOMPARE(rejected.size(), 0);
    server.approveDeferredClaim();
    QTRY_COMPARE_WITH_TIMEOUT(server.logoutRequestCount, 1, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(rejected.size(), 1, 5000);
    QVERIFY(auth.authenticatedUserId().isEmpty());
}

void LoginDialogTest::cancelAfterApprovalRevokesAdoptedSession() {
    FakeQrServer server;
    server.claimStatus = 200;
    server.imCredentialStatus = 503;
    DesktopAuthClient auth(nullptr, server.url(), false);
    LoginDialog dialog(&auth);
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("loginStatus"));
    auto* qr = dialog.findChild<QLabel*>(QStringLiteral("loginQr"));
    QSignalSpy rejected(&dialog, &QDialog::rejected);
    dialog.show();
    dialog.start();
    QTRY_COMPARE_WITH_TIMEOUT(status->text(), QStringLiteral("连接聊天服务失败"), 5000);
    QVERIFY(qr->pixmap().isNull());
    QCOMPARE(auth.authenticatedUserId(), QStringLiteral("im-auth-test"));

    dialog.reject();
    QTRY_COMPARE_WITH_TIMEOUT(server.logoutRequestCount, 1, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(rejected.size(), 1, 5000);
    QVERIFY(auth.authenticatedUserId().isEmpty());
    QVERIFY(!auth.imCredential().isValid());
}

QTEST_MAIN(LoginDialogTest)
#include "LoginDialogTest.moc"
