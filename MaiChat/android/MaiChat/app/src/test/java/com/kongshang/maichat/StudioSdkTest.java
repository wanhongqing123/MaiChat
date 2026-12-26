package com.kongshang.maichat;

import static org.junit.Assert.*;
import androidx.test.core.app.ApplicationProvider;
import com.tencent.imsdk.v2.V2TIMCustomElem;
import com.tencent.imsdk.v2.V2TIMElem;
import com.tencent.imsdk.v2.V2TIMFileElem;
import com.tencent.imsdk.v2.V2TIMMessage;
import java.lang.reflect.Proxy;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk=34)
public class StudioSdkTest {
    private static class Incoming extends V2TIMMessage {
        String sender="im-a", group="", cloud="";
        byte[] data;
        @Override public boolean isSelf() { return false; }
        @Override public String getSender() { return sender; }
        @Override public String getUserID() { return "untrusted-fallback"; }
        @Override public String getGroupID() { return group; }
        @Override public String getCloudCustomData() { return cloud; }
        @Override public int getElemType() { return data==null ? V2TIM_ELEM_TYPE_FILE : V2TIM_ELEM_TYPE_CUSTOM; }
        @Override public V2TIMCustomElem getCustomElem() {
            return new V2TIMCustomElem() {
                @Override public byte[] getData() { return data; }
                @Override public V2TIMElem getNextElem() { return null; }
            };
        }
        @Override public V2TIMFileElem getFileElem() {
            return new V2TIMFileElem() {
                @Override public String getFileName() { return "图.png"; }
                @Override public int getFileSize() { return 42; }
                @Override public V2TIMElem getNextElem() { return null; }
            };
        }
    }

    @Test public void onlyTrustedDirectTrafficReachesStudioAndNoneReachesChatOrTools() throws Exception {
        List<String> received = new ArrayList<>();
        CountDownLatch drained = new CountDownLatch(1);
        TencentIMClient.Listener listener = (TencentIMClient.Listener) Proxy.newProxyInstance(
            getClass().getClassLoader(),new Class<?>[]{TencentIMClient.Listener.class}, (proxy,method,args)->{
                if ("onStudio".equals(method.getName())) {
                    StudioFrame frame = (StudioFrame)args[2];
                    received.add(args[0]+"/"+args[1]+"/"+frame.kind);
                } else received.add(method.getName());
                return null;
            });
        TencentIMClient.SelfProfileSdk sdk = (TencentIMClient.SelfProfileSdk)Proxy.newProxyInstance(
            getClass().getClassLoader(),new Class<?>[]{TencentIMClient.SelfProfileSdk.class},
            (p,m,a) -> "loginUser".equals(m.getName()) ? "phone" : null);
        TencentIMClient client = new TencentIMClient(ApplicationProvider.getApplicationContext(),listener,
            (url,path,max,scope,done)->fail("download before authorization"),sdk);
        try {
            ReflectionHelpers.setField(client,"currentUserId","phone");
            byte[] data=StudioInboxTest.frame("a","catalog","f1","end","listing","done").toString()
                .getBytes(StandardCharsets.UTF_8);
            Incoming absent = new Incoming();
            absent.data=data;
            absent.sender="";
            client.handleIncomingMessage(absent);
            Incoming group = new Incoming();
            group.data=data;
            group.group="group";
            client.handleIncomingMessage(group);
            Incoming invalid = new Incoming();
            invalid.cloud="{\"studio\":null}";
            client.handleIncomingMessage(invalid);
            Incoming custom = new Incoming();
            custom.data=data;
            client.handleIncomingMessage(custom);
            Incoming media = new Incoming();
            media.cloud=StudioInboxTest.file("f2",null).toString();
            client.handleIncomingMessage(media);
            android.os.Handler handler=ReflectionHelpers.getField(client,"sdkHandler");
            handler.post(drained::countDown);
            assertTrue(drained.await(5,TimeUnit.SECONDS));
            assertEquals(List.of("phone/im-a/end","phone/im-a/attachment"),received);
        } finally { client.destroy(); }
    }
}
