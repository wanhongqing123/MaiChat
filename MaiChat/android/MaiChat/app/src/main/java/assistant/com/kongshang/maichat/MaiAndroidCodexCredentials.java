// Native credential callback bound to one MaiChat login, using the same
// account cache/service as MaiAgent. No Codex login or ambient key fallback.
package com.kongshang.maichat;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.function.BooleanSupplier;

final class MaiAndroidCodexCredentials implements MaiMobileCodexBridge.Credentials {
    private final MaiChatAuthClient auth;
    private final String account;
    private final long loginGeneration, nativeGeneration;
    private final BooleanSupplier active;

    MaiAndroidCodexCredentials(MaiChatAuthClient auth, String account, long loginGeneration,
                              long nativeGeneration, BooleanSupplier active) {
        this.auth = auth; this.account = account; this.loginGeneration = loginGeneration;
        this.nativeGeneration = nativeGeneration; this.active = active;
    }
    private static String provider(byte[] binding) {
        if (binding == null || binding.length > 64) return "";
        String value = new String(binding, StandardCharsets.UTF_8);
        switch (value) {
        case "glm": case "deepseek": case "openrouter": case "openai": return value;
        default: return "";
        }
    }
    public boolean isCurrent(long generation, byte[] binding) {
        return generation == nativeGeneration && active.getAsBoolean() && !provider(binding).isEmpty()
            && !account.isEmpty() && loginGeneration == auth.accountSessionGeneration()
            && account.equals(auth.accountId());
    }
    public byte[] resolve(long generation, byte[] binding, boolean refresh) throws Exception {
        if (!isCurrent(generation, binding)) throw new IOException("MaiChat credential owner changed");
        String provider = provider(binding);
        auth.sharedAccountModelKeys(account, loginGeneration, refresh);
        if (!isCurrent(generation, binding)) throw new IOException("MaiChat credential owner changed");
        byte[] key = auth.cachedAccountModelKey(account, loginGeneration, provider).getBytes(StandardCharsets.UTF_8);
        if (key.length == 0 || key.length > 4096) throw new IOException("Selected model credential unavailable");
        for (byte value : key) if ((value & 255) < 32 || (value & 255) == 127)
            throw new IOException("Selected model credential invalid");
        return key;
    }
}
