package com.kongshang.maichat;

import org.json.JSONArray;
import org.json.JSONObject;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Locale;

// Wire checks are shared by the native viewer and JVM tests. The server supplies
// the authenticated IM identity outside the signal object.
final class DesktopRelayPolicy {
    static boolean device(String value) {
        return value != null && value.matches("[a-zA-Z0-9_-]{16,64}");
    }

    static boolean matches(String owner, String peer, String local, String target, String session,
                           String from, JSONObject signal) {
        String source = signal.optString("sourceDeviceId");
        return !owner.isEmpty() && !peer.isEmpty() && peer.equals(from) && signal.optInt("v") == 2
            && device(local) && local.equals(signal.optString("targetDeviceId"))
            && device(source) && !(owner.equals(from) && source.equals(local))
            && !session.isEmpty() && session.equals(signal.optString("sessionId"))
            && (target.isEmpty() ? "device".equals(signal.optString("type")) : target.equals(source));
    }

    static String mediaUser(String owner, String device) throws Exception {
        byte[] hash = MessageDigest.getInstance("SHA-256").digest(
            ("maichat-remote-v2\0" + owner + "\0" + device).getBytes(StandardCharsets.UTF_8));
        StringBuilder id = new StringBuilder("rd_");
        for (int i = 0; i < 12; i++) id.append(String.format(Locale.ROOT, "%02x", hash[i] & 255));
        return id.toString();
    }

    static JSONArray servers(JSONObject response, String owner, String local, long now) throws Exception {
        JSONArray nodes = response.getJSONArray("ice_servers");
        if (!device(local) || owner.isEmpty() || !owner.equals(response.getString("owner_user_id"))
                || !local.equals(response.getString("device_id"))
                || !mediaUser(owner, local).equals(response.getString("user_id"))
                || response.getLong("expires_at") <= now
                || !"relay".equals(response.getString("ice_transport_policy"))
                || nodes.length() == 0 || nodes.length() > 32) throw new IllegalArgumentException();
        for (int i = 0; i < nodes.length(); ++i) {
            JSONObject item = nodes.getJSONObject(i);
            JSONArray urls = urls(item);
            if (urls.length() == 0 || urls.length() > 32 || item.getString("username").isEmpty()
                    || item.getString("credential").isEmpty()) throw new IllegalArgumentException();
            for (int j = 0; j < urls.length(); ++j) {
                String url = urls.getString(j);
                if (!url.startsWith("turn:") && !url.startsWith("turns:"))
                    throw new IllegalArgumentException();
            }
        }
        return nodes;
    }

    static JSONArray urls(JSONObject item) throws Exception {
        return item.optJSONArray("urls") != null ? item.getJSONArray("urls")
            : new JSONArray().put(item.getString("urls"));
    }

    static boolean relay(String candidate) {
        String[] parts = candidate.trim().split("\\s+");
        return parts.length >= 8 && parts[6].equals("typ") && parts[7].equals("relay");
    }

    static boolean validSdp(String sdp, boolean offer) {
        if (!sdp.startsWith("v=0") || sdp.indexOf(0) >= 0 ||
            sdp.getBytes(StandardCharsets.UTF_8).length > 32768) return false;
        int video = 0, data = 0, candidates = 0, directions = 0;
        boolean inVideo = false;
        for (String raw : sdp.split("\n")) {
            String line = raw.trim();
            if (line.startsWith("m=")) {
                inVideo = line.startsWith("m=video ");
                if (inVideo) video++;
                else if (line.startsWith("m=application ")) data++;
                else return false;
            }
            if (inVideo && (line.equals("a=sendrecv") || line.equals("a=inactive")
                    || line.equals("a=sendonly") || line.equals("a=recvonly"))) {
                if (!line.equals(offer ? "a=recvonly" : "a=sendonly")) return false;
                directions++;
            }
            if (line.startsWith("a=candidate:")) {
                if (!relay(line)) return false;
                candidates++;
            }
        }
        return candidates > 0 && video == 1 && data == 1 && directions == 1;
    }
}
