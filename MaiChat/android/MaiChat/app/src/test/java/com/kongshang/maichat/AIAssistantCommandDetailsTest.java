// 文件作用：验证 Creator 命令详情按三段投影，不改原参数或分页字节。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import org.json.JSONObject;
import org.junit.Test;

public final class AIAssistantCommandDetailsTest {
    private JSONObject part(String tool, String input, String output) throws Exception {
        return new JSONObject().put("kind", "tool").put("tool", tool)
            .put("input", input).put("output", output).put("error", "");
    }
    @Test public void inlineShellSplitsOnlyDirectoryAndPreservesScript() throws Exception {
        String script = "python3 - <<'PY'\n\tprint('中文 😀')\n\nPY\n";
        JSONObject args = new JSONObject().put("cmd", script).put("workdir", "/owned/work");
        JSONObject part = part("exec_command", args.toString(), "owned output");
        String raw = part.toString();
        assertEquals("参数\n" + script + "\n\n工作目录\n/owned/work\n\n输出\nowned output",
            AIAssistantToolDetails.displayText(part, null));
        assertEquals(raw, part.toString());
    }
    @Test public void additionalArgumentsStayVisibleAndNoDirectoryIsInvented() throws Exception {
        JSONObject args = new JSONObject().put("cmd", "pwd").put("max_output_tokens", 12).put("tty", true);
        String text = AIAssistantToolDetails.displayText(part("shell", args.toString(), "ok"), null);
        assertTrue(text.startsWith("参数\npwd\n\n其他参数\n"));
        assertTrue(text.contains("\"max_output_tokens\": 12"));
        assertTrue(text.contains("\"tty\": true"));
        assertTrue(text.contains("\n\n工作目录\n（未提供）\n\n输出\nok"));
    }
    @Test public void unknownToolInputIsNeverInterpretedAsAShellCommand() throws Exception {
        String raw = "{\"cmd\":\"literal data\",\"workdir\":\"literal path\"}";
        String text = AIAssistantToolDetails.displayText(part("owned_custom_tool", raw, "ok"), null);
        assertTrue(text.startsWith("参数\n" + raw));
        assertFalse(text.contains("工作目录\n"));
    }
    @Test public void partialInputPageKeepsRawJsonAndWaitsForCompleteDirectory() throws Exception {
        JSONObject metadata = new JSONObject().put("tool", "exec_command").put("detailsAvailable", true);
        String fragment = "{\"cmd\":\"pwd\",\"workdir\":\"/looks/complete\"}";
        JSONObject cached = new JSONObject().put("input", new JSONObject().put("text", fragment).put("hasMore", true));
        String raw = cached.toString();
        String text = AIAssistantToolDetails.displayText(metadata, cached);
        assertTrue(text.startsWith("参数\n" + fragment));
        assertTrue(text.contains("工作目录\n（参数尚未读全）"));
        assertEquals(raw, cached.toString());
    }
    @Test public void completePagesUseActualDirectoryFromShellReceipt() throws Exception {
        JSONObject metadata = new JSONObject().put("tool", "exec_command").put("detailsAvailable", true);
        JSONObject cached = new JSONObject()
            .put("input", new JSONObject().put("text", "{\"cmd\":\"pwd\",\"workdir\":\"relative\"}"))
            .put("output", new JSONObject().put("text", "{\"initial_working_directory\":\"/owned/relative\",\"output\":\"ok\"}"));
        String raw = cached.toString();
        String text = AIAssistantToolDetails.displayText(metadata, cached);
        assertTrue(text.startsWith("参数\npwd\n\n工作目录\n/owned/relative\n\n输出\n"));
        assertTrue(text.contains("\"output\":\"ok\""));
        assertEquals(raw, cached.toString());
    }
    @Test public void invalidDirectoryIsKeptInArgumentsWithoutBeingTreatedAsAPath() throws Exception {
        JSONObject args = new JSONObject().put("cmd", "pwd").put("workdir", 42);
        String text = AIAssistantToolDetails.displayText(part("exec_command", args.toString(), "ok"), null);
        assertTrue(text.contains("\"workdir\": 42"));
        assertTrue(text.contains("工作目录\n（未提供）"));
    }
    @Test public void malformedOrTrailingArgumentTextIsNeverHiddenByPermissiveJsonParsing() throws Exception {
        for (String raw : new String[] {"{\"cmd\":\"pwd\",\"workdir\":\"/owned\"}\nTRAILING",
                "{'cmd':'pwd','workdir':'/owned'}", "{cmd:pwd,workdir:'/owned'}",
                "{\"cmd\":\"pwd\\'\",\"workdir\":\"/owned\"}",
                "{\"cmd\":\"pwd\nuname\",\"workdir\":\"/owned\"}"}) {
            String text = AIAssistantToolDetails.displayText(part("exec_command", raw, "failed"), null);
            assertTrue(raw, text.startsWith("参数\n" + raw + "\n\n工作目录\n（未提供）"));
        }
    }
    @Test public void malformedReceiptCannotClaimAnActualWorkingDirectory() throws Exception {
        String text = AIAssistantToolDetails.displayText(part("exec_command", "{\"cmd\":\"pwd\"}",
            "{\"initial_working_directory\":\"/not/verified\"}\nTRAILING"), null);
        assertTrue(text.contains("工作目录\n（未提供）"));
        assertTrue(text.contains("TRAILING"));
    }
}
