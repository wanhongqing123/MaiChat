// Owned isolated native controls. The system-broker case explicitly opts out of IME only for its non-editor window.
package com.kongshang.maichat;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import org.junit.Test;
import org.junit.runner.RunWith;

@RunWith(AndroidJUnit4.class)
public final class HistoryScrollViewInstrumentedTest extends HistoryScrollViewNativeFixture {
    @Test public void passiveRemeasurePreservesTheActualFocusedCaretAndViewport() throws Exception { runPassiveRemeasureControl(); }
    @Test public void explicitUnmarkedRectangleDuringGuardRevealsTheActualFirstLine() throws Exception { runExplicitRectangleControl(); }
    @Test public void selectionRangeChangeDuringGuardKeepsAndRevealsTheNewRange() throws Exception { runSelectionRangeControl(); }
    @Test public void publicWindowDispatchedDpadComponentPreservesNavigationDuringGuard() throws Exception { runWindowComponentControl(); }
    @Test public void systemBrokerOwnedNonImeWindowPreservesNativeNavigation() throws Exception { runOwnedNonImeBrokerControl(); }
    @Test public void descendantAccessibilityShowOnScreenRevealsTheActualBody() throws Exception { runAccessibilityControl(); }
}
