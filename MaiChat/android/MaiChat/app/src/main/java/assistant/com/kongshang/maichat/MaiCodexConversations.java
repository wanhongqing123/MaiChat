// Creator source adapter for the original in-process Codex runtime. It consumes
// only common C++ display DTOs and prepares the existing shared message rows.
package com.kongshang.maichat;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import java.io.IOException;
import java.lang.ref.WeakReference;
import java.util.*;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.atomic.*;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONObject;

final class MaiCodexConversations {
    static final class Session {
        final String id, title; final boolean busy;
        Session(String id, String title, boolean busy) { this.id=id; this.title=title; this.busy=busy; }
    }
    static final class Choice {
        final String id, provider; final List<String> efforts;
        Choice(String id, String provider, List<String> efforts) {
            this.id=id; this.provider=provider; this.efforts=Collections.unmodifiableList(new ArrayList<>(efforts));
        }
    }
    static final class Snapshot {
        final long epoch;
        final long draftRevision;
        final String selected,draft,error,model,effort,turn;
        final boolean ready,busy,sending,creating,hasMore,loading;
        final List<MessagePresentation> rows;
        final List<Session> sessions;
        final List<Choice> choices;
        final Map<String,JSONObject> questions;
        Snapshot(long epoch, String selected, MaiCodexConversationPage page, boolean ready, boolean creating,
                 String error, List<MessagePresentation> rows, List<Session> sessions, List<Choice> choices) throws Exception {
            this.epoch=epoch; this.selected=selected; this.ready=ready; this.creating=creating; this.error=error;
            draft=page==null?"":page.draft; model=page==null?"":page.model; effort=page==null?"":page.effort;
            turn=page==null?"":page.turn;
            draftRevision=page==null?0:page.draftRevision;
            busy=page!=null&&page.busy; sending=page!=null&&page.sending(); hasMore=page!=null&&page.hasMore;
            loading=page!=null&&page.loading;
            this.rows=Collections.unmodifiableList(new ArrayList<>(rows));
            this.sessions=Collections.unmodifiableList(new ArrayList<>(sessions));
            this.choices=Collections.unmodifiableList(new ArrayList<>(choices));
            Map<String,JSONObject> q=new LinkedHashMap<>();
            if(page!=null) for(Map.Entry<String,JSONObject> entry:page.questions.entrySet())
                q.put(entry.getKey(),new JSONObject(entry.getValue().toString()));
            questions=Collections.unmodifiableMap(q);
        }
    }
    private static MaiCodexConversations shared;
    private static final Map<String,List<CompletableFuture<Void>>> retiring=new HashMap<>();
    private static final AtomicLong epochs=new AtomicLong(1);
    static synchronized MaiCodexConversations get(Context context) throws Exception {
        MaiAndroidAccountTools environment=MaiAndroidAccountTools.current();
        if(environment==null) throw new IOException("请先登录 MaiChat 账号");
        if(shared!=null&&shared.environment==environment) return shared;
        if(shared!=null) retainRetirement(shared.environment.imUser,shared.close());
        shared=new MaiCodexConversations(context.getApplicationContext(),environment); return shared;
    }
    private static synchronized void retainRetirement(String owner,CompletableFuture<Void> future) {
        List<CompletableFuture<Void>> work=retiring.computeIfAbsent(owner,key->new ArrayList<>());
        work.removeIf(CompletableFuture::isDone); work.add(future);
    }
    static synchronized CompletableFuture<Void> stopForAccount(String owner) {
        if(shared!=null&&shared.environment.imUser.equals(owner)) {
            retainRetirement(owner,shared.close()); shared=null;
        }
        List<CompletableFuture<Void>> work=retiring.getOrDefault(owner,Collections.emptyList());
        return CompletableFuture.allOf(work.toArray(new CompletableFuture[0]));
    }
    private final Context context;
    private final MaiAndroidAccountTools environment;
    private volatile MaiAndroidCodexBackend backend;
    private final Handler main=new Handler(Looper.getMainLooper());
    private final List<WeakReference<Consumer<Snapshot>>> listeners=new ArrayList<>();
    private final AtomicBoolean notification=new AtomicBoolean(),closed=new AtomicBoolean();
    private final AtomicBoolean reconnecting=new AtomicBoolean();
    private final Object lifecycle=new Object();
    private final AtomicLong epoch=new AtomicLong(epochs.getAndIncrement()), runtime=new AtomicLong();
    // Only the actor commits this stamp with selected. Main may invalidate the
    // requested epoch immediately; publishing must never label A with B's stamp.
    private long committedEpoch=epoch.get();
    private final Object draftAdmission=new Object();
    private long draftSequence;
    private final Map<String,Long> issuedDrafts=new HashMap<>();
    private final Map<String,Draft> drafts=new HashMap<>();
    private volatile Snapshot visible;
    private final LinkedHashMap<String,String> catalog=new LinkedHashMap<>();
    private final Set<String> loaded=new HashSet<>();
    private final Set<String> resuming=new HashSet<>();
    private final Map<String,String> modelPending=new HashMap<>();
    private final LinkedHashMap<String,MaiCodexConversationPage> pages=new LinkedHashMap<>(8,.75f,true);
    private final List<Choice> choices=new ArrayList<>();
    private final Map<String,Read> reads=new HashMap<>();
    private final Map<String,Pending> pending=new HashMap<>();
    private String selected="",error="",createId="",newModel="",newEffort="";
    private boolean ready;
    private long createNavigation;
    private static final class Draft {final String text;final long revision;Draft(String text,long revision){this.text=text;this.revision=revision;}}
    private static final class Read {
        final String request,thread,kind,part,field,revision; final long epoch; final boolean replace;
        Read(String request,String thread,String kind,long epoch,boolean replace,String part,String field,String revision) {
            this.request=request;this.thread=thread;this.kind=kind;this.epoch=epoch;this.replace=replace;this.part=part;this.field=field;this.revision=revision;
        }
    }
    private static final class Pending {
        final String thread,kind,id; final long epoch; final Consumer<Boolean> callback;
        Pending(String thread,String kind,String id,long epoch,Consumer<Boolean> callback) {
            this.thread=thread;this.kind=kind;this.id=id;this.epoch=epoch;this.callback=callback;
        }
    }
    private MaiCodexConversations(Context context,MaiAndroidAccountTools environment) {
        this.context=context;this.environment=environment; begin();
    }
    private void begin() {
        backend=new MaiAndroidCodexBackend(context,environment);
        long generation=runtime.incrementAndGet();
        backend.execute(()->{
            try {
                JSONObject directory=new JSONObject(new String(MaiMobileCodexBridge.modelCatalog(),java.nio.charset.StandardCharsets.UTF_8));
                choices.clear();
                JSONArray models=directory.getJSONArray("models");
                for(int i=0;i<models.length();++i) {
                    JSONObject model=models.getJSONObject(i); List<String> levels=new ArrayList<>();
                    if(MaiCodexOwnedUiConfig.enabled()&&!AIAssistantModelSettings.OPENAI_MODEL.equals(model.getString("id")))continue;
                    JSONArray values=model.optJSONArray("reasoning_efforts");
                    if(values!=null)for(int j=0;j<values.length();++j)levels.add(values.getString(j));
                    choices.add(new Choice(model.getString("id"),model.getString("provider"),levels));
                }
                publish();
            } catch(Exception | LinkageError failure){ fail("模型目录暂不可用"); }
        });
        backend.open(packet->{ if(runtime.get()==generation&&!closed.get()) consume(packet); });
    }
    Snapshot snapshot(){return visible;}
    boolean current(Snapshot snapshot){return snapshot!=null&&!closed.get()&&!backend.isClosing()
        &&environment.isCurrent()&&snapshot.epoch==epoch.get();}
    void addListener(Consumer<Snapshot> listener){
        synchronized(listeners){listeners.add(new WeakReference<>(listener));}
        backend.execute(this::publish);
    }
    void removeListener(Consumer<Snapshot> listener){synchronized(listeners){listeners.removeIf(ref->ref.get()==null||ref.get()==listener);}}
    private void notifyViews(){
        if(!notification.compareAndSet(false,true))return;
        main.post(()->{
            notification.set(false);Snapshot state=visible;
            List<Consumer<Snapshot>> active=new ArrayList<>();
            synchronized(listeners){listeners.removeIf(ref->ref.get()==null);for(WeakReference<Consumer<Snapshot>> ref:listeners)if(ref.get()!=null)active.add(ref.get());}
            for(Consumer<Snapshot> listener:active)listener.accept(state);
        });
    }
    private MaiCodexConversationPage page(String thread){return pages.computeIfAbsent(thread,key->{
        MaiCodexConversationPage p=new MaiCodexConversationPage(key);Draft saved=drafts.get(key);
        if(saved!=null)p.editDraft(saved.text,saved.revision);return p;
    });}
    private JSONObject command(String name,String thread,String request,JSONObject fields)throws Exception {
        JSONObject value=fields==null?new JSONObject():new JSONObject(fields.toString());
        value.put("command",name).put("request_id",request);if(thread!=null&&!thread.isEmpty())value.put("thread_id",thread);return value;
    }
    private void issue(String name,String thread,String request,JSONObject fields,Consumer<Boolean> admitted){
        try{backend.request(command(name,thread,request,fields),admitted);}
        catch(Exception invalid){if(admitted!=null)admitted.accept(false);}
    }
    private static String id(){return UUID.randomUUID().toString();}
    private static JSONObject fields(Object... values){
        try{JSONObject result=new JSONObject();for(int i=0;i<values.length;i+=2)result.put((String)values[i],values[i+1]);return result;}
        catch(Exception invalid){throw new IllegalArgumentException("Invalid native command",invalid);}
    }
    private boolean admit(long expected){return expected==epoch.get()&&environment.isCurrent()&&!closed.get()&&ready;}
    long editDraft(String thread,long expected,String text){
        if(expected!=epoch.get()||closed.get())return -1;
        final long revision;
        synchronized(draftAdmission){revision=++draftSequence;issuedDrafts.put(thread,revision);}
        backend.execute(()->{if(!closed.get()&&environment.isCurrent()){
            page(thread).editDraft(text,revision);drafts.put(thread,new Draft(text,revision));publish();}});
        return revision;
    }
    void create(String model,String effort){create(model,effort,epoch.get());}
    private void create(String model,String effort,long navigation){backend.execute(()->{
        if(!ready||!createId.isEmpty()||!known(model))return;
        createId=id();createNavigation=navigation;newModel=model;newEffort=effort;String request=createId;
        issue("start","",request,fields("model_route",model),ok->{if(!ok&&createId.equals(request)){createId="";fail("新建对话未受理");}});publish();
    });}
    private boolean known(String model){for(Choice choice:choices)if(choice.id.equals(model))return true;return false;}
    private String provider(String model){for(Choice choice:choices)if(choice.id.equals(model))return choice.provider;return "";}
    void select(String thread){
        Snapshot snapshot=visible;boolean found=false;if(snapshot!=null)for(Session row:snapshot.sessions)if(row.id.equals(thread))found=true;
        if(!found)return;
        long revision=epochs.getAndIncrement();epoch.set(revision);
        backend.execute(()->{if(epoch.get()!=revision||!catalog.containsKey(thread))return;
            selected=thread;committedEpoch=revision;error="";page(thread).invalidateActions();pending.clear();abandonReads();
            if(loaded.contains(thread))refresh(thread,true);
            else resume(thread);publish();});
    }
    private void resume(String thread){if(!resuming.add(thread))return;
        issue("resume",thread,id(),null,ok->{if(!ok){resuming.remove(thread);fail("恢复对话未受理");}});}
    private void refresh(String thread,boolean history){
        if(history){String request=id();reads.put(request,new Read(request,thread,"history",epoch.get(),true,"","",""));page(thread).loading=true;
            issue("history",thread,request,fields("limit",50,"cursor",JSONObject.NULL),ok->{if(!ok)readFailed(request);});}
        readLive(thread);issue("pending_approvals",thread,id(),null,null);issue("pending_questions",thread,id(),null,null);
        issue("model_configuration",thread,id(),null,null);
    }
    private void readLive(String thread){
        // Native busy rejects admission without a later event. Keep at most one
        // current live read and release its loading owner on rejection as well.
        for(Read read:reads.values())if(read.thread.equals(thread)&&read.kind.equals("live")&&read.epoch==epoch.get())return;
        String request=id();reads.put(request,new Read(request,thread,"live",epoch.get(),false,"","",""));
        issue("live_snapshot",thread,request,null,ok->{if(!ok)readFailed(request);});}
    void older(long expected){backend.execute(()->{if(!admit(expected)||selected.isEmpty())return;MaiCodexConversationPage p=page(selected);
        if(p.loading||!p.hasMore)return;p.loading=true;String request=id();reads.put(request,new Read(request,selected,"history",expected,false,"","",""));
        issue("history",selected,request,fields("limit",50,"cursor",p.cursor),ok->{if(!ok)readFailed(request);});publish();});}
    void send(String text,long expected){Snapshot target=visible;if(!current(target)||target.epoch!=expected||target.selected.isEmpty())return;
        String thread=target.selected;long generation=runtime.get();
        backend.execute(()->{if(!environment.isCurrent()||closed.get()||runtime.get()!=generation||text.trim().isEmpty())return;
        MaiCodexConversationPage p=page(thread);if(p.sending()||p.model.isEmpty()||modelPending.containsKey(thread)||!loaded.contains(thread))return;
        p.draft=text;String request=id();p.beginInput(request,text);
        issue("send",thread,request,fields("text",text),ok->{if(!ok){p.inputFailed(request);fail("消息未受理，草稿已保留");}});publish();});}
    void stop(long expected){Snapshot state=visible;if(!current(state)||state.epoch!=expected||state.selected.isEmpty())return;
        if(!state.turn.isEmpty())environment.cancelTurn(state.selected,state.turn);
        String thread=state.selected;long generation=runtime.get();
        backend.execute(()->{if(!environment.isCurrent()||closed.get()||runtime.get()!=generation)return;MaiCodexConversationPage p=page(thread);
            if(!p.turn.isEmpty())environment.cancelTurn(thread,p.turn);
            issue("interrupt",thread,id(),null,ok->{if(!ok)fail("停止请求未受理");});});
    }
    void selectModel(String model,String effort,long expected){Snapshot state=visible;if(!current(state)||state.epoch!=expected)return;
        String thread=state.selected;long generation=runtime.get();
        backend.execute(()->{if(!environment.isCurrent()||closed.get()||runtime.get()!=generation||!known(model))return;
        if(thread.isEmpty()){create(model,effort,expected);return;}
        if(!provider(page(thread).model).equals(provider(model))){create(model,effort,expected);return;}
        changeModel(thread,model,effort);publish();});}
    private void changeModel(String thread,String model,String effort){String request=id();modelPending.put(thread,request);
        issue("select_model",thread,request,fields("model_route",model,"effort",effort.isEmpty()?JSONObject.NULL:effort),
            ok->{if(!ok){modelPending.remove(thread);fail("模型切换未受理");}});}
    void disclose(String key,boolean expanded,long expected){backend.execute(()->{if(!admit(expected)||selected.isEmpty())return;
        if(expanded)page(selected).expanded.add(key);else page(selected).expanded.remove(key);publish();});}
    void decide(String approval,String choice,long expected,Consumer<Boolean> callback){backend.execute(()->{
        if(!admit(expected)||selected.isEmpty()||!page(selected).approvals.containsKey(approval)){complete(callback,false,expected);return;}
        action("decide_approval","approval_queued",approval,fields("approval_id",approval,"choice_key",choice),expected,callback);
    });}
    void answer(String question,JSONArray answers,long expected,Consumer<Boolean> callback){
        final String encoded=answers.toString();backend.execute(()->{
            if(!admit(expected)||selected.isEmpty()||!page(selected).questions.containsKey(question)){complete(callback,false,expected);return;}
            try{action("answer_question","accepted",question,fields("question_id",question,"answers",new JSONArray(encoded)),expected,callback);}
            catch(Exception invalid){complete(callback,false,expected);}
        });
    }
    private void action(String name,String accepted,String target,JSONObject fields,long expected,Consumer<Boolean> callback){
        if(pending.size()>=16){complete(callback,false,expected);return;}
        String request=id();pending.put(request,new Pending(selected,accepted,target,expected,callback));
        issue(name,selected,request,fields,ok->{if(!ok)finishAction(request,false);});
        main.postDelayed(()->backend.execute(()->finishAction(request,false)),15000);
    }
    private void complete(Consumer<Boolean> callback,boolean accepted,long expected){if(callback!=null)main.post(()->{if(expected==epoch.get())callback.accept(accepted);});}
    private void finishAction(String request,boolean accepted){Pending action=pending.remove(request);if(action==null)return;
        complete(action.callback,accepted,action.epoch);if(!accepted){error="操作尚未确认，请同步后再操作";publish();}}
    private JSONObject part(MaiCodexConversationPage page,MessagePresentation.Source source){
        JSONObject message=page.messages.get(source.messageId);JSONArray parts=message==null?null:message.optJSONArray("parts");
        if(parts!=null)for(int i=0;i<parts.length();++i){JSONObject item=parts.optJSONObject(i);if(item!=null&&source.partId.equals(item.optString("id")))return item;}
        return null;
    }
    void detail(MessagePresentation.Source source,String field,boolean restart,long expected){backend.execute(()->{
        if(!admit(expected)||!selected.equals(source.scope.conversationId)||source.scope.channel!=MessagePresentation.Channel.CODEX_AGENT
            ||!environment.account.equals(source.scope.accountId)||source.scope.accountGeneration!=environment.nativeGeneration)return;
        if(!(field.equals("input")||field.equals("output")||field.equals("error")||field.equals("workingDirectory")))return;
        try{
            MaiCodexConversationPage page=page(selected);JSONObject actual=part(page,source);if(actual==null)return;
            String key=AIAssistantToolDetails.key(source.messageId,source.partId);
            JSONObject all=page.details.optJSONObject(key);if(all==null){all=new JSONObject();page.details.put(key,all);}
            JSONObject state=all.optJSONObject(field);if(state==null){state=new JSONObject();all.put(field,state);}
            if(state.optBoolean("loading")||(!restart&&state.has("text")&&!state.optBoolean("hasMore")))return;
            if(restart){state=new JSONObject();all.put(field,state);}
            String request=id(),revision=actual.optString("detailRevision");
            state.put("loading",true).put("error","").put("requestId",request).put("detailRevision",revision);
            reads.put(request,new Read(request,selected,"field",expected,false,key,field,revision));
            JSONObject values=fields("turn_id",source.turnId,"item_id",source.partId,"field",field.equals("workingDirectory")?"working_directory":field,"max_bytes",16384);
            if(!state.optString("cursor").isEmpty())values.put("cursor",state.getString("cursor"));
            issue("tool_field",selected,request,values,ok->{if(!ok)readFailed(request);});publish();
        }catch(Exception invalid){fail("工具详情暂不可用");}
    });}
    private void readFailed(String request){Read read=reads.remove(request);if(read==null)return;
        MaiCodexConversationPage p=page(read.thread);p.loading=false;
        if(read.kind.equals("field")){JSONObject state=ownedField(p,read);
            if(state!=null)try{state.put("loading",false).put("error","详情尚未确认，请重新读取");}catch(Exception ignored){}}
        publish();
    }
    private void abandonRead(Read read){
        if(!read.kind.equals("field"))return;
        MaiCodexConversationPage p=pages.get(read.thread);if(p==null)return;
        JSONObject state=ownedField(p,read);
        if(state!=null)try{state.put("loading",false);}catch(Exception ignored){}
    }
    private void abandonReads(){for(Read read:reads.values())abandonRead(read);reads.clear();}
    // A running and completed attempt can share native message/part IDs. Only
    // this request and the current native revision may update its field cache.
    private JSONObject ownedField(MaiCodexConversationPage page,Read read){
        JSONObject all=page.details.optJSONObject(read.part),state=all==null?null:all.optJSONObject(read.field);
        if(state==null||!read.request.equals(state.optString("requestId"))
            ||!read.revision.equals(state.optString("detailRevision")))return null;
        for(JSONObject message:page.messages.values()){
            JSONArray parts=message.optJSONArray("parts");if(parts==null)continue;
            for(int i=0;i<parts.length();++i){JSONObject part=parts.optJSONObject(i);
                if(part!=null&&read.part.equals(AIAssistantToolDetails.key(message.optString("id"),part.optString("id"))))
                    return read.revision.equals(part.optString("detailRevision"))?state:null;
            }
        }
        return null;
    }
    private void retireChangedFields(MaiCodexConversationPage page){
        Iterator<Read> iterator=reads.values().iterator();while(iterator.hasNext()){
            Read read=iterator.next();if(read.thread.equals(page.thread)&&read.kind.equals("field")&&ownedField(page,read)==null)iterator.remove();
        }
    }
    private void consume(JSONObject packet){
        try{
            if(!packet.optBoolean("ok")){ready=false;fail("连接已中断，请重新连接");closeRuntime();return;}
            JSONArray events=packet.getJSONArray("events");
            for(int i=0;i<events.length();++i){JSONObject event=events.getJSONObject(i);
                String kind=event.optString("kind"),thread=event.optString("thread_id"),request=event.optString("request_id");
                Pending action=pending.get(request);
                if(action!=null&&action.thread.equals(thread)){
                    if(action.kind.equals(kind))finishAction(request,true);
                    else if(kind.equals("error")||kind.equals("adapter_error"))finishAction(request,false);
                }
                if(kind.equals("ready")){ready=true;issue("catalog","",id(),null,null);}
                if(kind.equals("catalog")){JSONArray items=event.getJSONObject("payload").getJSONArray("items");
                    for(int j=0;j<items.length();++j){JSONObject item=items.getJSONObject(j);catalog.put(item.getString("id"),item.optString("title","Codex 对话"));}
                    String cursor=event.getJSONObject("payload").optString("next_cursor");
                    if(!cursor.isEmpty()&&!cursor.equals("null"))issue("catalog","",id(),fields("cursor",cursor),null);
                    if(!selected.isEmpty()&&catalog.containsKey(selected)&&!loaded.contains(selected))resume(selected);}
                if(kind.equals("session_started")){
                    loaded.add(thread);resuming.remove(thread);catalog.putIfAbsent(thread,"Codex 对话");
                    boolean fresh=request.equals(createId);
                    if(fresh){createId="";page(thread).invalidateActions();
                        if(!newEffort.isEmpty())changeModel(thread,newModel,newEffort);
                        if(epoch.get()==createNavigation){selected=thread;committedEpoch=epochs.getAndIncrement();epoch.set(committedEpoch);error="";}}
                    if(thread.equals(selected))refresh(thread,!fresh);
                }
                if(kind.equals("error")||kind.equals("adapter_error")){
                    resuming.remove(thread);if(request.equals(modelPending.get(thread)))modelPending.remove(thread);
                    if(request.equals(createId))createId="";
                    if(!thread.isEmpty())page(thread).inputFailed(request);
                    readFailed(request);error="Codex 请求失败，请检查状态后重试";
                }
                JSONArray displays=event.optJSONArray("display");if(displays==null||thread.isEmpty())continue;
                MaiCodexConversationPage p=page(thread);
                for(int j=0;j<displays.length();++j){JSONObject display=displays.getJSONObject(j);String type=display.getString("type");
                    String tag=display.optString("requestId");
                    if(type.equals("history")||type.equals("live")||type.equals("tool_page")){
                        Read read=reads.remove(tag);
                        if(read==null)continue;
                        if(!read.thread.equals(thread)||read.epoch!=epoch.get()||!selected.equals(thread)){abandonRead(read);continue;}
                        if(type.equals("tool_page")){applyField(p,read,display);continue;}
                        if(read.replace&&type.equals("history"))p.messages.clear();
                    }
                    if(type.equals("receipt")){
                        synchronized(draftAdmission){
                            p.apply(display,issuedDrafts.getOrDefault(thread,0L)<=p.draftRevision);
                            if(p.receiptClearedDraft){p.draftRevision=++draftSequence;issuedDrafts.put(thread,p.draftRevision);
                                drafts.put(thread,new Draft(p.draft,p.draftRevision));}
                        }
                    }else p.apply(display);
                    retireChangedFields(p);
                    if(type.equals("model")&&tag.equals(modelPending.get(thread)))modelPending.remove(thread);
                    if(type.equals("outcome"))issue("catalog","",id(),null,null);
                    if(p.needsLive&&thread.equals(selected)){p.needsLive=false;readLive(thread);}
                }
            }
            publish();
        }catch(Exception invalid){ready=false;fail("会话状态需要重新同步，请重新连接");closeRuntime();}
    }
    private void applyField(MaiCodexConversationPage page,Read read,JSONObject response)throws Exception{
        JSONObject state=ownedField(page,read);if(state==null||!read.request.equals(response.optString("requestId")))return;
        String text=state.optString("text")+response.optString("text");boolean omitted=state.optBoolean("prefixOmitted");
        if(text.getBytes(java.nio.charset.StandardCharsets.UTF_8).length>65536){int start=Math.max(0,text.length()-16384);
            if(start>0&&Character.isLowSurrogate(text.charAt(start)))start--;text=text.substring(start);omitted=true;}
        state.put("text",text).put("loading",false).put("cursor",response.optString("cursor")).put("hasMore",response.optBoolean("hasMore"))
            .put("detailRevision",read.revision).put("prefixOmitted",omitted).put("nextOffset",text.getBytes(java.nio.charset.StandardCharsets.UTF_8).length);
    }
    private void fail(String message){error=message;publish();}
    private CompletableFuture<Void> closeRuntime(){synchronized(lifecycle){return backend.close();}}
    private CompletableFuture<Void> close(){synchronized(lifecycle){closed.set(true);epoch.set(epochs.getAndIncrement());return backend.close();}}
    void reconnect(){
        if(!environment.isCurrent()||!reconnecting.compareAndSet(false,true))return;
        epoch.set(epochs.getAndIncrement());runtime.incrementAndGet();ready=false;
        MaiAndroidCodexBackend previous=backend;long token=runtime.get();
        previous.close().whenComplete((unused,failure)->{
            synchronized(lifecycle){
                if(!environment.isCurrent()||closed.get()||backend!=previous||runtime.get()!=token){reconnecting.set(false);return;}
                environment.retiredThreads(new HashSet<>(loaded));
                loaded.clear();resuming.clear();modelPending.clear();abandonReads();pending.clear();catalog.clear();createId="";
                boolean uncertain=false;for(MaiCodexConversationPage p:pages.values())uncertain|=p.retireRuntime();
                committedEpoch=epoch.get();error=uncertain?"上次发送状态未确认，请先核对历史；草稿已保留":"";begin();reconnecting.set(false);
            }
        });
    }
    private void publish(){
        try{
            trimPages();MaiCodexConversationPage p=selected.isEmpty()?null:page(selected);
            List<Session> sessions=new ArrayList<>();for(Map.Entry<String,String> item:catalog.entrySet()){
                MaiCodexConversationPage loaded=pages.get(item.getKey());sessions.add(new Session(item.getKey(),item.getValue(),loaded!=null&&loaded.busy));}
            List<MessagePresentation> rows=p==null?Collections.emptyList():prepareRows(p);
            if(p!=null){p.loading=false;for(Read read:reads.values())if(read.thread.equals(selected)&&!read.kind.equals("field"))p.loading=true;}
            boolean usable=ready&&(p==null||loaded.contains(selected)&&!p.model.isEmpty()&&!modelPending.containsKey(selected));
            visible=new Snapshot(committedEpoch,selected,p,usable, !createId.isEmpty(),error,rows,sessions,choices);notifyViews();
        }catch(Exception invalid){error="消息展示暂不可用";}
    }
    private void trimPages(){
        long bytes=0;for(MaiCodexConversationPage p:pages.values())bytes+=p.estimatedBytes();
        Iterator<Map.Entry<String,MaiCodexConversationPage>> iterator=pages.entrySet().iterator();
        while((pages.size()>5||bytes>16L*1024*1024)&&iterator.hasNext()){
            Map.Entry<String,MaiCodexConversationPage> item=iterator.next();if(item.getKey().equals(selected)||item.getValue().sending())continue;
            bytes-=item.getValue().estimatedBytes();iterator.remove();
        }
    }
    private List<MessagePresentation> prepareRows(MaiCodexConversationPage page)throws Exception{
        JSONArray messages=new JSONArray();for(JSONObject value:page.messages.values())messages.put(value);
        JSONObject data=fields("sourceBackend","codex","remoteImageAccountId",environment.account,
            "remoteImageAccountGeneration",environment.nativeGeneration,"messages",messages,"toolDetails",page.details,
            "sessions",new JSONArray().put(fields("id",selected,"model",page.model,"reasoningEffort",page.effort,"busy",page.busy)));
        AIAssistantController.State state=new AIAssistantController.State(data,null,selected,"",page.model,"on-request","","","",0,false,ready);
        List<MessagePresentation> rows=new ArrayList<>();
        for(JSONObject message:page.messages.values()){
            MessagePresentation row=AIAssistantMessagePresentation.project(state,message,page.expanded,new AIAssistantMessagePresentation.MediaLookup(){
                public MessagePresentation.Media remote(MessagePresentation.Source source,String key,JSONObject part){return null;}
                public boolean videoCircle(JSONObject part){return false;}public boolean cloudSave(){return false;}
            });
            java.util.EnumMap<MessagePresentation.Action,Boolean> actions=new java.util.EnumMap<>(MessagePresentation.Action.class);
            actions.putAll(row.actions);actions.put(MessagePresentation.Action.FORWARD,false);
            rows.add(row.withActions(actions));
        }
        return appendDecisions(MaiCodexMessageRuns.combine(rows,page.messages,page.expanded),page,state);
    }
    private List<MessagePresentation> appendDecisions(List<MessagePresentation> rows,MaiCodexConversationPage page,AIAssistantController.State state)throws Exception{
        MessagePresentation.Scope scope=AIAssistantMessagePresentation.scope(state);
        List<JSONObject> active=new ArrayList<>(page.approvals.values());active.addAll(page.questions.values());
        for(JSONObject value:active){boolean question=value.optString("type").equals("question");
            String nonce=value.getString("id"),message=value.optString("messageId"),part=value.optString("partId");
            if(message.isEmpty()&&part.isEmpty())continue;
            MessagePresentation.Source source=new MessagePresentation.Source(scope,message,"","","",part,part,value.optString("turnId"),"",nonce);
            List<MessagePresentation.DecisionOption> options=new ArrayList<>();String title=value.optString("title","需要回答"),description=value.optString("summary");
            if(question)options.add(new MessagePresentation.DecisionOption(MessagePresentation.Decision.ANSWER,"answer","回答问题",true));
            else {JSONArray choices=value.getJSONArray("choices");for(int i=0;i<choices.length();++i){JSONObject option=choices.getJSONObject(i);
                options.add(new MessagePresentation.DecisionOption(option.optString("kind").equals("reject")?MessagePresentation.Decision.DENY:MessagePresentation.Decision.APPROVE_ONCE,
                    option.getString("key"),option.getString("title"),true));}}
            MessagePresentation.DecisionBlock block=new MessagePresentation.DecisionBlock("decision:"+nonce,source,0,
                question?MessagePresentation.DecisionKind.QUESTION:MessagePresentation.DecisionKind.AGENT_PERMISSION,
                MessagePresentation.DecisionState.AVAILABLE,nonce,title,description,options);
            int index=-1;for(int i=0;i<rows.size();++i){MessagePresentation row=rows.get(i);
                if(row.source.messageId.equals(message)){index=i;break;}
                for(MessagePresentation.Block candidate:row.blocks)if(candidate instanceof MessagePresentation.ToolRun)
                    for(MessagePresentation.Source member:((MessagePresentation.ToolRun)candidate).originalMembers)
                        if(member.messageId.equals(message))index=i;
                if(index>=0)break;
            }
            if(index>=0){MessagePresentation row=rows.get(index);List<MessagePresentation.Block> blocks=new ArrayList<>(row.blocks);blocks.add(block);
                rows.set(index,new MessagePresentation(row.visibleScope,row.source,row.displayRowId,row.createdAtMillis,row.direction,row.delivery,blocks,row.actions,row.copyBody,row.copyInfo,row.forward,row.metadataOwner));}
            else rows.add(new MessagePresentation(scope,source,"decision:"+nonce,0,MessagePresentation.Direction.INCOMING,MessagePresentation.Delivery.NONE,
                Collections.singletonList(block),Collections.emptyMap(),"","",null,false));
        }
        return rows;
    }
}
