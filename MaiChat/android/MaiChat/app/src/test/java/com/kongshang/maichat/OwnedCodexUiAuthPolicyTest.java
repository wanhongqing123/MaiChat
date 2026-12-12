package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.io.IOException;
import java.net.URL;
import org.junit.Test;

public final class OwnedCodexUiAuthPolicyTest {
    @Test public void onlyExplicitOwnedBuildAcceptsItsExactLoopbackAccountEndpoint() throws Exception {
        URL owned=new URL("http://127.0.0.1:18390/v1/auth/me");
        if(MaiCodexOwnedUiConfig.enabled())MaiChatAuthTransport.validateRequest(owned,"GET",null,"");
        else assertThrows(IOException.class,()->MaiChatAuthTransport.validateRequest(owned,"GET",null,""));
        for(String value:new String[]{"http://127.0.0.1:18391/v1/auth/me","http://localhost:18390/v1/auth/me",
            "http://127.0.0.1:18390/admin","http://127.0.0.1:18390/v1/auth/me?token=x"})
            assertThrows(IOException.class,()->MaiChatAuthTransport.validateRequest(new URL(value),"GET",null,""));
    }
}
