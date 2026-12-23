// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

package org.chromium.chrome.browser.palmsend;

import android.Manifest;
import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.ParcelFileDescriptor;
import android.os.PersistableBundle;
import android.os.PowerManager;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import android.provider.MediaStore;
import android.provider.Settings;
import android.text.TextUtils;

import org.jni_zero.CalledByNative;
import org.jni_zero.JNINamespace;
import org.jni_zero.JniType;
import org.jni_zero.NativeMethods;

import org.chromium.base.ActivityState;
import org.chromium.base.ApplicationState;
import org.chromium.base.ApplicationStatus;
import org.chromium.base.ContextUtils;
import org.chromium.base.Log;
import org.chromium.build.annotations.NullMarked;
import org.chromium.build.annotations.Nullable;
import org.chromium.chrome.R;
import org.chromium.chrome.browser.IntentHandler;
import org.chromium.chrome.browser.app.ChromeActivity;
import org.chromium.chrome.browser.tab.Tab;
import org.chromium.chrome.browser.tab.TabLaunchType;
import org.chromium.chrome.browser.tab.TabSelectionType;
import org.chromium.chrome.browser.tabmodel.TabCreator;
import org.chromium.chrome.browser.tabmodel.TabModel;
import org.chromium.chrome.browser.tabmodel.TabModelSelector;
import org.chromium.components.browser_ui.styles.SemanticColorUtils;
import org.chromium.content_public.browser.LoadUrlParams;

import java.util.ArrayList;
import java.util.List;

/** The Android side of PalmSend; see //chrome/browser/palmsend. */
@JNINamespace("palmsend")
@NullMarked
public class PalmSendBridge {
    private static final String TAG = "PalmSend";
    static final String PAGE_URL = "chrome://palmsend/";

    private static final String CHANNEL_REQUESTS = "palmsend_requests";
    static final String CHANNEL_SERVICE = "palmsend_service";
    private static final String NOTIFICATION_TAG = "palmsend";
    private static final int INFO_NOTIFICATION_ID = 0;

    private static final int PERMISSION_REQUEST_CODE = 0x5053;
    // ACCESS_LOCAL_NETWORK is enforced from this version on.
    private static final int LOCAL_NETWORK_SDK = 37;
    private static final String LOCAL_NETWORK_PERMISSION =
            "android.permission.ACCESS_LOCAL_NETWORK";

    private static boolean sStarted;
    private static boolean sAskedForPermissions;
    private static long sLastClipTime;
    private static @Nullable String sLastClip;
    private static WifiManager.@Nullable MulticastLock sMulticastLock;
    private static PowerManager.@Nullable WakeLock sWakeLock;

    private PalmSendBridge() {}

    /** Called once native is ready. */
    public static void start() {
        if (sStarted) return;
        sStarted = true;
        PalmSendBridgeJni.get().start(isForeground());
        ApplicationStatus.registerApplicationStateListener(
                state -> PalmSendBridgeJni.get().setForeground(isForeground()));
        // Android only lets the focused app read the clipboard.
        ApplicationStatus.registerWindowFocusChangedListener(
                (activity, hasFocus) -> {
                    if (hasFocus) checkClipboard();
                });
        getClipboard().addPrimaryClipChangedListener(PalmSendBridge::checkClipboard);
        checkClipboard();
    }

    static boolean isForeground() {
        int state = ApplicationStatus.getStateForApplication();
        return state == ApplicationState.HAS_RUNNING_ACTIVITIES
                || state == ApplicationState.HAS_PAUSED_ACTIVITIES;
    }

    /** Opens PalmSend from the app menu, offering to send the current page. */
    public static void openFromMenu(
            @Nullable Tab currentTab, TabModelSelector selector, TabCreator creator) {
        if (currentTab != null) {
            PalmSendBridgeJni.get()
                    .setSourcePage(currentTab.getUrl().getSpec(), currentTab.getTitle());
        }
        TabModel model = selector.getModel(/* incognito= */ false);
        for (int i = 0; i < model.getCount(); i++) {
            Tab tab = model.getTabAt(i);
            if (tab != null && tab.getUrl().getSpec().startsWith(PAGE_URL)) {
                selector.selectModel(/* incognito= */ false);
                model.setIndex(i, TabSelectionType.FROM_USER);
                return;
            }
        }
        creator.createNewTab(new LoadUrlParams(PAGE_URL), TabLaunchType.FROM_CHROME_UI, null);
    }

    static Intent createOpenIntent(String url) {
        return createOpenIntent(url, /* incognito= */ false);
    }

    private static Intent createOpenIntent(String url, boolean incognito) {
        Context context = ContextUtils.getApplicationContext();
        Intent intent = IntentHandler.createTrustedOpenNewTabIntent(context, incognito);
        intent.setData(Uri.parse(url));
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        return intent;
    }

    // Clipboard -----------------------------------------------------------------------------------

    private static ClipboardManager getClipboard() {
        return (ClipboardManager)
                ContextUtils.getApplicationContext().getSystemService(Context.CLIPBOARD_SERVICE);
    }

    private static void checkClipboard() {
        if (!PalmSendBridgeJni.get().isLiveClipboardOn()) return;
        try {
            // The description can be checked without the system telling the user that the clipboard
            // was read.
            ClipDescription description = getClipboard().getPrimaryClipDescription();
            if (description == null || description.getTimestamp() == sLastClipTime) return;
            sLastClipTime = description.getTimestamp();
            PersistableBundle extras = description.getExtras();
            // Passwords stay on this device.
            if (extras != null && extras.getBoolean("android.content.extra.IS_SENSITIVE")) return;
            if (!description.hasMimeType("text/*")) return;
            String text = readClipboard();
            if (text == null || text.equals(sLastClip)) return;
            sLastClip = text;
            PalmSendBridgeJni.get().onClipboardText(text);
        } catch (RuntimeException e) {
            Log.w(TAG, "Can't read the clipboard", e);
        }
    }

    static @Nullable String readClipboard() {
        ClipData clip = getClipboard().getPrimaryClip();
        if (clip == null || clip.getItemCount() == 0) return null;
        CharSequence text = clip.getItemAt(0).getText();
        return TextUtils.isEmpty(text) ? null : text.toString();
    }

    // Files ---------------------------------------------------------------------------------------

    /** Creates a file in {@code directory} (a document tree), or in Downloads if it is empty. */
    @CalledByNative
    private static @JniType("std::string") String createFile(
            @JniType("std::string") String directory,
            @JniType("std::string") String name,
            @JniType("std::string") String mime) {
        ContentResolver resolver = ContextUtils.getApplicationContext().getContentResolver();
        String type = mime.isEmpty() ? "application/octet-stream" : mime;
        try {
            Uri uri;
            if (directory.isEmpty()) {
                ContentValues values = new ContentValues();
                values.put(MediaStore.MediaColumns.DISPLAY_NAME, name);
                values.put(MediaStore.MediaColumns.MIME_TYPE, type);
                values.put(MediaStore.MediaColumns.IS_PENDING, 1);
                uri = resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values);
            } else {
                Uri tree = Uri.parse(directory);
                uri =
                        DocumentsContract.createDocument(
                                resolver,
                                DocumentsContract.buildDocumentUriUsingTree(
                                        tree, DocumentsContract.getTreeDocumentId(tree)),
                                type,
                                name);
            }
            return uri == null ? "" : uri.toString();
        } catch (Exception e) {
            // The folder may be gone, or its provider may throw anything.
            Log.w(TAG, "Can't create a file", e);
            return "";
        }
    }

    @CalledByNative
    private static int openFile(@JniType("std::string") String uri) {
        try {
            ParcelFileDescriptor file =
                    ContextUtils.getApplicationContext()
                            .getContentResolver()
                            .openFileDescriptor(Uri.parse(uri), "w");
            return file == null ? -1 : file.detachFd();
        } catch (Exception e) {
            Log.w(TAG, "Can't write the file", e);
            return -1;
        }
    }

    @CalledByNative
    private static boolean finishFile(@JniType("std::string") String uri) {
        try {
            if (isInDownloads(uri)) {
                ContentValues values = new ContentValues();
                values.put(MediaStore.MediaColumns.IS_PENDING, 0);
                ContextUtils.getApplicationContext()
                        .getContentResolver()
                        .update(Uri.parse(uri), values, null, null);
            }
            return true;
        } catch (Exception e) {
            Log.w(TAG, "Can't publish the file", e);
            return false;
        }
    }

    @CalledByNative
    private static void deleteFile(@JniType("std::string") String uri) {
        ContentResolver resolver = ContextUtils.getApplicationContext().getContentResolver();
        try {
            if (isInDownloads(uri)) {
                resolver.delete(Uri.parse(uri), null, null);
            } else {
                DocumentsContract.deleteDocument(resolver, Uri.parse(uri));
            }
        } catch (Exception e) {
            Log.w(TAG, "Can't delete the file", e);
        }
    }

    private static boolean isInDownloads(String uri) {
        return MediaStore.AUTHORITY.equals(Uri.parse(uri).getAuthority());
    }

    // Used by native ------------------------------------------------------------------------------

    @CalledByNative
    private static @JniType("std::string") String getDeviceName() {
        String name =
                Settings.Global.getString(
                        ContextUtils.getApplicationContext().getContentResolver(),
                        Settings.Global.DEVICE_NAME);
        return TextUtils.isEmpty(name) ? Build.MODEL : name;
    }

    /** Whether the system would let us open a tab, rather than silently ignoring it. */
    @CalledByNative
    private static boolean canOpenUrl() {
        return isForeground();
    }

    @CalledByNative
    private static void openUrl(@JniType("std::string") String url, boolean incognito) {
        startActivity(createOpenIntent(url, incognito));
    }

    /** The browser's background, text and accent colors, or nothing if no window is open. */
    @CalledByNative
    private static @JniType("std::vector<int32_t>") int[] getThemeColors() {
        Activity activity = ApplicationStatus.getLastTrackedFocusedActivity();
        if (!(activity instanceof ChromeActivity)) return new int[0];
        return new int[] {
            SemanticColorUtils.getDefaultBgColor(activity),
            SemanticColorUtils.getDefaultTextColor(activity),
            SemanticColorUtils.getColorPrimary(activity),
        };
    }

    @CalledByNative
    private static void viewFile(
            @JniType("std::string") String uri, @JniType("std::string") String mime) {
        Intent intent = new Intent(Intent.ACTION_VIEW);
        intent.setDataAndType(Uri.parse(uri), mime.isEmpty() ? "*/*" : mime);
        intent.addFlags(
                Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_GRANT_READ_URI_PERMISSION);
        startActivity(Intent.createChooser(intent, null).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    private static void startActivity(Intent intent) {
        try {
            ContextUtils.getApplicationContext().startActivity(intent);
        } catch (RuntimeException e) {
            Log.w(TAG, "Can't start the activity", e);
        }
    }

    @CalledByNative
    private static void requestPermissions() {
        Activity activity = ApplicationStatus.getLastTrackedFocusedActivity();
        if (sAskedForPermissions
                || activity == null
                || ApplicationStatus.getStateForActivity(activity) != ActivityState.RESUMED) {
            return;
        }
        List<String> permissions = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= LOCAL_NETWORK_SDK) permissions.add(LOCAL_NETWORK_PERMISSION);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            permissions.add(Manifest.permission.POST_NOTIFICATIONS);
        }
        permissions.removeIf(
                p -> activity.checkSelfPermission(p) == PackageManager.PERMISSION_GRANTED);
        if (permissions.isEmpty()) return;
        // Once per run is enough; the system also stops asking after two refusals.
        sAskedForPermissions = true;
        activity.requestPermissions(permissions.toArray(new String[0]), PERMISSION_REQUEST_CODE);
    }

    // Notifications -------------------------------------------------------------------------------

    static NotificationManager getNotificationManager() {
        return (NotificationManager)
                ContextUtils.getApplicationContext().getSystemService(Context.NOTIFICATION_SERVICE);
    }

    static Notification.Builder createNotification(String channel, String name, int importance) {
        getNotificationManager()
                .createNotificationChannel(new NotificationChannel(channel, name, importance));
        return new Notification.Builder(ContextUtils.getApplicationContext(), channel)
                .setSmallIcon(R.drawable.ic_palmsend_24dp)
                .setContentIntent(activityIntent(createPageIntent(), 0));
    }

    private static Intent createPageIntent() {
        return new Intent(ContextUtils.getApplicationContext(), PalmSendActivity.class)
                .setAction(PalmSendActivity.ACTION_OPEN_PAGE);
    }

    static PendingIntent activityIntent(Intent intent, int code) {
        return PendingIntent.getActivity(
                ContextUtils.getApplicationContext(),
                code,
                intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    static Notification.Action broadcastAction(String label, String action, int id) {
        Intent intent =
                new Intent(ContextUtils.getApplicationContext(), PalmSendReceiver.class)
                        .setAction(action)
                        .putExtra(PalmSendReceiver.EXTRA_ID, id);
        PendingIntent pending =
                PendingIntent.getBroadcast(
                        ContextUtils.getApplicationContext(),
                        id,
                        intent,
                        PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Action.Builder(null, label, pending).build();
    }

    @CalledByNative
    private static void showRequest(
            int id,
            @JniType("std::u16string") String title,
            @JniType("std::u16string") String body,
            @JniType("std::string") String link,
            @JniType("std::u16string") String accept,
            @JniType("std::u16string") String reject,
            @JniType("std::u16string") String channelName) {
        Notification.Builder builder =
                createNotification(
                                CHANNEL_REQUESTS, channelName, NotificationManager.IMPORTANCE_HIGH)
                        .setContentTitle(title)
                        .setContentText(body)
                        .setStyle(new Notification.BigTextStyle().bigText(body))
                        .setVisibility(Notification.VISIBILITY_PRIVATE)
                        .setAutoCancel(true);
        if (link.isEmpty()) {
            builder.addAction(broadcastAction(accept, PalmSendReceiver.ACTION_ACCEPT, id));
            builder.addAction(broadcastAction(reject, PalmSendReceiver.ACTION_REJECT, id));
        } else {
            // Straight to an activity: Android blocks opening one from a receiver.
            Intent intent =
                    new Intent(ContextUtils.getApplicationContext(), PalmSendActivity.class)
                            .setAction(PalmSendActivity.ACTION_OPEN_LINK)
                            .putExtra(PalmSendActivity.EXTRA_LINK, link)
                            .putExtra(PalmSendReceiver.EXTRA_ID, id);
            PendingIntent pending = activityIntent(intent, id);
            builder.setContentIntent(pending);
            builder.addAction(new Notification.Action.Builder(null, accept, pending).build());
        }
        getNotificationManager().notify(NOTIFICATION_TAG, id, builder.build());
    }

    @CalledByNative
    static void hideRequest(int id) {
        getNotificationManager().cancel(NOTIFICATION_TAG, id);
    }

    @CalledByNative
    private static void showInfo(
            @JniType("std::u16string") String title,
            @JniType("std::u16string") String body,
            @JniType("std::u16string") String channelName) {
        getNotificationManager()
                .notify(
                        NOTIFICATION_TAG,
                        INFO_NOTIFICATION_ID,
                        createNotification(
                                        CHANNEL_REQUESTS,
                                        channelName,
                                        NotificationManager.IMPORTANCE_HIGH)
                                .setContentTitle(title)
                                .setContentText(body)
                                .setVisibility(Notification.VISIBILITY_PRIVATE)
                                .setOnlyAlertOnce(true)
                                .setTimeoutAfter(60_000)
                                .setAutoCancel(true)
                                .build());
    }

    // Background ----------------------------------------------------------------------------------

    @CalledByNative
    private static void updateStatus(
            boolean running,
            boolean background,
            boolean transferring,
            int progress,
            @JniType("std::u16string") String title,
            @JniType("std::u16string") String body,
            @JniType("std::u16string") String sendClipboard,
            @JniType("std::u16string") String turnOff,
            @JniType("std::u16string") String channelName) {
        Context context = ContextUtils.getApplicationContext();
        if (sMulticastLock == null) {
            WifiManager wifi = (WifiManager) context.getSystemService(Context.WIFI_SERVICE);
            if (wifi != null) {
                sMulticastLock = wifi.createMulticastLock("PalmSend");
                sMulticastLock.setReferenceCounted(false);
            }
        }
        if (sMulticastLock != null && sMulticastLock.isHeld() != running) {
            if (running) {
                sMulticastLock.acquire();
            } else {
                sMulticastLock.release();
            }
        }
        if (sWakeLock == null) {
            PowerManager power = (PowerManager) context.getSystemService(Context.POWER_SERVICE);
            sWakeLock = power.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "Palmium:PalmSend");
            sWakeLock.setReferenceCounted(false);
        }
        if (transferring) {
            // Extended with every progress update, so it can't be left behind.
            sWakeLock.acquire(60_000);
        } else if (sWakeLock.isHeld()) {
            sWakeLock.release();
        }

        PalmSendForegroundService.update(
                running && (background || transferring),
                transferring,
                progress,
                title,
                body,
                sendClipboard,
                turnOff,
                channelName);
    }

    static long now() {
        return SystemClock.elapsedRealtime();
    }

    @NativeMethods
    interface Natives {
        void start(boolean foreground);

        void setForeground(boolean foreground);

        void setSourcePage(
                @JniType("std::string") String url, @JniType("std::u16string") String title);

        boolean isLiveClipboardOn();

        void onClipboardText(@JniType("std::u16string") String text);

        void answerRequest(int id, boolean accept);

        void turnOffBackground();

        /** Id and label of every paired device, one after another. */
        @JniType("std::vector<std::u16string>")
        String[] getTargets();

        /** The titles and messages of the share dialog. */
        @JniType("std::vector<std::u16string>")
        String[] getShareStrings();

        void refresh();

        void sendLink(
                @JniType("std::string") String peer,
                @JniType("std::string") String url,
                @JniType("std::u16string") String title);

        void sendText(
                @JniType("std::string") String peer, @JniType("std::u16string") String text);

        void sendFiles(
                @JniType("std::string") String peer,
                @JniType("std::vector<int32_t>") int[] fds,
                @JniType("std::vector<std::string>") String[] names,
                @JniType("std::vector<std::string>") String[] mimes,
                @JniType("std::vector<int64_t>") long[] sizes);
    }
}
