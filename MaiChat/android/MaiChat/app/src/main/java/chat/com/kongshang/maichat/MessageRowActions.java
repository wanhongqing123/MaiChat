// Source adapters expose typed actions and values; they never construct Views.
package com.kongshang.maichat;

import android.view.View;
import java.util.function.Consumer;
import java.io.File;

interface MessageRowActions {
    void lifetime(MessagePresentation.Binding binding, java.util.function.BooleanSupplier currentView);
    // Main-thread, memory-only check. Revalidate scoped account/owner/source and
    // row generation before any action, then use existing ordinary host APIs.
    boolean current(MessagePresentation.Binding binding);
    boolean ownerCurrentForWorker(MessagePresentation.Binding binding);
    void perform(MessagePresentation.Action action, MessagePresentation presentation,
                 MessagePresentation.Binding binding, String targetBlockKey);
    default void jumpToQuote(MessagePresentation.Binding binding, MessagePresentation.Source target) { throw new UnsupportedOperationException("Quote target unavailable"); }
    default void preview(MessagePresentation.Binding binding, MessagePresentation.Media media, View actualThumbnail) { throw new UnsupportedOperationException("Media source unavailable"); }
    default void mediaAction(MessagePresentation.Binding binding, MessagePresentation.Media media,
                     MessagePresentation.MediaAction action) { throw new UnsupportedOperationException("Media action unavailable"); }
    default void requestToolField(MessagePresentation.Binding binding, MessagePresentation.ToolField field) { requestToolField(binding, field, false); }
    default void requestToolField(MessagePresentation.Binding binding, MessagePresentation.ToolField field, boolean restart) { throw new UnsupportedOperationException("Tool source unavailable"); }
    void disclosure(MessagePresentation.Binding binding, String blockKey, boolean expanded,
                    Consumer<MessagePresentation> updated);
    // Data callbacks only. No host creates/mutates a renderer View.
    default void observeMedia(MessagePresentation.Binding binding, MessagePresentation.Media media, Consumer<MessagePresentation.Media> updated) { }
    default void mediaDecodeFailed(MessagePresentation.Binding binding, MessagePresentation.Media media) { }
    default void releaseMedia(MessagePresentation.Binding binding, MessagePresentation.Media media) { }
    default File resolveMediaForWorker(MessagePresentation.Binding binding, MessagePresentation.Media media) throws Exception { throw new UnsupportedOperationException("Media source unavailable"); }
    default File previewRoot(MessagePresentation.Binding binding) { return null; }
    default void decide(MessagePresentation.Binding binding, MessagePresentation.DecisionBlock block,
                MessagePresentation.DecisionOption option) { throw new UnsupportedOperationException("Decision source unavailable"); }
}
