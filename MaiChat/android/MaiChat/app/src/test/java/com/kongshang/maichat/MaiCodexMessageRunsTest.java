package com.kongshang.maichat;

import static org.junit.Assert.*;
import java.util.*;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.Test;

public final class MaiCodexMessageRunsTest {
    @Test public void adjacentNativeItemsGroupWithoutReplacingTheirOriginalSourceIds() throws Exception {
        MessagePresentation.Scope scope=new MessagePresentation.Scope("owned",17,MessagePresentation.Channel.CODEX_AGENT,"thread","","");
        List<MessagePresentation> rows=new ArrayList<>();Map<String,JSONObject> raw=new LinkedHashMap<>();
        for(int i=0;i<2;++i){String message="original-message-"+i,part="original-part-"+i;
            MessagePresentation.Source source=new MessagePresentation.Source(scope,message,"","","",part,part,"original-turn","","");
            MessagePresentation.Tool tool=new MessagePresentation.Tool(part,source,0,"Shell","completed","已完成","","",Collections.emptyList());
            MessagePresentation.ToolRun run=new MessagePresentation.ToolRun("tools:"+message,source,0,"Shell","",Collections.singletonList(tool),Collections.singletonList(source),false);
            rows.add(new MessagePresentation(scope,source,message,i+1,MessagePresentation.Direction.INCOMING,MessagePresentation.Delivery.NONE,
                Collections.singletonList(run),Collections.emptyMap(),"body","info",null,true));
            raw.put(message,new JSONObject().put("parts",new JSONArray().put(new JSONObject().put("id",part).put("kind","tool")
                .put("tool",i==0?"exec_command":"write_stdin").put("state","completed"))));
        }
        List<MessagePresentation> combined=MaiCodexMessageRuns.combine(rows,raw,Collections.emptySet());
        assertEquals(1,combined.size());MessagePresentation.ToolRun run=(MessagePresentation.ToolRun)combined.get(0).blocks.get(0);
        assertEquals(2,run.calls.size());assertEquals("original-message-0",run.calls.get(0).source.messageId);
        assertEquals("original-message-1",run.calls.get(1).source.messageId);assertEquals("original-part-1",run.calls.get(1).source.partId);
        assertTrue(run.title.contains("2"));
    }
}
