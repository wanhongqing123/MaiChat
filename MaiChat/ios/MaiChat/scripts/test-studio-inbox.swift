// Run bash scripts/test-studio-inbox.sh from MaiChat/ios/MaiChat.
// No SDK or account network is started. Test exactly the same phone reducer as the App.
import Foundation
import CryptoKit
import Combine

// Only the value passed by the recorder is needed in this standalone test.
struct RemoteIMVoiceRecording: Sendable {
    let fileURL: URL
    let durationSeconds: Int
}

@main
@MainActor
struct StudioInboxTest {
    static func approvalDecisions() async throws {
        let inbox = StudioInbox()
        let device = StudioRoster.Device(deviceId:"desk",deviceName:"Mac",platform:"mac",imUserId:"ms_host",
            expires:4_000_000_000_000,transport:"maiim",grantId:"original")
        try inbox.install(.init(appId:"maistudio",ownerId:"test",human:"human",devices:[device],mock:nil),
                          owner:"test",login:"human")
        let original = StudioSessionFrame.input(device:"desk",session:"room",text:"ask")
        let address = original.to
        precondition(inbox.mirror(original,file:nil))
        inbox.reading(address)
        var sent = [StudioSessionFrame]()
        inbox.send = { _,_,data in sent.append(try StudioSessionFrame.decode(data)) }
        func receive(_ id:String, close:Bool=false, expires:TimeInterval=600) {
            var step:[String:Any] = ["state":close ? "running":"approval","turnId":"runtime"]
            if close { step["approvalClosed"]=id }
            else { step["approval"] = ["id":id,"command":"df -h","expiresAt":Int64(Date().addingTimeInterval(expires).timeIntervalSince1970*1000)] as [String:Any] }
            let text=String(decoding:try! JSONSerialization.data(withJSONObject:step),as:UTF8.self)
            inbox.receive(login:"human",sender:"ms_host",frame:.init(ns:StudioSessionFrame.namespace,
                v:1,id:UUID().uuidString,kind:"progress",from:address,to:.init(device:"owner",session:"inbox"),
                text:text,replyTo:original.id))
        }
        let id = UUID().uuidString.lowercased()
        receive(id)
        let card = try require(inbox.review(at:address))
        precondition(card.input == original.id && card.execution == "runtime")
        try await inbox.decide(card,allow:true)
        precondition(sent.count == 1 && sent[0].text == "allow_once" && sent[0].kind == "approval_decision" &&
            sent[0].approvalId == id && sent[0].replyTo == original.id && sent[0].to == address)
        do { try await inbox.decide(card,allow:false); preconditionFailure() } catch {}
        receive(id,close:true)
        receive(id)
        receive(UUID().uuidString.lowercased(),expires:-1)
        precondition(inbox.review(at:address) == nil && sent.count == 1)
        receive(UUID().uuidString.lowercased())
        let denied = try require(inbox.review(at:address))
        try await inbox.decide(denied,allow:false)
        precondition(sent.last?.text == "deny" && inbox.turns[address]?.count == 1)
        var other=device
        other.grantId="rotated"
        try inbox.install(.init(appId:"maistudio",ownerId:"test",human:"human",devices:[other],mock:nil),
                          owner:"test",login:"human")
        precondition(inbox.review(at:address) == nil)
        do { try await inbox.decide(denied,allow:true); preconditionFailure() } catch {}
        precondition(sent.count == 2)
    }

    static func joinedActivity() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at:root) }
        let device = StudioRoster.Device(deviceId:"desk", deviceName:"test", platform:"mac",
            imUserId:"ms_host", expires:4_000_000_000_000, transport:"maiim", grantId:"original")
        let roster = StudioRoster(appId:"maistudio", ownerId:"test", human:"human", devices:[device], mock:nil)
        let inbox = StudioInbox(storageRoot:root)
        try inbox.install(roster, owner:"test", login:"human")
        let inputs = (0..<5).map { StudioSessionFrame.input(device:"desk", session:"room", text:String($0)) }
        let address = inputs[0].to
        func deliver(_ target: StudioInbox, _ index: Int, _ kind: String, _ text: String) {
            target.receive(login:"human", sender:"ms_host", frame:.init(ns:StudioSessionFrame.namespace,
                v:1, id:UUID().uuidString, kind:kind, from:address, to:StudioSessionFrame.phone, text:text, replyTo:inputs[index].id))
        }
        func active(_ model: StudioInbox) -> [String] {
            StudioInbox.pendingTurns(in:model.displayTurns[address] ?? []).map(\.id)
        }
        for (i,frame) in inputs.enumerated() {
            precondition(inbox.mirror(frame,file:nil))
            deliver(inbox,i,"progress",i == 4 ? #"{"state":"running","turnId":"other"}"# :
                                              #"{"state":"running","turnId":"shared"}"#)
        }
        precondition(active(inbox).count == 5)
        deliver(inbox,0,"progress",#"{"state":"item","kind":"tool"}"#)
        deliver(inbox,0,"result","finished")
        deliver(inbox,3,"progress",#"{"state":"running","turnId":"shared"}"#)
        precondition(active(inbox) == [inputs[4].id])
        precondition(inbox.turns[address]?[3].response == nil)
        precondition(inbox.unread[address] == 1)
        for index in 1...3 { deliver(inbox,index,"result","已合并到本轮处理") }
        precondition(inbox.unread[address] == 1)
        precondition(inbox.lines(at:address).filter { !$0.outgoing }.map(\.text) == ["finished"])
        // A stale clock from disk is not a new signal. Fresh activity for a
        // different task can still arrive and end without a new submission.
        let restored = StudioInbox(storageRoot:root)
        try restored.install(roster, owner:"test", login:"human")
        precondition(restored.turns[address]?.count == 5 && active(restored).isEmpty)
        deliver(restored,4,"progress",#"{"state":"running","turnId":"other"}"#)
        precondition(active(restored) == [inputs[4].id])
        precondition(restored.lines(at:address).filter { !$0.outgoing }.map(\.text) == ["finished"])
        deliver(restored,4,"error","已合并到本轮处理")
        precondition(restored.lines(at:address).last?.text == "已合并到本轮处理")
        precondition(active(restored).isEmpty)
    }

    static func fileHistory() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at:root) }
        let peer = StudioRoster.Device(deviceId:"desk",deviceName:"test",platform:"mac",imUserId:"ms_host",
            expires:4_000_000_000_000,transport:"maiim",grantId:"original")
        let source = StudioHistory.Source(deviceId:"desk",imUserId:"ms_host",grantId:"original",
            deviceName:"test",platform:"mac",persistent:true)
        let inbox = StudioInbox(storageRoot:root)
        var roster = StudioRoster(appId:"maistudio",ownerId:"owner1",human:"human",devices:[peer],mock:nil)
        try inbox.install(roster,owner:"owner1",login:"human")
        inbox.openHistory(owner:"owner1",login:"human")
        let input = StudioSessionFrame.input(device:"desk",session:"room",text:"query")
        let item = String(repeating:"a",count:64)
        func row(_ turn:String) -> StudioHistory.Row {
            let body = #"{"messageVersion":1,"sessionId":"room","turnId":"\#(turn)","role":"assistant","id":"\#(item)","seq":1,"created":0,"completed":0,"active":false,"parts":[{"kind":"tool","tool":"fileChange","state":"completed","id":"\#(item)","created":0,"file":{"path":"App/a.swift","action":"add","additions":1,"deletions":0}}]}"#
            return .init(deviceId:"desk",imUserId:"ms_host",grantId:"original",session:"room",turnId:turn,
                itemId:item,text:body,position:1,seq:1,created:1,expires:4_000_000_000_000,kind:"tool")
        }
        func page(_ rows:[StudioHistory.Row],_ cursor:Int64) throws {
            try inbox.acceptHistory(.init(ownerId:"owner1",human:"human",sources:[source],rows:rows,
                next:cursor+1,now:100,more:false),after:cursor)
        }
        var reads = 0
        inbox.readCommand = { q in
            reads += 1
            return .init(ok:true,device:q.device,grant:reads == 1 ? "wrong" : q.grant,session:q.session,
                turn:q.turn,item:q.item,content:"let x = 42",truncated:true)
        }
        inbox.reading(input.to)
        let desktop = row("desktop-" + UUID().uuidString.lowercased())
        try page([desktop,row("desktop-invalid")],0)
        precondition(inbox.displayTurns[input.to]?.count == 1)
        let (uuid,card) = try require(inbox.displayTurns[input.to]?.first?.toolCards.first)
        precondition(inbox.commandTarget(message:UUID(),turn:desktop.turnId,card:card) == nil)
        // A missing desktop snapshot is read before the first tap. Ignore
        // the wrong grant, leaving the original summary available for retry.
        for _ in 0..<100 where reads == 0 { try await Task.sleep(for:.milliseconds(5)) }
        precondition(reads == 1 && inbox.displayTurns[input.to]?.first?.toolCards[uuid] == card)
        _ = try await inbox.commandDetail(message:uuid,turn:desktop.turnId,card:card)
        try page([desktop],1)
        precondition(inbox.displayTurns[input.to]?.first?.toolCards[uuid]?.contains("let x = 42") == true)
        precondition(inbox.mirror(input,file:nil))
        var live = row(input.id)
        inbox.receive(login:"human",sender:peer.imUserId,frame:.init(ns:StudioSessionFrame.namespace,v:1,
            id:UUID().uuidString,kind:"progress",from:input.to,to:.init(device:"owner",session:"inbox"),
            text:live.text,replyTo:input.id))
        let (stamp,summary) = try require(inbox.turns[input.to]?.last?.toolCards.first)
        // Live delivery and the history echo share one read without a tap.
        try page([live],2)
        for _ in 0..<100 where inbox.turns[input.to]?.last?.receivedCards?[item] == nil {
            try await Task.sleep(for:.milliseconds(5))
        }
        precondition(reads == 3 && !summary.contains("content"))
        live.detail = .init(ok:true,device:"desk",grant:"original",session:"room",turn:input.id,item:item,
                            content:"history detail",truncated:false)
        try page([live],3)
        let merged = try require(inbox.displayTurns[input.to]?.last?.toolCards)
        // Do not replace a verified live snapshot with a later history echo.
        precondition(merged.count == 1 && merged[stamp]?.contains("let x = 42") == true)
        precondition(inbox.turns[input.to]?.last?.toolCards[stamp]?.contains("let x = 42") == true)
        // An AI sending the modified file in the same turn produces a
        // second, ordinary attachment, even if its caption looks like a tool.
        let bytes = Data("let x = 42".utf8)
        let sent = try StudioFile(.init(kind:"file",name:"a.swift",size:bytes.count))
        try bytes.write(to:sent.url)
        let share = StudioFileEnvelope(namespace:"multi-ai-code",version:2,origin:"machine",attachment:sent.info,
            studio:.init(ns:StudioSessionFrame.namespace,v:1,id:"send-existing",kind:"attachment",
                         from:input.to,to:StudioSessionFrame.phone,text:"fileChange",replyTo:input.id))
        inbox.receiveFile(login:"human",sender:peer.imUserId,envelope:try .decode(share.encoded()),cached:sent)
        let replay = StudioHistory.Row(deviceId:"desk",imUserId:"ms_host",grantId:"original",session:"room",
            turnId:input.id,itemId:share.studio.id,text:share.studio.text,position:4,seq:1000002,created:2,
            expires:4_000_000_000_000,kind:"attachment",attachment:sent.info,fileId:"sent")
        try page([live,replay],4)
        let pair = try require(inbox.displayTurns[input.to]?.first { $0.id == input.id })
        let attachment = try require(pair.attachments.first)
        precondition(pair.toolCards.count == 1 && pair.toolCards[stamp]?.contains("App/a.swift") == true)
        precondition(pair.attachments.count == 1 && attachment.localID != stamp && attachment.file?.info == sent.info)
        precondition(inbox.commandTarget(message:attachment.localID,turn:input.id,card:summary) == nil && reads == 3)
        let pending = row("desktop-" + UUID().uuidString.lowercased())
        try page([pending],5)
        let turn = try require(inbox.displayTurns[input.to]?.first { $0.id == pending.turnId })
        let (pendingID,pendingCard) = try require(turn.toolCards.first)
        inbox.readCommand = { [weak inbox] q in
            // Revoke while the transport is returning its previous response.
            inbox?.clearPublicHistory()
            return .init(ok:true,device:q.device,grant:q.grant,session:q.session,turn:q.turn,item:q.item,
                         content:"revoked",truncated:false)
        }
        let rejected = try? await inbox.commandDetail(message:pendingID,turn:pending.turnId,card:pendingCard)
        precondition(rejected == nil && inbox.displayTurns[input.to]?.count == 1)
        roster.devices[0].grantId = "new"
        try inbox.install(roster,owner:"owner1",login:"human")
        precondition(inbox.commandTarget(message:uuid,turn:desktop.turnId,card:card) == nil)
    }

    static func commandHistory() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at:root) }
        let peer = StudioRoster.Device(deviceId:"desk", deviceName:"test", platform:"mac",
            imUserId:"ms_host", expires:4_000_000_000_000, transport:"maiim", grantId:"original")
        var roster = StudioRoster(appId:"maistudio", ownerId:"owner1", human:"human",devices:[peer],mock:nil)
        let inbox = StudioInbox(storageRoot:root)
        try inbox.install(roster,owner:"owner1",login:"human")
        let input = StudioSessionFrame.input(device:"desk",session:"room",text:"query")
        precondition(inbox.mirror(input,file:nil))
        let id=String(repeating:"b",count:64)
        var reads=0
        inbox.readCommand = { q in
            reads += 1
            return .init(ok:true,device:q.device,grant:q.grant,session:q.session,turn:q.turn,item:q.item,
                         command:"echo sample",output:"sample",truncated:false)
        }
        func incoming() {
            let body = #"{"messageVersion":1,"sessionId":"room","turnId":"\#(input.id)","role":"assistant","id":"\#(id)","seq":1,"created":0,"completed":0,"active":false,"parts":[{"kind":"tool","tool":"commandExecution","state":"completed","id":"\#(id)","created":0,"durationMs":53,"exitCode":0}]}"#
            inbox.receive(login:"human",sender:peer.imUserId,frame:.init(ns:StudioSessionFrame.namespace,v:1,
                id:UUID().uuidString,kind:"progress",from:input.to,to:.init(device:"owner",session:"inbox"),
                text:body,replyTo:input.id))
        }
        incoming();incoming()
        try await Task.sleep(for:.milliseconds(120))
        precondition(reads == 1 && inbox.unread[input.to] == 1)
        incoming()
        let again = StudioInbox(storageRoot:root)
        try again.install(roster,owner:"owner1",login:"human")
        let card = try require(again.turns[input.to]?.first?.toolCards.values.first)
        precondition(card.contains("echo sample") && card.contains(#""output":"sample""#))
        roster.devices[0].grantId="replacement"
        try again.install(roster,owner:"owner1",login:"human")
        precondition(again.turns[input.to]?.first?.toolCards.values.first?.contains("echo sample") == false)
    }

    static func chatHistory() throws {
        let inbox = StudioInbox()
        let address = StudioInbox.Address(device:"pc",session:"room1")
        let source = StudioHistory.Source(deviceId:"pc",imUserId:"im",grantId:"g",deviceName:"PC",platform:"mac",persistent:false)
        func row(_ seq: Int64, _ kind: String, _ text: String) -> StudioHistory.Row {
            .init(deviceId:"pc",imUserId:"im",grantId:"g",session:"room1",turnId:"voice-turn",itemId:String(seq),
                  text:text,position:1,seq:seq,created:1,expires:200,kind:kind)
        }
        var page = StudioHistory(ownerId:"owner",human:"phone",sources:[source],
            rows:[row(0,"input","owned"),row(2,"result","done"),row(1,"message","12")],next:3,now:100,more:false)
        if let sample = ProcessInfo.processInfo.environment["STUDIO_CHAT_SAMPLE"] {
            page = try JSONDecoder().decode(StudioHistory.self,from:Data(contentsOf:URL(fileURLWithPath:sample)))
        }
        inbox.openHistory(owner:page.ownerId,login:page.human)
        try inbox.acceptHistory(page,after:0)
        try inbox.acceptHistory(page,after:page.next)
        for (id,info) in inbox.missingHistoryFiles() {
            let file = try StudioFile(info)
            try Data(repeating:0,count:info.size).write(to:file.url)
            try file.verify()
            inbox.acceptHistoryFile(file,id:id)
        }
        let history = inbox.displayTurns[address] ?? []
        precondition(history.count == 1 && inbox.turns.isEmpty && inbox.unread[address] == 1)
        // A notification may arrive after natural expiry. Its opaque key must
        // resolve via this exact history source, even without a live directory.
        let sourceKey = ["studio-v1",page.ownerId,"pc",page.sources[0].grantId,"room1"].joined(separator:"\u{0}")
        let route = SHA256.hash(data:Data(sourceKey.utf8)).map { String(format:"%02x",$0) }.joined()
        precondition(inbox.notificationAddress(route) == address)
        let turn = history[0]
        precondition(turn.input == (turn.upload == nil ? "owned" : "") && turn.response == "done" && turn.archived == true)
        precondition(turn.publicReplies.map { $0.1 } == ["12"])
        if page.rows.first?.fileId != nil { precondition(turn.upload?.voiceDuration == 1) }
        try inbox.acceptHistory(.init(ownerId:page.ownerId,human:page.human,sources:[],rows:page.rows,
                                      next:page.next,now:page.now,more:false),after:page.next)
        precondition(inbox.displayTurns.isEmpty && inbox.unread.isEmpty)
        precondition(inbox.notificationAddress(route) == nil)
    }

    static func publicHistory() throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at:folder) }
        let inbox = StudioInbox(storageRoot:folder)
        let source = StudioHistory.Source(deviceId:"pc", imUserId:"ms_host", grantId:"original",
            deviceName:"Mac", platform:"mac", persistent:true)
        func row(_ seq: Int64, _ text: String) -> StudioHistory.Row {
            .init(deviceId:"pc", imUserId:"ms_host", grantId:"original", session:"room",
                turnId:"desktop-12345678-1234-4abc-8def-123456789abc", itemId:String(seq), text:text,
                position:1, seq:seq, created:seq, expires:200)
        }
        var page = StudioHistory(ownerId:"account", human:"phone", sources:[source],
            rows:[row(2,"second"),row(1,"first"),row(2,"second")], next:3, now:100, more:false)
        var expected = ["first","second"]
        var expectedTimes: [Int64]? = [1,2]
        if let path = ProcessInfo.processInfo.environment["STUDIO_PUBLIC_PAGE"] {
            let data = try Data(contentsOf: URL(fileURLWithPath:path))
            page = try JSONDecoder().decode(StudioHistory.self,from:data)
            struct Test: Decodable { let expected: [String]; let expectedTimes: [Int64]? }
            let test = try JSONDecoder().decode(Test.self,from:data)
            expected = test.expected
            expectedTimes = test.expectedTimes
        }
        for attempt in 0..<2 {
            inbox.openHistory(owner:page.ownerId,login:page.human)
            try inbox.acceptHistory(page,after:0)
            try inbox.acceptHistory(page,after:page.next)
            let history = inbox.displayTurns.values.flatMap { $0 }
            let replies = history.flatMap { $0.publicReplies }
            precondition(replies.map { $0.1 } == expected)
            // A batch read or re-login must preserve each paragraph's timestamp.
            if let expectedTimes {
                precondition(replies.map { Int64(($0.2.timeIntervalSince1970 * 1000).rounded()) } == expectedTimes)
            }
            precondition(history.allSatisfy { $0.standalone && $0.input.isEmpty && $0.toolCards.isEmpty })
            precondition(inbox.turns.isEmpty && inbox.devices.isEmpty)
            let address = try require(inbox.displayTurns.keys.first)
            let count = Set(page.rows.map(\.turnId)).count
            precondition((inbox.unread[address] ?? 0) == (attempt == 0 ? count : 0))
            inbox.reading(address)
            precondition(inbox.unread.isEmpty)
            inbox.reading(nil)
            try inbox.acceptHistory(page,after:page.next)
            precondition(inbox.unread.isEmpty)
            if page.ownerId == "account" && attempt == 0 {
                let later = StudioHistory(ownerId:"account",human:"phone",sources:[source],rows:[row(3,"late")],
                    next:page.next,now:page.now,more:false)
                try inbox.acceptHistory(later,after:page.next)
                precondition(inbox.unread[address] == 1)
                inbox.reading(address)
                try inbox.acceptHistory(.init(ownerId:"account",human:"phone",sources:[source],rows:[row(4,"open")],
                    next:page.next,now:page.now,more:false),after:page.next)
                precondition(inbox.unread.isEmpty)
                inbox.reading(nil)
            }
            precondition(inbox.friends.count == 1 && !inbox.friends[0].device.active)
            try inbox.acceptHistory(.init(ownerId:page.ownerId,human:page.human,sources:[],rows:page.rows,
                next:page.next,now:page.now,more:false),after:page.next)
            precondition(inbox.displayTurns.isEmpty && inbox.unread.isEmpty)
            inbox.reset()
        }
        inbox.openHistory(owner:"other",login:page.human)
        do { try inbox.acceptHistory(page,after:0); preconditionFailure() }
        catch is StudioSessionFrame.InvalidFrame {}
    }

    static func standaloneAttachmentHistory() throws {
        let png = try require(Data(base64Encoded:"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII="))
        try standaloneShare("image","design.png",png)
        try standaloneShare("file","Existing.swift",Data("let existing = true".utf8))
        try standaloneShare("file","remote-im-diff-archive.html",Data("<html></html>".utf8))
    }

    static func standaloneShare(_ kind:String, _ name:String, _ data:Data) throws {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at:folder) }
        let file = try StudioFile(.init(kind:kind,name:name,size:data.count))
        try data.write(to:file.url)
        try file.verify()
        let source = StudioHistory.Source(deviceId:"pc", imUserId:"ms_host", grantId:"original",
            deviceName:"Mac", platform:"mac", persistent:true)
        let row = StudioHistory.Row(deviceId:"pc",imUserId:"ms_host",grantId:"original",session:"room",
            turnId:"share1",itemId:"share1",text:"来自 MaiStudio",position:1,seq:1000002,created:1,
            expires:200,kind:"attachment",attachment:file.info,fileId:"file1")
        let page = StudioHistory(ownerId:"account",human:"phone",sources:[source],rows:[row],next:1,now:100,more:false)
        let address = StudioInbox.Address(device:"pc", session:"room")
        let device = StudioRoster.Device(deviceId:"pc",deviceName:"test",platform:"mac",
            imUserId:"ms_host",expires:4_000_000_000_000,transport:"maiim",grantId:"original")
        let roster = StudioRoster(appId:"maistudio",ownerId:"account",human:"phone",devices:[device],mock:nil)
        let envelope = StudioFileEnvelope(namespace:"multi-ai-code",version:2,origin:"machine",attachment:file.info,
            studio:.init(ns:StudioSessionFrame.namespace,v:1,id:"share1",kind:"attachment",from:address,
                         to:StudioSessionFrame.phone,text:row.text,replyTo:nil))
        for liveFirst in [false,true] {
            let inbox = StudioInbox(storageRoot:folder.appendingPathComponent(UUID().uuidString))
            try inbox.install(roster,owner:"account",login:"phone")
            inbox.openHistory(owner:"account",login:"phone")
            func live() { inbox.receiveFile(login:"phone",sender:"ms_host",envelope:envelope,cached:file) }
            if liveFirst { live() }
            try inbox.acceptHistory(page,after:0)
            try inbox.acceptHistory(page,after:1)
            precondition(inbox.missingHistoryFiles().count == (liveFirst ? 0 : 1))
            inbox.acceptHistoryFile(file,id:"file1")
            precondition(inbox.displayTurns[address]?.count == 1, "Missing or duplicate shared attachment: \(name)")
            let restored = try require(inbox.displayTurns[address]?.first)
            precondition(restored.standalone && restored.input.isEmpty && restored.attachments.first?.file != nil)
            precondition(restored.toolCards.isEmpty && restored.attachments.first?.info.name == name)
            if !liveFirst { live() }
            precondition(inbox.displayTurns[address]?.count == 1 && inbox.unread[address] == 1)
            precondition(StudioInbox.pendingTurns(in:inbox.displayTurns[address] ?? []).isEmpty)
        }
    }

    // An early desktop reply is a view of a future row, never a second
    // execution or a reason to advance past the middle of the history.
    // The Node integration tests can supply exact synthetic wire responses.
    // The early answer must keep its row identity after contiguous replay.
    static func batchReplay() throws {
        // Apply the out-of-order preview, its contiguous replay and the bulk
        // page. A complete archive must work even with no detail transport.
        if let path = ProcessInfo.processInfo.environment["STUDIO_FC1_SAMPLE"] {
            let pages = try JSONDecoder().decode([StudioHistory].self,from:Data(contentsOf:URL(fileURLWithPath:path)))
            let first = try require(pages.first)
            let source = try require(first.sources.first)
            let peer = StudioRoster.Device(deviceId:source.deviceId,deviceName:"test",platform:"mac",
                imUserId:source.imUserId,expires:4_000_000_000_000,transport:"maiim",grantId:source.grantId)
            let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
            defer { try? FileManager.default.removeItem(at:root) }
            let inbox = StudioInbox(storageRoot:root)
            try inbox.install(.init(appId:"maistudio",ownerId:first.ownerId,human:first.human,devices:[peer],mock:nil),
                              owner:first.ownerId,login:first.human)
            inbox.openHistory(owner:first.ownerId,login:first.human)
            let room = StudioInbox.Address(device:source.deviceId,session:"room")
            for (index,page) in pages.enumerated() {
                if index == 2 { inbox.clearPublicHistory() }
                try inbox.acceptHistory(page,after:index == 1 ? first.next : 0)
                let cards = (inbox.displayTurns[room] ?? []).flatMap { $0.toolCards.values }
                precondition(cards.count == 4 && cards.allSatisfy { $0.contains("content") })
                precondition(cards.contains { $0.contains(String(repeating:"行",count:9600)) })
            }
        }
        if let path = ProcessInfo.processInfo.environment["STUDIO_BATCH_SAMPLE"] {
            let page = try JSONDecoder().decode(StudioHistory.self, from: Data(contentsOf: URL(fileURLWithPath:path)))
            let inbox = StudioInbox()
            inbox.openHistory(owner:page.ownerId,login:page.human)
            try inbox.acceptHistory(page,after:0)
            let address = StudioInbox.Address(device:"mac",session:"room")
            precondition(inbox.historyCursor == 7473 && !page.more)
            precondition(inbox.lines(at:address).count == 7473 && inbox.turns.isEmpty)
        }
        if let path = ProcessInfo.processInfo.environment["STUDIO_CHAT_PREVIEW_SAMPLE"] {
            let pages = try JSONDecoder().decode([StudioHistory].self, from:Data(contentsOf: URL(fileURLWithPath:path)))
            let inbox = StudioInbox()
            let first = try require(pages.first)
            let room = StudioInbox.Address(device:try require(first.sources.first).deviceId,session:"room")
            inbox.openHistory(owner:first.ownerId,login:first.human)
            try inbox.acceptHistory(first,after:0)
            let early = inbox.lines(at:room).filter { $0.text == "answer" }
            precondition(early.count == 1 && inbox.historyCursor == first.next && first.more)
            for page in pages.dropFirst() {
                try inbox.acceptHistory(page,after:inbox.historyCursor)
            }
            let lines = inbox.lines(at:room)
            precondition(lines.filter { $0.text == "answer" }.map(\.id) == early.map(\.id))
            precondition(lines.filter { $0.text == "original" || $0.text == "next question" }.count == 2)
            precondition(inbox.turns.isEmpty)
        }
    }

    static func recentDesktopReplay() throws {
        let inbox = StudioInbox()
        let source = StudioHistory.Source(deviceId:"pc", imUserId:"ms_host", grantId:"original",
            deviceName:"Mac", platform:"mac", persistent:true)
        func page(_ numbers: [Int], next: Int64, more: Bool) -> StudioHistory {
            let rows = numbers.map { i in
                StudioHistory.Row(deviceId:"pc", imUserId:"ms_host", grantId:"original", session:"room",
                    turnId:"desktop-" + String(i), itemId:String(i), text:String(i), position:Int64(i+1),
                    seq:1000001, created:Int64(i+1)*1000, expires:90000)
            }
            return .init(ownerId:"account", human:"phone", sources:[source], rows:rows, next:next, now:50000, more:more)
        }
        var pages = [page(Array(0..<20) + Array(33..<45), next:20, more:true),
                     page(Array(20..<45), next:45, more:false)]
        if let file = ProcessInfo.processInfo.environment["STUDIO_PREVIEW_SAMPLE"] {
            pages = try JSONDecoder().decode([StudioHistory].self,from:Data(contentsOf:URL(fileURLWithPath:file)))
        }
        let first = pages[0]
        inbox.openHistory(owner:first.ownerId,login:first.human)
        try inbox.acceptHistory(first, after:0)
        let address = try require(inbox.displayTurns.keys.first)
        func replies() -> [(UUID,String,Date)] { (inbox.displayTurns[address] ?? []).flatMap { $0.publicReplies } }
        let early = try require(replies().first { $0.1 == "44" })
        precondition(inbox.historyCursor == first.next && inbox.unread[address] == 32)
        inbox.reading(address)
        inbox.reading(nil)
        try inbox.acceptHistory(pages[1], after:first.next)
        let all = replies()
        precondition(all.count == 45 && Set(all.map { $0.1 }) == Set((0..<45).map(String.init)))
        precondition(all.first { $0.1 == "44" }?.0 == early.0 && inbox.unread[address] == 13)
        precondition(inbox.turns.isEmpty && inbox.friends.first?.sessionCount == 0)
    }

    // Deterministic worst case: many independent desktop replies, no inputs.
    // Keep timing informational; regression checks below use identities and counts.
    static func largeHistory() throws {
        let inbox = StudioInbox()
        inbox.openHistory(owner:"owner",login:"phone")
        let source = StudioHistory.Source(deviceId:"pc",imUserId:"im",grantId:"g",deviceName:"PC",platform:"mac",persistent:true)
        let address = StudioInbox.Address(device:"pc",session:"room")
        let rows = (0..<6000).map { (i: Int) -> StudioHistory.Row in
            let session = i < 3000 ? "room" : "other\(i%10)"
            return StudioHistory.Row(deviceId:"pc",imUserId:"im",grantId:"g",session:session,
                turnId:"desktop-\(i)",itemId:"step\(i)",text:"text\(i)",position:Int64(i+1),seq:1,
                created:Int64(i+1),expires:4_000_000_000_000)
        }
        try inbox.acceptHistory(.init(ownerId:"owner",human:"phone",sources:[source],rows:rows,
            next:6000,now:100,more:false),after:0)
        let start = Date()
        let snapshot = inbox.displayTurns
        let first = Date()
        let id = try require(snapshot[address]?.first?.localID)
        for _ in 0..<5 {
            let current = inbox.displayTurns
            precondition(current[address]?.first?.localID == id && current[address]?.count == 3000)
            precondition(inbox.displaySessions("pc").count == 11)
        }
        print("studio 6000 first_ms=\(first.timeIntervalSince(start)*1000) repeat_avg_ms=\(Date().timeIntervalSince(first)*200)")
        let lines = inbox.lines(at:address)
        precondition(lines.count == 3000 && lines.last?.preview == "text2999")
        let other = StudioInbox.Address(device:"pc", session:"other2")
        let untouched = inbox.lines(at: other)
        precondition(!untouched.isEmpty)
        let next = StudioHistory.Row(deviceId:"pc",imUserId:"im",grantId:"g",session:"room",
            turnId:"desktop-new",itemId:"new",text:"latest",position:6001,seq:1,
            created:6001,expires:4_000_000_000_000)
        for cursor: Int64 in [6000,6001] {
            let begin = Date()
            try inbox.acceptHistory(.init(ownerId:"owner",human:"phone",sources:[source],rows:[next],
                next:6001,now:101,more:false),after:cursor)
            print("receipt cursor=\(cursor) time_ms=\(Date().timeIntervalSince(begin)*1000)")
            let updated = inbox.lines(at:address)
            precondition(inbox.lines(at: other).isTriviallyIdentical(to: untouched))
            precondition(updated.count == 3001 && updated.last?.preview == "latest" && updated.first?.id == lines.first?.id)
        }
        inbox.clearPublicHistory()
        precondition(inbox.lines(at:address).isEmpty && inbox.displaySessions("pc").isEmpty)
        try inbox.acceptHistory(.init(ownerId:"owner",human:"phone",sources:[source],rows:rows,
            next:6000,now:100,more:false),after:0)
        // A changing tool indicator is not a text edit. Reuse the rendered
        // transcript even if the room has thousands of archived replies.
        let peer = StudioRoster.Device(deviceId:"pc",deviceName:"PC",platform:"mac",imUserId:"im",
            expires:4_000_000_000_000,transport:"maiim",grantId:"g")
        try inbox.install(.init(appId:"maistudio",ownerId:"owner",human:"phone",devices:[peer],mock:nil),
                          owner:"owner",login:"phone")
        // A grant renewal can arrive while another IM or Creator editor is active.
        let renewalStart = Date()
        var notifications = 0
        let changes = inbox.objectWillChange.sink { notifications += 1 }
        let beforeRenewal = inbox.lines(at: address)
        let initialUnread = inbox.unread
        for n in 1...12 {
            let renewed = StudioRoster.Device(deviceId: "pc", deviceName: "PC", platform: "mac", imUserId: "im",
                expires: peer.expires + Int64(n), transport: "maiim", grantId: "g")
            try inbox.install(.init(appId: "maistudio", ownerId: "owner", human: "phone", devices: [renewed], mock: nil),
                              owner: "owner", login: "phone")
            precondition(inbox.devices.first?.expires == renewed.expires)
            precondition(inbox.lines(at: address).isTriviallyIdentical(to: beforeRenewal))
        }
        changes.cancel()
        print("renewals average_ms=\(Date().timeIntervalSince(renewalStart)*1000/12) notifications=\(notifications)")
        precondition(notifications == 0 && inbox.unread == initialUnread)
        let request = StudioSessionFrame.input(device:"pc",session:"room",text:"question")
        precondition(inbox.mirror(request,file:nil))
        func progress(_ n: Int) {
            let text = n.isMultiple(of:2) ? #"{"state":"running","turnId":"job"}"# :
                #"{"state":"item","turnId":"job","kind":"tool"}"#
            inbox.receive(login:"phone",sender:"im",frame:.init(ns:StudioSessionFrame.namespace,v:1,
                id:"status-\(n)",kind:"progress",from:address,to:StudioSessionFrame.phone,text:text,replyTo:request.id))
        }
        progress(0)
        let baseline = inbox.lines(at:address)
        // A phase changes the activity in this room even when rows are shared.
        // Another room's timeline and editor must not be invalidated.
        let live = StudioInbox.Address(device:"pc",session:"live")
        let liveRevision = inbox.roomRevision(at: live)
        var revision = inbox.roomRevision(at: address)
        let started = Date()
        var reused = 0
        for n in 1...12 {
            progress(n)
            precondition(inbox.roomRevision(at: live) == liveRevision)
            precondition(inbox.roomRevision(at: address) != revision)
            revision = inbox.roomRevision(at: address)
            let updated = inbox.lines(at:address)
            if updated.isTriviallyIdentical(to:baseline) { reused += 1 }
            precondition(inbox.pending(at:address).last?.usingTool == !n.isMultiple(of:2))
        }
        print("activity average_ms=\(Date().timeIntervalSince(started)*1000/12) reused=\(reused)")
        precondition(reused == 12)
        // 来信应只合并所属轮次，不能因其他会话有大量未读就重新遍历整份历史。
        let from = Date()
        for i in 0..<20 {
            let input = StudioSessionFrame.input(device:"pc",session:"live",text:"query")
            precondition(inbox.mirror(input,file:nil))
            inbox.receive(login:"phone",sender:"im",frame:.init(ns:StudioSessionFrame.namespace,v:1,
                id:"reply-\(i)",kind:"result",from:live,to:StudioSessionFrame.phone,
                text:"answer",replyTo:input.id))
        }
        print("live avg_ms=\(Date().timeIntervalSince(from)*1000/20)")
        precondition(inbox.unread[live] == 20 && inbox.unread[address] == 3000)
        precondition(inbox.roomRevision(at: live) != liveRevision)
        precondition(inbox.roomRevision(at: address) == revision)
        inbox.clearPublicHistory()
        precondition(inbox.roomRevision(at: address) != revision)
        precondition(inbox.lines(at:address).count == 1 && inbox.lines(at:address).first?.text == "question")
    }

    // Failed media/journal writes must not produce ACKs, even after in-memory
    // deduplication. Editing, receiving and reopening use the same real files.
    static func durableDelivery() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let peer = StudioRoster.Device(deviceId:"desk",deviceName:"pc",platform:"mac",imUserId:"host",
            expires:4_000_000_000_000,transport:"maiim",grantId:"g")
        let roster = StudioRoster(appId:"maistudio", ownerId:"test", human:"human", devices:[peer], mock:nil)
        let box = StudioInbox(storageRoot: root)
        try box.install(roster, owner:"test", login:"human")
        let input = StudioSessionFrame.input(device:"desk", session:"room", text:"query")
        let sent = await box.storeDelivery(for:peer) { box.mirror(input,file:nil) }
        precondition(sent)
        let dir = try require(FileManager.default.contentsOfDirectory(at:root,
            includingPropertiesForKeys:nil).first(where: { $0.hasDirectoryPath }))
        let file = dir.appendingPathComponent("inbox.json")
        let original = try Data(contentsOf:file)
        for n in 0..<20 { box.setDraft("draft \(n)", file:nil, at:input.to, editing:true) }
        let before = try Data(contentsOf:file)
        precondition(before == original && box.draft(input.to).text == "draft 19")
        try FileManager.default.removeItem(at:file)
        try FileManager.default.createDirectory(at:file, withIntermediateDirectories:false)
        let response = StudioSessionFrame(ns:StudioSessionFrame.namespace,v:1,id:"step",kind:"result",
            from:input.to,to:StudioSessionFrame.phone,text:"done",replyTo:input.id)
        func receive() async -> Bool {
            await box.storeDelivery(for:peer) {
                box.receive(login:"human",sender:"host",frame:response)
                return box.acceptedProgress(response)
            }
        }
        let failed = await receive()
        precondition(!failed && box.storageError != nil)
        try FileManager.default.removeItem(at:file)
        let replay = await receive()
        precondition(replay && box.storageError == nil)
        let restored = StudioInbox(storageRoot:root)
        try restored.install(roster,owner:"test",login:"human")
        precondition(restored.turns[input.to]?.first?.response == "done" && restored.unread[input.to] == 1)
        precondition(restored.draft(input.to).text == "draft 19")
    }

    // An interrupted send survives reopening. Retry the same identity and bytes
    // once, without consuming the next draft or re-running a completed task.
    static func retryDelivery() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let peer = StudioRoster.Device(deviceId: "desk", deviceName: "pc", platform: "mac", imUserId: "host",
            expires: 4_000_000_000_000, transport: "maiim", grantId: "g")
        let roster = StudioRoster(appId: "maistudio", ownerId: "test", human: "human", devices: [peer], mock: nil)
        let room = StudioInbox.Address(device: peer.id, session: "room")
        let other = StudioInbox.Address(device: peer.id, session: "other")
        let box = StudioInbox(storageRoot: root)
        try box.install(roster, owner: "test", login: "human")
        box.applyDirectory(.init(deviceId: peer.id, imUserId: peer.imUserId, deviceName: "pc",
            platform: peer.platform, revision: 1, titles: ["room":"Room","other":"Other"]), owner: "test")
        let bytes = Data("owned recording".utf8)
        let file = try StudioFile(.init(kind: "file", name: "studio-voice-12s.m4a", size: bytes.count))
        try bytes.write(to: file.url)
        var requests = [StudioFileEnvelope]()
        box.sendFile = { _, _, data, _ in
            requests.append(try StudioFileEnvelope.decode(data))
            throw URLError(.networkConnectionLost)
        }
        try await box.input(room, text: "", file: file)
        let failed = try require(box.lines(at: room).first)
        precondition(failed.deliveryFailed && failed.file?.voiceDuration == 12)
        box.setDraft("next draft", file: nil, at: room)
        let saved = await box.storeDelivery(for: peer) { true }
        precondition(saved)
        let restored = StudioInbox(storageRoot: root)
        try restored.install(roster, owner: "test", login: "human")
        let row = try require(restored.lines(at: room).first)
        precondition(row.id == failed.id && row.deliveryFailed)
        restored.sendFile = { [weak restored] login, recipient, data, original in
            precondition(login == "human" && recipient == peer.imUserId && original.id == file.id)
            precondition((try? Data(contentsOf: original.url)) == bytes)
            requests.append(try StudioFileEnvelope.decode(data))
            precondition(requests.count <= 3)
            if requests.count == 2 { throw URLError(.networkConnectionLost) }
            // A quick second tap and a receipt racing a timeout must both be harmless.
            try await restored?.retry(row.id, at: room)
            restored?.receive(login: login, sender: recipient, frame: .init(ns: StudioSessionFrame.namespace,
                v: 1, id: "receipt", kind: "receipt", from: room, to: StudioSessionFrame.phone,
                text: "ok", replyTo: requests[0].studio.id))
            throw URLError(.timedOut)
        }
        try await restored.retry(row.id, at: other)
        precondition(requests.count == 1)
        try await restored.retry(row.id, at: room)
        precondition(restored.lines(at: room).first?.deliveryFailed == true)
        try await restored.retry(row.id, at: room)
        try await restored.retry(row.id, at: room)
        precondition(requests.count == 3 && requests.allSatisfy { $0 == requests[0] })
        precondition(restored.lines(at: room).count == 1 && restored.lines(at: room).first?.deliveryFailed == false)
        precondition(restored.turns[room]?.first?.status == "已接收" && restored.draft(room).text == "next draft")

        var frames = [StudioSessionFrame]()
        restored.send = { _, _, data in
            frames.append(try StudioSessionFrame.decode(data))
            throw URLError(.timedOut)
        }
        try await restored.input(room, text: "original text")
        let text = try require(restored.lines(at: room).last)
        precondition(text.deliveryFailed)
        try await restored.retry(text.id, at: room)
        precondition(frames.count == 2 && frames[0] == frames[1] && restored.lines(at: room).last?.deliveryFailed == true)
        // A late receipt must also refresh the cached line without a new row.
        restored.receive(login: "human", sender: peer.imUserId, frame: .init(ns: StudioSessionFrame.namespace,
            v: 1, id: "late", kind: "receipt", from: room, to: StudioSessionFrame.phone,
            text: "ok", replyTo: frames[0].id))
        precondition(restored.lines(at: room).last?.deliveryFailed == false)
        try await restored.retry(text.id, at: room)
        precondition(frames.count == 2)

        // A mirror can beat the transport callback, even while the host is offline.
        restored.send = { [weak restored] _, _, data in
            let frame = try StudioSessionFrame.decode(data)
            precondition(restored?.mirror(frame, file: nil) == true)
            throw URLError(.networkConnectionLost)
        }
        try await restored.input(other, text: "mirror")
        precondition(restored.lines(at: other).first?.deliveryFailed == false, "confirmed mirror regressed")
        precondition(restored.pending(at: other).isEmpty)

        // A server record settles the same input even after the public page is evicted.
        restored.send = { _, _, _ in throw URLError(.timedOut) }
        try await restored.input(other, text: "history")
        let lost = try require(restored.turns[other]?.last)
        precondition(lost.canRetry)
        let source = StudioHistory.Source(deviceId:peer.id, imUserId:peer.imUserId, grantId:"g",
            deviceName:"pc", platform:peer.platform, persistent:false)
        let input = StudioHistory.Row(deviceId:peer.id, imUserId:peer.imUserId, grantId:"g", session:other.session,
            turnId:lost.id, itemId:lost.id, text:lost.input, position:1, seq:1, created:1, expires:4_000_000_000_000, kind:"input")
        // A stale source must not clear a retry for this installation's current grant.
        let stale = StudioHistory.Source(deviceId:peer.id, imUserId:peer.imUserId, grantId:"old",
            deviceName:"pc", platform:peer.platform, persistent:false)
        let staleInput = StudioHistory.Row(deviceId:peer.id, imUserId:peer.imUserId, grantId:"old", session:other.session,
            turnId:lost.id, itemId:lost.id, text:lost.input, position:1, seq:1, created:1, expires:4_000_000_000_000, kind:"input")
        try restored.acceptHistory(.init(ownerId:"test", human:"human", sources:[stale], rows:[staleInput],
            next:1, now:100, more:false), after:0)
        precondition(restored.lines(at: other).last?.deliveryFailed == true)
        restored.clearPublicHistory()
        try restored.acceptHistory(.init(ownerId:"test", human:"human", sources:[source], rows:[input],
            next:1, now:100, more:false), after:0)
        restored.clearPublicHistory()
        precondition(restored.lines(at: other).last?.deliveryFailed == false)
        let flushed = await restored.storeDelivery(for:peer) { true }
        precondition(flushed)
        let reopened = StudioInbox(storageRoot:root)
        try reopened.install(roster, owner:"test", login:"human")
        precondition(reopened.turns[other]?.map(\.status) == ["已发送","已发送"])
        precondition(reopened.pending(at:other).isEmpty)

        // The same installation can renew while the mandatory disk commit is in flight.
        // Do not reject the first send just because the expiry changed.
        var submissions = 0
        reopened.send = { _, _, _ in submissions += 1 }
        let renewal = Task { @MainActor in
            let renewed = StudioRoster.Device(deviceId:peer.id, deviceName:"pc", platform:"mac",
                imUserId:peer.imUserId, expires:peer.expires + 1000, transport:"maiim", grantId:"g")
            try reopened.install(.init(appId:"maistudio", ownerId:"test", human:"human",
                devices:[renewed], mock:nil), owner:"test", login:"human")
        }
        try await reopened.input(other, text:"during renewal")
        try await renewal.value
        precondition(submissions == 1 && reopened.turns[other]?.last?.status == "已发送", "renewal blocked send")

        // Previously saved accepted sends never depended on a peer receipt.
        for status in ["已发送，等待回执", "已排队，等待 MaiStudio 登录"] {
            var legacy = StudioInbox.Turn(id:"old", input:"offline", status:status)
            if status.contains("排队") { legacy.queuedUntil = peer.expires }
            legacy.restoreSubmission()
            precondition(legacy.status == "已发送" && !legacy.canRetry)
        }
    }

    // A cold phone may have thousands of older rows in other rooms. The
    // server in this fixture supports only forward pages, without recent_desktop.
    static func resumeDesktopHistory() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let source = StudioHistory.Source(deviceId:"pc", imUserId:"host", grantId:"grant",
            deviceName:"PC", platform:"windows", persistent:true)
        let room = StudioInbox.Address(device:"pc", session:"room")
        func page(_ start: Int64, _ end: Int64, more: Bool) -> StudioHistory {
            let rows = (start..<end).map { i in
                StudioHistory.Row(deviceId:"pc", imUserId:"host", grantId:"grant",
                    session:i == 0 || i >= 4001 ? "room" : "other",
                    turnId:"desktop-\(i)", itemId:"item-\(i)", text:String(i),
                    position:i+1, seq:1, created:i+1, expires:90000)
            }
            return .init(ownerId:"owner", human:"phone", sources:[source],
                         rows:rows, next:end, now:5000, more:more)
        }
        let prior = StudioInbox(storageRoot:root)
        prior.openHistory(owner:"owner",login:"phone")
        try prior.acceptHistory(page(0,4000,more:true),after:0)
        try prior.acceptHistory(page(4000,4001,more:false),after:4000)
        prior.reading(room)
        // Account and login scopes never share the optional fast path.
        let unrelated = StudioInbox(storageRoot:root)
        unrelated.openHistory(owner:"owner",login:"other")
        try unrelated.acceptHistory(.init(ownerId:"owner", human:"other", sources:[source],
            rows:[], next:32, now:5000, more:true),after:0)
        precondition(unrelated.nextHistoryCursor == 32)
        let interrupted = StudioInbox(storageRoot:root)
        interrupted.openHistory(owner:"owner",login:"phone")
        try interrupted.acceptHistory(page(0,32,more:true),after:0)
        precondition(interrupted.nextHistoryCursor == 4000)
        try interrupted.acceptHistory(page(4000,4032,more:true),after:4000)
        precondition(interrupted.nextHistoryCursor == 32)
        try interrupted.acceptHistory(page(32,64,more:true),after:32)
        precondition(interrupted.nextHistoryCursor == 4032)
        interrupted.abandonRecentPage()
        precondition(interrupted.nextHistoryCursor == 64)
        precondition((try? interrupted.acceptHistory(page(4032,4033,more:false),after:4032)) == nil)
        precondition(interrupted.historyCursor == 64)
        let cold = StudioInbox(storageRoot:root)
        cold.openHistory(owner:"owner",login:"phone")
        try cold.acceptHistory(page(0,32,more:true),after:0)
        precondition(cold.lines(at:room).map(\.text) == ["0"])
        let next = cold.nextHistoryCursor
        try cold.acceptHistory(page(next,next+4,more:next+4<4004),after:next)
        precondition(cold.lines(at:room).map(\.text) == ["0","4001","4002","4003"], "today is missing after cold start")
        precondition(cold.historyCursor == 32 && cold.unread[room] == 3)
        let latest = cold.lines(at:room).last?.id
        try cold.acceptHistory(page(32,4004,more:false),after:32)
        precondition(cold.lines(at:room).count == 4 && cold.lines(at:room).last?.id == latest)
        precondition(cold.lines(at:.init(device:"pc",session:"other")).count == 4000)
        precondition(cold.turns.isEmpty && cold.unread[room] == 3)
    }

    // A pushed snapshot may arrive while the legacy list request is still
    // sending. Neither a late send failure nor a stale end may supersede it.
    static func directoryOvertakesRequest() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let box = StudioInbox(storageRoot: root)
        let peer = StudioRoster.Device(deviceId: "desk", deviceName: "Desk", platform: "mac",
            imUserId: "ms_host", expires: 4_000_000_000_000, transport: "maiim", grantId: "original")
        try box.install(.init(appId: "maistudio", ownerId: "test", human: "human", devices: [peer], mock: nil),
                        owner: "test", login: "human")
        var request: String?
        box.send = { [weak box] _, _, data in
            request = try StudioSessionFrame.decode(data).id
            box?.applyDirectory(.init(deviceId: peer.id, imUserId: peer.imUserId,
                deviceName: "Desk", platform: "mac", revision: 2, titles: ["room": "mac-u3player"]), owner: "test")
            throw URLError(.timedOut)
        }
        box.list(peer.id)
        await Task.yield()
        precondition(request != nil && box.hasServerDirectory(peer.id))
        precondition(!box.loading(peer.id) && box.errors[peer.id] == nil, "stale error over valid sessions")
        box.receive(login: "human", sender: peer.imUserId, frame: .init(ns: StudioSessionFrame.namespace,
            v: 1, id: UUID().uuidString, kind: "end", from: .init(device: peer.id, session: "catalog"),
            to: StudioSessionFrame.phone, text: "", replyTo: request))
        precondition(box.displaySessions(peer.id) == ["room": "mac-u3player"])
    }

    static func main() async throws {
        try await directoryOvertakesRequest()
        try resumeDesktopHistory()
        try await retryDelivery()
        try await durableDelivery()
        try largeHistory()
        if ProcessInfo.processInfo.environment["STUDIO_PERF"] != nil { return }
        try recentDesktopReplay()
        try batchReplay()
        try standaloneAttachmentHistory()
        try await approvalDecisions()
        try joinedActivity()
        try publicHistory()
        try chatHistory()
        try await commandHistory()
        try await fileHistory()
        typealias Frame = StudioSessionFrame
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        let inbox = StudioInbox(storageRoot: root)
        let peers = ["a", "b"].map {
            StudioRoster.Device(deviceId: $0, deviceName: "测试设备", platform: "mac",
                                imUserId: "im-" + $0, expires: 4_000_000_000_000)
        }
        let roster = StudioRoster(appId: "maistudio", ownerId: "account", human: "phone", devices: peers, mock: nil)
        try inbox.install(roster, owner: "account", login: "phone")
        // Both computers deliberately use the same hostname. Their labels
        // must stay distinct even after the server returns the reverse order.
        let names = peers.map { inbox.friendName($0, nickname: "小麦") }
        precondition(Set(names).count == peers.count)
        precondition(names.allSatisfy { $0.hasPrefix("小麦 · 测试设备") })
        precondition(inbox.friendName(peers[0], nickname: "  ").hasPrefix("account · 测试设备"))
        precondition(inbox.friendName(peers[0], nickname: " 新昵称 ").hasPrefix("新昵称 · 测试设备"))
        try inbox.install(StudioRoster(appId: "maistudio", ownerId: "account", human: "phone",
            devices: Array(peers.reversed()), mock: nil), owner: "account", login: "phone")
        precondition(peers.map { inbox.friendName($0, nickname: "小麦") } == names)
        precondition(inbox.friends.allSatisfy { $0.sessionCount == 0 })
        let pc = StudioRoster.Device(deviceId: "00", deviceName: "测试设备", platform: "windows",
                                    imUserId: "im-pc", expires: peers[0].expires)
        try inbox.install(.init(appId: "maistudio", ownerId: "account", human: "phone",
                                devices: [pc] + peers, mock: nil), owner: "account", login: "phone")
        precondition(inbox.friends.map(\.id) == ["a", "b", "00"])
        precondition(inbox.friends.allSatisfy { $0.sessionCount == 0 })
        try inbox.install(roster, owner: "account", login: "phone")
        var outgoing: [Frame] = []
        inbox.send = { login, peer, bytes in
            let p = try Frame.decode(bytes)
            precondition(login == "phone" && peer == "im-" + p.to.device && p.from == Frame.phone)
            outgoing.append(p)
        }
        func reply(_ f: Frame, _ kind: String, _ text: String, _ session: String,
                   sender: String? = nil, key: String? = nil, agent: String? = nil) throws {
            var p = Frame(ns: Frame.namespace, v: 1, id: UUID().uuidString, kind: kind,
                          from: .init(device: f.to.device, session: session), to: Frame.phone,
                          text: text, replyTo: key ?? f.id)
            p.agent = agent
            let wire = try p.encoded()
            inbox.receive(login: "phone", sender: sender ?? "im-" + f.to.device, frame: try Frame.decode(wire))
        }
        for device in peers {
            inbox.list(device.id)
            await Task.yield()
            let request = try require(outgoing.last)
            precondition(request.to.session == "catalog" && request.to.device == device.id)
            try reply(request, "session", "旧目录", "stale", key: "unrelated")
            let address = Frame.Address(device: device.id, session: "s1")
            try reply(request, "session", "测试", "s1", agent: device.id == "a" ? "codex" : "antigravity")
            precondition(inbox.agent(at: address) == nil)
            precondition(inbox.sessions[device.id] == nil)
            precondition(inbox.friends.first { $0.id == device.id }?.sessionCount == 0)
            try reply(request, "end", "sessions", "catalog")
            precondition(inbox.friends.first { $0.id == device.id }?.sessionCount == 1)
            precondition(inbox.sessions[device.id] == ["s1":"测试"])
            precondition(inbox.agent(at: address) == (device.id == "a" ? .codex : .antigravity))
        }
        let text = "第一行\n第二行 🇨🇳\n\n原样保留"
        let a = Frame.Address(device: "a", session: "s1")
        let b = Frame.Address(device: "b", session: "s1")
        try await inbox.input(a, text: text)
        precondition(inbox.turns[a]?.last?.status == "已发送" && inbox.pending(at:a).isEmpty)
        let input = try require(outgoing.last)
        precondition(input.text == text)
        try await inbox.input(b, text: "另一台")
        try reply(input, "result", "错误身份", "s1", sender: "im-b")
        try reply(input, "error", "错误会话", "s2")
        try reply(input, "error", "未知请求", "s1", key: "other")
        precondition(inbox.turns[a]?.first?.response == nil)
        try reply(input, "receipt", "ok", "s1")
        precondition(inbox.turns[a]?.first?.status == "已接收")
        try reply(input, "progress", #"{"state":"approval"}"#, "s1")
        precondition(inbox.turns[a]?.first?.status == "请在电脑上审批")
        try reply(input, "result", text, "s1")
        try reply(input, "progress", #"{"state":"running"}"#, "s1")
        try reply(input, "error", "重复", "s1")
        precondition(inbox.turns[a]?.first?.response == text && inbox.turns[a]?.first?.status == "已完成")
        precondition(inbox.unread[a] == 1 && inbox.unread[b] == nil && inbox.turns[b]?.first?.response == nil)
        inbox.reading(a)
        precondition(inbox.unread.isEmpty)
        let invalid = Frame.input(device: "a", session: "s1", text: String(repeating: "测", count: 2700))
        precondition((try? invalid.encoded()) == nil)
        precondition((try? Frame.list(device: "owner").encoded()) == nil)
        precondition((try? Frame.decode(Data(repeating: 0, count: 10001))) == nil)
        // Incoming native file callbacks carry no executable command. Exercise
        // the actual reducer with owned bytes, including late and repeated shares.
        let bytes = Data("原始字节\n第二行".utf8)
        let file = try StudioFile(.init(kind: "file", name: "联调.txt", size: bytes.count))
        try bytes.write(to: file.url)
        try file.verify()
        var issued: StudioFileEnvelope?
        inbox.sendFile = { _, _, wire, local in
            issued = try StudioFileEnvelope.decode(wire)
            let disk = try Data(contentsOf: local.url)
            precondition(bytes == disk)
        }
        try await inbox.input(a, text: "", file: file)
        let uploaded = try require(issued)
        precondition(uploaded.studio.text.isEmpty && (try? uploaded.studio.encoded()) == nil)
        for name in ["studio-voice-1s.m4a", "image.png", "file.txt"] {
            let attachment = StudioAttachment(kind:name.hasSuffix(".png") ? "image" : "file",name:name,size:30)
            for caption in ["", "   ", "  保留原文  "] {
                let value = StudioFileEnvelope.input(device:"pc",session:"room",text:caption,attachment:attachment)
                let parsed = try StudioFileEnvelope.decode(value.encoded())
                precondition(parsed.studio.text == (caption.trimmingCharacters(in:.whitespaces).isEmpty ? "" : caption))
            }
        }
        func share(_ id: String, _ reply: String?) throws -> StudioFileEnvelope {
            let e = StudioFileEnvelope(namespace: "multi-ai-code", version: 2, origin: "machine",
                attachment: file.info, studio: .init(ns: Frame.namespace, v: 1, id: id, kind: "attachment",
                from: a, to: Frame.phone, text: "附件", replyTo: reply))
            return try StudioFileEnvelope.decode(e.encoded())
        }
        let copy: StudioInbox.Download = { url, done in
            do { try bytes.write(to: url); done(true) } catch { done(false) }
        }
        let first = try share("first", uploaded.studio.id)
        inbox.receiveFile(login: "phone", sender: "im-b", envelope: first) { _,_ in fatalError() }
        inbox.receiveFile(login: "phone", sender: "im-a", envelope: try share("bad", "missing")) { _,_ in fatalError() }
        inbox.receiveFile(login: "phone", sender: "im-a", envelope: first, download: copy)
        inbox.receiveFile(login: "phone", sender: "im-a", envelope: first) { _,_ in fatalError() }
        precondition(inbox.turns[a]?.last?.response == nil)
        try reply(uploaded.studio, "result", "结束", "s1")
        inbox.receiveFile(login: "phone", sender: "im-a", envelope: try share("late", uploaded.studio.id), download: copy)
        inbox.receiveFile(login: "phone", sender: "im-a", envelope: try share("standalone", nil), download: copy)
        try await Task.sleep(nanoseconds: 50_000_000)
        let rows = try require(inbox.turns[a])
        precondition(rows.count == 3 && rows[1].attachments.count == 2 && rows[1].response == "结束")
        precondition(rows[2].standalone && rows[2].attachments.count == 1)
        for item in rows.flatMap(\.attachments) {
            let content = try Data(contentsOf: require(item.file).url)
            precondition(content == bytes)
        }
        for name in ["../x", "x/y", "x\\y", ".", "..", String(repeating: "界", count: 61)] {
            precondition((try? StudioAttachment(kind: "file", name: name, size: 1).validate()) == nil)
        }
        let image = StudioAttachment(kind: "image", name: "图.png", size: 20971520)
        let normal = Data(#"{"namespace":"multi-ai-code","version":2,"origin":"human"}"#.utf8)
        precondition(StudioFileEnvelope.ordinary(StudioFileEnvelope.adding(image, to: normal)) == image)
        precondition(StudioFileEnvelope.owns(Data(#"{"studio":null}"#.utf8)))
        for (kind, name, mb) in [("image","p.png",28), ("file","studio-voice-2s.m4a",28),
                                 ("file","n",100), ("file","clip.mov",100)] {
            let size = mb * 1024 * 1024
            try StudioAttachment(kind:kind,name:name,size:size).validate()
            precondition((try? StudioAttachment(kind:kind,name:name,size:size + 1).validate()) == nil)
        }
        precondition((try? StudioAttachment(kind:"image",name:"n.pdf",size:42).validate()) == nil)
        precondition((try? StudioFileEnvelope.input(device:"a",session:"x",text:String(repeating:"图",count:333),
                                                   attachment:image).encoded()) == nil)
        let png = try require(Data(base64Encoded:"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII="))
        let original = try StudioFile(.init(kind:"image",name:"图.png",size:png.count))
        try png.write(to:original.url)
        let selected = try StudioFile.importing(original.url,image:true)
        let selectedBytes = try Data(contentsOf:selected.url)
        precondition(selectedBytes == png)
        try Data(repeating:0,count:png.count).write(to:selected.url)
        precondition((try? selected.verify()) == nil)
        inbox.setDraft("draft A", file: original, at: a)
        inbox.setDraft("draft B", file: nil, at: b)
        let unread = inbox.unread
        let reopened = StudioInbox(storageRoot: root)
        try reopened.install(roster, owner: "account", login: "phone")
        precondition(reopened.unread == unread)
        precondition(reopened.draft(a).text == "draft A" && reopened.draft(b).text == "draft B")
        let restoredImage = try Data(contentsOf: require(reopened.draft(a).file).url)
        precondition(restoredImage == png)
        let restoredTurns = try require(reopened.turns[a])
        precondition(restoredTurns.count == 3 && restoredTurns[1].response == "结束")
        for item in restoredTurns.flatMap(\.attachments) {
            let restored = try Data(contentsOf: require(item.file).url)
            precondition(restored == bytes)
        }
        // A separate viewer receives only a projection. Replayed progress
        // must not reopen a completed turn or create another unread row.
        let observer = StudioInbox(storageRoot: root)
        var viewerRoster = roster
        viewerRoster.devices[0].transport = "maiim"
        viewerRoster.devices[0].grantId = "first-grant"
        try observer.install(viewerRoster, owner: "account", login: "phone")
        let projection = Frame.input(device: "a", session: "shared", text: "from Mac")
        precondition(observer.mirror(projection, file: nil))
        precondition(observer.mirror(projection, file: nil))
        func observed(_ kind: String, _ text: String) {
            let event = Frame(ns: Frame.namespace, v: 1, id: UUID().uuidString, kind: kind,
                              from: projection.to, to: Frame.phone, text: text, replyTo: projection.id)
            observer.receive(login: "phone", sender: "im-a", frame: event)
        }
        observed("progress", #"{"state":"running"}"#)
        observed("progress", #"{"state":"item","kind":"tool"}"#)
        let started = observer.turns[projection.to]?.first?.phaseStarted
        precondition(started != nil && observer.turns[projection.to]?.first?.usingTool == true)
        observed("progress", #"{"state":"item","kind":"command"}"#)
        precondition(observer.turns[projection.to]?.first?.phaseStarted == started)
        observed("progress", #"{"state":"running"}"#)
        precondition(observer.turns[projection.to]?.first?.usingTool == false)
        observed("result", "complete")
        observed("progress", #"{"state":"running"}"#)
        observed("result", "duplicate")
        precondition(observer.turns[projection.to]?.count == 1)
        precondition(observer.turns[projection.to]?.first?.response == "complete")
        precondition(observer.turns[projection.to]?.first?.status == "已完成")
        precondition(observer.unread[projection.to] == 1)
        // 路由绑定当前账号及授权代次。旧推送不能唤起同名的新授权会话。
        let previousKey = "e1c00261c211f9e2d2025c9b7e4cb285c259796e37f84a11ca55de4bb5f2c8ab"
        let currentKey = "b9357b1726297afb3bcc327912e9dd6253d9c7854d72396a55f6414630941321"
        precondition(observer.notificationAddress(previousKey) == projection.to)
        precondition(observer.notificationAddress(currentKey) == nil)
        // 断开后不等网络即可从本机恢复。缓存设备不具备发送权限。
        let cold = StudioInbox(storageRoot: root)
        cold.openHistory(owner: "account", login: "phone")
        precondition(cold.notificationAddress(previousKey) == nil)
        precondition(cold.friends.contains { $0.id == "a" && !$0.device.active })
        precondition(cold.turns[projection.to]?.first?.response == "complete")
        var offline = viewerRoster
        offline.devices.removeAll()
        try cold.install(offline, owner: "account", login: "phone")
        precondition(cold.sessions["a"]?["shared"] != nil)
        do {
            try await cold.input(projection.to, text: "offline")
            preconditionFailure("cached roster must not authorize delivery")
        } catch is StudioSessionFrame.InvalidFrame {}
        try cold.install(viewerRoster, owner: "account", login: "phone")
        precondition(cold.turns[projection.to]?.first?.archived != true)
        let pending = Frame.input(device: "a", session: "shared", text: "previous grant")
        precondition(observer.mirror(pending, file: nil))
        viewerRoster.devices[0].grantId = "renewed-grant"
        try observer.install(viewerRoster, owner: "account", login: "phone")
        precondition(observer.turns[projection.to]?.first?.response == "complete")
        precondition(observer.notificationAddress(previousKey) == nil)
        precondition(observer.notificationAddress(currentKey) == projection.to)
        precondition(observer.turns[projection.to]?.last?.archived == true)
        let late = Frame(ns: Frame.namespace, v: 1, id: UUID().uuidString, kind: "result",
            from: pending.to, to: Frame.phone, text: "wrong grant", replyTo: pending.id)
        observer.receive(login: "phone", sender: "im-a", frame: late)
        precondition(observer.turns[pending.to]?.last?.response == nil && !observer.canAssociate(late))
        let restarted = StudioInbox(storageRoot: root)
        restarted.openHistory(owner: "account", login: "phone")
        precondition(restarted.turns[projection.to]?.first?.response == "complete")
        var catalog: Frame?
        restarted.send = { _, _, data in
            let request = try Frame.decode(data)
            if request.to.device == "a" { catalog = request }
        }
        try restarted.install(viewerRoster, owner: "account", login: "phone")
        await Task.yield()
        let listing = try require(catalog)
        func end(_ id: String) {
            restarted.receive(login: "phone", sender: "im-a", frame: Frame(ns: Frame.namespace,
                v: 1, id: UUID().uuidString, kind: "end", from: listing.to, to: Frame.phone, text: "done", replyTo: id))
        }
        end("stale")
        precondition(restarted.sessions["a"]?["shared"] != nil)
        end(listing.id)
        precondition(restarted.notificationAddress(currentKey) == nil)
        precondition(restarted.sessions["a"]?.isEmpty == true && restarted.unread[projection.to] == nil)
        restarted.openHistory(owner: "account", login: "different")
        precondition(restarted.friends.isEmpty && restarted.turns.isEmpty)
        let foreign = StudioRoster(appId: "maistudio", ownerId: "other", human: "phone", devices: peers, mock: nil)
        try reopened.install(foreign, owner: "other", login: "phone")
        precondition(reopened.turns.isEmpty && reopened.draft(a).text.isEmpty && reopened.unread.isEmpty)
        inbox.reset()
        precondition(inbox.turns.isEmpty && inbox.devices.isEmpty && inbox.sessions.isEmpty)
        // A new phone with no active roster sees only its own published directory.
        let directory = StudioInbox(storageRoot: root)
        directory.openHistory(owner: "fresh", login: "phone")
        let entry = StudioDirectory.Entry(deviceId: "a", imUserId: "im-a", deviceName: "Desk", platform: "mac",
                                          revision: 2, titles: ["s1":"latest"], agents: ["s1":"antigravity"])
        directory.applyDirectory(entry, owner: "other")
        precondition(directory.devices.isEmpty)
        directory.applyDirectory(entry, owner: "fresh")
        precondition(directory.friends.first?.sessionCount == 1)
        directory.applyDirectory(.init(deviceId: "a", imUserId: "im-a", deviceName: "Desk",
            platform: "mac", revision: 1, titles: ["s1":"stale"]), owner: "fresh")
        precondition(directory.sessions["a"]?["s1"] == "latest" && directory.devices.first?.active == false)
        precondition(directory.agent(at: a) == .antigravity)
        var queued: Frame?
        directory.enqueue = { login, installation, frame, _ in
            precondition(login == "phone" && installation == "im-a" && frame.to == a)
            queued = frame
            return 4_000_000_000_000
        }
        try await directory.input(a, text: "later")
        let deferred = try require(queued)
        let offlinePeer = try require(directory.devices.first)
        let accepted = try require(directory.turns[a]?.first)
        precondition(accepted.status == "已发送" && !accepted.canRetry && directory.pending(at:a).isEmpty)
        let stored = await directory.storeDelivery(for:offlinePeer) { true }
        precondition(stored)
        let again = StudioInbox(storageRoot: root)
        again.openHistory(owner: "fresh", login: "phone")
        precondition(again.agent(at: a) == .antigravity)
        precondition(again.turns[a]?.first?.queuedUntil == 4_000_000_000_000)
        precondition(again.turns[a]?.first?.status == "已发送" && again.lines(at:a).first?.deliveryFailed == false)
        precondition(again.friends.first?.sessionCount == 1)
        try again.install(.init(appId: "maistudio", ownerId: "fresh", human: "phone",
            devices: [viewerRoster.devices[0]], mock: nil), owner: "fresh", login: "phone")
        let delivered = Frame(ns: Frame.namespace,v: 1,id: "final",kind: "result",from:a,to:Frame.phone,
                              text:"completed later",replyTo:deferred.id)
        again.receive(login: "phone", sender: "im-a", frame: delivered)
        precondition(again.turns[a]?.count == 1 && again.turns[a]?.first?.response == "completed later")
        // An incoming copy can precede the server directory. Keep the same
        // message and room while replacing the temporary title with the real one.
        let roomId = UUID().uuidString.lowercased()
        let early = Frame.input(device: "a", session: roomId, text: "first")
        precondition(again.mirror(early, file: nil))
        precondition(again.displayTitle(early.to) == "工作站会话")
        precondition(again.friends.first?.sessionCount == 1)
        again.applyDirectory(.init(deviceId: "a", imUserId: "im-a", deviceName: "Desk", platform: "mac",
            revision: 3, titles: [roomId:"New project"]), owner: "fresh")
        precondition(again.displayTitle(early.to) == "New project")
        precondition(again.turns[early.to]?.first?.id == early.id)
        for (revision, titles) in [(4, ["s1":"", "s2":"new"]), (5, [:])] {
            again.applyDirectory(.init(deviceId: "a", imUserId: "im-a", deviceName: "Desk", platform: "mac",
                revision: Int64(revision), titles: titles), owner: "fresh")
            precondition(again.friends.first { $0.id == "a" }?.sessionCount == titles.count)
        }
        print("Studio inbox routing and wire checks passed")
    }
    static func require<T>(_ value: T?) throws -> T {
        guard let value else { throw StudioSessionFrame.InvalidFrame() }
        return value
    }
}
