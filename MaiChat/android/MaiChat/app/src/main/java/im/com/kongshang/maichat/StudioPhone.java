package com.kongshang.maichat;

import java.io.IOException;
import org.json.JSONObject;

// The phone authenticates as itself. Detail reads echo the public grant ID
// from the roster, never the workstation's credential or IM login secret.
final class StudioPhone {
    interface Request {
        JSONObject send(String path, String method, JSONObject body) throws Exception;
    }
    private final Request request;

    // Preserve HTTP status. Only an explicit absence of the roster endpoint
    // allows discovery against the authenticated legacy directory.
    interface Mail {
        Reply post(String operation, JSONObject body) throws Exception;

        // A queued UI operation can expire while the account refreshes access.
        default Reply postWhileCurrent(String operation, JSONObject body, java.util.function.BooleanSupplier current)
                throws Exception {
            if (!current.getAsBoolean()) throw new IOException();
            return post(operation, body);
        }
    }
    static final class Reply {
        final int status;
        final JSONObject body;
        Reply(int status, JSONObject body) { this.status = status; this.body = body; }
        boolean ok() { return status >= 200 && status < 300; }
    }
    final Mail mail;
    final MaiIMAdapter.Objects objects;

    StudioPhone(Request request) { this(request, null); }
    StudioPhone(Request request, Mail mail) { this(request, mail, StudioObjects::transfer); }
    StudioPhone(Request request, Mail mail, MaiIMAdapter.Objects objects) {
        this.request = request;
        this.mail = mail;
        this.objects = objects;
    }

    Reply roster() throws Exception {
        if (mail == null) throw new IOException("此版本不支持工作站名录");
        Reply result = mail.post("roster", new JSONObject());
        if (result.status == 404) return new Reply(404, devices());
        if (!result.ok()) throw new IOException("设备列表读取失败");
        return result;
    }

    JSONObject devices() throws Exception {
        return request.send("auth/studio/devices", "GET", null);
    }

    MaiChatAuthClient.DesktopRequestInfo scan(String raw) throws Exception {
        String id = MaiChatAuthClient.canonicalRequestId(raw);
        JSONObject data = request.send("auth/studio/request/" + id, "GET", null);
        String code = StudioFrame.string(data, "display_code");
        String platform = StudioFrame.string(data, "platform");
        String name = StudioFrame.string(data, "device_name");
        int ttl = data.getInt("expires_in");
        if (!"maistudio".equals(data.opt("app_id")) || !StudioFrame.validDevice(StudioFrame.string(data,"device_id"))
            || !code.matches("[0-9]{6}") || !platform.matches("mac|windows|linux")
            || name.trim().isEmpty() || ttl < 0 || ttl > 120)
            throw new IOException("MaiStudio 登录请求无效");
        return new MaiChatAuthClient.DesktopRequestInfo(platform, code, StudioFrame.string(data,"status"), ttl, name);
    }

    void decide(String raw, String code, boolean approve) throws Exception {
        String id = MaiChatAuthClient.canonicalRequestId(raw);
        MaiChatAuthClient.DesktopRequestInfo info = scan(id);
        if (!info.displayCode.equals(code)) throw new IOException("核对码已变化，请重新扫码");
        if (!info.isAwaitingDecision()) throw new IOException("二维码已过期或已处理");
        JSONObject result = request.send(approve ? "auth/studio/approve" : "auth/studio/deny", "POST",
            new JSONObject().put("request_id",id).put("display_code",code));
        if (!(approve ? "approved" : "denied").equals(result.opt("status")))
            throw new IOException("MaiStudio 登录结果无效");
    }
}
