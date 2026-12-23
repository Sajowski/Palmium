// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

package org.chromium.chrome.browser.palmsend;

import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Handler;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.text.TextUtils;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.URLUtil;
import android.widget.ArrayAdapter;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AlertDialog;

import org.chromium.base.IntentUtils;
import org.chromium.base.Log;
import org.chromium.base.supplier.OneshotSupplier;
import org.chromium.base.task.PostTask;
import org.chromium.base.task.TaskTraits;
import org.chromium.build.annotations.NullMarked;
import org.chromium.build.annotations.Nullable;
import org.chromium.chrome.R;
import org.chromium.chrome.browser.init.ActivityProfileProvider;
import org.chromium.chrome.browser.init.AsyncInitializationActivity;
import org.chromium.chrome.browser.profiles.ProfileProvider;

import java.util.ArrayList;
import java.util.List;

/**
 * The invisible activity behind the system's share sheet, PalmSend links and notifications. Other
 * apps can only reach it through {@link #SHARE_ALIAS}.
 */
@NullMarked
public class PalmSendActivity extends AsyncInitializationActivity {
    private static final String TAG = "PalmSend";
    private static final String SHARE_ALIAS =
            "org.chromium.chrome.browser.palmsend.PalmSendShareActivity";
    static final String ACTION_OPEN_PAGE = "org.palmoland.palmium.palmsend.OPEN_PAGE";
    static final String ACTION_OPEN_LINK = "org.palmoland.palmium.palmsend.OPEN_LINK";
    static final String ACTION_SEND_CLIPBOARD = "org.palmoland.palmium.palmsend.SEND_CLIPBOARD";
    static final String EXTRA_LINK = "link";
    private static final int MAX_FILES = 500;
    private static final int REFRESH_MS = 700;

    private interface Sender {
        void sendTo(String peer);
    }

    private final Handler mHandler = new Handler();
    private boolean mNativeReady;
    private boolean mClipboardPending;
    private @Nullable AlertDialog mDialog;

    @Override
    protected void triggerLayoutInflation() {
        onInitialLayoutInflationComplete();
    }

    @Override
    protected OneshotSupplier<ProfileProvider> createProfileProvider() {
        return new ActivityProfileProvider(
                getLifecycleDispatcher(), /* profileToken= */ null);
    }

    @Override
    public boolean shouldStartGpuProcess() {
        return false;
    }

    @Override
    public void finishNativeInitialization() {
        super.finishNativeInitialization();
        PalmSendBridge.start();
        mNativeReady = true;
        try {
            handleIntent(getIntent());
        } catch (RuntimeException e) {
            // Extras from other apps can be malformed in many ways.
            Log.w(TAG, "Bad intent", e);
            finish();
        }
    }

    private void handleIntent(@Nullable Intent intent) {
        String action = intent == null ? null : intent.getAction();
        if (intent == null || action == null || intent.getComponent() == null) {
            finish();
            return;
        }
        if (intent.getComponent().getClassName().equals(SHARE_ALIAS)) {
            handleExternalIntent(intent, action);
            return;
        }
        switch (action) {
            case ACTION_OPEN_LINK:
                int id = intent.getIntExtra(PalmSendReceiver.EXTRA_ID, 0);
                PalmSendBridge.hideRequest(id);
                PalmSendBridgeJni.get().answerRequest(id, false);
                String link = intent.getStringExtra(EXTRA_LINK);
                if (URLUtil.isNetworkUrl(link)) {
                    startActivity(PalmSendBridge.createOpenIntent(link));
                }
                finish();
                break;
            case ACTION_SEND_CLIPBOARD:
                mClipboardPending = true;
                maybeSendClipboard();
                break;
            default:
                startActivity(PalmSendBridge.createOpenIntent(PalmSendBridge.PAGE_URL));
                finish();
        }
    }

    private void handleExternalIntent(Intent intent, String action) {
        if (Intent.ACTION_VIEW.equals(action)) {
            // A pairing code scanned with the camera app. The page asks before using it.
            Uri data = intent.getData();
            if (data != null && "palmsend".equals(data.getScheme())) {
                startActivity(
                        PalmSendBridge.createOpenIntent(
                                PalmSendBridge.PAGE_URL + "#" + Uri.encode(data.toString())));
            }
            finish();
            return;
        }

        List<Uri> files = new ArrayList<>();
        if (Intent.ACTION_SEND_MULTIPLE.equals(action)) {
            List<Uri> uris = intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
            if (uris != null) files.addAll(uris);
        } else if (Intent.ACTION_SEND.equals(action)) {
            Uri uri = IntentUtils.safeGetParcelableExtra(intent, Intent.EXTRA_STREAM);
            if (uri != null) files.add(uri);
        }
        files.removeIf(uri -> !isShareable(uri));
        if (!files.isEmpty()) {
            chooseDevice(peer -> sendFiles(peer, files.subList(0, Math.min(files.size(), MAX_FILES))));
            return;
        }

        CharSequence text =
                intent.getCharSequenceExtra(
                        Intent.ACTION_PROCESS_TEXT.equals(action)
                                ? Intent.EXTRA_PROCESS_TEXT
                                : Intent.EXTRA_TEXT);
        if (TextUtils.isEmpty(text)) {
            finish();
            return;
        }
        String content = text.toString().trim();
        String subject = intent.getStringExtra(Intent.EXTRA_SUBJECT);
        chooseDevice(
                peer -> {
                    if (URLUtil.isNetworkUrl(content) && !content.contains(" ")
                            && !content.contains("\n")) {
                        PalmSendBridgeJni.get()
                                .sendLink(peer, content, subject == null ? "" : subject);
                    } else {
                        PalmSendBridgeJni.get().sendText(peer, content);
                    }
                    finish();
                });
    }

    /** Other apps must not get at this app's own files by "sharing" them. */
    private boolean isShareable(@Nullable Uri uri) {
        if (uri == null || !ContentResolver.SCHEME_CONTENT.equals(uri.getScheme())) return false;
        String authority = uri.getAuthority();
        if (authority == null) return false;
        // Without the user id, as in "10@authority".
        String provider = authority.substring(authority.lastIndexOf('@') + 1);
        if (!provider.startsWith(getPackageName())) return true;
        // Images shared from pages. The same provider also has things like exported passwords.
        List<String> path = uri.getPathSegments();
        return provider.equals(getPackageName() + ".FileProvider")
                && !path.isEmpty()
                && path.get(0).equals("images");
    }

    private void sendFiles(String peer, List<Uri> uris) {
        PostTask.postTask(
                TaskTraits.USER_BLOCKING_MAY_BLOCK,
                () -> {
                    List<Integer> fds = new ArrayList<>();
                    List<String> names = new ArrayList<>();
                    List<String> mimes = new ArrayList<>();
                    List<Long> sizes = new ArrayList<>();
                    for (Uri uri : uris) {
                        // Opened now, as the permission ends with this activity.
                        try {
                            String name = null;
                            try (Cursor cursor =
                                    getContentResolver()
                                            .query(
                                                    uri,
                                                    new String[] {OpenableColumns.DISPLAY_NAME},
                                                    null,
                                                    null,
                                                    null)) {
                                if (cursor != null && cursor.moveToFirst()) {
                                    name = cursor.getString(0);
                                }
                            }
                            String mime = getContentResolver().getType(uri);
                            ParcelFileDescriptor file =
                                    getContentResolver().openFileDescriptor(uri, "r");
                            if (file == null) continue;
                            sizes.add(file.getStatSize());
                            fds.add(file.detachFd());
                            names.add(TextUtils.isEmpty(name) ? "file" : name);
                            mimes.add(mime == null ? "" : mime);
                        } catch (Exception e) {
                            Log.w(TAG, "Can't open a shared file", e);
                        }
                    }
                    PostTask.postTask(
                            TaskTraits.UI_DEFAULT,
                            () -> {
                                PalmSendBridgeJni.get()
                                        .sendFiles(
                                                peer,
                                                fds.stream().mapToInt(i -> i).toArray(),
                                                names.toArray(new String[0]),
                                                mimes.toArray(new String[0]),
                                                sizes.stream().mapToLong(l -> l).toArray());
                                finish();
                            });
                });
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) maybeSendClipboard();
    }

    private void maybeSendClipboard() {
        // The clipboard can only be read with focus.
        if (!mNativeReady || !mClipboardPending || !hasWindowFocus()) return;
        mClipboardPending = false;
        String text = PalmSendBridge.readClipboard();
        if (text == null) {
            Toast.makeText(this, PalmSendBridgeJni.get().getShareStrings()[2], Toast.LENGTH_SHORT)
                    .show();
            finish();
            return;
        }
        Sender sender =
                peer -> {
                    PalmSendBridgeJni.get().sendText(peer, text);
                    finish();
                };
        String[] targets = PalmSendBridgeJni.get().getTargets();
        if (targets.length == 2) {
            sender.sendTo(targets[0]);
        } else {
            chooseDevice(sender);
        }
    }

    private void chooseDevice(Sender sender) {
        String[] strings = PalmSendBridgeJni.get().getShareStrings();
        if (PalmSendBridgeJni.get().getTargets().length == 0) {
            Toast.makeText(this, strings[1], Toast.LENGTH_LONG).show();
            startActivity(PalmSendBridge.createOpenIntent(PalmSendBridge.PAGE_URL));
            finish();
            return;
        }
        PalmSendBridgeJni.get().refresh();
        List<String> ids = new ArrayList<>();
        ArrayAdapter<String> adapter =
                new ArrayAdapter<>(this, android.R.layout.simple_list_item_1) {
                    @Override
                    public View getView(int position, @Nullable View view, ViewGroup parent) {
                        TextView item = (TextView) super.getView(position, view, parent);
                        item.setTextAppearance(R.style.TextAppearance_TextLarge_Primary);
                        // Lines the names up with the dialog's title.
                        int side = Math.round(24 * getResources().getDisplayMetrics().density);
                        item.setPaddingRelative(side, 0, side, 0);
                        return item;
                    }
                };
        updateDevices(ids, adapter);
        mDialog =
                new AlertDialog.Builder(this, R.style.ThemeOverlay_BrowserUI_AlertDialog)
                        .setTitle(strings[0])
                        .setAdapter(
                                adapter,
                                (dialog, which) -> {
                                    mDialog = null;
                                    sender.sendTo(ids.get(which));
                                })
                        .setNegativeButton(
                                android.R.string.cancel, (dialog, which) -> dialog.cancel())
                        .setOnCancelListener(dialog -> finish())
                        .create();
        mDialog.show();
    }

    private void updateDevices(List<String> ids, ArrayAdapter<String> adapter) {
        String[] targets = PalmSendBridgeJni.get().getTargets();
        List<String> labels = new ArrayList<>();
        List<String> newIds = new ArrayList<>();
        // The order is kept once shown, so that nothing moves under the user's finger.
        for (String id : ids) {
            for (int i = 0; i < targets.length; i += 2) {
                if (targets[i].equals(id)) {
                    newIds.add(id);
                    labels.add(targets[i + 1]);
                }
            }
        }
        for (int i = 0; i < targets.length; i += 2) {
            if (!newIds.contains(targets[i])) {
                newIds.add(targets[i]);
                labels.add(targets[i + 1]);
            }
        }
        ids.clear();
        ids.addAll(newIds);
        adapter.clear();
        adapter.addAll(labels);
        mHandler.postDelayed(
                () -> {
                    if (mDialog != null) updateDevices(ids, adapter);
                },
                REFRESH_MS);
    }

    @Override
    protected void onDestroy() {
        mHandler.removeCallbacksAndMessages(null);
        if (mDialog != null) {
            mDialog.dismiss();
            mDialog = null;
        }
        super.onDestroy();
    }
}
