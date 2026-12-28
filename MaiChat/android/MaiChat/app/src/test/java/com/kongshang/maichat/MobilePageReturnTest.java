package com.kongshang.maichat;

import static org.junit.Assert.*;
import static org.robolectric.util.ReflectionHelpers.ClassParameter.from;

import android.os.Bundle;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.lang.reflect.Proxy;
import java.util.ArrayList;
import java.util.List;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.GraphicsMode;
import org.robolectric.util.ReflectionHelpers;

// Exercise production page builders without a network client, real account or device invitation.
@RunWith(RobolectricTestRunner.class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = 34, qualifiers = "w400dp-h800dp-mdpi")
public class MobilePageReturnTest {
    private static MainActivity host() {
        MainActivity activity = Robolectric.buildActivity(MainActivity.class).get();
        ReflectionHelpers.setField(activity, "content", new LinearLayout(activity));
        return activity;
    }

    private static void visit(View v, List<View> all) {
        all.add(v);
        if (v instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) v;
            for (int i = 0; i < group.getChildCount(); i++) visit(group.getChildAt(i), all);
        }
    }

    @Test public void smsRoundTripKeepsTheStepButNotSecrets() {
        MainActivity old = host();
        ReflectionHelpers.setField(old, "loginUserDraft", "10000000000");
        ReflectionHelpers.setField(old, "loginChallengeId", "owned-challenge");
        ReflectionHelpers.setField(old, "loginChallengeExpiry", SystemClock.elapsedRealtime() + 60000L);
        ReflectionHelpers.setField(old, "loginCodeDraft", "123456");
        ReflectionHelpers.setField(old, "loginPasswordDraft", "fixture-only");
        ReflectionHelpers.setField(old, "loginAcceptedTerms", true);
        ReflectionHelpers.setField(old, "loginConfirmedAge", true);
        Bundle saved = ReflectionHelpers.callInstanceMethod(old, "saveSmsForm");
        assertEquals(5, saved.size());
        for (String key : saved.keySet()) {
            assertNotEquals("123456", saved.get(key));
            assertNotEquals("fixture-only", saved.get(key));
        }
        for (boolean expired : new boolean[]{false, true}) {
            MainActivity fresh = host();
            if (expired) saved.putLong("expiry", 0);
            ReflectionHelpers.callInstanceMethod(fresh, "restoreSmsForm", from(Bundle.class, saved));
            ReflectionHelpers.callInstanceMethod(fresh, "renderLogin");
            List<View> views = new ArrayList<>();
            visit(ReflectionHelpers.getField(fresh, "content"), views);
            List<EditText> fields = new ArrayList<>();
            for (View v : views) if (v instanceof EditText) fields.add((EditText) v);
            assertEquals(expired ? 1 : 2, fields.size());
            assertEquals("10000000000", fields.get(0).getText().toString());
            assertEquals(expired, fields.get(0).isEnabled());
            if (!expired) {
                assertEquals("输入验证码", fields.get(1).getHint());
                assertEquals("", fields.get(1).getText().toString());
            }
            assertEquals(Boolean.TRUE, ReflectionHelpers.getField(fresh, "loginAcceptedTerms"));
            assertEquals(Boolean.TRUE, ReflectionHelpers.getField(fresh, "loginConfirmedAge"));
        }
    }

    static void capture(View view, String name, int width, int height) throws Exception {
        view.measure(View.MeasureSpec.makeMeasureSpec(width, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(height, View.MeasureSpec.AT_MOST));
        view.layout(0, 0, width, view.getMeasuredHeight());
        AIAssistantActionMenuTest.captureMenu(view, name + ".png");
    }

    @Test public void compareStandardContactRowsAndHomeTabs() throws Exception {
        MainActivity host = host();
        File dir = new File(host.getCacheDir(), "compare-" + System.nanoTime());
        assertTrue(dir.mkdirs());
        LocalSettingsStore settings = new LocalSettingsStore(new File(dir, "settings"));
        settings.save(new RemoteIMSettings("fixture-owner"));
        RemoteIMSessionController session = new RemoteIMSessionController(settings,
            new LocalChatHistoryStore(new File(dir, "history")));
        ReflectionHelpers.setField(host, "session", session);
        LinearLayout contacts = new LinearLayout(host);
        contacts.setOrientation(LinearLayout.VERTICAL);
        LinearLayout messages = new LinearLayout(host);
        messages.setOrientation(LinearLayout.VERTICAL);
        ReflectionHelpers.setField(session, "remoteDesktop", new AndroidDesktopViewer(host, null, () -> "", () -> {}));
        View header = ReflectionHelpers.callInstanceMethod(host, "conversationHeader");
        messages.addView(header, -1, 54);
        for (int i = 0; i < 8; i++) {
            RemoteIMContact item = new RemoteIMContact("fixture-" + i, i == 1
                ? "测试-Nickname-中央-超长昵称-ContactName-完整资料" : "边缘测试联系人 " + i);
            session.chatState().upsertContact(item);
            if (i == 0) session.chatState().selectPeer(item.userId());
            if (i == 1) {
                java.util.Set<String> pending = ReflectionHelpers.getField(session, "pendingFriendSyncUserIds");
                pending.add(item.userId());
            }
            ReflectionHelpers.callInstanceMethod(host, "addContactRow", from(LinearLayout.class, contacts),
                from(RemoteIMContact.class, item));
            View row = ReflectionHelpers.callInstanceMethod(host, "conversationRow", from(RemoteIMContact.class, item));
            messages.addView(row, -1, 72);
        }
        capture(contacts, "contacts", 430, 820);
        assertEquals(60, contacts.getChildAt(0).getHeight());
        assertEquals(60, contacts.getChildAt(1).getHeight());
        capture(messages, "messages", 430, 820);
        LinearLayout page = new LinearLayout(host);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(20, 35, 20, 20);
        page.setBackgroundColor(MaiChatTheme.GROUPED_PAGE);
        ReflectionHelpers.callInstanceMethod(host, "renderMeHome", from(LinearLayout.class, page));
        ReflectionHelpers.callInstanceMethod(host, "updateSelfProfilePresentation");
        capture(page, "settings", 430, 920);
    }

    @Test public void selectedContactKeepsNameAndHidesBackgroundSync() throws Exception {
        MainActivity activity = host();
        File dir = new File(activity.getCacheDir(), "contacts-" + System.nanoTime());
        assertTrue(dir.mkdirs());
        LocalSettingsStore settings = new LocalSettingsStore(new File(dir, "settings"));
        settings.save(new RemoteIMSettings("fixture-owner"));
        RemoteIMSessionController session = new RemoteIMSessionController(settings,
            new LocalChatHistoryStore(new File(dir, "history")));
        ReflectionHelpers.setField(activity, "session", session);
        RemoteIMContact contact = new RemoteIMContact("peer", "测试好友");
        session.chatState().upsertContact(contact);
        session.chatState().selectPeer("peer");
        java.util.Set<String> pending = ReflectionHelpers.getField(session, "pendingFriendSyncUserIds");
        pending.add("peer");
        LinearLayout page = new LinearLayout(activity);
        page.setOrientation(LinearLayout.VERTICAL);
        ReflectionHelpers.callInstanceMethod(activity, "addContactRow", from(LinearLayout.class, page),
            from(RemoteIMContact.class, contact));
        page.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(150, View.MeasureSpec.EXACTLY));
        page.layout(0, 0, 400, 150);
        AIAssistantActionMenuTest.captureMenu(page, "contacts-sync.png");
        List<View> all = new ArrayList<>();
        visit(page, all);
        // Background reconciliation must not add a second line, even on selection.
        assertEquals(60, page.getChildAt(0).getHeight());
        assertTrue(all.stream().anyMatch(v -> v instanceof TextView && v.isShown() == page.isShown()
            && "测试好友".contentEquals(((TextView) v).getText())));
        assertFalse(all.stream().anyMatch(v -> v instanceof TextView
            && "聊天服务同步中".contentEquals(((TextView) v).getText())));
    }

    @Test public void messageActionsAndFlatContactsFollowMobileLayout() throws Exception {
        MainActivity activity = host();
        File dir = new File(activity.getCacheDir(), "owned-" + System.nanoTime());
        assertTrue(dir.mkdirs());
        LocalSettingsStore settings = new LocalSettingsStore(new File(dir, "settings"));
        settings.save(new RemoteIMSettings("fixture-owner"));
        RemoteIMSessionController session = new RemoteIMSessionController(settings,
            new LocalChatHistoryStore(new File(dir, "history")));
        List<String> requested = new ArrayList<>();
        RemoteDesktopController desktop = (RemoteDesktopController) Proxy.newProxyInstance(
            RemoteDesktopController.class.getClassLoader(), new Class<?>[]{RemoteDesktopController.class},
            (proxy, method, args) -> {
                if (method.getName().equals("requestView")) {
                    requested.add((String) args[0]);
                    // Stop the fixture at the controller boundary, before opening a native viewer.
                    ReflectionHelpers.setField(activity, "destroyed", true);
                }
                if (method.getReturnType() == boolean.class) return false;
                return null;
            });
        ReflectionHelpers.setField(session, "remoteDesktop", desktop);
        ReflectionHelpers.setField(activity, "session", session);
        View header = ReflectionHelpers.callInstanceMethod(activity, "conversationHeader");
        LinearLayout page = new LinearLayout(activity);
        page.setOrientation(LinearLayout.VERTICAL);
        page.addView(header, -1, 54);
        LinearLayout friends = new LinearLayout(activity);
        friends.setOrientation(LinearLayout.VERTICAL);
        page.addView(friends,-1,-2);
        session.chatState().setContactGroups(List.of("设计团队", "空分组"));
        for (String name : new String[]{"同事甲", "同事乙"}) {
            session.chatState().upsertContact(new RemoteIMContact(name,name));
        }
        session.chatState().setContactGroup("同事乙","设计团队");
        ReflectionHelpers.callInstanceMethod(activity,"renderContactRows",from(LinearLayout.class,friends));
        page.measure(View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(300, View.MeasureSpec.EXACTLY));
        page.layout(0, 0, 400, 300);
        AIAssistantActionMenuTest.captureMenu(page, "mobile-rows.png");
        List<View> views = new ArrayList<>();
        visit(header, views);
        View remote = null, plus = null;
        for (View v : views) {
            if (v instanceof TextView) assertNotEquals("消息", ((TextView) v).getText().toString());
            if ("我的电脑".equals(v.getContentDescription())) remote = v;
            if ("新建聊天".equals(v.getContentDescription())) plus = v;
        }
        assertNotNull(remote);
        assertNotNull(plus);
        assertEquals(14, plus.getLeft() - remote.getRight());
        assertEquals(44, remote.getWidth());
        assertTrue(requested.isEmpty());
        remote.performClick();
        assertEquals(List.of("fixture-owner"), requested);
        assertEquals(session.acceptedFriends().size(), friends.getChildCount());
        assertEquals(2, session.chatState().contactGroups().size());
        for (int i = 0; i < friends.getChildCount(); i++) {
            ViewGroup row = (ViewGroup)friends.getChildAt(i);
            assertEquals(60,row.getHeight());
            List<View> children = new ArrayList<>();
            visit(row, children);
            String name = session.acceptedFriends().get(i).displayName();
            assertTrue(children.stream().anyMatch(v -> v instanceof TextView && name.contentEquals(((TextView)v).getText())));
            assertTrue(children.stream().anyMatch(v -> v.getPaddingLeft() == 16 && v.isClickable() && !v.isLongClickable()));
            assertFalse(children.stream().anyMatch(v -> v instanceof TextView &&
                ("设计团队".contentEquals(((TextView)v).getText()) || "空分组".contentEquals(((TextView)v).getText()))));
        }
    }
}
