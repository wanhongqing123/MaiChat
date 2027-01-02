package com.kongshang.maichat;

import java.io.File;
import java.io.IOException;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;

// Android provides I/O only. Every request including cursor advancement,
// grant binding, ACK eligibility and signature validation comes from MaiIM.
final class MaiIMAdapter implements AutoCloseable {
    interface Objects {
        int transfer(JSONObject step, File file, BooleanSupplier current) throws Exception;
    }

    static final class Failure extends IOException {
        final String reason;
        final int status;
        final boolean uncertain;
        Failure(String reason, int status, String stage) {
            super("MaiIM " + reason);
            this.reason = reason;
            this.status = status;
            uncertain = "send".equals(stage) && (status == 0 || status >= 500 || status == 408
                || (status >= 200 && status < 300));
        }
    }

    private final StudioNative sdk;
    private final JSONObject grants;
    private final StudioPhone.Mail network;
    private final Objects objects;
    private final BooleanSupplier current;

    MaiIMAdapter(JSONObject roster, StudioPhone.Mail network, Objects objects, BooleanSupplier current) throws Exception {
        this.network = network;
        this.objects = objects;
        this.current = current;
        JSONObject config = new JSONObject().put("device", "owner").put("self", roster.getString("self"))
            .put("human", roster.getString("human")).put("expires", roster.getLong("expires"))
            .put("peers", roster.getJSONObject("peers")).put("sync_inputs", true);
        grants = roster.has("grants") ? new JSONObject(roster.getJSONObject("grants").toString()) : new JSONObject();
        config.put("grants", grants);
        sdk = new StudioNative(config);
    }

    static JSONObject operation(String name) throws Exception {
        return new JSONObject().put("op", name);
    }

    JSONObject send(StudioFrame frame, StudioFiles original, BooleanSupplier authorized) throws Exception {
        if (original != null) original.verify();
        JSONObject create = operation("create").put("attachment", frame.attachment());
        // An owner never supplies a source session. The shared SDK checks the
        // target installation and grant; catalog/old grants retain v1 framing.
        if ("input".equals(frame.kind) && grants.has(frame.device)) {
            JSONObject target = new JSONObject().put("device", frame.device).put("session", frame.session)
                .put("epoch", grants.getString(frame.device));
            create.put("sessionRoute", new JSONObject().put("to", target))
                .put("id", frame.id).put("text", frame.text);
        } else {
            create.put("frame", frame.outgoing());
        }
        if (frame.approval != null) {
            String grant = frame.approval.device.grant;
            if (original != null || !frame.approval.active() || !grant.equals(grants.opt(frame.device)))
                throw new IOException("审批已失效");
            create.put("target_grant", grant);
        }
        JSONObject message = perform(create, null, authorized).getJSONObject("message");
        if (frame.approval != null && !frame.approval.device.grant.equals(message.opt("target_grant")))
            throw new IOException("审批授权已变更");
        // Preserve the session header across native SDK frame construction.
        // Its validated route, target grant and original input stay intact.
        if ("input".equals(frame.kind))
            message.getJSONObject("frame").put("conversation", frame.outgoing().getJSONObject("conversation"));
        return perform(operation("send").put("message", message), original, authorized).getJSONObject("result");
    }

    JSONObject poll() throws Exception {
        return perform(operation("poll"), null, current).getJSONObject("result");
    }

    void settle(JSONArray ids, boolean retry) throws Exception {
        if (ids.length() == 0) return;
        JSONObject call = operation(retry ? "defer" : "ack").put("ids", ids);
        if (retry) call.put("delay_ms", 3000);
        perform(call, null, current);
    }

    void download(JSONObject message, StudioFiles original, BooleanSupplier authorized) throws Exception {
        perform(operation("download").put("message", message), original, authorized);
        original.verify();
    }

    private JSONObject perform(JSONObject call, StudioFiles original, BooleanSupplier authorized) throws Exception {
        JSONObject step = sdk.call(call);
        int status = 0;
        String stage = "";
        while (step.optBoolean("ok") && step.has("request")) {
            JSONObject request = step.getJSONObject("request");
            String method = request.getString("method");
            stage = "POST".equals(method) ? request.getString("path") : method;
            status = 0;
            long bytes = 0;
            JSONObject response = new JSONObject();
            try {
                if (current.getAsBoolean() && authorized.getAsBoolean()) {
                    if ("POST".equals(method)) {
                        StudioPhone.Reply reply = network.postWhileCurrent(stage, request.getJSONObject("body"),
                            () -> current.getAsBoolean() && authorized.getAsBoolean());
                        status = reply.status;
                        response = reply.body;
                    } else if (original != null && ("PUT".equals(method) || "GET".equals(method))
                            && original.info.size == request.getLong("size")) {
                        status = objects.transfer(request, original.original,
                            () -> current.getAsBoolean() && authorized.getAsBoolean());
                        bytes = original.original.length();
                    }
                }
            } catch (Exception | LinkageError unavailable) {
                // Complete the ticket once even when the host operation throws.
                status = 0;
            }
            step = sdk.call(operation("complete").put("ticket", step.getString("ticket"))
                .put("status", status).put("body", response).put("size", bytes));
        }
        if (!step.optBoolean("ok")) throw new Failure(step.optString("error", "invalid_response"), status, stage);
        if (!current.getAsBoolean() || !authorized.getAsBoolean()) throw new IOException("设备授权已失效");
        return step;
    }

    @Override public void close() { sdk.close(); }
}
