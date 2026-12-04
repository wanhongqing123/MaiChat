// 文件作用：证明规范工具卡在普通消息快照中保留身份，增量更新会触发消息差异。
package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.lang.reflect.Method;
import org.junit.Test;

public class RemoteIMToolMessageTest {
    @Test public void snapshotsKeepCanonicalCardAndCardUpdatesChangeEquality() throws Exception {
        RemoteIMMessage message = new RemoteIMMessage("peer", "owner", "tool", RemoteIMMessage.Direction.INCOMING,
            RemoteIMMessage.Status.RECEIVED, 10, null, null);
        Method setter = method("setToolCard", String.class, String.class);
        Method scope = method("toolCardScope"), json = method("toolCardJson");
        setter.invoke(message, "[\"123\",\"owner\"]", "{\"output\":\"first\"}");
        RemoteIMMessage snapshot = message.snapshot();
        assertEquals(scope.invoke(message), scope.invoke(snapshot));
        assertEquals(json.invoke(message), json.invoke(snapshot));
        assertEquals(message, snapshot);
        setter.invoke(message, "[\"123\",\"owner\"]", "{\"output\":\"second\"}");
        assertNotEquals(message, snapshot);
        assertEquals("{\"output\":\"first\"}", json.invoke(snapshot));
    }

    private Method method(String name, Class<?>... arguments) {
        try { return RemoteIMMessage.class.getMethod(name, arguments); }
        catch (NoSuchMethodException missing) { fail("Tool card message API is missing: " + name); return null; }
    }
}
