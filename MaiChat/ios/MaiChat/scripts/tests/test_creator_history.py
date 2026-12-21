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
        swift.extend(["enum Timeline {", source[start:end], "}", r'''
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
'''])
        with tempfile.TemporaryDirectory() as directory:
            main = Path(directory) / "main.swift"
            executable = main.with_suffix("")
            main.write_text("\n".join(swift), encoding="utf-8")
            subprocess.run(["swiftc", "-O", main, "-o", executable], check=True)
            subprocess.run([executable], cwd=directory, check=True)
