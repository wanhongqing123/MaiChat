// Explicit, separately identified Debug acceptance build. Ordinary Debug and
// Release never redirect account/model traffic or skip their IM transport.
package com.kongshang.maichat;

final class MaiCodexOwnedUiConfig {
    private MaiCodexOwnedUiConfig() {}
    static boolean enabled() {
        return BuildConfig.DEBUG && BuildConfig.OWNED_CODEX_UI && BuildConfig.APPLICATION_ID.endsWith(".codexui");
    }
    static String authUrl() { return "http://127.0.0.1:18390/v1/"; }
    static String modelUrl() { return "http://127.0.0.1:18392/v1"; }
}
