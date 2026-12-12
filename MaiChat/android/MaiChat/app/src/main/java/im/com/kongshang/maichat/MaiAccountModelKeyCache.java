// One process-memory credential snapshot for the signed-in MaiChat account.
// Ordinary MaiAgent and Codex use this same cache/acquisition path. It is never
// serialized, exposed as a model tool, or populated from a login token/file/env.
package com.kongshang.maichat;

import java.io.IOException;
import java.util.concurrent.Callable;
import java.util.concurrent.atomic.AtomicReference;
import java.util.function.BooleanSupplier;

final class MaiAccountModelKeyCache {
    private static final class Entry {
        final String owner; final long generation;
        final MaiChatAuthClient.AccountModelKeys keys;
        Entry(String owner, long generation, MaiChatAuthClient.AccountModelKeys keys) {
            this.owner = owner; this.generation = generation; this.keys = keys;
        }
        boolean matches(String owner, long generation) {
            return this.owner.equals(owner) && this.generation == generation;
        }
    }
    private final AtomicReference<Entry> current = new AtomicReference<>(new Entry("", -1, null));

    synchronized MaiChatAuthClient.AccountModelKeys acquire(String owner, long generation, boolean force,
            BooleanSupplier live, Callable<MaiChatAuthClient.AccountModelKeys> loader) throws Exception {
        if (owner == null || owner.isEmpty() || !live.getAsBoolean())
            throw new IOException("MaiChat credential owner changed");
        Entry cached = current.get();
        if (!force && cached != null && cached.matches(owner, generation)) return cached.keys;
        // Fail closed before a refresh. A rejected/failed refresh cannot reuse
        // a formerly valid provider key or publish a result to a new login.
        Entry pending = new Entry("", -1, null);
        current.set(pending);
        MaiChatAuthClient.AccountModelKeys keys = loader.call();
        if (keys == null || !live.getAsBoolean()) throw new IOException("MaiChat credential owner changed");
        if (!current.compareAndSet(pending, new Entry(owner, generation, keys)))
            throw new IOException("MaiChat credential acquisition was revoked");
        return keys;
    }

    String peek(String owner, long generation, String provider, BooleanSupplier live) {
        Entry snapshot = current.get();
        if (snapshot == null || !snapshot.matches(owner, generation) || !live.getAsBoolean()) return "";
        switch (provider) {
        case "glm": return snapshot.keys.glm;
        case "deepseek": return snapshot.keys.deepseek;
        case "minimax": return snapshot.keys.minimax;
        case "openrouter": return snapshot.keys.openrouter;
        case "openai": return snapshot.keys.openai;
        default: return "";
        }
    }
    // Auth/logout can hold its own lock while a worker is in the loader.
    // Revoke without waiting for that worker, and reject its later CAS result.
    void clear() { current.set(new Entry("", -1, null)); }
}
