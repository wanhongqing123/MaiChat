package com.kongshang.maichat;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public final class NativeRemoteToolEventsResultTest {
    @Test public void resultCanBeUsedByFakeEnginesWithoutLoadingAndroidNativeLibrary() {
        assertTrue(new NativeRemoteToolEvents.Result("Updated", "key", "{}", true).updated());
        for (String status : new String[] {"NotTool", "Invalid", "Partial", "Duplicate", "Ignored", "LimitExceeded"}) {
            assertFalse(new NativeRemoteToolEvents.Result(status, "", null, false).updated());
        }
    }
}
