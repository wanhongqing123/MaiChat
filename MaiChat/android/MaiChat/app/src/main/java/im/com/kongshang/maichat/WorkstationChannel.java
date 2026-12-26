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
    Collection<StudioInbox.Device> devices();
    boolean rosterRequested();
    boolean loading();
    String error();
    void refresh();
    void reading(StudioInbox.Room room);
    void listSessions(StudioInbox.Device device);
    void send(StudioInbox.Device device, StudioInbox.Room room, String text, StudioFiles file) throws Exception;
    void download(StudioInbox.Device device, StudioInbox.Shared entry);
    void transfer(StudioInbox.Device device, ContentResolver resolver, Uri uri, StudioFiles export,
                  boolean photo, java.util.function.BiConsumer<Boolean, StudioFiles> completion);
}
