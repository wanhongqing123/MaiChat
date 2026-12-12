// Display-only grouping of adjacent native tool items. Every member retains its
// original message/part/turn Source; the synthetic row key never reaches Core.
package com.kongshang.maichat;

import java.util.*;
import org.json.JSONArray;
import org.json.JSONObject;

final class MaiCodexMessageRuns {
    private MaiCodexMessageRuns() {}
    static List<MessagePresentation> combine(List<MessagePresentation> input,Map<String,JSONObject> messages,Set<String> expanded) {
        List<MessagePresentation> result=new ArrayList<>(),run=new ArrayList<>();
        for(MessagePresentation row:input){
            if(!onlyTools(row)||!run.isEmpty()&&(!run.get(0).visibleScope.equals(row.visibleScope)
                ||!run.get(0).source.turnId.equals(row.source.turnId))){flush(result,run,messages,expanded);}
            if(onlyTools(row))run.add(row);else result.add(row);
        }
        flush(result,run,messages,expanded);return result;
    }
    private static boolean onlyTools(MessagePresentation row){
        if(row.source.turnId.isEmpty()||row.blocks.isEmpty())return false;
        for(MessagePresentation.Block block:row.blocks)if(!(block instanceof MessagePresentation.ToolRun))return false;
        return true;
    }
    private static void flush(List<MessagePresentation> result,List<MessagePresentation> run,Map<String,JSONObject> messages,Set<String> expanded){
        if(run.isEmpty())return;
        if(run.size()==1){result.add(run.get(0));run.clear();return;}
        MessagePresentation first=run.get(0),last=run.get(run.size()-1);
        List<MessagePresentation.Tool> calls=new ArrayList<>();List<MessagePresentation.Source> members=new ArrayList<>();
        JSONArray parts=new JSONArray();StringBuilder body=new StringBuilder(),info=new StringBuilder();
        for(MessagePresentation row:run){
            for(MessagePresentation.Block block:row.blocks){MessagePresentation.ToolRun item=(MessagePresentation.ToolRun)block;
                calls.addAll(item.calls);members.addAll(item.originalMembers);}
            JSONObject original=messages.get(row.source.messageId);JSONArray raw=original==null?null:original.optJSONArray("parts");
            if(raw!=null)for(int i=0;i<raw.length();++i)parts.put(raw.opt(i));
            if(body.length()>0)body.append('\n');body.append(row.copyBody);
            if(info.length()>0)info.append('\n');info.append(row.copyInfo);
        }
        String key="codex-run:"+first.source.messageId;
        MessagePresentation.ToolRun grouped=new MessagePresentation.ToolRun(key,first.source,0,
            AIAssistantMessagePresentation.toolGroupTitle(parts),"",calls,members,expanded.contains(key));
        result.add(new MessagePresentation(first.visibleScope,first.source,key,last.createdAtMillis,first.direction,first.delivery,
            Collections.singletonList(grouped),first.actions,body.toString(),info.toString(),null,true));
        run.clear();
    }
}
