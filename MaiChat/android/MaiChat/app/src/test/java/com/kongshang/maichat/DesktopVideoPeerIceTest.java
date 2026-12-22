package com.kongshang.maichat;

import static org.junit.Assert.assertEquals;
import static org.robolectric.Shadows.shadowOf;

import android.os.Looper;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.LooperMode;
import org.webrtc.IceCandidate;
import org.webrtc.PeerConnection;

// Replay observer callbacks on the Android main looper with no native socket,
// network, account or target. An empty initial network list can finish a round.
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, manifest = Config.NONE)
@LooperMode(LooperMode.Mode.PAUSED)
public class DesktopVideoPeerIceTest {
    @Test public void emptyRoundDoesNotPublishOrTearDownBeforeRelay() {
        int[] failures = {0};
        int[] offers = {0};
        DesktopVideoPeer peer = new DesktopVideoPeer(new DesktopVideoPeer.Listener() {
            public void failure() { failures[0]++; }
            public void frame(int w, int h) { throw new AssertionError("Unexpected frame"); }
            public void offer(String sdp) { offers[0]++; }
        });
        try {
            peer.onIceGatheringChange(PeerConnection.IceGatheringState.COMPLETE);
            shadowOf(Looper.getMainLooper()).idle();
            assertEquals(0, failures[0]);
            assertEquals(0, offers[0]);

            // Waiting for an initial relay must never allow a direct candidate.
            peer.onIceCandidate(new IceCandidate("0", 0,
                "candidate:1 1 udp 5 127.0.0.1 5000 typ host"));
            shadowOf(Looper.getMainLooper()).idle();
            assertEquals(1, failures[0]);
            assertEquals(0, offers[0]);
        } finally {
            peer.close();
        }
    }
}
