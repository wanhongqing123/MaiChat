package com.kongshang.maichat;

import static org.junit.Assert.*;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

// Never consult real device registration, credential storage or network state.
public class DesktopRelayPolicyTest {
    private static final String LOCAL = "abcdefghijklmnop";
    private static final String TARGET = "ponmlkjihgfedcba";

    @Test public void onlyBoundAuthenticatedPeerCanAnswer() throws Exception {
        JSONObject body = new JSONObject().put("v",2).put("type","accept").put("sessionId","s")
            .put("sourceDeviceId", TARGET).put("targetDeviceId", LOCAL);
        assertTrue(DesktopRelayPolicy.matches("owner","peer",LOCAL,TARGET,"s","peer",body));
        assertFalse(DesktopRelayPolicy.matches("owner","peer",LOCAL,TARGET,"s","other",body));
        assertFalse(DesktopRelayPolicy.matches("owner","peer",LOCAL,TARGET,"old","peer",body));
        assertFalse(DesktopRelayPolicy.matches("owner","peer",LOCAL,LOCAL,"s","peer",body));
        assertFalse(DesktopRelayPolicy.matches("owner","peer",TARGET,TARGET,"s","peer",body));
        assertFalse(DesktopRelayPolicy.matches("owner","peer",LOCAL,"","s","peer",body));
        body.put("type","device");
        assertTrue(DesktopRelayPolicy.matches("owner","peer",LOCAL,"","s","peer",body));
        body.put("v",1);
        assertFalse(DesktopRelayPolicy.matches("owner","peer",LOCAL,"","s","peer",body));
    }

    @Test public void onlyUnexpiredDeviceBoundTurnCredentials() throws Exception {
        JSONObject server = new JSONObject().put("urls",new JSONArray().put("turn:127.0.0.1:3478"))
            .put("username","fixture").put("credential","fixture");
        JSONObject ice = new JSONObject().put("owner_user_id","owner").put("device_id",LOCAL)
            .put("user_id","rd_acc565837fbc99a2d3302b4c").put("ice_transport_policy","relay")
            .put("expires_at",100).put("ice_servers",new JSONArray().put(server));
        assertEquals(1, DesktopRelayPolicy.servers(ice,"owner",LOCAL,99).length());
        assertThrows(Exception.class, () -> DesktopRelayPolicy.servers(ice,"owner",LOCAL,100));
        assertThrows(Exception.class, () -> DesktopRelayPolicy.servers(ice,"other",LOCAL,99));
        assertThrows(Exception.class, () -> DesktopRelayPolicy.servers(ice,"owner",TARGET,99));
        for (String key : new String[]{"user_id","ice_transport_policy"}) {
            JSONObject copy = new JSONObject(ice.toString()).put(key,"wrong");
            assertThrows(Exception.class, () -> DesktopRelayPolicy.servers(copy,"owner",LOCAL,99));
        }
        server.put("urls","stun:127.0.0.1");
        assertThrows(Exception.class, () -> DesktopRelayPolicy.servers(ice,"owner",LOCAL,99));
    }

    @Test public void requireVideoAndDataWithoutDirectFallback() {
        String sdp = "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96\r\na=recvonly\r\n"
            + "a=candidate:1 1 udp 5 127.0.0.1 5000 typ relay\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n";
        assertTrue(DesktopRelayPolicy.validSdp(sdp,true));
        assertTrue(DesktopRelayPolicy.validSdp(sdp.replace("recvonly","sendonly"),false));
        assertFalse(DesktopRelayPolicy.validSdp(sdp,false));
        assertFalse(DesktopRelayPolicy.validSdp(sdp+"m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n",true));
        for (String type : new String[]{"host","host ext typ relay","srflx","prflx"})
            assertFalse(DesktopRelayPolicy.validSdp(sdp.replace("typ relay","typ "+type),true));
    }
}
