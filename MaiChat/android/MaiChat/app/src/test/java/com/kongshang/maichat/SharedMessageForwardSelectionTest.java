// Candidate regression: actual production forward host/picker/sender and held
// existing I/O queue. All contacts/store/target messages belong to this fixture.
// No SDK/account lifecycle, normal data, system clipboard or paid model.
package com.kongshang.maichat;

import static org.junit.Assert.*;

import android.app.Dialog;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import java.io.File;
import java.lang.reflect.Constructor;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.TimeUnit;
import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.junit.rules.TemporaryFolder;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.Shadows;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.shadows.ShadowActivity;
import org.robolectric.shadows.ShadowDialog;
import org.robolectric.util.ReflectionHelpers;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, shadows = SharedMessageForwardSelectionTest.OwnedChrome.class)
public final class SharedMessageForwardSelectionTest {
    private static final String OWNER="owned-forward-owner", A="owned-forward-a", B="owned-forward-b", TARGET="owned-forward-target";
    @Rule public final TemporaryFolder files = new TemporaryFolder();
    private MainActivity host;
    private RemoteIMSessionController session;
    private ExecutorService io;
    private CountDownLatch release;
    private RemoteIMMessage source;
    private AndroidChatHistoryStore groupStore;

    @Implements(value=MainActivity.class, isInAndroidSdk=false)
    public static final class OwnedChrome extends ShadowActivity {
        @Implementation protected void render() { /* Selection/navigation is real; account/SDK chrome is excluded. */ }
    }
    @Before public void setup() throws Exception {
        host=Robolectric.buildActivity(MainActivity.class).get();
        File root=files.newFolder("owned-shared-forward");
        LocalSettingsStore settings=new LocalSettingsStore(new File(root,"settings"));
        settings.save(new RemoteIMSettings(OWNER));
        session=new RemoteIMSessionController(settings,new LocalChatHistoryStore(new File(root,"legacy")));
        // The Legacy constructor intentionally has no dispatch Handler. Own a
        // real main-looper dispatch boundary so actual worker completions do
        // not run Dialog/Toast work on the I/O thread in this UI fixture.
        ReflectionHelpers.setField(session,"mainHandler",new android.os.Handler(Looper.getMainLooper()));
        for(String id:new String[]{A,B,TARGET}) session.addContact(id);
        source=session.sendTextMessageTo(A," \tOwned literal source\n\tkeep indentation\n ",null);
        ReflectionHelpers.setField(host,"session",session);
        ReflectionHelpers.setField(host,"displayedOwner",OWNER);
        ReflectionHelpers.setField(host,"root",new LinearLayout(host));
        MaiChatTheme.configure(host); MaiChatTypography.configure(host); MarkdownRenderer.initialize(host);
        CountDownLatch prepared=new CountDownLatch(1);
        MarkdownRenderer.preparePresentations(Collections.singletonList(new MarkdownRenderer.Presentation(source.text(),source.createdAtMillis())),
            ()->true,prepared::countDown);
        awaitPrepared(prepared);
        io=ReflectionHelpers.getField(session,"ioExecutor");
        openChat(A); drainIo();
        assertEquals("Only owned target state is observed",0,session.chatState().messagesWith(TARGET).size());
    }
    @After public void cleanup() throws Exception {
        if(release!=null) release.countDown();
        Dialog dialog=ShadowDialog.getLatestDialog(); if(dialog!=null) dialog.dismiss();
        if(host!=null) {
            ReflectionHelpers.setField(host,"destroyed",true);
            ((ExecutorService)ReflectionHelpers.getField(host,"mediaExecutor")).shutdownNow();
        }
        if(session!=null) {
            ReflectionHelpers.setField(session,"destroyed",true);
            android.os.Handler main=ReflectionHelpers.getField(session,"mainHandler");
            if(main!=null)main.removeCallbacksAndMessages(null);
            io.shutdownNow(); assertTrue(io.awaitTermination(5,TimeUnit.SECONDS));
            ExecutorService history=ReflectionHelpers.getField(session,"messageHistoryExecutor");
            history.shutdownNow(); assertTrue(history.awaitTermination(5,TimeUnit.SECONDS));
        }
        if(groupStore!=null)groupStore.close();
    }
    @Test public void privateForwardCannotResumeAfterLeavingAndReturningToTheSamePeer() throws Exception {
        holdIo(); startPrivateForward(); chooseTarget();
        assertEquals("Held preparation must not accept early",0,session.chatState().messagesWith(TARGET).size());
        openChat(B); openChat(A); release.countDown(); drainIo();
        assertEquals("A-B-A is a new selection: the obsolete forward must accept zero messages",0,
            session.chatState().messagesWith(TARGET).size());
    }
    @Test public void unchangedSelectionAcceptsTheLiteralPayloadWithANewRealOutgoingId() throws Exception {
        holdIo(); startPrivateForward(); chooseTarget();
        release.countDown(); drainIo();
        List<RemoteIMMessage> accepted=session.chatState().messagesWith(TARGET);
        assertEquals(1,accepted.size()); assertEquals(source.text(),accepted.get(0).text());
        assertNotEquals("The normal sender creates the actual target message identity",source.id(),accepted.get(0).id());
    }
    @Test public void ordinaryPagingDoesNotInvalidateThePendingForwardSelection() throws Exception {
        holdIo(); startPrivateForward(); chooseTarget();
        session.loadInitialMessages(A); // page request cursor changes, UI selection does not
        release.countDown(); drainIo();
        assertEquals("Pagination is not a new UI selection generation",1,session.chatState().messagesWith(TARGET).size());
    }
    @Test public void groupForwardCannotResumeAfterLeavingAndReturningToTheSameGroup() throws Exception {
        Map<String,RemoteIMGroup> groups=ReflectionHelpers.getField(session,"groupsById");
        Map<String,List<RemoteIMGroupMessage>> messages=ReflectionHelpers.getField(session,"groupMessagesById");
        for(String group:new String[]{"owned-group-a","owned-group-b"}) {
            groups.put(group,new RemoteIMGroup(group,"Owned group",2));
            messages.put(group,new ArrayList<>());
        }
        File database=files.newFile("owned-forward-group.sqlite"); assertTrue(database.delete());
        groupStore=new AndroidChatHistoryStore(host,database.getAbsolutePath());
        assertEquals("The SQLite store is owned by this fixture",database.getCanonicalPath(),
            ((File)ReflectionHelpers.getField(groupStore,"databaseFile")).getCanonicalPath());
        for(RemoteIMGroup group:groups.values())groupStore.upsertGroup(OWNER,group);
        RemoteIMGroupMessage groupSource=new RemoteIMGroupMessage("owned-group-source","owned-group-sdk","owned-group-a",A,
            "Owned group source",1000,RemoteIMGroupMessage.Status.RECEIVED);
        groupStore.upsertGroupMessage(OWNER,groupSource);
        assertEquals("Seed through the ordinary owned SQL API",1,groupStore.loadGroupPage(OWNER,"owned-group-a",null,null,20).size());
        ReflectionHelpers.setField(session,"historyStore",groupStore);
        openGroup("owned-group-a"); drainIo();
        assertEquals("Production group history read must adopt the owned SQL row",1,session.groupMessages("owned-group-a").size());
        groupSource=session.groupMessages("owned-group-a").get(0);
        assertEquals("owned-group-source",groupSource.id());
        assertEquals("Owned group source",groupSource.text());
        MessagePresentation.Scope scope=new MessagePresentation.Scope(OWNER,session.accountGeneration(),MessagePresentation.Channel.GROUP_IM,"owned-group-a","","");
        MessagePresentation value=RemoteIMMessagePresentation.projectGroup(scope,groupSource,OWNER,"Owned sender");
        MessagePresentation.Binding binding=new MessagePresentation.Binding(scope,value.displayRowId,value.source,1);
        Class<?> type=null;
        for(Class<?> candidate:MainActivity.class.getDeclaredClasses()) if(candidate.getSimpleName().equals("GroupRowActions")) type=candidate;
        assertNotNull("Exercise the actual group source action host",type);
        Constructor<?> constructor=type.getDeclaredConstructor(MainActivity.class,MessagePresentation.Scope.class,String.class);
        constructor.setAccessible(true);
        MessageRowActions actions=(MessageRowActions)constructor.newInstance(host,scope,groupSource.id());
        actions.lifetime(binding,()->true);
        holdIo(); actions.perform(MessagePresentation.Action.FORWARD,value,binding,""); chooseTarget();
        assertEquals(0,session.chatState().messagesWith(TARGET).size());
        openGroup("owned-group-b"); openGroup("owned-group-a"); release.countDown(); drainIo();
        assertEquals("A-B-A group selection cannot revive the obsolete prepared forward",0,
            session.chatState().messagesWith(TARGET).size());
    }
    private void openChat(String peer) {
        ReflectionHelpers.callInstanceMethod(host,"openChat",ReflectionHelpers.ClassParameter.from(String.class,peer));
    }
    private void startPrivateForward() {
        MessageRowView row=ReflectionHelpers.callInstanceMethod(host,"messageBubble",
            ReflectionHelpers.ClassParameter.from(RemoteIMMessage.class,source),
            ReflectionHelpers.ClassParameter.from(RemoteIMContact.class,null),
            ReflectionHelpers.ClassParameter.from(RemoteIMApprovalDisplayPolicy.State.class,RemoteIMApprovalDisplayPolicy.State.AVAILABLE));
        MessagePresentation value=ReflectionHelpers.getField(row,"value");
        MessagePresentation.Binding binding=ReflectionHelpers.getField(row,"binding");
        MessageRowActions actions=row.actions();
        // Only the JVM attachment boundary is owned. Actual production owner
        // predicate, navigation, target picker and single sender queue remain.
        actions.lifetime(binding,()->true);
        actions.perform(MessagePresentation.Action.FORWARD,value,binding,"");
    }
    private void openGroup(String group) {
        ReflectionHelpers.callInstanceMethod(host,"openGroup",ReflectionHelpers.ClassParameter.from(String.class,group));
    }
    private void holdIo() throws Exception {
        release=new CountDownLatch(1); CountDownLatch entered=new CountDownLatch(1);
        io.execute(()->{entered.countDown();try{release.await();}catch(InterruptedException stopped){Thread.currentThread().interrupt();}});
        assertTrue("Hold the actual existing single I/O worker",entered.await(3,TimeUnit.SECONDS));
    }
    private void chooseTarget() {
        Dialog dialog=ShadowDialog.getLatestDialog(); assertNotNull("The real contact picker must open",dialog);
        View row=named(dialog.getWindow().getDecorView(),"转发给 "+TARGET);
        assertNotNull("The owned accepted target is in the production picker",row); assertTrue(row.performClick());
    }
    private void drainIo() throws Exception {
        for(int pass=0;pass<3;pass++) {
            io.submit(()->{}).get(5,TimeUnit.SECONDS); Shadows.shadowOf(Looper.getMainLooper()).idle();
        }
    }
    private static void awaitPrepared(CountDownLatch prepared) throws Exception {
        long until=System.nanoTime()+TimeUnit.SECONDS.toNanos(5);
        while(prepared.getCount()!=0 && System.nanoTime()<until) {
            Shadows.shadowOf(Looper.getMainLooper()).idle(); Thread.sleep(10);
        }
        assertEquals("The real owned Markdown presentation must be ready before its row factory",0,prepared.getCount());
    }
    private static View named(View view,String description) {
        if(description.contentEquals(view.getContentDescription()==null?"":view.getContentDescription())) return view;
        if(view instanceof ViewGroup) for(int i=0;i<((ViewGroup)view).getChildCount();i++) {
            View found=named(((ViewGroup)view).getChildAt(i),description); if(found!=null)return found;
        }
        return null;
    }
}
