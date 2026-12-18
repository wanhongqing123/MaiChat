// Android projection of the Session protocol. Transport negotiation, binary
// framing, history windows and invocation replay live in MaiSessionReplica.
package com.kongshang.maichat;

import java.io.IOException;
import org.json.JSONArray;
import org.json.JSONObject;

final class AndroidMaiIM {
    private AndroidMaiIM() {}

    static JSONObject advertise(JSONObject presence) throws Exception {
        return presence.put("maiim_version", 1).put("maiim_parts", 1)
            .put("maiim_controls", 1).put("maiim_actions", 1);
    }

    static boolean isControl(String name) {
        return name.equals("stop") || name.equals("permission") || name.equals("answer");
    }

    static final class Request {
        final String op, id, callback, name, target;
        final JSONObject body;
        Request(JSONObject owner, String session, JSONObject action, String callback) throws Exception {
            this.callback = callback;
            name = action.getString("action");
            String intent = action.optString("requestId");
            id = intent.isEmpty() ? callback : intent;
            boolean connector = session.startsWith("hcx_");
            boolean control = isControl(name) && !connector;
            target = control ? action.optString(name.equals("stop") ? "turnId" : "id") : "";
            body = new JSONObject().put("to_slot", owner.getString("device_slot"))
                .put("to_login_session_id", owner.getString("login_session_id"))
                .put("session_id", session).put("request_id", id);
            String epoch = owner.optString("session_epoch");
            JSONArray attachments = action.optJSONArray("attachments");
            String quote = action.optString("quoteMessageId");
            if (control) {
                if (epoch.isEmpty() || owner.optInt("maiim_controls") != 1 || target.isEmpty() ||
                    action.has("attachments")) throw new IOException("请更新所属设备并重新打开会话后操作");
                op = "session.control";
                body.put("session_epoch", epoch).put("action", name).put("target_id", target);
                if (name.equals("permission")) body.put("decision", action.getString("decision"));
                if (name.equals("answer")) body.put("text", action.getString("text"));
            } else if (!connector && name.equals("prompt") && !epoch.isEmpty()
                && (owner.optInt("maiim_parts") == 1 || (attachments == null && quote.isEmpty()))) {
                op = "session.submit";
                body.put("session_epoch", epoch).put("text", action.optString("text"));
                if (attachments != null && attachments.length() > 0) body.put("attachments", attachments);
                if (!quote.isEmpty()) body.put("quoteMessageId", quote);
            } else if (!owner.optString("invoke_epoch").isEmpty() && (connector || !name.equals("prompt"))) {
                op = "session.invoke";
                body.put("invoke_epoch", owner.getString("invoke_epoch")).put("callback_id", callback)
                    .put("operation", action);
            } else {
                // Old devices advertise neither operation capability nor room epoch.
                op = "send";
                body.remove("request_id");
                body.put("kind", "command").put("client_message_id", callback).put("payload", action);
            }
        }
        boolean expectsReceipt() { return op.equals("session.submit") || op.equals("session.control"); }
    }

    // Reconciliation retains only routing and identity, never draft text or attachment paths.
    static final class Pending {
        final String id, callback, slot, login, room, epoch, action, target, senderLogin;
        Pending(Request r, String sender) throws Exception {
            id = r.id; callback = r.callback; action = r.name; target = r.target; senderLogin = sender;
            slot = r.body.getString("to_slot"); login = r.body.getString("to_login_session_id");
            room = r.body.getString("session_id"); epoch = r.body.getString("session_epoch");
        }
        JSONObject query() throws Exception {
            return new JSONObject().put("to_slot", slot).put("to_login_session_id", login)
                .put("session_id", room).put("session_epoch", epoch).put("request_ids", new JSONArray().put(id));
        }
        JSONObject source() throws Exception {
            return new JSONObject().put("from_slot", slot).put("from_login_session_id", login)
                .put("session_id", room).put("session_epoch", epoch);
        }
        JSONObject verified(JSONObject envelope, JSONObject receipt, String sender) throws Exception {
            if (!senderLogin.equals(sender) || !id.equals(receipt.optString("request_id"))) return null;
            if (receipt.has("session_epoch") && !epoch.equals(receipt.optString("session_epoch"))) return null;
            if (envelope != null && (!slot.equals(envelope.optString("from_slot")) ||
                !login.equals(envelope.optString("from_login_session_id")) ||
                !room.equals(envelope.optString("session_id")) || !receipt.has("session_epoch")))
                return null;
            JSONObject result = receipt.optJSONObject("result");
            if (result == null || !(result.opt("ok") instanceof Boolean)) return null;
            boolean ok = result.getBoolean("ok");
            String state = receipt.optString("state");
            if (ok && (result.optBoolean("unknown") || result.optBoolean("delivery_unknown"))) return null;
            if (isControl(action)) {
                if (!action.equals(result.optString("action")) || !target.equals(result.optString("target_id")) ||
                    ok && (!state.equals("applied") || action.equals("answer") &&
                    !target.equals(result.optString("question_id")))) return null;
            } else if (result.has("action") || ok && (!state.equals("received") ||
                !(result.opt("user_message_id") instanceof String) || result.optString("user_message_id").isEmpty())) return null;
            if (!ok && !(state.equals("rejected") || state.equals("unknown"))) return null;
            if (!ok && state.equals("unknown")) result.put("unknown", true);
            if (!ok && !result.has("error")) result.put("error", state.equals("unknown") ?
                "操作结果未知，请核对原会话" : "所属设备未接受操作");
            return new JSONObject().put("type", "command_result").put("command_id", callback)
                .put("request_id", id).put("result", result);
        }
    }

    static JSONObject ownerAction(JSONObject envelope, String login) throws Exception {
        JSONObject input = envelope.getJSONObject("payload");
        String kind = envelope.getString("kind");
        if (login.isEmpty() || !login.equals(envelope.optString("to_login_session_id")) ||
            envelope.optString("session_epoch").isEmpty() || input.optString("request_id").isEmpty())
            throw new IOException("原设备或会话已更换");
        JSONObject action = new JSONObject().put("requestId", input.getString("request_id"));
        if (kind.equals("session.input")) {
            // Text that looks like a command is still a prompt.
            action.put("action", "prompt").put("text", input.getString("text"));
            if (input.has("attachments")) action.put("attachments", input.getJSONArray("attachments"));
            if (input.has("quoteMessageId")) action.put("quoteMessageId", input.getString("quoteMessageId"));
        } else {
            String operation = input.getString("action");
            String key = operation.equals("stop") ? "turnId" : "id";
            if (!kind.equals("session.control") || !isControl(operation) || input.optString(key).isEmpty())
                throw new IOException("无效的会话操作");
            action.put("action", operation).put(key, input.getString(key));
            if (operation.equals("permission")) action.put("decision", input.getString("decision"));
            if (operation.equals("answer")) action.put("text", input.getString("text"));
        }
        return action;
    }

    static JSONObject commit(JSONObject envelope, JSONObject action, JSONObject result) throws Exception {
        String operation = action.getString("action");
        boolean unknown = result == null || !(result.opt("ok") instanceof Boolean)
            || result.optBoolean("unknown") || result.optBoolean("delivery_unknown");
        boolean ok = !unknown && result.getBoolean("ok");
        JSONObject outcome = new JSONObject();
        if (isControl(operation)) {
            String target = action.getString(operation.equals("stop") ? "turnId" : "id");
            outcome.put("action", operation).put("target_id", target);
            if (ok && operation.equals("answer")) {
                if (!target.equals(result.optString("question_id"))) unknown = true;
                else outcome.put("question_id", target);
            }
        } else if (ok) {
            if (!(result.opt("user_message_id") instanceof String) || result.optString("user_message_id").isEmpty())
                unknown = true;
            else outcome.put("user_message_id", result.getString("user_message_id"));
        }
        if (unknown) outcome.put("delivery_unknown", true);
        outcome.put("ok", ok && !unknown);
        return new JSONObject().put("input_id", envelope.getLong("id"))
            .put("request_id", action.getString("requestId")).put("session_id", envelope.getString("session_id"))
            .put("session_epoch", envelope.getString("session_epoch")).put("from_slot", envelope.getString("from_slot"))
            .put("from_login_session_id", envelope.getString("from_login_session_id")).put("result", outcome);
    }
}
