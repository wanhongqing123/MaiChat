// Public status only. Never infer success from a missing status or a zero exit code.
package com.kongshang.maichat;

import java.util.Locale;
import org.json.JSONObject;

final class ConversationToolStatus {
    private ConversationToolStatus() { }

    static String phase(JSONObject part) {
        return phase(part.optString("state"), part);
    }

    static String phase(String state, JSONObject part) {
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

    // Only display names are normalized. Keep wire names for detail reads,
    // revisions and action routing. A duration is never a command argument.
    static String displayName(String name) {
        return "commandExecution".equals(name) || "exec_command".equals(name)
            || "shell".equalsIgnoreCase(name) ? "Shell" : name;
    }

    static String metadata(JSONObject item) {
        if (item == null) return "";
        Object raw = item.opt("durationMs");
        double millis = raw instanceof Number ? ((Number) raw).doubleValue() : -1;
        String duration = "";
        if (Double.isFinite(millis) && millis >= 0)
            duration = millis < 1000 ? Math.round(millis) + " 毫秒"
                : String.format(Locale.ROOT, "%.2f 秒", millis / 1000);
        if (!(item.opt("exitCode") instanceof Number)) return duration;
        return (duration.isEmpty() ? "" : duration + " · ") + "退出码 " + item.optInt("exitCode");
    }

    // Keep the same priority as the shared IM summary when states are mixed.
    static final class Summary {
        private int shells;
        private int count, denied, canceled;
        private boolean running, pending, failed, unknown;
        void add(String name, String phase) {
            if ("Shell".equals(displayName(name))) ++shells;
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
        String title() { return title(false); }
        String title(boolean external) {
            if (count == 0) return "";
            String status = running ? "运行中" : pending ? "等待授权" : failed ? "有失败"
                : denied == count ? "已拒绝" : denied > 0 ? "有拒绝"
                : canceled == count ? "已取消" : canceled > 0 ? "部分取消"
                : unknown ? "状态未知" : "已完成";
            int others = count - shells;
            String category = external ? "工具调用 " : "内置工具调用 ";
            return (others == 0 ? "" : category + others + " 次 · ")
                + (shells == 0 ? "" : "Shell 执行 " + shells + " 次 · ") + status;
        }
    }
}
