// 文件作用：用本机测试账号验证 iOS 扫码登录与会话替换的真实界面。
import XCTest
import AVFoundation
import CryptoKit

final class DesktopLoginUITests: XCTestCase {
    #if targetEnvironment(simulator)
    // This test runs concurrently on an owned iPhone and iPad simulator.
    // The fixture sends one direct and one group message. Only the apps'
    // real read actions are allowed to move the service's read cursors.
    @MainActor func testNativeChatTwoInstallationsShareReadProgress() async throws {
        continueAfterFailure = false
        guard let role = ProcessInfo.processInfo.environment["MAICHAT_TEST_PAIR_ROLE"],
              ["iphone", "ipad"].contains(role) else { throw XCTSkip("需要双端回环服务") }
        let origin = "http://127.0.0.1:18190/test/"
        struct State: Decodable {
            let started: Bool
            let group_id: String?
            let delivered, direct, group, pictures, mediaRead: Int?
        }
        func step(_ action: String) async throws -> State {
            var request = URLRequest(url: URL(string: origin + "chat-pair/" + action)!)
            request.httpMethod = "POST"
            let (data, response) = try await URLSession.shared.data(for: request)
            XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
            return try JSONDecoder().decode(State.self, from: data)
        }
        func waitForState(_ condition: (State) -> Bool) async throws -> State {
            let deadline = ContinuousClock.now + .seconds(50)
            var state = try await step("status")
            while !condition(state) && ContinuousClock.now < deadline {
                try await Task.sleep(for: .milliseconds(400))
                state = try await step("status")
            }
            XCTAssertTrue(condition(state), "对端尚未完成预期操作")
            return state
        }
        let (certificate, _) = try await URLSession.shared.data(from: URL(string: origin + "cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_IM_TRANSPORT"] = "maiim"
        app.launchEnvironment["MAICHAT_TEST_CHAT_PAIR"] = "1"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchArguments = ["-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["消息"].waitForExistence(timeout: 30))
        if app.buttons["稍后"].waitForExistence(timeout: 2) { app.buttons["稍后"].tap() }
        _ = try await step(role + "-ready")
        let state = try await waitForState { $0.started }
        let direct = app.buttons["im-conversation-sync-ui-viewer"]
        let group = app.buttons["im-group-conversation-" + (try XCTUnwrap(state.group_id))]
        func check(_ row: XCUIElement, unread: Bool) async {
            let ready = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
                row.exists && row.label.contains("1 条未读消息") == unread
            }, object: nil)
            let result = await XCTWaiter.fulfillment(of: [ready], timeout: 25)
            XCTAssertEqual(result, .completed, "期望未读 \(unread)，实际 \(row.exists ? row.label : "无会话")")
        }
        func capture(_ label: String) {
            let proof = XCTAttachment(screenshot: app.screenshot())
            proof.name = role + "-" + label
            proof.lifetime = .keepAlways
            add(proof)
        }
        await check(direct, unread: true)
        await check(group, unread: true)
        capture("both-unread")
        _ = try await step(role + "-delivered")
        _ = try await waitForState { $0.delivered == 2 }
        if role == "iphone" {
            direct.tap()
            XCTAssertTrue(app.buttons["返回会话列表"].waitForExistence(timeout: 10))
            _ = try await waitForState { $0.direct == 1 && $0.group == 0 }
            app.buttons["返回会话列表"].tap()
        }
        await check(direct, unread: false)
        await check(group, unread: true)
        capture("group-unread")
        if role == "ipad" {
            group.tap()
            XCTAssertTrue(app.buttons["返回会话列表"].waitForExistence(timeout: 10))
            _ = try await waitForState { $0.direct == 1 && $0.group == 1 }
            app.buttons["返回会话列表"].tap()
        }
        await check(group, unread: false)
        await check(direct, unread: false)
        capture("both-read")
        _ = try await step(role + "-read")
        for row in [direct, group] {
            let redacted = XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "label CONTAINS %@", "消息已撤回"), object: row)
            let result = await XCTWaiter.fulfillment(of: [redacted], timeout: 25)
            XCTAssertEqual(result, .completed, "撤回后的会话预览 \(row.label)")
            XCTAssertFalse(row.label.contains("条未读消息"))
        }
        capture("both-recalled")
        app.buttons["好友列表"].tap()
        let peer = app.buttons["friend-profile-sync-ui-viewer"]
        for (index, status) in ["在线", "离线", "在线"].enumerated() {
            let changed = XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "label CONTAINS %@", status), object: peer)
            let result = await XCTWaiter.fulfillment(of: [changed], timeout: 18)
            XCTAssertEqual(result, .completed, "好友状态 \(status)，实际 \(peer.exists ? peer.label : "无好友")")
            capture("presence-\(index)")
            if index < 2 { _ = try await step(role + (index == 0 ? "-online" : "-offline")) }
        }
        // Sample the visible row at one pixel per point. Count enough solid
        // pixels to exclude the small green presence indicator and badges.
        func avatarVisible(red: Bool) -> Bool {
            let row = peer.screenshot().image
            let width = Int(row.size.width), height = Int(row.size.height)
            guard let image = row.cgImage, width > 0, height > 0,
                  let canvas = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8,
                      bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue),
                  let pixels = canvas.data?.assumingMemoryBound(to: UInt8.self) else { return false }
            canvas.draw(image, in: CGRect(origin: .zero, size: row.size))
            var count = 0
            for p in stride(from: 0, to: width * height * 4, by: 4) {
                if pixels[p + (red ? 0 : 1)] > 220 && pixels[p + (red ? 1 : 0)] < 45 && pixels[p + 2] < 45 {
                    count += 1
                }
            }
            return count > 500
        }
        for first in [true, false] {
            _ = try await step(role + (first ? "-restored" : "-avatar"))
            let end = ContinuousClock.now + .seconds(24)
            while !avatarVisible(red: first), ContinuousClock.now < end {
                try await Task.sleep(for: .milliseconds(600))
            }
            capture(first ? "avatar-first" : "avatar-replaced")
            XCTAssertTrue(avatarVisible(red: first), "联系人列表应在不切页的情况下更新头像")
        }
        // Both devices must commit the group image before either one opens it.
        // A single read then clears the other device's unread badge as well.
        app.buttons["消息"].tap()
        XCTAssertTrue(group.waitForExistence(timeout: 10))
        _ = try await step(role + "-media")
        await check(group, unread: true)
        await check(direct, unread: false)
        _ = try await step(role + "-picture")
        _ = try await waitForState { $0.pictures == 2 }
        if role == "ipad" {
            _ = try await waitForState { $0.mediaRead == 1 }
            await check(group, unread: false)
        }
        group.tap()
        let photo = app.buttons["remote-im-message-image"]
        XCTAssertTrue(photo.firstMatch.waitForExistence(timeout: 15))
        XCTAssertEqual(app.buttons.matching(identifier: "remote-im-message-image").count, 1)
        XCTAssertFalse(app.staticTexts["图片无法显示"].exists)
        _ = try await waitForState { $0.mediaRead == 1 }
        capture("group-image")
        _ = try await step(role + "-visible")
        XCTAssertTrue(photo.firstMatch.waitForNonExistence(timeout: 25))
        app.buttons["返回会话列表"].tap()
        let recalled = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label CONTAINS %@", "消息已撤回"), object: group)
        let result = await XCTWaiter.fulfillment(of: [recalled], timeout: 15)
        XCTAssertEqual(result, .completed, "群图片撤回后不应残留原说明")
        await check(group, unread: false)
        group.tap()
        XCTAssertTrue(app.buttons["返回会话列表"].waitForExistence(timeout: 10))
        XCTAssertFalse(photo.firstMatch.exists)
        capture("group-image-recalled")
    }

    // The paired Electron process owns its QR, sessions and model stream.
    // XCTest only drives the iOS application. It never writes a delivery.
    @MainActor func testPairedStudioOpensTheRequestedSession() async throws {
        continueAfterFailure = false
        guard let port = ProcessInfo.processInfo.environment["MAICHAT_STUDIO_PAIR_PORT"],
              let number = UInt16(port), number > 0 else { throw XCTSkip("需要隔离的 MaiStudio 工作站") }
        struct Station: Decodable {
            let request, device, marker: String
            let ready: Bool
        }
        func station() async throws -> Station {
            let url = URL(string: "http://127.0.0.1:\(number)/__test/paired-studio")!
            let (data, response) = try await URLSession.shared.data(from: url)
            XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
            return try JSONDecoder().decode(Station.self, from: data)
        }
        let desktop = try await station()
        XCTAssertNotNil(UUID(uuidString: desktop.request))
        XCTAssertFalse(desktop.marker.isEmpty)
        let app = XCUIApplication()
        app.launchArguments = ["--studio-loopback-ui-test", "--studio-maiim-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "studio-mock"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = port
        app.launchEnvironment["MAICHAT_LOCAL_UI_DESKTOP_QR"] = "maichat://auth/studio?request_id=" + desktop.request
        app.launch()
        defer { app.terminate() }
        func tap(_ name: String) {
            let element = app.descendants(matching: .any)[name].firstMatch
            XCTAssertTrue(element.waitForExistence(timeout: 15))
            element.tap()
        }
        tap("模拟识别二维码")
        tap("desktop-login-approve")
        XCTAssertTrue(app.staticTexts["已允许电脑登录"].waitForExistence(timeout: 10))
        let deadline = ContinuousClock.now + .seconds(45)
        var status = try await station()
        while !status.ready && ContinuousClock.now < deadline {
            try await Task.sleep(for: .milliseconds(400))
            status = try await station()
        }
        XCTAssertTrue(status.ready)
        XCTAssertEqual(status.device, desktop.device)
        tap("返回消息")
        tap("studio-friend-" + desktop.device)
        let rows = app.descendants(matching: .any).matching(NSPredicate(
            format: "identifier BEGINSWITH %@", "studio-session-"))
        let target = rows.matching(NSPredicate(format: "label CONTAINS %@", "收件测试")).firstMatch
        XCTAssertTrue(target.waitForExistence(timeout: 20))
        XCTAssertTrue(rows.matching(NSPredicate(format: "label CONTAINS %@", "前台会话")).firstMatch.exists)
        target.tap()
        tap("studio-input")
        app.descendants(matching: .any)["studio-input"].firstMatch.typeText("paired-" + desktop.marker + "\n")
        func reply(_ label: String) -> XCUIElement {
            app.descendants(matching: .any).matching(NSPredicate(
                format: "label CONTAINS %@", label + desktop.marker)).firstMatch
        }
        XCTAssertTrue(reply("reply-").waitForExistence(timeout: 35))
        tap("展开更多功能")
        tap("联调文件")
        tap("studio-send")
        XCTAssertTrue(reply("file-ok-").waitForExistence(timeout: 35))
        let proof = XCTAttachment(screenshot: app.screenshot())
        proof.name = "paired-studio-text-and-file"
        proof.lifetime = .keepAlways
        add(proof)
    }
    #endif

    // A signed-in owner can reopen answers without sending an input and
    // withdraw exactly the source shown on the workstation directory.
    @MainActor func testStudioPublicRepliesAndRevoke() async throws {
        continueAfterFailure = false
        guard let port = ProcessInfo.processInfo.environment["MAICHAT_STUDIO_TEST_PORT"],
              UInt16(port) != nil else { throw XCTSkip("需要独立回环服务") }
        let origin = "http://127.0.0.1:" + port
        func call(_ path: String, _ body: [String:Any]?, _ bearer: String = "") async throws -> [String:Any] {
            var request = URLRequest(url: URL(string:origin + path)!)
            request.httpMethod = body == nil ? "GET" : "POST"
            if let body {
                request.setValue("application/json",forHTTPHeaderField:"Content-Type")
                request.httpBody = try JSONSerialization.data(withJSONObject:body)
            }
            if !bearer.isEmpty { request.setValue("Bearer " + bearer,forHTTPHeaderField:"Authorization") }
            let (data,response) = try await URLSession.shared.data(for:request)
            XCTAssertEqual((response as? HTTPURLResponse)?.statusCode,200)
            return try XCTUnwrap(JSONSerialization.jsonObject(with:data) as? [String:Any])
        }
        func encode(_ data: Data) -> String {
            data.base64EncodedString().replacingOccurrences(of:"+",with:"-")
                .replacingOccurrences(of:"/",with:"_").replacingOccurrences(of:"=",with:"")
        }
        let phone = try await call("/__test/phone",[:])
        guard phone["mock"] as? Bool == true else { return XCTFail("需要模拟账号") }
        let owner = try XCTUnwrap(phone["access_token"] as? String)
        let device = UUID().uuidString, base = "/v1/auth/studio/"
        let proof = Data((0..<32).map { _ in UInt8.random(in:0...255) })
        let start = try await call(base+"request",["app_id":"maistudio","device_id":device,
            "platform":"mac","device_name":"Studio Mac","code_challenge":encode(Data(SHA256.hash(data:proof))),
            "maiim_version":1,"keep_login":true])
        let id = try XCTUnwrap(start["request_id"] as? String)
        _ = try await call(base+"request/"+id,nil,owner)
        _ = try await call(base+"approve",["request_id":id,"display_code":try XCTUnwrap(start["display_code"] as? String),
            "maiim_version":1],owner)
        let claim = try await call(base+"claim",["app_id":"maistudio","device_id":device,
            "request_id":id,"verifier":encode(proof)])
        let im = try XCTUnwrap(claim["im"] as? [String:Any])
        let short = try XCTUnwrap(im["token"] as? String)
        let text = "电脑端公开回复已同步"
        let frame: [String:Any] = ["ns":"maistudio.session","v":1,"kind":"result","id":UUID().uuidString,
            "from":["device":device,"session":"fixture"],"to":["device":"owner","session":"inbox"],
            "replyTo":"desktop-"+UUID().uuidString.lowercased(),"text":text]
        for _ in 0..<2 { _ = try await call(base+"maiim/send",["frame":frame],short) }
        let app = XCUIApplication()
        app.launchArguments = ["--studio-loopback-ui-test","--studio-maiim-test","--studio-resume"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"]="studio-mock"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"]=port
        func tap(_ name: String) {
            let node = app.descendants(matching:.any)[name].firstMatch
            XCTAssertTrue(node.waitForExistence(timeout:12))
            node.tap()
        }
        app.launch()
        defer { app.terminate() }
        func captureDirectory(_ name: String) {
            let row = app.buttons["studio-session-fixture"]
            XCTAssertTrue(row.waitForExistence(timeout:10))
            let image = XCTAttachment(screenshot:app.screenshot())
            image.name=name;image.lifetime = .keepAlways;add(image)
        }
        tap("studio-friend-"+device)
        captureDirectory("studio-public-unread")
        tap("studio-session-fixture")
        let matches=app.descendants(matching:.any).matching(NSPredicate(format:"label CONTAINS %@",text))
        XCTAssertTrue(matches.firstMatch.waitForExistence(timeout:10))
        let shot=XCTAttachment(screenshot:app.screenshot())
        shot.name="studio-public-reply";shot.lifetime = .keepAlways;add(shot)
        app.terminate()
        app.launch()
        tap("studio-friend-"+device)
        captureDirectory("studio-public-after-relaunch")
        tap("退出这台电脑的 MaiStudio")
        tap("取消")
        tap("退出这台电脑的 MaiStudio")
        tap("退出登录")
        for _ in 0..<20 {
            let result = try await call(base+"logins",nil,owner)
            let logins = try XCTUnwrap(result["logins"] as? [[String:Any]])
            if !logins.contains(where: { $0["device_id"] as? String == device }) { return }
            try await Task.sleep(for:.milliseconds(200))
        }
        XCTFail("原工作站授权没有撤销")
    }

    // The test process acts only as the other end of the wire. The app
    // approves, polls, uploads and ACKs via the production Swift/SDK bridge.
    @MainActor func testStudioMaiIMDelivery() async throws {
        continueAfterFailure = false
        guard let port = ProcessInfo.processInfo.environment["MAICHAT_STUDIO_TEST_PORT"],
              UInt16(port) != nil else { throw XCTSkip("需要本机 Studio 服务") }
        let base = "http://127.0.0.1:" + port + "/v1/auth/studio/"
        let device = UUID().uuidString
        var token = ""
        func post(_ path: String, _ body: [String:Any]) async throws -> [String:Any] {
            var request = URLRequest(url: URL(string:base+path)!)
            request.httpMethod = "POST"
            request.setValue("application/json",forHTTPHeaderField:"Content-Type")
            if !token.isEmpty { request.setValue("Bearer " + token, forHTTPHeaderField:"Authorization") }
            request.httpBody = try JSONSerialization.data(withJSONObject:body)
            let (data,response) = try await URLSession.shared.data(for:request)
            XCTAssertEqual((response as? HTTPURLResponse)?.statusCode,200)
            return try XCTUnwrap(JSONSerialization.jsonObject(with:data) as? [String:Any])
        }
        func b64(_ data: Data) -> String {
            data.base64EncodedString().replacingOccurrences(of:"+",with:"-").replacingOccurrences(of:"/",with:"_").replacingOccurrences(of:"=",with:"")
        }
        let proof = Data((0..<32).map { _ in UInt8.random(in:0...255) })
        let response = try await post("request",["app_id":"maistudio","device_id":device,"platform":"windows",
            "device_name":"Owned PC","code_challenge":b64(Data(SHA256.hash(data:proof))),"maiim_version":1,"maiim_required":true])
        let id = try XCTUnwrap(response["request_id"] as? String)
        let app = XCUIApplication()
        // A one-second AAC fixture exercises the recording handoff without
        // requesting microphone permission or capturing the tester's room.
        let recording = FileManager.default.temporaryDirectory.appendingPathComponent(device + ".m4a")
        defer { try? FileManager.default.removeItem(at: recording) }
        do {
            let writer = try AVAudioFile(forWriting: recording, settings: [
                AVFormatIDKey: Int(kAudioFormatMPEG4AAC), AVSampleRateKey: 16000, AVNumberOfChannelsKey: 1
            ])
            let samples = try XCTUnwrap(AVAudioPCMBuffer(pcmFormat: writer.processingFormat, frameCapacity: 16000))
            samples.frameLength = 16000
            samples.floatChannelData?[0].update(repeating: 0, count: 16000)
            try writer.write(from: samples)
        }
        let voiceBytes = try Data(contentsOf: recording)
        app.launchEnvironment["MAICHAT_TEST_VOICE"] = voiceBytes.base64EncodedString()
        app.launchArguments = ["--studio-loopback-ui-test","--studio-maiim-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"]="studio-mock"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"]=port
        app.launchEnvironment["MAICHAT_LOCAL_UI_DESKTOP_QR"]="maichat://auth/studio?request_id="+id
        app.launch()
        defer { app.terminate() }
        func tap(_ name:String) {
            let node=app.descendants(matching:.any)[name].firstMatch
            XCTAssertTrue(node.waitForExistence(timeout:12))
            node.tap()
        }
        tap("模拟识别二维码")
        tap("desktop-login-approve")
        XCTAssertTrue(app.staticTexts["已允许电脑登录"].waitForExistence(timeout:8))
        let claim=try await post("claim",["app_id":"maistudio","device_id":device,"request_id":id,"verifier":b64(proof)])
        let im=try XCTUnwrap(claim["im"] as? [String:Any])
        XCTAssertEqual(im["transport"] as? String,"maiim")
        token=try XCTUnwrap(im["token"] as? String)
        tap("返回消息")
        tap("studio-friend-"+device)
        func read() async throws -> [String:Any] {
            for _ in 0..<40 {
                let data=try await post("maiim/poll",[:])
                if let item=(data["messages"] as? [[String:Any]])?.first {
                    _=try await post("maiim/ack",["ids":[try XCTUnwrap(item["id"] as? String)]])
                    return item
                }
                try await Task.sleep(for:.milliseconds(200))
            }
            throw NSError(domain:"Missing delivery",code:1)
        }
        func answer(_ kind:String,_ room:String,_ text:String,_ input:[String:Any]) async throws {
            let frame=try XCTUnwrap(input["frame"] as? [String:Any])
            let reply:[String:Any]=["ns":"maistudio.session","v":1,"id":UUID().uuidString,"kind":kind,
                "from":["device":device,"session":room],"to":["device":"owner","session":"inbox"],
                "text":text,"replyTo":try XCTUnwrap(frame["id"] as? String)]
            _=try await post("maiim/send",["frame":reply])
        }
        let list=try await read()
        try await answer("session","fixture","Owned room",list)
        try await answer("end","catalog","done",list)
        tap("studio-session-fixture")
        tap("studio-input")
        app.descendants(matching:.any)["studio-input"].firstMatch.typeText("owned text\n")
        let input=try await read()
        XCTAssertEqual((input["frame"] as? [String:Any])?["text"] as? String,"owned text")
        try await answer("receipt","fixture","ok",input)
        // No system command runs. Exercise both buttons over the real SDK
        // and mock owner/installation route, including desktop dismissal.
        for (button, choice) in [("允许一次","allow_once"), ("拒绝","deny"), ("","")] {
            let prompt = UUID().uuidString.lowercased()
            let deadline = Int64(Date().addingTimeInterval(600).timeIntervalSince1970*1000)
            let payload:[String:Any] = ["state":"approval","turnId":"run-1",
                "approval":["id":prompt,"command":"df -h","reason":"检查磁盘空间","expiresAt":deadline] as [String:Any]]
            let text = String(decoding:try JSONSerialization.data(withJSONObject:payload),as:UTF8.self)
            try await answer("progress","fixture",text,input)
            XCTAssertTrue(app.buttons["允许一次"].firstMatch.waitForExistence(timeout:12))
            XCTAssertTrue(app.buttons["拒绝"].firstMatch.exists)
            if button == "允许一次" {
                let shot=XCTAttachment(screenshot:app.screenshot())
                shot.name="studio-command-approval";shot.lifetime = .keepAlways;add(shot)
            }
            if !button.isEmpty {
                app.buttons[button].firstMatch.tap()
                let item = try await read()
                let result = try XCTUnwrap(item["frame"] as? [String:Any])
                XCTAssertEqual(result["kind"] as? String,"approval_decision")
                XCTAssertEqual(result["approvalId"] as? String,prompt)
                XCTAssertEqual(result["text"] as? String,choice)
                XCTAssertEqual(result["replyTo"] as? String,(input["frame"] as? [String:Any])?["id"] as? String)
            }
            try await answer("progress","fixture","{\"state\":\"running\",\"turnId\":\"run-1\",\"approvalClosed\":\"\(prompt)\"}",input)
            XCTAssertTrue(app.buttons["允许一次"].firstMatch.waitForNonExistence(timeout:12))
        }
        try await answer("result","fixture","owned-complete",input)
        XCTAssertTrue(app.descendants(matching:.any).matching(NSPredicate(format:"label CONTAINS %@", "owned-complete")).firstMatch.waitForExistence(timeout:10))
        tap("展开更多功能")
        tap("联调语音")
        let voice = try await read()
        XCTAssertEqual((voice["attachment"] as? [String:Any])?["name"] as? String, "studio-voice-1s.m4a")
        let voiceFrame = try XCTUnwrap(voice["frame"] as? [String:Any])
        XCTAssertEqual((voiceFrame["to"] as? [String:String])?["session"], "fixture")
        let voiceLink = try await post("maiim/download", ["file_id":try XCTUnwrap(voice["file_id"] as? String)])
        let signed = try XCTUnwrap(voiceLink["read_url"] as? String)
        guard signed.hasPrefix("http://127.0.0.1:"+port+"/__test/object/") else { return XCTFail("unexpected URL") }
        let (raw,_) = try await URLSession.shared.data(from:try XCTUnwrap(URL(string:signed)))
        XCTAssertEqual(raw, voiceBytes)
        try await answer("result","fixture","voice-complete",voice)
        tap("展开更多功能")
        tap("联调文件")
        tap("studio-send")
        let file=try await read()
        let link=try await post("maiim/download",["file_id":try XCTUnwrap(file["file_id"] as? String)])
        let url=try XCTUnwrap(link["read_url"] as? String)
        XCTAssertTrue(url.hasPrefix("http://127.0.0.1:"+port+"/__test/object/"))
        let (body,_)=try await URLSession.shared.data(from:URL(string:url)!)
        XCTAssertEqual(body.count,(file["attachment"] as? [String:Any])?["size"] as? Int)
        // Use a distinct object for the return path. No account bearer is sent
        // to the signed object URL and the phone's ordinary inbox opens it.
        let meta: [String:Any] = ["name":"owned-reply.txt","kind":"file","size":body.count]
        let plan = try await post("maiim/upload",["attachment":meta])
        let putURL = try XCTUnwrap(plan["upload_url"] as? String)
        guard putURL.hasPrefix("http://127.0.0.1:"+port+"/__test/object/") else { return XCTFail("invalid fixture URL") }
        var put = URLRequest(url:try XCTUnwrap(URL(string:putURL)))
        put.httpMethod = "PUT"
        put.allHTTPHeaderFields = plan["upload_headers"] as? [String:String]
        let (_,up) = try await URLSession.shared.upload(for:put,from:body)
        XCTAssertEqual((up as? HTTPURLResponse)?.statusCode,200)
        let request = try XCTUnwrap(file["frame"] as? [String:Any])
        let reply:[String:Any] = ["ns":"maistudio.session","v":1,"kind":"attachment","id":UUID().uuidString,
            "text":"owned return","replyTo":try XCTUnwrap(request["id"] as? String),
            "to":["device":"owner","session":"inbox"],"from":["device":device,"session":"fixture"]]
        _ = try await post("maiim/send",["frame":reply,"file_id":try XCTUnwrap(plan["file_id"] as? String),"attachment":meta])
        XCTAssertTrue(app.descendants(matching:.any).matching(NSPredicate(format:"label CONTAINS %@", "owned-reply.txt")).firstMatch.waitForExistence(timeout:12))
        // A separate Mac login sends to the same Windows room. The phone
        // never created its request, but must show both input and response.
        var siblingRequest = URLRequest(url: URL(string:"http://127.0.0.1:"+port+"/__test/sibling")!)
        siblingRequest.httpMethod = "POST"
        let (siblingData, _) = try await URLSession.shared.data(for:siblingRequest)
        let sibling = try XCTUnwrap(JSONSerialization.jsonObject(with:siblingData) as? [String:Any])
        let workstationToken = token
        token = try XCTUnwrap(sibling["access_token"] as? String)
        let original: [String:Any] = ["ns":"maistudio.session","v":1,"kind":"input","id":UUID().uuidString,
            "text":"sibling request","from":["device":"owner","session":"inbox"],
            "to":["device":device,"session":"fixture"]]
        _ = try await post("maiim/send",["frame":original,"target_grant":try XCTUnwrap(im["grant_id"] as? String)])
        token = workstationToken
        let delivered = try await read()
        XCTAssertNil(delivered["projection"])
        XCTAssertEqual((delivered["frame"] as? [String:Any])?["id"] as? String,original["id"] as? String)
        try await answer("result","fixture","sibling response",delivered)
        for expected in ["sibling request","sibling response"] {
            let matches=app.descendants(matching:.any).matching(NSPredicate(format:"label CONTAINS %@",expected))
            XCTAssertTrue(matches.firstMatch.waitForExistence(timeout:10))
        }
        let evidence=XCTAttachment(screenshot:app.screenshot())
        evidence.name="studio-native-chat";evidence.lifetime = .keepAlways;add(evidence)
    }

    // 用临时验证值驱动真正的扫码和确认页，测试进程只连接本机模拟服务。
    @MainActor func testStudioLoopbackScanner() async throws {
        continueAfterFailure = false
        guard let port = ProcessInfo.processInfo.environment["MAICHAT_STUDIO_TEST_PORT"],
              UInt16(port) != nil else { throw XCTSkip("需要本机 Studio 服务") }
        func b64(_ data: Data) -> String {
            data.base64EncodedString().replacingOccurrences(of: "+", with: "-")
                .replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "=", with: "")
        }
        func post(_ path: String, _ body: [String: String]) async throws -> [String: Any] {
            var r = URLRequest(url: URL(string: "http://127.0.0.1:\(port)/v1/auth/studio/" + path)!)
            r.httpMethod = "POST"
            r.setValue("application/json", forHTTPHeaderField: "Content-Type")
            r.httpBody = try JSONEncoder().encode(body)
            let (data, _) = try await URLSession.shared.data(for: r)
            return try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        }
        for approve in [false, true] {
            let bytes = Data((0..<32).map { _ in UInt8.random(in: 0...255) })
            let base = ["app_id":"maistudio", "device_id":UUID().uuidString]
            let platform = approve ? "mac" : "windows"
            let name = approve ? "MacBook Pro" : "Office PC"
            let r = try await post("request", base.merging(["platform":platform, "device_name":name,
                "code_challenge":b64(Data(SHA256.hash(data: bytes)))]) { _, b in b })
            let id = try XCTUnwrap(r["request_id"] as? String)
            let app = XCUIApplication()
            app.launchArguments = ["--studio-loopback-ui-test"]
            app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "studio-mock"
            app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = port
            app.launchEnvironment["MAICHAT_LOCAL_UI_DESKTOP_QR"] = "maichat://auth/studio?request_id=" + id
            app.launch()
            let scan = app.buttons["模拟识别二维码"]
            guard scan.waitForExistence(timeout: 15) else { XCTFail("scanner unavailable"); return }
            scan.tap()
            let code = app.staticTexts["desktop-login-code"]
            guard code.waitForExistence(timeout: 10) else { XCTFail("code unavailable"); return }
            XCTAssertTrue(code.label == r["display_code"] as? String)
            XCTAssertFalse(app.staticTexts["确认登录 MaiStudio"].exists)
            XCTAssertTrue(app.staticTexts[approve ? "MacBook Pro · Mac" : "Office PC · Windows"].exists)
            XCTAssertTrue(app.staticTexts["允许收发会话消息 1 小时"].exists)
            XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "请与电脑核对")).firstMatch.exists)
            let shot = XCTAttachment(screenshot: app.screenshot())
            shot.name = "studio-approval-" + platform
            shot.lifetime = .keepAlways
            add(shot)
            app.buttons[approve ? "desktop-login-approve" : "desktop-login-deny"].tap()
            XCTAssertTrue(app.staticTexts[approve ? "已允许电脑登录" : "已取消本次登录"].waitForExistence(timeout: 8))
            let claim = try await post("claim", base.merging(["request_id":id,"verifier":b64(bytes)]) { _, b in b })
            if approve {
                XCTAssertTrue((claim["im"] as? [String: Any])?["mock"] as? Bool == true)
                app.buttons["返回消息"].tap()
                @MainActor func tap(_ id: String) throws {
                    let item = app.descendants(matching: .any)[id].firstMatch
                    guard item.waitForExistence(timeout: 8) else {
                        throw NSError(domain: "Missing Studio control", code: 1)
                    }
                    item.tap()
                }
                @MainActor func shot(_ name: String) {
                    let capture = XCTAttachment(screenshot: app.screenshot())
                    capture.name = name
                    capture.lifetime = .keepAlways
                    add(capture)
                }
                @MainActor func has(_ label: String) -> Bool {
                    app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", label))
                        .firstMatch.waitForExistence(timeout: 6)
                }
                let dev = "studio-friend-" + (base["device_id"] ?? "")
                XCTAssertTrue(has("小麦 · MacBook Pro"))
                XCTAssertTrue(has("小麦 · Windows 工作站"))
                XCTAssertFalse(app.buttons["studio-devices"].exists)
                XCTAssertTrue(has("小麦 · Mac mini"))
                XCTAssertTrue(has("小麦 · Windows 笔记本"))
                shot("studio-friends")
                try tap(dev)
                XCTAssertTrue(has("产品设计"))
                XCTAssertTrue(has("小麦 · MacBook Pro"))
                for key in ["daily", "design", "fixture", "launch", "mobile", "other"] {
                    XCTAssertTrue(app.buttons["studio-session-" + key].exists)
                }
                shot("studio-sessions")
                try tap("studio-session-fixture")
                let input = app.descendants(matching: .any)["studio-input"].firstMatch
                try tap("studio-input")
                input.typeText("Prepare a summary\n")
                XCTAssertTrue(has("已收到"))
                shot("studio-chat")
                app.buttons["展开更多功能"].tap()
                try tap("联调文件")
                try tap("studio-send")
                XCTAssertTrue(has("附件已处理"))
                XCTAssertTrue(has("联调.txt"))
                shot("studio-files")
                try tap("studio-input")
                input.typeText("Draft A")
                app.buttons["返回会话列表"].tap()
                try tap("studio-session-other")
                try tap("studio-input")
                XCTAssertFalse((input.value as? String ?? "").contains("Draft A"))
                input.typeText("Draft B")
                app.terminate()
                app.launchArguments.append("--studio-resume")
                app.launch()
                try tap("studio-friend-second-pc")
                XCTAssertTrue(has("另一台的设计"))
                try tap("studio-session-fixture")
                XCTAssertTrue(input.waitForExistence(timeout: 6))
                XCTAssertFalse((input.value as? String ?? "").contains("Draft A"))
                XCTAssertFalse(app.staticTexts["联调.txt"].exists)
                app.buttons["返回会话列表"].tap()
                app.navigationBars.buttons.firstMatch.tap()
                try tap(dev)
                try tap("studio-session-fixture")
                XCTAssertTrue(has("附件已处理"))
                XCTAssertTrue(has("联调.txt"))
                XCTAssertEqual(input.value as? String, "Draft A")
                shot("studio-restored")
                let document = app.descendants(matching: .any)
                    .matching(NSPredicate(format: "label CONTAINS %@", "联调.txt")).firstMatch
                document.tap()
                let close = app.buttons["document-file-preview-close"]
                XCTAssertTrue(close.waitForExistence(timeout: 8))
                XCTAssertTrue(app.buttons["分享文件"].exists)
                // Quick Look paints the document after the navigation buttons become available.
                try await Task.sleep(nanoseconds: 2_000_000_000)
                shot("studio-preview")
                close.tap()
                XCTAssertTrue(input.waitForExistence(timeout: 6))
                app.buttons["返回会话列表"].tap()
                try tap("studio-session-other")
                XCTAssertTrue(input.waitForExistence(timeout: 6))
                XCTAssertEqual(input.value as? String, "Draft B")
                XCTAssertFalse(app.staticTexts["联调.txt"].exists)
            } else { XCTAssertEqual(claim["status"] as? String, "denied") }
            app.terminate()
        }
    }

    private struct LocalDesktopRequest: Decodable {
        let qrUri: String
    }

    func testPrivacyAndDeletionEntries() throws {
        let environment = ProcessInfo.processInfo.environment
        guard let phone = environment["MAICHAT_LOCAL_UI_PHONE"],
              let password = environment["MAICHAT_LOCAL_UI_PASSWORD"] else {
            throw XCTSkip("需要本机测试账号")
        }
        let app = launchAccountApp(phone: phone, password: password)
        XCTAssertTrue(app.buttons["我的"].waitForExistence(timeout: 30))
        if app.buttons["稍后"].exists { app.buttons["稍后"].tap() }
        tapMeTab(in: app)
        let settings = app.buttons["my-account-entry"]
        if !settings.waitForExistence(timeout: 2) {
            app.coordinate(withNormalizedOffset: CGVector(dx: 0.85, dy: 0.955)).tap()
        }
        XCTAssertTrue(settings.waitForExistence(timeout: 10))
        settings.tap()
        dismissLocalIMError(in: app)
        let deletion = app.buttons["account-deletion-entry"]
        if !deletion.isHittable { app.swipeUp() }
        XCTAssertTrue(deletion.waitForExistence(timeout: 10))
        deletion.tap()
        XCTAssertTrue(app.textFields["account-deletion-confirm-id"]
            .waitForExistence(timeout: 10))
        XCTAssertTrue(app.buttons["account-deletion-submit"].exists)
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "account-deletion-confirmation"
        screenshot.lifetime = .keepAlways
        add(screenshot)
    }

    func testLocalAccountDeletionShowsReceipt() throws {
        let environment = ProcessInfo.processInfo.environment
        guard let phone = environment["MAICHAT_LOCAL_UI_PHONE"],
              let password = environment["MAICHAT_LOCAL_UI_PASSWORD"] else {
            throw XCTSkip("需要本机测试账号")
        }
        let app = launchAccountApp(phone: phone, password: password)
        XCTAssertTrue(app.buttons["我的"].waitForExistence(timeout: 30))
        if app.buttons["稍后"].exists { app.buttons["稍后"].tap() }
        tapMeTab(in: app)
        let settings = app.buttons["my-account-entry"]
        if !settings.waitForExistence(timeout: 2) {
            app.coordinate(withNormalizedOffset: CGVector(dx: 0.85, dy: 0.955)).tap()
        }
        XCTAssertTrue(settings.waitForExistence(timeout: 10))
        settings.tap()
        dismissLocalIMError(in: app)
        let deletion = app.buttons["account-deletion-entry"]
        if !deletion.isHittable { app.swipeUp() }
        XCTAssertTrue(deletion.waitForExistence(timeout: 10))
        deletion.tap()
        let accountID = app.staticTexts["account-deletion-current-id"].label
        XCTAssertFalse(accountID.isEmpty)
        let idField = app.textFields["account-deletion-confirm-id"]
        idField.tap()
        idField.typeText(accountID)
        app.swipeDown()
        let passwordField = app.secureTextFields["输入登录密码"]
        XCTAssertTrue(passwordField.waitForExistence(timeout: 10))
        passwordField.tap()
        passwordField.typeText(password + "\n")
        let submit = app.buttons["account-deletion-submit"]
        for _ in 0..<3 where !submit.exists {
            app.collectionViews.firstMatch.swipeUp()
        }
        XCTAssertTrue(submit.waitForExistence(timeout: 5))
        submit.tap()
        XCTAssertTrue(app.buttons["确认提交"].waitForExistence(timeout: 5))
        app.buttons["确认提交"].tap()
        XCTAssertTrue(app.staticTexts["注销申请已提交"].waitForExistence(timeout: 20))
        XCTAssertTrue(app.staticTexts["查询进度"].exists || app.buttons["查询进度"].exists)
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "account-deletion-receipt"
        screenshot.lifetime = .keepAlways
        add(screenshot)
    }

    @MainActor func testDesktopLoginScannerEntry() async throws {
        let (phone, password) = try await localAccount()
        let app = launchAccountApp(phone: phone, password: password)
        let me = app.buttons["我的"]
        XCTAssertTrue(me.waitForExistence(timeout: 30))
        dismissLocalIMError(in: app)
        openDesktopScanner(in: app)
        XCTAssertTrue(app.staticTexts["扫描好友二维码或电脑登录二维码"]
            .waitForExistence(timeout: 10))
        let scannerScreenshot = XCTAttachment(screenshot: app.screenshot())
        scannerScreenshot.name = "desktop-login-scanner"
        scannerScreenshot.lifetime = .keepAlways
        add(scannerScreenshot)
        app.buttons["关闭"].tap()
        XCTAssertTrue(app.buttons["im-message-actions"].waitForExistence(timeout: 5))
        tapMeTab(in: app)
        let settings = app.buttons["my-account-entry"]
        XCTAssertTrue(settings.waitForExistence(timeout: 5))
        settings.tap()
        XCTAssertFalse(app.buttons["desktop-login-entry"].exists)
        XCTAssertFalse(app.staticTexts["扫码登录电脑"].exists)
        let settingsScreenshot = XCTAttachment(screenshot: app.screenshot())
        settingsScreenshot.name = "desktop-login-removed-from-settings"
        settingsScreenshot.lifetime = .keepAlways
        add(settingsScreenshot)
    }

    @MainActor func testDesktopLoginConfirmationAndCancel() async throws {
        let (phone, password) = try await localAccount()
        let qr = try await makeDesktopRequest(platform: "mac")
        let app = launchAccountApp(phone: phone, password: password, qr: qr)
        let me = app.buttons["我的"]
        XCTAssertTrue(me.waitForExistence(timeout: 30))
        dismissLocalIMError(in: app)
        openDesktopScanner(in: app)
        let simulatedScan = app.buttons["模拟识别二维码"]
        XCTAssertTrue(simulatedScan.waitForExistence(timeout: 5))
        simulatedScan.tap()
        XCTAssertTrue(app.staticTexts["desktop-login-code"].waitForExistence(timeout: 15))
        let confirmation = XCTAttachment(screenshot: app.screenshot())
        confirmation.name = "desktop-login-confirmation"
        confirmation.lifetime = .keepAlways
        add(confirmation)
        XCUIDevice.shared.orientation = .landscapeLeft
        defer { XCUIDevice.shared.orientation = .portrait }
        XCTAssertTrue(app.staticTexts["desktop-login-code"].waitForExistence(timeout: 10))
        let landscapeDeadline = Date().addingTimeInterval(5)
        while app.frame.width < app.frame.height && Date() < landscapeDeadline {
            try await Task.sleep(for: .milliseconds(100))
        }
        XCTAssertGreaterThan(app.frame.width, app.frame.height)
        try await Task.sleep(for: .seconds(1))
        XCTAssertTrue(app.staticTexts["desktop-login-code"].isHittable)
        XCTAssertTrue(app.buttons["desktop-login-approve"].isHittable)
        XCUIDevice.shared.orientation = .portrait
        let portraitDeadline = Date().addingTimeInterval(5)
        while app.frame.height < app.frame.width && Date() < portraitDeadline {
            try await Task.sleep(for: .milliseconds(100))
        }
        app.buttons["desktop-login-deny"].tap()
        XCTAssertTrue(app.staticTexts["已取消本次登录"].waitForExistence(timeout: 15))
        let cancelled = XCTAttachment(screenshot: app.screenshot())
        cancelled.name = "desktop-login-cancelled"
        cancelled.lifetime = .keepAlways
        add(cancelled)
        app.buttons["返回消息"].tap()
        XCTAssertTrue(app.buttons["im-message-actions"].waitForExistence(timeout: 5))
    }

    @MainActor func testDesktopLoginApproval() async throws {
        let (phone, password) = try await localAccount()
        let qr = try await makeDesktopRequest(platform: "windows")
        let app = launchAccountApp(phone: phone, password: password, qr: qr)
        let me = app.buttons["我的"]
        XCTAssertTrue(me.waitForExistence(timeout: 30))
        dismissLocalIMError(in: app)
        openDesktopScanner(in: app)
        let simulatedScan = app.buttons["模拟识别二维码"]
        XCTAssertTrue(simulatedScan.waitForExistence(timeout: 5))
        simulatedScan.tap()
        XCTAssertTrue(app.staticTexts["desktop-login-code"].waitForExistence(timeout: 15))
        app.buttons["desktop-login-approve"].tap()
        XCTAssertTrue(app.staticTexts["已允许电脑登录"].waitForExistence(timeout: 15))
        let approved = XCTAttachment(screenshot: app.screenshot())
        approved.name = "desktop-login-approved"
        approved.lifetime = .keepAlways
        add(approved)
        app.buttons["返回消息"].tap()
        XCTAssertTrue(app.buttons["im-message-actions"].waitForExistence(timeout: 5))
    }

    @MainActor func testReplacedPhoneSessionReturnsToLogin() async throws {
        let environment = ProcessInfo.processInfo.environment
        guard let phone = environment["MAICHAT_LOCAL_UI_PHONE"],
              let password = environment["MAICHAT_LOCAL_UI_PASSWORD"] else {
            throw XCTSkip("需要本机测试账号")
        }
        let app = launchAccountApp(phone: phone, password: password)
        let me = app.buttons["我的"]
        XCTAssertTrue(me.waitForExistence(timeout: 30))
        tapMeTab(in: app)
        let settings = app.buttons["my-account-entry"]
        XCTAssertTrue(settings.waitForExistence(timeout: 10))
        settings.tap()
        dismissLocalIMError(in: app)

        var request = URLRequest(url: URL(string: "http://127.0.0.1:18190/v1/auth/password/login")!)
        request.httpMethod = "POST"
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        request.httpBody = try JSONSerialization.data(withJSONObject: [
            "phone": phone, "password": password,
            "age_confirmed_14_plus": true,
            "device_slot": "ios_phone", "device_platform": "ios"
        ])
        let (_, response) = try await URLSession.shared.data(for: request)
        XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)

        XCUIDevice.shared.press(.home)
        app.activate()
        XCTAssertTrue(app.textFields["account-phone"].waitForExistence(timeout: 15))
        let explanation = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "账号已在另一台同类设备登录")
        ).firstMatch
        XCTAssertTrue(explanation.waitForExistence(timeout: 5))
        let login = XCTAttachment(screenshot: app.screenshot())
        login.name = "phone-session-replaced-login"
        login.lifetime = .keepAlways
        add(login)
    }

    @MainActor func testLegacyDeviceSlotRejectionClearsAccessAndRefreshSessions() async throws {
        let environment = ProcessInfo.processInfo.environment
        guard environment["MAICHAT_LOCAL_UI_DEVICE_SLOT_TEST"] == "1",
              let phone = environment["MAICHAT_LOCAL_UI_PHONE"],
              let password = environment["MAICHAT_LOCAL_UI_PASSWORD"] else {
            throw XCTSkip("需要严格设备槽本机测试服务")
        }
        let app = launchAccountApp(phone: phone, password: password)
        XCTAssertTrue(app.buttons["我的"].waitForExistence(timeout: 30))
        try await forceLegacyDeviceSlot()
        XCUIDevice.shared.press(.home)
        app.activate()
        XCTAssertTrue(app.textFields["account-phone"].waitForExistence(timeout: 15))
        XCTAssertTrue(app.staticTexts["请更新 App 后重新登录"].waitForExistence(timeout: 10))

        app.terminate()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = password
        app.launch()
        XCTAssertTrue(app.buttons["我的"].waitForExistence(timeout: 30))
        try await forceLegacyDeviceSlot()
        app.terminate()
        // 保留本机刷新令牌，不让本机自动登录钩子在第二次启动时新建会话。
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = ""
        app.launch()
        XCTAssertTrue(app.textFields["account-phone"].waitForExistence(timeout: 15))
        XCTAssertTrue(app.staticTexts["请更新 App 后重新登录"].waitForExistence(timeout: 10))
        let login = XCTAttachment(screenshot: app.screenshot())
        login.name = "legacy-device-slot-refresh-rejected"
        login.lifetime = .keepAlways
        add(login)
    }

    private func launchAccountApp(
        phone: String, password: String, qr: String = ""
    ) -> XCUIApplication {
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = phone
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = password
        app.launchEnvironment["MAICHAT_LOCAL_UI_DESKTOP_QR"] = qr
        app.launch()
        // 本机模拟服务重启后，旧 Keychain 会话可在首次启动时被清理；
        // 重开即用新账号登录。
        if !app.buttons["我的"].waitForExistence(timeout: 10),
           app.textFields["account-phone"].exists {
            app.terminate()
            app.launch()
        }
        return app
    }

    @MainActor private func localAccount() async throws -> (String, String) {
        let environment = ProcessInfo.processInfo.environment
        if let phone = environment["MAICHAT_LOCAL_UI_PHONE"],
           let password = environment["MAICHAT_LOCAL_UI_PASSWORD"] {
            return (phone, password)
        }
        guard let statusURL = URL(string: "http://127.0.0.1:18190/test/status"),
              let (_, response) = try? await URLSession.shared.data(from: statusURL),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机测试账号服务")
        }
        return ("sync-ui-test", "local sync UI test passphrase")
    }

    private func dismissLocalIMError(in app: XCUIApplication) {
        let error = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 操作失败")
        ).firstMatch
        if error.exists { error.tap() }
    }

    private func openDesktopScanner(in app: XCUIApplication) {
        let actions = app.buttons["im-message-actions"]
        XCTAssertTrue(actions.waitForExistence(timeout: 10))
        actions.tap()
        let scan = app.buttons["扫一扫"]
        XCTAssertTrue(scan.waitForExistence(timeout: 5))
        scan.tap()
    }

    /// SwiftUI TabView 的“我”在 iOS 26 无可点击 frame；按实际底栏中心进入个人页。
    private func tapMeTab(in app: XCUIApplication) {
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.85, dy: 0.925)).tap()
    }

    @MainActor private func makeDesktopRequest(platform: String) async throws -> String {
        let bytes = Data((0..<32).map { _ in UInt8.random(in: .min ... .max) })
        let challenge = bytes.base64EncodedString()
            .replacingOccurrences(of: "+", with: "-")
            .replacingOccurrences(of: "/", with: "_")
            .replacingOccurrences(of: "=", with: "")
        var request = URLRequest(url: URL(string: "http://127.0.0.1:18190/v1/auth/desktop/request")!)
        request.httpMethod = "POST"
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        request.httpBody = try JSONSerialization.data(withJSONObject: [
            "platform": platform, "code_challenge": challenge
        ])
        let (data, response) = try await URLSession.shared.data(for: request)
        XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        return try decoder.decode(LocalDesktopRequest.self, from: data).qrUri
    }

    @MainActor private func forceLegacyDeviceSlot() async throws {
        var request = URLRequest(url: URL(string: "http://127.0.0.1:18190/v1/test/force-legacy-slot")!)
        request.httpMethod = "POST"
        let (data, response) = try await URLSession.shared.data(for: request)
        XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
        let value = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Int])
        XCTAssertGreaterThan(value["changed"] ?? 0, 0)
    }

}
