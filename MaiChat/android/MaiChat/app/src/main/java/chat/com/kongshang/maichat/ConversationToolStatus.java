// Public status only. Never infer success from a missing status or a zero exit code.
package com.kongshang.maichat;

import java.util.LinkedHashMap;
import java.util.Map;
import org.json.JSONObject;

final class ConversationToolStatus {
    private ConversationToolStatus() { }

    static String phase(JSONObject part) {
        String state = part.optString("state");
        switch (state) {
            case "declined": return "declined";
            case "interrupted": case "cancelled": case "canceled": return "canceled";
            case "running": case "in_progress": case "inProgress": return "running";
            case "pending": return "pending";
            case "error": case "failed": return "error";
        }
        Object exit = part.opt("exitCode");
        if ((exit instanceof Integer || exit instanceof Long) && ((Number)exit).longValue() != 0)
            return "error";
        return "completed".equals(state) ? "completed" : "unknown";
    }

    static String label(String phase) {
        switch (phase) {
            case "declined": return "已拒绝";
            case "canceled": return "已取消";
            case "completed": return "已完成";
            case "pending": return "等待授权";
            case "running": return "正在运行";
            case "error": return "失败";
            default: return "状态未知";
        }
    }

    // Keep the same priority as the shared IM summary when states are mixed.
    static final class Summary {
        private final Map<String,Integer> names = new LinkedHashMap<>();
        private int count, denied, canceled;
        private boolean running, pending, failed, unknown;
        void add(String name, String phase) {
            names.put(name, names.getOrDefault(name, 0) + 1);
            ++count;
            switch (phase) {
                case "running": running = true; break;
                case "pending": pending = true; break;
                case "error": failed = true; break;
                case "declined": ++denied; break;
                case "canceled": ++canceled; break;
                case "completed": break;
                default: unknown = true;
            }
        }
        String title() {
            if (count == 0) return "";
            String status = running ? "运行中" : pending ? "等待授权" : failed ? "有失败"
                : denied == count ? "已拒绝" : denied > 0 ? "有拒绝"
                : canceled == count ? "已取消" : canceled > 0 ? "部分取消"
                : unknown ? "状态未知" : "已完成";
            StringBuilder title = new StringBuilder("工具调用 ").append(count).append(" 次，").append(status);
            for (Map.Entry<String,Integer> name : names.entrySet())
                title.append(" · ").append(name.getKey()).append(" ×").append(name.getValue());
            return title.toString();
        }
    }
}
