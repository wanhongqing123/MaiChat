package com.kongshang.maichat;

import android.content.ContentValues;
import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONObject;

// StudioInbox remains the sole timeline. This private journal is the commit
// fence for redelivery and restores correlation after process death. It never
// stores a request ticket, bearer, signed URL or transport response.
final class StudioStore implements AutoCloseable {
    static final class Entry {
        final StudioFrame frame;
        final boolean outgoing;
        final StudioFiles original;
        final String status;
        final long created;
        String commandJSON;
        Entry(StudioFrame frame, boolean outgoing, StudioFiles original, String status) {
            this(frame, outgoing, original, status, System.currentTimeMillis());
        }
        Entry(StudioFrame frame, boolean outgoing, StudioFiles original, String status, long created) {
            this.created = created;
            this.frame = frame;
            this.outgoing = outgoing;
            this.original = original;
            this.status = status;
        }
    }

    private final File root;
    private SQLiteDatabase db;
    StudioStore(File base, String owner) throws IOException {
        root = new File(new File(base, "StudioInbox"), MaiChatAcceptedAccountCleanup.accountKey(owner));
    }

    void open() throws IOException {
        if (db != null) return;
        if (!root.mkdirs() && !root.isDirectory()) throw new IOException("无法保存工作站收件记录");
        db = SQLiteDatabase.openOrCreateDatabase(new File(root, "events.sqlite"), null);
        db.execSQL("CREATE TABLE IF NOT EXISTS events (scope TEXT, session TEXT, id TEXT, outgoing INTEGER,"
            + " frame TEXT, attachment TEXT, folder TEXT, status TEXT, expires INTEGER,"
            + " UNIQUE(scope,session,id,outgoing))");
        // Old rows have no reliable timestamp. Do not move them to the top
        // of Recents every time the journal is replayed on startup.
        try (Cursor c = db.rawQuery("SELECT * FROM events LIMIT 0", null)) {
            if (c.getColumnIndex("created") < 0)
                db.execSQL("ALTER TABLE events ADD COLUMN created INTEGER NOT NULL DEFAULT 0");
        }
        try (Cursor c = db.rawQuery("SELECT * FROM events LIMIT 0", null)) {
            if (c.getColumnIndex("command_json") < 0) db.execSQL("ALTER TABLE events ADD COLUMN command_json TEXT");
            if (c.getColumnIndex("commentary") < 0) db.execSQL("ALTER TABLE events ADD COLUMN commentary TEXT");
        }
        db.execSQL("CREATE INDEX IF NOT EXISTS progress_items ON events(scope,session,commentary)");
        String[] cutoff = {Long.toString(System.currentTimeMillis())};
        try (Cursor c = db.rawQuery("SELECT folder FROM events WHERE expires<=? AND folder IS NOT NULL", cutoff)) {
            while (c.moveToNext()) {
                File directory = folder(c.getString(0));
                File[] children = directory.listFiles();
                if (children != null) for (File file : children) file.delete();
                directory.delete();
            }
        }
        db.delete("events", "expires<=?", cutoff);
    }

    private File folder(String id) throws IOException {
        if (id == null || !id.matches("[0-9a-f-]{36}")) throw new IOException("附件记录无效");
        File file = new File(root, id);
        if (Files.isSymbolicLink(file.toPath())) throw new IOException("附件路径无效");
        return file;
    }

    StudioFiles allocate(StudioFrame.Attachment metadata) throws IOException {
        return new StudioFiles(root, metadata);
    }

    static String scope(String account, StudioInbox.Device device, String legacySession) throws IOException {
        // Without a grant identifier, do not restore content into a new login.
        String identity = device.grant.isEmpty() ? legacySession : device.grant;
        return MaiChatAcceptedAccountCleanup.accountKey(account + "/" + device.id + "/" + device.peer + "/" + identity);
    }

    private static String[] keys(String scope, StudioFrame frame, boolean outgoing) {
        return new String[]{scope, frame.session, frame.id, outgoing ? "1" : "0"};
    }

    private static final String MATCH = "scope=? AND session=? AND id=? AND outgoing=?";

    private static String itemKey(StudioFrame frame) {
        return frame.replyTo + "/" + frame.commentary.item;
    }

    boolean committed(String scope, StudioFrame frame, boolean outgoing) {
        try (Cursor c = db.rawQuery("SELECT frame FROM events WHERE " + MATCH, keys(scope, frame, outgoing))) {
            if (c.moveToFirst()) {
                if (frame.commentary != null) {
                    try {
                        JSONObject old = new JSONObject(c.getString(0));
                        if (!frame.replyTo.equals(old.optString("replyTo")) || !frame.text.equals(old.optString("text")))
                            throw new IllegalStateException("Conflicting progress receipt");
                    } catch (org.json.JSONException bad) { throw new IllegalStateException(bad); }
                }
                return true;
            }
        }
        // A transport retry may get a new envelope ID. Validate its original
        // ordinal against committed progress before treating it as a duplicate.
        StudioCommentary.Piece piece = frame.commentary;
        if (piece != null) try (Cursor rows = db.rawQuery(
                "SELECT frame FROM events WHERE scope=? AND session=? AND commentary=?",
                new String[]{scope,frame.session,itemKey(frame)})) {
            while (rows.moveToNext()) {
                StudioCommentary.Piece old = StudioCommentary.Piece.parse(
                    new JSONObject(rows.getString(0)).getString("text"), frame.session, frame.replyTo);
                if (old == null || old.parts != piece.parts || old.seq != piece.seq
                        || (old.tool == null ? piece.tool != null : !old.tool.same(piece.tool))
                        || old.part == piece.part && !piece.text.equals(old.text))
                    throw new IllegalStateException("Conflicting progress chunk");
                if (old.part == piece.part) return true;
            }
        } catch (IOException | org.json.JSONException bad) { throw new IllegalStateException(bad); }
        return false;
    }

    void save(String scope, long expires, JSONObject data, Entry entry) throws Exception {
        ContentValues values = new ContentValues();
        values.put("scope", scope);
        values.put("session", entry.frame.session);
        values.put("id", entry.frame.id);
        values.put("outgoing", entry.outgoing ? 1 : 0);
        values.put("frame", data.toString());
        values.put("status", entry.status);
        values.put("expires", expires);
        values.put("created", entry.created);
        if (entry.frame.commentary != null) values.put("commentary",itemKey(entry.frame));
        if (entry.original != null) {
            entry.original.verify();
            values.put("folder", entry.original.original.getParentFile().getName());
            values.put("attachment", entry.frame.attachment().toString());
        }
        db.insertOrThrow("events", null, values);
    }

    void sent(String scope, StudioFrame frame, String state) {
        ContentValues values = new ContentValues();
        values.put("status", state);
        db.update("events", values, MATCH, keys(scope, frame, true));
    }

    // A command or file detail belongs to the original received item. It expires and is
    // purged with its event, never with a guessed current session.
    void saveCommand(String scope, String session, String turn, String item, String value) {
        ContentValues fields = new ContentValues();
        fields.put("command_json",value);
        db.update("events",fields,"scope=? AND session=? AND commentary=? AND outgoing=0 AND command_json IS NULL",
            new String[]{scope,session,turn+"/"+item});
    }

    List<Entry> history(String scope) throws Exception {
        List<Entry> result = new ArrayList<>();
        try (Cursor c = db.rawQuery("SELECT frame,attachment,folder,outgoing,status,created,command_json FROM events WHERE scope=?"
                + " ORDER BY rowid", new String[]{scope})) {
            while (c.moveToNext()) {
                boolean outgoing = c.getInt(3) != 0;
                StudioFiles original = null;
                StudioFrame.Attachment attachment = null;
                if (!c.isNull(1)) {
                    attachment = StudioFrame.metadata(new JSONObject(c.getString(1)));
                    original = StudioFiles.stored(folder(c.getString(2)), attachment);
                }
                Entry row = new Entry(StudioFrame.decode(new JSONObject(c.getString(0)), attachment, outgoing),
                    outgoing, original, c.getString(4), c.getLong(5));
                row.commandJSON = c.getString(6);
                result.add(row);
            }
        }
        return result;
    }

    @Override public void close() {
        if (db != null) db.close();
        db = null;
    }
}
