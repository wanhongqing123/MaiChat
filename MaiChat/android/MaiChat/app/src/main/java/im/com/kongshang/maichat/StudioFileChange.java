package com.kongshang.maichat;

import java.io.IOException;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.json.JSONObject;

// FC1 is display data. Paths are labels only and never passed to a filesystem API.
final class StudioFileChange {
    final String path, oldPath, action;
    final int additions, deletions;
    private static final Pattern HUNK = Pattern.compile("^@@ -(\\d{1,10})(?:,\\d+)? \\+(\\d{1,10})(?:,\\d+)? @@.*");

    StudioFileChange(JSONObject file) throws IOException {
        if (file == null || file.length() != (file.has("oldPath") ? 5 : 4)) throw invalid();
        path = relative(file, "path");
        oldPath = file.has("oldPath") ? relative(file, "oldPath") : "";
        action = StudioFrame.string(file, "action");
        if (!action.matches("add|update|delete|rename")) throw invalid();
        additions = count(file.opt("additions"));
        deletions = count(file.opt("deletions"));
    }

    static boolean desktop(String turn) {
        return turn != null && turn.matches("desktop-[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");
    }

    private static IOException invalid() { return new IOException("无效的文件变更"); }

    private static String relative(JSONObject file, String key) throws IOException {
        String path = StudioFrame.string(file,key);
        if (path.trim().isEmpty() || path.matches("^[A-Za-z]:.*") || path.indexOf('\\') >= 0
                || path.chars().anyMatch(Character::isISOControl)) throw invalid();
        for (String segment : path.split("/",-1))
            if (segment.isEmpty() || segment.equals(".") || segment.equals("..")) throw invalid();
        return path;
    }

    private static int count(Object n) throws IOException {
        if (!(n instanceof Integer || n instanceof Long) || ((Number)n).longValue()<0 ||
                ((Number)n).longValue()>Integer.MAX_VALUE) throw invalid();
        return ((Number)n).intValue();
    }

    boolean same(StudioFileChange other) {
        return other != null && path.equals(other.path) && oldPath.equals(other.oldPath)
            && action.equals(other.action) && additions==other.additions && deletions==other.deletions;
    }

    String name() { return path.substring(path.lastIndexOf('/')+1); }
    String label() {
        switch (action) {
            case "add": return "新增";
            case "delete": return "已删除";
            case "rename": return "重命名";
            default: return "修改";
        }
    }
    boolean patch() { return action.equals("update") || action.equals("rename"); }

    interface Line { void append(long oldNumber, long newNumber, char sign, String text); }

    // Parse only actual hunks. Source lines starting with +, - or @@ in a
    // whole-file snapshot are literal, including a missing trailing newline.
    void render(String content, Line sink) {
        long before=1, after=1;
        boolean hunk=false;
        String[] lines=content.split("\n",-1);
        for (int i=0;i<lines.length;i++) {
            String text=lines[i];
            if (i==lines.length-1 && text.isEmpty()) break;
            if (text.endsWith("\r")) text=text.substring(0,text.length()-1);
            if (!patch()) { sink.append(0,after++,' ',text); continue; }
            Matcher m=HUNK.matcher(text);
            if (m.matches()) {
                before=Long.parseLong(m.group(1));
                after=Long.parseLong(m.group(2));
                hunk=true;
                continue;
            }
            if (!hunk && (text.startsWith("--- ") || text.startsWith("+++ "))) continue;
            if (!hunk || text.isEmpty() || " +-".indexOf(text.charAt(0))<0) {
                sink.append(0,0,' ',text);
                continue;
            }
            char sign=text.charAt(0);
            sink.append(sign=='+' ? 0 : before,sign=='-' ? 0 : after,sign,text.substring(1));
            if (sign!='+') before++;
            if (sign!='-') after++;
        }
    }
}
