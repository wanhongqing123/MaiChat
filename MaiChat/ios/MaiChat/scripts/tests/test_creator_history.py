"""Run the Creator timeline against synthetic history without a device or a live account."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


MODEL = Path(__file__).resolve().parents[2] / "MaiChat/Assistant/AIAssistantModel.swift"


class CreatorHistoryTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("swiftc"), "Swift compiler required")
    def test_long_reply_with_interleaved_questions_and_tools(self):
        # The app target owns these types. Compile its Foundation-only declarations
        # directly so the test exercises the same ordering as page and row prep.
        source = MODEL.read_text(encoding="utf-8")
        swift = ["import Foundation"]
        for name in ("AIRemoteImageMetadata", "AIPart", "AIMessage"):
            start = source.index(f"struct {name}:")
            swift.append(source[start:source.index("\n}", start) + 2])
        start = source.index("    nonisolated private static func coreIdTime")
        end = source.index("    private var currentAcceptedQuestionAnswers", start)
        payload = MODEL.with_name("AIOutgoingMessagePayload.swift").read_text(encoding="utf-8")
        merger = payload[payload.index("enum AICreatorTimelineItem:"):]
        swift.extend(["enum Timeline {", source[start:end], "}", r"""
// No transport or account needed to order an already selected outbox.
struct AIOutgoingMessageRow {
    struct Entry { let requestID: String }
    let entry: Entry
    let sentMillis: Int64
}
""", merger, r'''
func row(_ id: String, _ time: Int64, _ parts: [AIPart], turn: String = "turn") -> AIMessage {
    AIMessage(id: id, role: "assistant", created: time, completed: time + 1,
              active: false, parts: parts, sessionId: "room", turnId: turn)
}
let parts = (1...512).map {
    AIPart(id: "part-\($0)", kind: "text", text: "line \($0)", created: Int64($0))
}
let reply = row("reply", 1, parts)
precondition(Timeline.questionDisplayTimeline([reply]) == [reply])
let question = row("question", 256, [
    AIPart(id: "question", kind: "tool", tool: "question", input: #"{"question":"continue?"}"#)
])
func tool(_ id: String, _ time: Int64, turn: String = "turn") -> AIMessage {
    row(id, time, [AIPart(id: id, kind: "tool", tool: "shell")], turn: turn)
}
let rows = Timeline.questionDisplayTimeline([
    tool("c", 602, turn: "next"), question, tool("b", 601), reply, tool("a", 600)
])
// At equal timestamps the legacy IDs place "question" before "reply:000255".
precondition(rows.map(\.displayIdentity) == ["reply", "question", "reply:segment:part-256", "a", "c"])
precondition(!rows[0].isLastDisplayFragment && rows[2].isLastDisplayFragment)
precondition(rows[0].parts + rows[2].parts == parts && rows[2].sourceParts == parts)
precondition(rows[3].isAtomicToolRun && rows[3].parts.map(\.id) == ["a", "b"])
precondition(rows[3].completed == 602 && rows[3].sourceMessageID(for: rows[3].parts[1]) == "b")
// Two failed recordings before successful replies. A failed image between
// two parts of one reply must also keep its original position after reload.
let pending = [("voice1", -2), ("voice2", -1), ("photo", 256), ("later", 900)].map {
    AIOutgoingMessageRow(entry: .init(requestID:$0.0), sentMillis:Int64($0.1))
}
let split = Timeline.questionDisplayTimeline([reply], separatingAt:pending.map(\.sentMillis))
let merged = AICreatorTimelineItem.merge(split, with:pending)
precondition(merged.map(\.id) == ["outgoing-voice1","outgoing-voice2","reply","outgoing-photo",
                                "reply:segment:part-257","outgoing-later"])
precondition(split[0].parts + split[1].parts == parts)
precondition(split[0].created == split[1].created && split[1].displayTime == 257)
precondition(AICreatorTimelineItem.merge([], with:pending).count == 4)
let tools = Timeline.questionDisplayTimeline([tool("b", 601),tool("a", 600)], separatingAt:[600])
precondition(tools.map(\.id) == ["a", "b"])

'''])
        with tempfile.TemporaryDirectory() as directory:
            main = Path(directory) / "main.swift"
            executable = main.with_suffix("")
            main.write_text("\n".join(swift), encoding="utf-8")
            subprocess.run(["swiftc", "-O", main, "-o", executable], check=True)
            subprocess.run([executable], cwd=directory, check=True)

    @unittest.skipUnless(shutil.which("swiftc"), "Swift compiler required")
    def test_late_page_and_config_keep_latest_unread_count(self):
        # The worker can deliver room.unread between request and response.
        # Exercise both merge sites with a snapshot taken before the read.
        source = MODEL.read_text(encoding="utf-8")
        start = source.index("struct AIRemoteSession:")
        session = source[start:source.index("\n}", start) + 2]
        start = source.index("        var source =", source.index("private func applyRemotePage("))
        history = source[start:source.index("        if let busy = page.busy", start)]
        end = source.index("            current.model = model; current.reasoningEffort = effort;",
                           source.index("latestModelCommandByRemote.removeValue(forKey: owner.id)"))
        config = source[source.rindex("            var current =", 0, end):end]
        swift = """
import Foundation
%s
let owner = AIRemoteSession(sessionID: "room", title: "Room", updatedAt: nil, busy: false,
    deviceSlot: "mac", deviceName: "Mac", deviceID: "device", loginSessionID: "login",
    online: true, sessionEpoch: "one", unreadCount: 7)
var other = owner
other.sessionEpoch = "two"
other.unreadCount = 9
var remoteSessions = [other, owner]
func page(_ source: AIRemoteSession) -> Int? {
%s
    source.busy = true
    return source.unreadCount
}
func settings(_ owner: AIRemoteSession) -> Int? {
%s
    current.model = "test"
    return current.unreadCount
}
for count in [0, 3, 0] {
    remoteSessions[1].unreadCount = count
    precondition(page(owner) == count && settings(owner) == count)
    precondition(page(other) == 9 && settings(other) == 9)
}
""" % (session, history, config)
        with tempfile.TemporaryDirectory() as directory:
            main = Path(directory) / "main.swift"
            main.write_text(swift, encoding="utf-8")
            subprocess.run(["swiftc", main, "-o", main.with_suffix("")], check=True)
            subprocess.run([main.with_suffix("")], cwd=directory, check=True)
