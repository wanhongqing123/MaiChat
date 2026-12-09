// Explicit diagnostic: default IME delivery remains unresolved and may fail. No fallback or swallowed assertion.
package com.kongshang.maichat;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class HistoryScrollViewDefaultImeDiagnosticTest extends HistoryScrollViewNativeFixture {
    @Override protected boolean requiresDefaultImeOptIn() { return true; }
    @Test public void defaultImeWindowRequiresActualSystemKeyDelivery() throws Exception { runDefaultImeKeyboardDiagnostic(); }
}
