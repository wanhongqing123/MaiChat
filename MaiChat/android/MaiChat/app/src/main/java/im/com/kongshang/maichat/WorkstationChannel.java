package com.kongshang.maichat;

import android.content.ContentResolver;
import android.net.Uri;
import java.util.Collection;

// Phone-facing operations. The transport settles each delivery after the
// journal commits, never on a UI read, view attachment or observer callback.
public interface WorkstationChannel {
    Runnable subscribe(Runnable observer);
    boolean current();
    boolean current(StudioInbox.Device device);
    // A display-only source is never current for task or file operations.
    default boolean readable(StudioInbox.Device device) { return current(device); }
    default String persistentGrant(StudioInbox.Device device) { return null; }
    default void revoke(StudioInbox.Device device, String grant, java.util.function.Consumer<Boolean> done) {
        done.accept(false);
    }
    Collection<StudioInbox.Device> devices();
    boolean rosterRequested();
    boolean loading();
    String error();
    void refresh();
    void reading(StudioInbox.Room room);
    void listSessions(StudioInbox.Device device);
    void detail(StudioToolDetail request, java.util.function.Consumer<StudioToolDetail.Result> done);
    void send(StudioInbox.Device device, StudioInbox.Room room, String text, StudioFiles file) throws Exception;
    default void decide(StudioInbox.Room room, StudioApproval prompt, boolean allow) throws Exception {
        throw new java.io.IOException("当前通道不支持审批");
    }
    void download(StudioInbox.Device device, StudioInbox.Shared entry);
    void prepareVoice(StudioInbox.Device device, java.io.File recording, int seconds,
                      java.util.function.Consumer<StudioFiles> completion);
    void transfer(StudioInbox.Device device, ContentResolver resolver, Uri uri, StudioFiles export,
                  boolean photo, java.util.function.BiConsumer<Boolean, StudioFiles> completion);
}
