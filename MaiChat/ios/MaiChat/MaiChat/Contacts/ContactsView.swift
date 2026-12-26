// 文件作用：展示联系人列表与联系人操作入口，并将选择结果交给 IM 状态层。
// 展示联系人、分组、搜索和添加入口，并将选择结果交给主导航。
// 关系状态与资料更新来自 IM 状态层，本文件负责列表交互。
import MaiChatCore
import AVFoundation
import CoreImage.CIFilterBuiltins
import SwiftUI
import UIKit

private enum FriendQRImage {
    static func image(for url: URL) -> UIImage? {
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(url.absoluteString.utf8)
        filter.correctionLevel = "M"
        guard let output = filter.outputImage,
              let bitmap = CIContext().createCGImage(
                output.transformed(by: CGAffineTransform(scaleX: 12, y: 12)),
                from: output.extent.applying(CGAffineTransform(scaleX: 12, y: 12))
              ) else { return nil }
        return UIImage(cgImage: bitmap)
    }
}

struct ContactsView: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @Binding var selectedTab: AppTab
    @Binding var activeContact: RemoteIMContact?
    @Binding var movingContact: RemoteIMContact?
    @Binding var groupActionName: String?
    let showAddContact: () -> Void
    let bottomBar: AnyView

    var body: some View {
        ZStack {
            NavigationStack {
                ContactList(
                    studio: appState.studioInbox,
                    selectedTab: $selectedTab,
                    activeContact: $activeContact,
                    movingContact: $movingContact,
                    groupActionName: $groupActionName
                )
                // Only the root list owns the main tabs. The pushed Studio
                // conversation must own the keyboard and composer safe area.
                .safeAreaInset(edge: .bottom, spacing: 0) { bottomBar }
                .background(RemoteIMStyle.pageBackground.ignoresSafeArea())
                .remoteIMNavigationBarMaterial()
                .task {
                    await appState.refreshAcceptedFriends()
                    guard !Task.isCancelled else { return }
                    await appState.refreshFriendRequests()
                }
            }
        }
    }
}

struct AddContactDialog: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @Binding var isPresented: Bool
    @FocusState private var isAccountFocused: Bool
    @State private var isSubmitting = false
    @State private var isShowingMyQRCode = false

    var body: some View {
        ZStack {
            Color.black.opacity(0.28)
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture(perform: cancel)

            VStack(alignment: .leading, spacing: 16) {
                VStack(alignment: .leading, spacing: 5) {
                    Text("添加好友")
                        .font(AppTypography.title.weight(.bold))
                        .foregroundStyle(RemoteIMStyle.textPrimary)
                    Text("输入手机号或好友账号 ID")
                        .font(AppTypography.detail)
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                }

                TextField("手机号或账号 ID", text: $appState.newContactUserID)
                    .font(AppTypography.detail)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .submitLabel(.done)
                    .focused($isAccountFocused)
                    .padding(.horizontal, 14)
                    .frame(height: 44)
                    .background(
                        RemoteIMStyle.pageBackground,
                        in: RoundedRectangle(cornerRadius: 9, style: .continuous)
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: 9, style: .continuous)
                            .stroke(
                                isAccountFocused ? AppAppearance.focus : AppAppearance.controlBorder,
                                lineWidth: isAccountFocused ? 1.5 : 1
                            )
                    )
                    .onSubmit(addContact)

                Button {
                    isAccountFocused = false
                    isShowingMyQRCode = true
                } label: {
                    Label("我的二维码", systemImage: "qrcode")
                }
                .font(AppTypography.detail.weight(.medium))
                .foregroundStyle(AppAppearance.accent)

                HStack(spacing: 10) {
                    Button("取消", action: cancel)
                        .buttonStyle(.plain)
                        .font(AppTypography.detail.weight(.semibold))
                        .foregroundStyle(RemoteIMStyle.textPrimary)
                        .frame(maxWidth: .infinity)
                        .frame(height: 42)
                        .background(
                            AppAppearance.panel,
                            in: RoundedRectangle(cornerRadius: 9, style: .continuous)
                        )

                    Button(isSubmitting ? "发送中" : "发送申请", action: addContact)
                        .buttonStyle(.plain)
                        .font(AppTypography.detail.weight(.semibold))
                        .foregroundStyle(canAdd ? AppAppearance.onAccent : RemoteIMStyle.textSecondary)
                        .frame(maxWidth: .infinity)
                        .frame(height: 42)
                        .background(
                            canAdd ? AppAppearance.accent : AppAppearance.panel,
                            in: RoundedRectangle(cornerRadius: 9, style: .continuous)
                        )
                        .disabled(!canAdd || isSubmitting)
                }
            }
            .padding(20)
            .frame(maxWidth: 340)
            .background(
                RemoteIMStyle.panelBackground,
                in: RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(16), style: .continuous)
            )
            .overlay(
                RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(16), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
            )
            .shadow(color: AppAppearance.popupShadow, radius: 18, y: 6)
            .padding(.horizontal, 24)
        }
        .onAppear {
            DispatchQueue.main.async {
                isAccountFocused = true
            }
        }
        .sheet(isPresented: $isShowingMyQRCode) {
            AppSheetSurface {
                NavigationStack {
                    FriendQRShareView(userID: appState.maiChatAccountID)
                }
            }
        }
    }

    private var canAdd: Bool {
        !appState.newContactUserID
            .trimmingCharacters(in: .whitespacesAndNewlines)
            .isEmpty
    }

    private func addContact() {
        guard canAdd && !isSubmitting else { return }
        isSubmitting = true
        Task {
            let added = await appState.addContact()
            isSubmitting = false
            if added { isPresented = false }
        }
    }

    private func cancel() {
        appState.newContactUserID = ""
        isPresented = false
    }
}

struct FriendQRShareView: View {
    let userID: String

    var body: some View {
        VStack(spacing: 22) {
            Text("让对方扫一扫添加你为好友")
                .font(AppTypography.heading)
            if let url = MaiChatFriendLink.url(for: userID),
               let image = FriendQRImage.image(for: url) {
                Image(uiImage: image)
                    .interpolation(.none)
                    .resizable()
                    .frame(width: 240, height: 240)
                    .padding(16)
                    .background(.white, in: RoundedRectangle(cornerRadius: 16))
            } else {
                Label("账号尚未就绪", systemImage: "qrcode")
                    .foregroundStyle(RemoteIMStyle.textSecondary)
            }
            Text(userID)
                .font(AppTypography.detailMonospaced)
                .textSelection(.enabled)
            Button("复制账号 ID") { UIPasteboard.general.string = userID }
                .buttonStyle(.bordered)
            Spacer(minLength: 0)
        }
        .padding(.top, 28)
        .padding(.horizontal, 20)
        .appNavigationTitle("我的好友二维码")
        .navigationBarTitleDisplayMode(.inline)
    }
}

struct MaiChatQRScanSheet: View {
    @Environment(\.dismiss) private var dismiss
    @State private var desktopRequestID: String?
    @State private var studio = false
    let onUserID: (String) -> Void

    var body: some View {
        NavigationStack {
            if let desktopRequestID {
                DesktopLoginApprovalView(requestID: desktopRequestID, studio: studio) {
                    self.desktopRequestID = nil
                }
            } else {
                MaiChatQRScanView(onUserID: onUserID) { requestID, isStudio in
                    studio = isStudio
                    desktopRequestID = requestID
                }
                .toolbar {
                    ToolbarItem(placement: .navigationBarLeading) {
                        Button("关闭") { dismiss() }
                    }
                }
            }
        }
    }
}

private struct MaiChatQRScanView: View {
    @Environment(\.scenePhase) private var scenePhase
    @State private var cameraAuthorized = false
    @State private var cameraDenied = false
    @State private var errorMessage: String?
    @State private var scanGeneration = 0
    let onUserID: (String) -> Void
    let onDesktopRequestID: (String, Bool) -> Void

    var body: some View {
        VStack(spacing: 18) {
            Text("扫描好友二维码或电脑登录二维码")
                .foregroundStyle(RemoteIMStyle.textSecondary)
            ZStack {
                RoundedRectangle(cornerRadius: 18)
                    .fill(Color(white: 0.12))
                if simulatedCode != nil {
                    Image(systemName: "qrcode.viewfinder")
                        .font(AppTypography.symbol(size: 74, weight: .ultraLight))
                        .foregroundStyle(.white)
                } else if cameraAuthorized {
                    MaiChatQRCodeCameraView(
                        isActive: scenePhase == .active && errorMessage == nil,
                        onCode: { receiveCode($0) },
                        onUnavailable: { errorMessage = "相机不可用" }
                    )
                    .id(scanGeneration)
                    .clipShape(RoundedRectangle(cornerRadius: 18))
                } else if cameraDenied {
                    Text("请在系统设置中允许\(AppVersion.displayName)使用相机")
                        .foregroundStyle(.white)
                } else {
                    ProgressView("正在打开相机").tint(.white)
                }
                RoundedRectangle(cornerRadius: 14)
                    .strokeBorder(.white.opacity(0.8), lineWidth: 3)
                    .frame(width: 220, height: 220)
                    .allowsHitTesting(false)
            }
            .frame(height: 340)
            if let errorMessage {
                Text(errorMessage).foregroundStyle(AppAppearance.danger)
                Button("重新扫描") {
                    self.errorMessage = nil
                    scanGeneration += 1
                }
                .buttonStyle(.bordered)
            }
            if cameraDenied {
                Link("打开系统设置", destination: URL(string: UIApplication.openSettingsURLString)!)
            }
            if let code = simulatedCode {
                Button("模拟识别二维码") { receiveCode(code) }
            }
            Spacer(minLength: 0)
        }
        .padding(20)
        .appNavigationTitle("扫一扫")
        .navigationBarTitleDisplayMode(.inline)
        .task {
            if simulatedCode != nil { return }
            switch AVCaptureDevice.authorizationStatus(for: .video) {
            case .authorized: cameraAuthorized = true
            case .notDetermined:
                cameraAuthorized = await AVCaptureDevice.requestAccess(for: .video)
                cameraDenied = !cameraAuthorized
            default: cameraDenied = true
            }
        }
    }

    private func receiveCode(_ text: String) {
        if let userID = MaiChatFriendLink.userID(from: text) {
            onUserID(userID)
        } else if let requestID = MaiChatDesktopLoginQRCode.requestID(from: text) {
            onDesktopRequestID(requestID, false)
        } else if let requestID = MaiChatDesktopLoginQRCode.requestID(from: text, studio: true) {
            onDesktopRequestID(requestID, true)
        } else {
            errorMessage = "这不是\(AppVersion.displayName)好友或电脑登录二维码"
        }
    }

    private var simulatedCode: String? {
        #if targetEnvironment(simulator)
        let environment = ProcessInfo.processInfo.environment
        if ProcessInfo.processInfo.arguments.contains("--friend-qr-ui-test") {
            return environment["MAICHAT_FRIEND_QR_TEST_VALUE"]
        }
        if environment["MAICHAT_LOCAL_UI_PHONE"] != nil,
           let desktopQRCode = environment["MAICHAT_LOCAL_UI_DESKTOP_QR"],
           !desktopQRCode.isEmpty {
            return desktopQRCode
        }
        return nil
        #else
        return nil
        #endif
    }
}

private struct ContactList: View {
    @ObservedObject var studio: StudioInbox
    @EnvironmentObject private var appState: RemoteIMAppState
    @Binding var selectedTab: AppTab
    @Binding var activeContact: RemoteIMContact?
    @Binding var movingContact: RemoteIMContact?
    @Binding var groupActionName: String?
    @State private var collapsedGroups = Set<String>()
    @State private var profileContact: RemoteIMContact?
    @State private var profilePresented = false

    var body: some View {
        VStack(spacing: 0) {
            List {
                Group {
                    #if DEBUG && targetEnvironment(simulator)
                    if StudioContactUITest.enabled {
                        StudioFriendRows(nickname: "小麦", inbox: studio)
                    }
                    #endif
                    if appState.hasUnifiedAccount {
                        StudioFriendRows(nickname: appState.maiChatNickname, inbox: studio)
                    }
                    if !appState.pendingFriendRequests.isEmpty {
                        Section("好友申请") {
                            ForEach(appState.pendingFriendRequests) { request in
                                HStack(spacing: 12) {
                                    RemoteIMContactAvatar(
                                        contact: RemoteIMContact(
                                            userID: request.userID,
                                            displayName: request.displayName,
                                            avatarURL: request.avatarURL
                                        ), isSelected: false,
                                        presenceStatus: .unknown, size: 38
                                    )
                                    VStack(alignment: .leading, spacing: 3) {
                                        Text(request.displayName).font(AppTypography.detail.weight(.semibold))
                                        Text(request.message.isEmpty ? "请求添加你为好友" : request.message)
                                            .font(AppTypography.metadata)
                                            .foregroundStyle(RemoteIMStyle.textSecondary)
                                    }
                                    Spacer()
                                    Button("同意") {
                                        Task { await appState.acceptFriendRequest(userID: request.userID) }
                                    }
                                    .buttonStyle(.borderedProminent)
                                    Button("拒绝") {
                                        Task { await appState.refuseFriendRequest(userID: request.userID) }
                                    }
                                    .buttonStyle(.bordered)
                                }
                            }
                        }
                    }
                    if visibleContacts.isEmpty && appState.chatState.contactGroups.isEmpty && !studio.devices.contains(where: \.active) {
                        EmptyContacts()
                            .padding(.top, 76)
                            .listRowInsets(EdgeInsets())
                            .listRowSeparator(.hidden)
                            .listRowBackground(RemoteIMStyle.panelBackground)
                    } else {
                        ForEach(contactListItems) { item in
                            switch item {
                            case let .group(name, memberCount):
                                groupHeader(name: name, memberCount: memberCount)
                            case let .contact(contact, indented):
                                contactButton(contact, grouped: indented)
                            }
                        }
                    }
                }
                .listRowBackground(AppAppearance.panel)
            }
            .scrollContentBackground(.hidden)
            .background(AppAppearance.groupedPage)
            .listStyle(.plain)
            .task(id: appState.maiChatAccountID) {
                #if DEBUG && targetEnvironment(simulator)
                if StudioContactUITest.enabled { StudioContactUITest.prepare(studio); return }
                #endif
                if appState.hasUnifiedAccount { try? await appState.refreshStudioDevices() }
            }
            .refreshable {
                if appState.hasUnifiedAccount { try? await appState.refreshStudioDevices() }
                await appState.refreshAcceptedFriends()
                guard !Task.isCancelled else { return }
                await appState.refreshFriendRequests()
            }
            .scrollContentBackground(.hidden)
            .scrollDismissesKeyboard(.immediately)
            .background(RemoteIMStyle.panelBackground)
        }
        .background(RemoteIMStyle.panelBackground)
        .navigationDestination(isPresented: $profilePresented) {
            if let contact = profileContact {
                FriendProfileView(userID: contact.userID, onMessage: {
                    let current = appState.chatState.contacts.first {
                        $0.userID == contact.userID
                    } ?? contact
                    appState.selectContact(current)
                    activeContact = current
                    selectedTab = .messages
                }, onDeleted: {
                    if activeContact?.userID == contact.userID { activeContact = nil }
                })
            }
        }
    }

    private var contactListItems: [RemoteIMContactListItem] {
        RemoteIMContactGroupDisplayPolicy.items(
            groups: appState.chatState.contactGroups,
            contacts: visibleContacts,
            collapsedGroupNames: collapsedGroups,
            query: ""
        )
    }

    private var visibleContacts: [RemoteIMContact] {
        let studioIDs = Set(studio.devices.map(\.imUserId))
        return appState.chatState.contacts.filter {
            appState.acceptedFriendIMIDs.contains($0.userID) && !studioIDs.contains($0.userID)
        }
    }

    private func groupHeader(name: String, memberCount: Int) -> some View {
        let isExpanded = !collapsedGroups.contains(name)
        return Button {
            if collapsedGroups.contains(name) {
                collapsedGroups.remove(name)
            } else {
                collapsedGroups.insert(name)
            }
        } label: {
            HStack(spacing: 8) {
                Image(systemName: isExpanded ? "chevron.down" : "chevron.right")
                    .font(AppTypography.symbol(size: 11, weight: .bold))
                Text(name)
                    .font(AppTypography.detail.weight(.semibold))
                Spacer()
                Text("\(memberCount)")
                    .font(AppTypography.metadata)
                    .foregroundStyle(RemoteIMStyle.textSecondary)
            }
            .foregroundStyle(RemoteIMStyle.textPrimary)
        }
        .buttonStyle(.plain)
        .listRowInsets(EdgeInsets(top: 7, leading: 16, bottom: 7, trailing: 16))
        .listRowSeparator(.hidden)
        .listRowBackground(RemoteIMStyle.panelBackground)
        .onLongPressGesture(minimumDuration: 0.42) {
            groupActionName = name
        }
        .accessibilityAction(named: "分组操作") {
            groupActionName = name
        }
    }

    private func contactButton(_ contact: RemoteIMContact, grouped: Bool) -> some View {
        Button {
            profileContact = contact
            profilePresented = true
        } label: {
            // The account directory owns accepted friendships. Transport
            // reconciliation is internal and cannot be acted on in this list.
            ContactRow(
                contact: contact,
                selected: contact.userID == appState.chatState.selectedPeerID,
                presenceStatus: appState.presenceStatus(for: contact)
            )
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("friend-profile-\(contact.userID)")
        .listRowInsets(EdgeInsets(
            top: 0,
            leading: grouped ? 30 : 16,
            bottom: 0,
            trailing: 0
        ))
        .listRowSeparator(.hidden)
        .listRowBackground(RemoteIMStyle.panelBackground)
        .onLongPressGesture(minimumDuration: 0.42) {
            movingContact = contact
        }
        .accessibilityAction(named: "移动到分组") {
            movingContact = contact
        }
        .swipeActions(edge: .trailing, allowsFullSwipe: true) {
            Button(role: .destructive) {
                Task {
                    if await appState.deleteContact(contact),
                       activeContact?.userID == contact.userID
                    {
                        activeContact = nil
                    }
                }
            } label: {
                Label("删除", systemImage: "trash")
            }
        }
    }

}

// The primary profile action uses a slightly deeper sky blue in light mode so
// its white title remains legible across the entire gradient.
private struct FriendMessageButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .foregroundStyle(AppAppearance.onAccent)
            .padding(.vertical, 7)
            .frame(maxWidth: .infinity)
            .background(LinearGradient(
                colors: [AppAppearance.color(0x087bb7, 0x67d4f5), AppNavigationIconStyle.bottom],
                startPoint: .top, endPoint: .bottom), in: Capsule())
            .opacity(configuration.isPressed ? 0.85 : 1)
    }
}

private struct FriendProfileView: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @Environment(\.dismiss) private var dismiss
    let userID: String
    let onMessage: () -> Void
    let onDeleted: () -> Void
    @State private var showsSessionSharing = false
    @State private var showsDeleteConfirmation = false
    @State private var showsBlockConfirmation = false
    @State private var showsReport = false
    @State private var isDeleting = false
    @State private var isBlocking = false

    var body: some View {
        let profile = appState.profile(for: userID)
        let accountID = appState.maiChatAccountId(forIMUserID: userID)
        ScrollView {
            VStack(spacing: 24) {
                RemoteIMContactAvatar(
                    contact: RemoteIMContact(userID: userID,
                        displayName: profile.displayName, avatarURL: profile.avatarURL),
                    isSelected: false, presenceStatus: .unknown, size: 88
                )
                Text(profile.displayName)
                    // 昵称是资料正文，和列表同一昵称共用偏好基准，不另用标题字号。
                    .font(AppTypography.body)
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .accessibilityIdentifier("friend-profile-nickname")
                VStack(alignment: .leading, spacing: 12) {
                    Text("账号 ID")
                        .font(AppTypography.metadata)
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                    HStack {
                        Text(accountID.isEmpty ? "正在读取账号" : accountID)
                            // 账号不是代码，使用用户选择的正文字体；等宽只留给代码内容。
                            .font(AppTypography.body)
                            .foregroundStyle(RemoteIMStyle.textPrimary)
                            .textSelection(.enabled)
                            .accessibilityIdentifier("friend-profile-account-id")
                        Spacer(minLength: 8)
                        if !accountID.isEmpty {
                            Button { UIPasteboard.general.string = accountID } label: {
                                Text("复制").font(AppTypography.body).fixedSize()
                                    .foregroundStyle(AppAppearance.cloudAction)
                            }
                            .accessibilityIdentifier("friend-profile-copy")
                        }
                    }
                }
                .padding(18)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(RemoteIMStyle.panelBackground,
                    in: RoundedRectangle(cornerRadius: 14, style: .continuous))

                Button(action: onMessage) {
                    Text("发消息").font(AppTypography.body)
                }
                .buttonStyle(FriendMessageButtonStyle())
                .accessibilityIdentifier("friend-profile-message")

                if let channel = appState.sessionSharing, appState.acceptedFriendIMIDs.contains(userID),
                   !appState.blockedIMUserIDs.contains(userID) {
                    Button("共享会话") { showsSessionSharing = true }
                        .font(AppTypography.body)
                        .accessibilityIdentifier("friend-profile-share-session")
                        .sheet(isPresented: $showsSessionSharing) {
                            NavigationStack {
                                SharedSessionView(channel:channel,peer:userID,name:profile.displayName)
                            }
                        }
                }

                // 字体落在实际按钮标签上，避免原生 ButtonStyle 覆盖统一正文环境。
                Button(role: .destructive) {
                    showsDeleteConfirmation = true
                } label: {
                    Text("删除好友").font(AppTypography.body)
                }
                .disabled(isDeleting)
                .accessibilityIdentifier("friend-profile-delete")

                Button { showsReport = true } label: {
                    Text("举报此用户").font(AppTypography.body)
                }
                .accessibilityIdentifier("friend-profile-report")
                if appState.blockedIMUserIDs.contains(userID) {
                    Button {
                        Task {
                            isBlocking = true
                            _ = await appState.unblockUser(userID)
                            isBlocking = false
                        }
                    } label: {
                        Text("解除屏蔽").font(AppTypography.body)
                    }
                    .disabled(isBlocking)
                } else {
                    Button(role: .destructive) {
                        showsBlockConfirmation = true
                    } label: {
                        Text("屏蔽此用户").font(AppTypography.body)
                    }
                    .disabled(isBlocking)
                    .accessibilityIdentifier("friend-profile-block")
                }
            }
            .padding(24)
        }
        .background(RemoteIMStyle.pageBackground.ignoresSafeArea())
        .appNavigationTitle("好友资料")
        .navigationBarTitleDisplayMode(.inline)
        .confirmationDialog("确定删除这位好友？", isPresented: $showsDeleteConfirmation) {
            Button("删除好友", role: .destructive) {
                isDeleting = true
                Task {
                    let deleted = await appState.deleteContact(userID: userID)
                    isDeleting = false
                    if deleted { onDeleted(); dismiss() }
                }
            }
        } message: {
            Text("删除后不再显示在通讯录，已有聊天记录会保留。")
        }
        .confirmationDialog("屏蔽后将不再收到对方的 IM 消息", isPresented: $showsBlockConfirmation) {
            Button("屏蔽此用户", role: .destructive) {
                Task {
                    isBlocking = true
                    _ = await appState.blockUser(userID)
                    isBlocking = false
                }
            }
        }
        .sheet(isPresented: $showsReport) {
            AppSheetSurface {
                NavigationStack {
                    SafetyReportView(targetIMUserID: userID, messageID: nil, excerpt: nil)
                }
            }
        }
        .task {
            await appState.refreshAcceptedFriends()
            await appState.refreshBlockedUsers()
        }
    }
}

struct SafetyReportView: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @Environment(\.dismiss) private var dismiss
    let targetIMUserID: String
    let messageID: String?
    let excerpt: String?
    @State private var reason = "harassment"
    @State private var details = ""
    @State private var isSending = false
    @State private var receipt: MaiChatSafetyReportReceipt?
    @State private var errorMessage: String?

    var body: some View {
        Form {
            Group {
                if let receipt {
                    Section {
                        Label("举报已提交", systemImage: "checkmark.circle.fill")
                        Text("编号：\(receipt.reportId)").textSelection(.enabled)
                        Text("可在“设置 → 我的举报”查看处理状态。")
                        Button("完成") { dismiss() }
                    }
                } else {
                    Section("举报原因") {
                        Picker("原因", selection: $reason) {
                            Text("骚扰辱骂").tag("harassment")
                            Text("垃圾信息").tag("spam")
                            Text("色情内容").tag("sexual")
                            Text("暴力威胁").tag("violence")
                            Text("其他").tag("other")
                        }
                    }
                    if let excerpt, !excerpt.isEmpty {
                        Section("将提交的消息文字") {
                            Text(String(excerpt.prefix(200)))
                                .font(AppTypography.detail)
                                .textSelection(.enabled)
                        }
                    }
                    Section("补充说明") {
                        TextField("可以补充情况（选填）", text: $details, axis: .vertical)
                            .lineLimit(3 ... 5)
                    }
                    if let errorMessage { Text(errorMessage).foregroundStyle(AppAppearance.danger) }
                    Section {
                        Button(isSending ? "提交中…" : "提交举报") {
                            Task { await submit() }
                        }
                        .disabled(isSending)
                        .accessibilityIdentifier("safety-report-submit")
                    } footer: {
                        Text("举报会发送所选消息的文字摘要、消息编号和补充说明；不会自动上传附件。")
                    }
                }
            }
            .listRowBackground(AppAppearance.panel)
        }
        .scrollContentBackground(.hidden)
        .background(AppAppearance.groupedPage)
        .appNavigationTitle("举报")
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Button("关闭") { dismiss() }
            }
        }
    }

    private func submit() async {
        isSending = true
        defer { isSending = false }
        do {
            receipt = try await appState.submitSafetyReport(
                targetIMUserID: targetIMUserID, messageID: messageID,
                excerpt: excerpt, reason: reason, details: details
            )
            errorMessage = nil
        } catch { errorMessage = error.localizedDescription }
    }
}

struct ContactGroupActionDialog: View {
    let groupName: String
    let dismiss: () -> Void
    let rename: () -> Void
    let delete: () -> Void

    var body: some View {
        ZStack {
            Color.black.opacity(0.28)
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture(perform: dismiss)

            VStack(alignment: .leading, spacing: 12) {
                Text(groupName)
                    .font(AppTypography.heading.weight(.bold))
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                    .lineLimit(1)

                groupActionButton(
                    title: "重命名分组",
                    systemImage: "pencil",
                    color: AppAppearance.accent,
                    destructive: false,
                    action: rename
                )
                groupActionButton(
                    title: "删除分组",
                    systemImage: "trash",
                    color: AppAppearance.danger,
                    destructive: true,
                    action: delete
                )
            }
            .padding(14)
            .frame(maxWidth: 330)
            .background(
                RemoteIMStyle.panelBackground,
                in: RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
            )
            .overlay {
                RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
            }
            .shadow(color: AppAppearance.popupShadow, radius: 18, y: 6)
            .padding(.horizontal, 28)
        }
        .accessibilityElement(children: .contain)
        .accessibilityAction(.escape, dismiss)
    }

    private func groupActionButton(
        title: String,
        systemImage: String,
        color: Color,
        destructive: Bool,
        action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            HStack(spacing: 13) {
                Image(systemName: systemImage)
                    .font(AppTypography.symbol(size: 17, weight: .semibold))
                    .foregroundStyle(color)
                    .frame(width: 30, height: 30)
                    .background(color.opacity(0.1), in: Circle())
                Text(title)
                    .font(AppTypography.body.weight(.semibold))
                    .foregroundStyle(destructive ? AppAppearance.danger : RemoteIMStyle.textPrimary)
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 14)
            .frame(height: 52)
            .background(
                RemoteIMStyle.pageBackground,
                in: RoundedRectangle(cornerRadius: 12, style: .continuous)
            )
        }
        .buttonStyle(.plain)
    }
}

struct RenameContactGroupDialog: View {
    let originalName: String
    @Binding var name: String
    let cancel: () -> Void
    let save: () -> Void
    @FocusState private var isFocused: Bool

    var body: some View {
        ZStack {
            Color.black.opacity(0.28)
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture(perform: cancel)

            VStack(alignment: .leading, spacing: 16) {
                Text("重命名分组")
                    .font(AppTypography.title.weight(.bold))
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                TextField(originalName, text: $name)
                    .focused($isFocused)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .padding(.horizontal, 14)
                    .frame(height: 48)
                    .background(
                        RemoteIMStyle.pageBackground,
                        in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                    )
                    .overlay {
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .stroke(AppAppearance.accent, lineWidth: 1.5)
                    }

                HStack(spacing: 12) {
                    dialogButton(title: "取消", primary: false, action: cancel)
                    dialogButton(title: "保存", primary: true, action: save)
                }
            }
            .padding(20)
            .frame(maxWidth: 360)
            .background(
                RemoteIMStyle.panelBackground,
                in: RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
            )
            .overlay {
                RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
            }
            .shadow(color: AppAppearance.popupShadow, radius: 18, y: 6)
            .padding(.horizontal, 24)
        }
        .onAppear {
            DispatchQueue.main.async { isFocused = true }
        }
        .accessibilityAction(.escape, cancel)
    }

    private func dialogButton(
        title: String,
        primary: Bool,
        action: @escaping () -> Void
    ) -> some View {
        Button(title, action: action)
            .buttonStyle(.plain)
            .font(AppTypography.body.weight(.semibold))
            .foregroundStyle(primary ? AppAppearance.onAccent : RemoteIMStyle.textPrimary)
            .frame(maxWidth: .infinity)
            .frame(height: 46)
            .background(
                primary ? AppAppearance.accent : RemoteIMStyle.pageBackground,
                in: RoundedRectangle(cornerRadius: 12, style: .continuous)
            )
    }
}

struct DeleteContactGroupDialog: View {
    let groupName: String
    let memberCount: Int
    let cancel: () -> Void
    let delete: () -> Void

    var body: some View {
        ZStack {
            Color.black.opacity(0.28)
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture(perform: cancel)

            VStack(alignment: .leading, spacing: 16) {
                Text("删除分组？")
                    .font(AppTypography.title.weight(.bold))
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                Text(deleteMessage)
                    .font(AppTypography.detail)
                    .foregroundStyle(RemoteIMStyle.textSecondary)

                HStack(spacing: 12) {
                    dialogButton(title: "取消", destructive: false, action: cancel)
                    dialogButton(title: "删除", destructive: true, action: delete)
                }
            }
            .padding(20)
            .frame(maxWidth: 360)
            .background(
                RemoteIMStyle.panelBackground,
                in: RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
            )
            .overlay {
                RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
            }
            .shadow(color: AppAppearance.popupShadow, radius: 18, y: 6)
            .padding(.horizontal, 24)
        }
        .accessibilityElement(children: .contain)
        .accessibilityAction(.escape, cancel)
    }

    private var deleteMessage: String {
        memberCount == 0
            ? "“\(groupName)”是空分组，删除后不影响联系人。"
            : "删除“\(groupName)”后，\(memberCount) 位联系人会回到未分组。"
    }

    private func dialogButton(
        title: String,
        destructive: Bool,
        action: @escaping () -> Void
    ) -> some View {
        Button(title, action: action)
            .buttonStyle(.plain)
            .font(AppTypography.body.weight(.semibold))
            .foregroundStyle(destructive ? AppAppearance.danger : RemoteIMStyle.textPrimary)
            .frame(maxWidth: .infinity)
            .frame(height: 46)
            .background(
                RemoteIMStyle.pageBackground,
                in: RoundedRectangle(cornerRadius: 12, style: .continuous)
            )
    }
}

struct MoveContactGroupDialog: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    let contact: RemoteIMContact
    let dismiss: () -> Void

    var body: some View {
        ZStack {
            Color.black.opacity(0.28)
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture(perform: dismiss)

            VStack(alignment: .leading, spacing: 16) {
                VStack(alignment: .leading, spacing: 5) {
                    Text("移动到分组")
                        .font(AppTypography.title.weight(.bold))
                        .foregroundStyle(RemoteIMStyle.textPrimary)
                    Text("为 \(contact.displayName) 选择一个分组")
                        .font(AppTypography.detail)
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                        .lineLimit(2)
                }

                ScrollView(showsIndicators: false) {
                    LazyVStack(spacing: 8) {
                        groupOption(
                            name: "",
                            title: contact.groupName.isEmpty ? "不在分组中" : "移出当前分组",
                            systemImage: "person"
                        )
                        ForEach(appState.chatState.contactGroups) { group in
                            groupOption(
                                name: group.name,
                                title: group.name,
                                systemImage: "folder"
                            )
                        }
                    }
                }
                .frame(height: optionListHeight)

                Button("取消", action: dismiss)
                    .buttonStyle(.plain)
                    .font(AppTypography.detail.weight(.semibold))
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                    .frame(maxWidth: .infinity)
                    .frame(height: 42)
                    .background(
                        AppAppearance.panel,
                        in: RoundedRectangle(cornerRadius: 9, style: .continuous)
                    )
            }
            .padding(20)
            .frame(maxWidth: 360)
            .background(
                RemoteIMStyle.panelBackground,
                in: RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(16), style: .continuous)
            )
            .overlay(
                RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(16), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
            )
            .shadow(color: AppAppearance.popupShadow, radius: 18, y: 6)
            .padding(.horizontal, 24)
        }
        .accessibilityElement(children: .contain)
        .accessibilityLabel("移动 \(contact.displayName) 到分组")
    }

    private var optionListHeight: CGFloat {
        let count = appState.chatState.contactGroups.count + 1
        let contentHeight = count * 46 + max(count - 1, 0) * 8
        return min(CGFloat(contentHeight), 320)
    }

    private func groupOption(
        name: String,
        title: String,
        systemImage: String
    ) -> some View {
        let isCurrent = contact.groupName == name
        return Button {
            if isCurrent {
                dismiss()
                return
            }
            if appState.setContactGroup(userID: contact.userID, groupName: name) {
                dismiss()
            } else {
                appState.errorMessage = "联系人已不存在，无法移动到分组"
                dismiss()
            }
        } label: {
            HStack(spacing: 12) {
                Image(systemName: systemImage)
                    .font(AppTypography.symbol(size: 15, weight: .semibold))
                    .foregroundStyle(isCurrent ? AppAppearance.accent : RemoteIMStyle.textSecondary)
                    .frame(width: 24)
                Text(title)
                    .font(AppTypography.detail.weight(isCurrent ? .semibold : .regular))
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                    .lineLimit(1)
                Spacer(minLength: 8)
                if isCurrent {
                    Image(systemName: "checkmark.circle.fill")
                        .font(AppTypography.symbol(size: 18))
                        .foregroundStyle(AppAppearance.accent)
                }
            }
            .padding(.horizontal, 14)
            .frame(height: 46)
            .background(
                isCurrent ? AppAppearance.accentSoft : RemoteIMStyle.pageBackground,
                in: RoundedRectangle(cornerRadius: 10, style: .continuous)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .stroke(
                        isCurrent ? AppAppearance.accent.opacity(0.45) : RemoteIMStyle.border,
                        lineWidth: 1
                    )
            )
        }
        .buttonStyle(.plain)
    }
}

struct ContactRow: View {
    let contact: RemoteIMContact
    let selected: Bool
    let presenceStatus: RemoteIMPresenceStatus
    var studioAvatar: StudioDeviceAvatar? = nil

    var body: some View {
        HStack(spacing: 12) {
            if let studioAvatar {
                studioAvatar
            } else {
                RemoteIMContactAvatar(
                    contact: contact,
                    isSelected: selected,
                    presenceStatus: presenceStatus,
                    size: 40
                )
            }

            // 列表用昵称识别人；账号与复制入口集中在资料页，避免重复占据一行。
            Text(contact.displayName)
                .font(AppTypography.body)
                .foregroundStyle(RemoteIMStyle.textPrimary)
                .lineLimit(1)
                .truncationMode(.middle)
                .frame(maxWidth: .infinity, alignment: .leading)

            VStack(alignment: .trailing, spacing: 6) {
                RemoteIMPresenceBadge(status: presenceStatus)
            }
        }
        .padding(.vertical, 10).padding(.trailing, 16)
        // Flat rows retain the selected fill and presence state, without per-person boxes.
        .background(selected ? AppAppearance.accentSoft : RemoteIMStyle.panelBackground)
        .overlay(alignment: .bottom) {
            Rectangle().fill(RemoteIMStyle.border.opacity(0.65))
                .frame(height: 0.5).padding(.leading, 52)
        }
    }
}

private struct EmptyContacts: View {
    var body: some View {
        VStack(spacing: 12) {
            Image(systemName: "person.2")
                .font(AppTypography.symbol(size: 28))
                .foregroundStyle(AppAppearance.secondary)
            Text("暂无联系人")
                .font(AppTypography.body.weight(.bold))
                .foregroundStyle(RemoteIMStyle.textPrimary)
            Text("添加好友账号后即可开始聊天。")
                .font(AppTypography.detail)
                .foregroundStyle(RemoteIMStyle.textSecondary)
        }
        .frame(maxWidth: .infinity)
    }
}

// A friend sees only the label deliberately shared with them. Only the owner
// receives the target device and session list, never the other account.
private struct SharedSessionView: View {
    let channel: SessionSharing
    let peer: String
    let name: String
    @Environment(\.dismiss) private var dismiss
    @State private var available: [RelayGrant] = []
    @State private var shared: [RelayGrant] = []
    @State private var targets: [AIRemoteSession] = []
    @State private var selected: AIRemoteSession?
    @State private var recipient: RelayGrant?
    @State private var alias = ""
    @State private var message = ""
    @State private var status = ""
    @State private var busy = false

    var body: some View {
        List {
            Section("好友共享给我") {
                if available.isEmpty { Text("暂无可用会话").foregroundStyle(.secondary) }
                ForEach(available) { grant in
                    Button(grant.label) { recipient = grant; message = "" }
                }
            }
            Section("我共享给好友") {
                ForEach(shared) { grant in
                    HStack {
                        Text(grant.label)
                        Spacer()
                        Button("撤销", role:.destructive) {
                            perform("已撤销。已开始的任务不会自动停止。") {
                                try await channel.revoke(peer:peer,grant:grant)
                            }
                        }
                    }
                }
                if shared.isEmpty { Text("尚未授权").foregroundStyle(.secondary) }
            }
            Section {
                ForEach(targets) { target in
                    Button {
                        alias = ""
                        selected = target
                    } label: {
                        VStack(alignment:.leading) {
                            Text(target.displayTitle)
                            Text(target.deviceName).font(.caption).foregroundStyle(.secondary)
                        }
                    }
                }
                if targets.isEmpty { Text("暂无在线的其他设备会话").foregroundStyle(.secondary) }
            } header: { Text("选择要共享的会话") } footer: {
                Text("授权后请保持本机在线。好友只能发送文字并收到该轮文字回复。")
            }
            if !status.isEmpty { Text(status).font(.callout) }
        }
        .disabled(busy)
        .navigationTitle("共享会话")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar { Button("完成") { dismiss() } }
        .task { await refresh() }
        .refreshable { await refresh() }
        .alert("授权给" + name, isPresented: Binding(get:{selected != nil},set:{if !$0 { selected=nil }}),
               presenting:selected) { room in
            TextField("好友可见的别名",text:$alias)
            Button("授权 15 分钟") {
                let label = alias.trimmingCharacters(in:.whitespacesAndNewlines)
                guard !label.isEmpty else { status = "请先填写会话别名"; return }
                perform("已授权 15 分钟") { try await channel.grant(peer:peer,target:room,label:label) }
            }
            Button("取消",role:.cancel) {}
        } message: { room in Text("允许好友向“" + room.displayTitle + "”发送文字并获得本轮回复。请只共享可信会话。") }
        .alert("发送文字", isPresented: Binding(get:{recipient != nil},set:{if !$0 { recipient=nil }}),
               presenting:recipient) { grant in
            TextField("输入消息",text:$message)
            Button("发送") {
                let text = message.trimmingCharacters(in:.whitespacesAndNewlines)
                guard !text.isEmpty else { status = "请先输入消息"; return }
                perform("已提交，回执和结果将在私聊中显示。") { try await channel.send(peer:peer,grant:grant,text:text) }
            }
            Button("取消",role:.cancel) {}
        } message: { grant in Text("由好友设备转交给“" + grant.label + "”。") }
    }

    private func refresh() async {
        do {
            let page = try await channel.grants(peer:peer)
            available = page.grants ?? []
            shared = page.mine ?? []
            targets = try await channel.targets()
        } catch {
            targets = []
            status = "暂时无法刷新授权，请检查连接。"
        }
    }
    private func perform(_ success: String, _ work: @escaping @MainActor () async throws -> Void) {
        guard !busy else { return }
        busy = true
        Task { @MainActor in
            defer { busy = false }
            do {
                try await work()
                status = success
                await refresh()
            } catch { status = "尚未确认，请先核对原请求，避免重复发送。" }
        }
    }
}
