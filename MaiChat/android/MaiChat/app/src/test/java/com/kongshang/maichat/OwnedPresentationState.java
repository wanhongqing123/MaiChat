// Test fixture only: production publication/metadata worker, no native/model startup.
package com.kongshang.maichat;

import android.os.Handler;
import android.os.Looper;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import org.json.JSONObject;
import org.robolectric.Shadows;
import org.robolectric.util.ReflectionHelpers;

final class OwnedPresentationState {
    static AIAssistantController.State publish(AIAssistantController controller, JSONObject data,
            JSONObject remote, String selected) throws Exception {
        Handler worker=ReflectionHelpers.getField(controller,"worker");
        CompletableFuture<Void> done=new CompletableFuture<>();
        worker.post(()->{
            try {
                ReflectionHelpers.setField(controller,"ready",true);
                ReflectionHelpers.setField(controller,"selected",selected);
                ReflectionHelpers.setField(controller,"selectedRemote",remote);
                ReflectionHelpers.setField(controller,"data",remote==null?data:new JSONObject());
                ReflectionHelpers.setField(controller,"remoteData",remote==null?new JSONObject():data);
                ReflectionHelpers.callInstanceMethod(controller,"publishState"); done.complete(null);
            } catch(Throwable failure){done.completeExceptionally(failure);}
        });
        done.get(5,TimeUnit.SECONDS); Shadows.shadowOf(Looper.getMainLooper()).idle(); return controller.state;
    }
    private OwnedPresentationState() { }
}
