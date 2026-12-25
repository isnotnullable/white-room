// SPDX-License-Identifier: MIT
package io.github.isnotnullable.whiteroom;

import android.content.ActivityNotFoundException;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Process;
import android.os.SystemClock;
import android.provider.OpenableColumns;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import android.util.Log;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyStore;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;
import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/** The window, and what src/mobile/mobile_android.c asks of the system. */
public final class WhiteRoomActivity extends SDLActivity {
    private static final String TAG = "WhiteRoom", KEY = "whiteroom-secrets";
    private static final int PICK = 7001, EXPORT = 7002;    // SDL counts its own up from 0
    private static WhiteRoomActivity self;
    private static File exporting;
    private static boolean used, ready, picking;
    private static volatile boolean keeping;    // unsaved work is being written
    private static String waiting;          // came in before the native side was up

    static native void picked(byte[] path, boolean failed);
    static native void received(byte[] path);

    @Override protected String[] getLibraries() { return new String[] {"main"}; }

    @Override protected void onCreate(Bundle state) {
        if (used) {
            // The system threw the first window away and wants another. SDL ends
            // the process on that, so come back in a new one.
            startActivity(new Intent(this, RestartActivity.class).putExtra(RestartActivity.OLD, Process.myPid()));
            super.onCreate(state);
            return;
        }
        used = true;
        self = this;
        Intent sent = getIntent();
        // SDL would take the address for a file name.
        setIntent(new Intent(Intent.ACTION_MAIN));
        super.onCreate(state);
        if (state == null) take(sent);
    }

    @Override protected SDLSurface createSDLSurface(Context c) {
        SDLSurface s = super.createSDLSurface(c);
        s.setDefaultFocusHighlightEnabled(false);       // a tint over everything once a key was pressed
        return s;
    }

    @Override protected void onNewIntent(Intent sent) {
        super.onNewIntent(sent);
        take(sent);
    }

    @Override protected void onPause() {
        keeping = ready;
        super.onPause();
    }

    /** The native side has put unsaved work away. */
    static void kept() { keeping = false; }

    @Override protected void onDestroy() {
        // SDL waits a second for the native side, which is too short for a large
        // picture. The system allows ten.
        for (long end = SystemClock.uptimeMillis() + 8000; keeping && SystemClock.uptimeMillis() < end; ) SystemClock.sleep(20);
        if (self == this) self = null;
        boolean over = isFinishing();
        super.onDestroy();
        // The native side starts from a clean slate only in a new process.
        if (over) System.exit(0);
    }

    /** A picture that another app opens with, or shares to, this one. */
    @SuppressWarnings("deprecation")
    private void take(Intent sent) {
        if (sent == null || mBrokenLibraries) return;
        Uri uri = Intent.ACTION_VIEW.equals(sent.getAction()) ? sent.getData()
                : Intent.ACTION_SEND.equals(sent.getAction()) ? (Uri) sent.getParcelableExtra(Intent.EXTRA_STREAM) : null;
        if (uri != null) deliver(uri);
    }

    private void deliver(Uri uri) {
        new Thread(() -> {
            File f = bring(uri);
            if (f == null) { say("The file could not be read."); return; }
            synchronized (WhiteRoomActivity.class) {
                if (!ready) { waiting = f.getPath(); return; }
            }
            received(bytes(f.getPath()));
        }).start();
    }

    /** The native side can take events from now on. */
    static void ready() {
        String path;
        synchronized (WhiteRoomActivity.class) { ready = true; path = waiting; waiting = null; }
        if (path != null) received(bytes(path));
    }

    // ---- files ----

    static void pick() {
        WhiteRoomActivity a = self;
        if (a == null) { picked(null, true); return; }
        a.runOnUiThread(() -> {
            picking = true;
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
            try {
                a.startActivityForResult(i, PICK);
            } catch (ActivityNotFoundException e) {
                picking = false;
                picked(null, true);
            }
        });
    }

    static boolean export(byte[] path, byte[] mime) {
        WhiteRoomActivity a = self;
        if (a == null) return false;
        exporting = new File(text(path));
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(text(mime))
                .putExtra(Intent.EXTRA_TITLE, exporting.getName());
        a.runOnUiThread(() -> {
            try {
                a.startActivityForResult(i, EXPORT);
            } catch (ActivityNotFoundException e) {
                a.say("This device has no app that can save files.");
            }
        });
        return true;
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        Uri uri = result == RESULT_OK && data != null ? data.getData() : null;
        if (request == PICK && !picking) {
            // The system ended the app while the picker was open, and started it again.
            if (uri != null) deliver(uri);
        } else if (request == PICK) {
            picking = false;
            if (uri == null) { picked(null, false); return; }
            new Thread(() -> {
                File f = bring(uri);
                picked(f != null ? bytes(f.getPath()) : null, false);
                if (f == null) say("The file could not be read.");
            }).start();
        } else if (request == EXPORT) {
            File f = exporting;
            if (uri == null || f == null) return;
            new Thread(() -> {
                try (InputStream in = new FileInputStream(f); OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {
                    copy(in, out);
                    say("Exported " + f.getName());
                } catch (IOException | RuntimeException e) {
                    Log.e(TAG, "Export failed", e);
                    say("The export failed. The picture is still in White Room.");
                }
                f.delete();
            }).start();
        } else {
            super.onActivityResult(request, result, data);
        }
    }

    private void say(String text) {
        runOnUiThread(() -> android.widget.Toast.makeText(this, text, android.widget.Toast.LENGTH_LONG).show());
    }

    /** Copy a document into a private folder, under its own name. */
    private File bring(Uri uri) {
        File dir = new File(getCacheDir(), "opened"), out = new File(dir, nameOf(uri));
        dir.mkdirs();
        File[] old = dir.listFiles();
        if (old != null) for (File f : old) f.delete();
        try (InputStream in = getContentResolver().openInputStream(uri); OutputStream to = new FileOutputStream(out)) {
            copy(in, to);
            return out;
        } catch (IOException | RuntimeException e) {
            Log.e(TAG, "Could not read " + uri, e);
            out.delete();
            return null;
        }
    }

    private String nameOf(Uri uri) {
        String name = null;
        if (ContentResolver.SCHEME_CONTENT.equals(uri.getScheme())) {
            try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if (c != null && c.moveToFirst()) name = c.getString(0);
            } catch (RuntimeException e) {
                Log.w(TAG, "No name for " + uri, e);
            }
        }
        if (name == null) name = uri.getLastPathSegment();
        if (name == null) name = "";
        // The name comes from another app: keep it from leaving the folder.
        name = name.replaceAll("[/\\\\:*?\"<>|\\p{Cntrl}]", "_").replaceFirst("^\\.+", "");
        if (name.length() > 100) name = name.substring(name.length() - 100);
        return name.isEmpty() ? "Picture" : name;
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        if (in == null || out == null) throw new IOException("no stream");
        byte[] part = new byte[1 << 16];
        for (int n; (n = in.read(part)) > 0; ) out.write(part, 0, n);
    }

    static void leave() {
        WhiteRoomActivity a = self;
        if (a != null) a.runOnUiThread(() -> a.moveTaskToBack(true));
    }

    // ---- secrets: encrypted with a key that never leaves the system's key store ----

    private static SecretKey key() throws GeneralSecurityException, IOException {
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        SecretKey k = (SecretKey) store.getKey(KEY, null);
        if (k != null) return k;
        KeyGenerator g = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore");
        g.init(new KeyGenParameterSpec.Builder(KEY, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build());
        return g.generateKey();
    }

    private static SharedPreferences saved(Context c) { return c.getSharedPreferences("secrets", MODE_PRIVATE); }

    static boolean secretSave(byte[] name, byte[] value) {
        WhiteRoomActivity a = self;
        if (a == null) return false;
        if (value == null) return saved(a).edit().remove(text(name)).commit();
        try {
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.ENCRYPT_MODE, key());
            c.updateAAD(name);
            byte[] iv = c.getIV(), sealed = c.doFinal(value), all = new byte[1 + iv.length + sealed.length];
            all[0] = (byte) iv.length;
            System.arraycopy(iv, 0, all, 1, iv.length);
            System.arraycopy(sealed, 0, all, 1 + iv.length, sealed.length);
            return saved(a).edit().putString(text(name), Base64.encodeToString(all, Base64.NO_WRAP)).commit();
        } catch (GeneralSecurityException | IOException | RuntimeException e) {
            Log.e(TAG, "Could not save a secret", e);
            return false;
        }
    }

    static byte[] secretLoad(byte[] name) {
        WhiteRoomActivity a = self;
        String s = a != null ? saved(a).getString(text(name), null) : null;
        if (s == null) return null;
        try {
            byte[] all = Base64.decode(s, Base64.NO_WRAP);
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.DECRYPT_MODE, key(), new GCMParameterSpec(128, all, 1, all[0]));
            c.updateAAD(name);
            return c.doFinal(all, 1 + all[0], all.length - 1 - all[0]);
        } catch (GeneralSecurityException | IOException | RuntimeException e) {
            Log.e(TAG, "Could not read a secret", e);
            return null;
        }
    }

    static Class<?> httpClass() { return HttpCall.class; }
    private static byte[] bytes(String s) { return s.getBytes(StandardCharsets.UTF_8); }
    private static String text(byte[] b) { return new String(b, StandardCharsets.UTF_8); }
}
