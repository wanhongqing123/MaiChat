package com.kongshang.maichat;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.UUID;
import java.util.regex.Pattern;
import org.json.JSONObject;

// MaiStudio v1 uses a custom element for text. A file uses the same addresses inside
// v2 cloudCustomData, never a text prefix or a second element in the same message.
final class StudioFrame {
    static final String NS = "maistudio.session";
    static final int MAX_FILE = 100 * 1024 * 1024;
    static final int MAX_IMAGE_VOICE = 28 * 1024 * 1024;
    // Studio v1 represents voice as a file. Ordinary voice has a typed kind.
    static int limit(String kind, String name) {
        return "image".equals(kind) || "voice".equals(kind) ||
            name != null && name.matches("studio-voice-[1-9][0-9]{0,3}s[.]m4a") ? MAX_IMAGE_VOICE : MAX_FILE;
    }
    private static final Pattern ID = Pattern.compile("[a-zA-Z0-9_:@.-]{1,96}");
    private static final Pattern RESERVED = Pattern.compile("(?i)(con|aux|nul|prn|com[1-9]|lpt[1-9])(\\..*)?");
    final String device, session, id, kind, text, replyTo;
    final Attachment file;
    final StudioCommentary.Piece commentary;
    final StudioApproval approval;

    static final class Attachment {
        final String name, kind;
        final int size;
        Attachment(String name, String kind, long bytes) throws IOException {
            if (bytes <= 0 || bytes > limit(kind, name)) throw new IOException("附件不能为空。图片、语音上限 28 MB，文件、短视频上限 100 MB");
            if (name == null || name.isEmpty() || utf8(name) > 180 || name.endsWith(".")
                || !name.equals(name.trim()) || Character.isSpaceChar(name.charAt(0))
                || Character.isSpaceChar(name.charAt(name.length()-1)) || RESERVED.matcher(name).matches()
                || name.matches("(?s).*[\\\\/:*?\"<>|\\p{Cc}\\p{Zl}\\p{Zp}].*"))
                throw new IOException("附件名称无效或过长");
            if (!"file".equals(kind) && !("image".equals(kind)
                && name.matches("(?i).*\\.(png|jpe?g|gif|webp)")))
                throw new IOException("请选择 PNG、JPEG、GIF 或 WebP 图片，其他格式可按文件发送");
            this.name = name;
            this.kind = kind;
            this.size = (int)bytes;
        }
    }

    static boolean validId(String id) {
        return id != null && ID.matcher(id).matches() && !".".equals(id) && !"..".equals(id)
            && !"__proto__".equals(id) && !"prototype".equals(id) && !"constructor".equals(id);
    }

    static boolean validDevice(String id) {
        return validId(id) && !"owner".equals(id) && !"inbox".equals(id) && !"catalog".equals(id);
    }

    private static int utf8(String s) { return s.getBytes(StandardCharsets.UTF_8).length; }
    static String string(JSONObject o, String k) throws IOException {
        Object value = o.opt(k);
        if (!(value instanceof String)) throw invalid();
        return (String)value;
    }
    private static IOException invalid() { return new IOException("MaiStudio 消息格式或地址无效"); }

    // Check for blank input without changing surrounding whitespace in a real caption.
    private static boolean blank(String text) {
        for (int i = 0; i < text.length(); i++) {
            char c = text.charAt(i);
            if (!Character.isWhitespace(c) && !Character.isSpaceChar(c) && c != '\u0085' && c != '\ufeff')
                return false;
        }
        return true;
    }

    private StudioFrame(String device, String session, String id, String kind, String text,
                        String replyTo, Attachment file) throws IOException {
        this(device, session, id, kind, text, replyTo, file, null);
    }

    private StudioFrame(String device, String session, String id, String kind, String text,
                        String replyTo, Attachment file, StudioApproval approval) throws IOException {
        this.approval = approval;
        if (!validDevice(device) || !validId(session) || !validId(id)
            || (replyTo != null && !validId(replyTo)) || text == null
            || (text.isEmpty() ? file == null || !"input".equals(kind) : blank(text))
            || utf8(text) > 8000) throw invalid();
        this.device = device;
        this.session = session;
        this.id = id;
        this.kind = kind;
        this.text = text;
        this.replyTo = replyTo;
        this.file = file;
        // Reject malformed or unbounded chunks before a delivery can be acknowledged.
        commentary = "progress".equals(kind) ? StudioCommentary.Piece.parse(text,session,replyTo) : null;
    }

    // A published desktop turn is not a phone request. Its send operation
    // stays a standalone attachment even when it shares the edit's turn ID.
    boolean standaloneShare() {
        return file != null && "attachment".equals(kind) && (replyTo == null || StudioFileChange.desktop(replyTo));
    }

    boolean desktopFile() {
        return commentary != null && commentary.tool != null && commentary.tool.file != null
            && StudioFileChange.desktop(replyTo);
    }

    // Construct display data only. Never enqueue a restored turn for delivery.
    static StudioFrame history(JSONObject row) throws Exception {
        boolean input = "input".equals(row.opt("kind"));
        String turn = string(row,"turnId");
        return new StudioFrame(string(row,"deviceId"),string(row,"session"),input ? turn : string(row,"itemId"),
            input ? "input" : "attachment",string(row,"text"),input ? null : turn,
            row.has("attachment") ? metadata(row.getJSONObject("attachment")) : null);
    }

    static StudioFrame decision(StudioApproval prompt, boolean allow) throws IOException {
        if (!prompt.active()) throw invalid();
        StudioFrame input = prompt.turn.input;
        return new StudioFrame(input.device, input.session, UUID.randomUUID().toString(), "approval_decision",
            allow ? "allow_once" : "deny", input.id, null, prompt);
    }

    static StudioFrame list(String device) throws IOException {
        return new StudioFrame(device, "catalog", UUID.randomUUID().toString(), "list", "sessions", null, null);
    }

    static StudioFrame input(String device, String session, String text, Attachment file) throws IOException {
        if ("catalog".equals(session)) throw invalid();
        // Only the sender normalizes a blank attachment caption to the wire value "".
        if (file != null && text != null && blank(text)) text = "";
        return new StudioFrame(device, session, UUID.randomUUID().toString(), "input", text, null, file);
    }

    static Attachment metadata(JSONObject item) throws Exception {
        // Do not let JSON coercion qualify a malformed attachment for an empty input.
        Object size = item.opt("size");
        if (item.length() != 3 || !(size instanceof Integer || size instanceof Long)) throw invalid();
        return new Attachment(string(item, "name"), string(item, "kind"), ((Number)size).longValue());
    }

    JSONObject attachment() throws Exception {
        return file == null ? null : new JSONObject().put("kind", file.kind).put("name", file.name).put("size", file.size);
    }

    // Both transports carry this same v1 frame. Only the legacy transport
    // needs the short, compound cloud metadata envelope.
    JSONObject outgoing() throws Exception {
        if (!"input".equals(kind) && !"list".equals(kind) && approval == null) throw invalid();
        JSONObject data = new JSONObject().put("ns", NS).put("v", 1).put("id", id).put("kind", kind)
            .put("from", new JSONObject().put("device", "owner").put("session", "inbox"))
            .put("to", new JSONObject().put("device", device).put("session", session)).put("text", text);
        if (approval != null) data.put("replyTo", replyTo).put("approvalId", approval.id);
        // No second copy of the user text in the event identity.
        if ("input".equals(kind)) data.put("conversation",new JSONObject().put("ns","mai.conversation")
            .put("v",1).put("kind","input").put("id",id).put("turnId",id).put("sessionId",session));
        if (utf8(data.toString()) > 10000) throw new IOException("消息过长");
        return data;
    }

    byte[] encode() throws Exception {
        JSONObject data = outgoing();
        if (file != null) data = new JSONObject().put("namespace", "multi-ai-code").put("version", 2)
            .put("origin", "human").put("studio", data).put("attachment", attachment());
        byte[] bytes = data.toString().getBytes(StandardCharsets.UTF_8);
        if (bytes.length > (file == null ? 10000 : 1000))
            throw new IOException(file == null ? "消息过长" : "附件信息超过 1000 字节，请缩短说明或文件名");
        return bytes;
    }

    // Claim even damaged Studio envelopes before the normal IM ingress journal.
    static boolean owns(String cloud, byte[] custom) {
        if (cloud != null && !cloud.isEmpty()) {
            try { if (new JSONObject(cloud).has("studio")) return true; }
            catch (Exception malformed) { if (cloud.contains("\"studio\"")) return true; }
        }
        if (custom == null) return false;
        String s = new String(custom, StandardCharsets.UTF_8);
        try { return NS.equals(new JSONObject(s).opt("ns")); }
        catch (Exception malformed) { return s.contains(NS); }
    }

    // Decode only the desktop-to-phone direction. A null SDK filename denotes a custom message.
    static StudioFrame incoming(byte[] bytes, String sdkName, long sdkSize) throws Exception {
        boolean isFile = sdkName != null;
        if (bytes == null || bytes.length > (isFile ? 1000 : 10000)) throw invalid();
        JSONObject data = new JSONObject(StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(bytes)).toString());
        Attachment file = null;
        if (isFile) {
            if (!"multi-ai-code".equals(data.opt("namespace")) || !Integer.valueOf(2).equals(data.opt("version"))
                || !"machine".equals(data.opt("origin"))) throw invalid();
            JSONObject meta = data.getJSONObject("attachment");
            if (!sdkName.equals(meta.opt("name")) || !Integer.valueOf((int)sdkSize).equals(meta.opt("size")))
                throw invalid();
            file = new Attachment(sdkName, string(meta, "kind"), sdkSize);
            data = data.getJSONObject("studio");
        }
        return decode(data, file, false);
    }

    static StudioFrame decode(JSONObject data, Attachment file, boolean projection) throws Exception {
        boolean isFile = file != null;
        JSONObject from = data.getJSONObject("from"), to = data.getJSONObject("to");
        if (projection) {
            if (!NS.equals(data.opt("ns")) || !Integer.valueOf(1).equals(data.opt("v"))
                || from.length() != 2 || to.length() != 2 || !"owner".equals(from.opt("device"))
                || !"inbox".equals(from.opt("session")) || !"input".equals(data.opt("kind"))
                || "catalog".equals(to.opt("session")) || data.has("replyTo")) throw invalid();
            return new StudioFrame(string(to, "device"), string(to, "session"), string(data, "id"),
                "input", string(data, "text"), null, file);
        }
        if (!NS.equals(data.opt("ns")) || !Integer.valueOf(1).equals(data.opt("v"))
            || from.length() != 2 || to.length() != 2 || !"owner".equals(to.opt("device"))
            || !"inbox".equals(to.opt("session"))) throw invalid();
        String kind = string(data,"kind"), session = string(from,"session");
        String reply = data.has("replyTo") ? string(data,"replyTo") : null;
        // Validate the common event separately from the delivery address.
        if (data.has("conversation")) {
            JSONObject header = data.getJSONObject("conversation");
            if (!"mai.conversation".equals(header.opt("ns")) || !Integer.valueOf(1).equals(header.opt("v"))
                || !session.equals(header.opt("sessionId")) || reply == null || !reply.equals(header.opt("turnId")))
                throw invalid();
            if ("progress".equals(kind)) {
                JSONObject part = new JSONObject(string(data,"text"));
                if (part.has("messageVersion")) {
                    if (!("message".equals(header.opt("kind")) || "tool".equals(header.opt("kind")))
                        || !string(part,"id").equals(header.opt("id")) || part.getInt("seq")!=header.getInt("seq"))
                        throw invalid();
                } else if (!string(part,"state").equals(header.opt("state"))) throw invalid();
            } else if (!kind.equals(header.opt("kind")) || !string(data,"id").equals(header.opt("id"))) throw invalid();
        }
        boolean catalog = "catalog".equals(session);
        boolean valid = isFile ? !catalog && "attachment".equals(kind)
            : catalog ? ("changed".equals(kind) && reply == null || "end".equals(kind) && reply != null)
            : reply != null && ("session".equals(kind) || "receipt".equals(kind)
                || "progress".equals(kind) || "result".equals(kind) || "error".equals(kind));
        if (!valid) throw invalid();
        return new StudioFrame(string(from,"device"), session, string(data,"id"), kind,
            string(data,"text"), reply, file);
    }
}
