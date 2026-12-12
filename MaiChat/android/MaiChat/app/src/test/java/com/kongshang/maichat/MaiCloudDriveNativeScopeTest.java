// Exercise the ordinary cloud executor with an original invocation scope. Only
// account/transport boundaries are owned fixtures; no Agent or network is started.
package com.kongshang.maichat;

import static org.junit.Assert.*;
import android.content.Context;
import androidx.test.core.app.ApplicationProvider;
import com.kongshang.maichat.tools.MaiChatToolScope;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = {MaiCloudDriveNativeScopeTest.OwnedAuth.class,
    MaiCloudDriveNativeScopeTest.OwnedClient.class})
public final class MaiCloudDriveNativeScopeTest {
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final AtomicBoolean current = new AtomicBoolean(true);
    private Context context;
    private File workspace;

    @Before public void setUp() throws Exception {
        context = ApplicationProvider.getApplicationContext();
        workspace = Files.createTempDirectory(context.getCacheDir().toPath(), "owned-native-cloud").toFile();
        OwnedClient.requests = 0; OwnedClient.uploads = 0;
        OwnedClient.revokeDuringPreparation = null;
    }
    @After public void tearDown() throws Exception {
        worker.shutdownNow(); worker.awaitTermination(3, TimeUnit.SECONDS);
        if (workspace != null) try (java.util.stream.Stream<java.nio.file.Path> files = Files.walk(workspace.toPath())) {
            for (java.nio.file.Path path : (Iterable<java.nio.file.Path>) files.sorted(java.util.Comparator.reverseOrder())::iterator)
                Files.deleteIfExists(path);
        }
    }
    private MaiChatToolScope scope() {
        return new MaiChatToolScope() {
            public String userId() { return "owned-im"; }
            public long authGeneration() { return 7; }
            public String sessionId() { return "owned-codex"; }
            public File workspace() { return workspace; }
            public boolean isCurrent() { return current.get(); }
            public File workspaceFile(String path) throws Exception {
                return AIAssistantPathPolicy.resolve(workspace, workspace, path);
            }
        };
    }
    private JSONObject execute(String name, JSONObject input) throws Exception {
        return worker.submit(() -> MaiCloudDriveAgentTools.executeScoped(context, name, input, scope()))
            .get(5, TimeUnit.SECONDS);
    }
    @Test public void downloadUsesCapturedWorkspaceWithoutInitializingAnAgent() throws Exception {
        JSONObject result = execute("maichat_cloud_drive_download_media",
            new JSONObject().put("media_id", "owned-media").put("output_path", "original.bin"));
        assertEquals(2, OwnedClient.requests);
        assertEquals(new File(workspace, "original.bin").getCanonicalPath(), result.getString("output_path"));
        assertNull(AIAssistantController.initializedAccountToolOwner());
    }
    @Test public void stoppedInvocationCannotStartAnyCloudRequest() throws Exception {
        current.set(false);
        assertThrows(Exception.class, () -> execute("maichat_cloud_drive_search_media", new JSONObject()));
        assertEquals(0, OwnedClient.requests);
    }
    @Test public void stopDuringImagePreparationDoesNotQueueOrAcknowledgeUpload() throws Exception {
        Files.write(new File(workspace, "original.png").toPath(), new byte[]{1, 2, 3});
        OwnedClient.revokeDuringPreparation = current;
        assertThrows(Exception.class, () -> execute("maichat_cloud_drive_upload_media",
            new JSONObject().put("file_path", "original.png")));
        assertEquals(0, OwnedClient.uploads);
        assertNull(AIAssistantController.initializedAccountToolOwner());
    }
    @Implements(value = MaiChatAuthClient.class, isInAndroidSdk = false)
    public static final class OwnedAuth {
        @Implementation protected String accountId() { return "owned-account"; }
    }
    @Implements(value = MaiCloudDrive.class, isInAndroidSdk = false)
    public static final class OwnedClient {
        static int requests, uploads;
        static AtomicBoolean revokeDuringPreparation;
        @Implementation protected void request(int command, JSONObject input, Consumer<MaiCloudDrive.Result> completion) {
            requests++;
            completion.accept(new MaiCloudDrive.Result(0, 200, 0,
                input.toString().getBytes(StandardCharsets.UTF_8)));
        }
        @Implementation protected MaiCloudDrive.Source inspect(File file) {
            return new MaiCloudDrive.Source(null, file, file.getName(), "image/png", file.length());
        }
        @Implementation protected MaiCloudDrive.Source prepareImageForUploadBlocking(MaiCloudDrive.Source source, File checkpoint) {
            if (revokeDuringPreparation != null) revokeDuringPreparation.set(false);
            return source;
        }
        @Implementation protected void upload(MaiCloudDrive.Source source, File checkpoint,
            MaiCloudDrive.Progress progress, Consumer<MaiCloudDrive.Result> completion, Runnable settled) {
            uploads++; settled.run();
        }
    }
}
