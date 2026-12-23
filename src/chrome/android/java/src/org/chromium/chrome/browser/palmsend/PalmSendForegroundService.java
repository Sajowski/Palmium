// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

package org.chromium.chrome.browser.palmsend;

import android.app.Notification;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;

import org.chromium.base.ContextUtils;
import org.chromium.base.Log;
import org.chromium.build.annotations.NullMarked;
import org.chromium.build.annotations.Nullable;
import org.chromium.chrome.browser.init.ChromeBrowserInitializer;

/**
 * Keeps PalmSend working in the background, visibly: while files are being transferred, and all the
 * time if the user has asked for that.
 */
@NullMarked
public class PalmSendForegroundService extends Service {
    private static final String TAG = "PalmSend";
    private static final int NOTIFICATION_ID = 0x5053;
    private static final long UPDATE_INTERVAL_MS = 500;

    private static @Nullable PalmSendForegroundService sService;
    private static boolean sStarting;
    private static @Nullable Notification sNotification;
    private static @Nullable String sShown;
    private static long sLastUpdate;

    static void update(
            boolean wanted,
            boolean transferring,
            int progress,
            String title,
            String body,
            String sendClipboard,
            String turnOff,
            String channelName) {
        Context context = ContextUtils.getApplicationContext();
        if (!wanted) {
            sShown = null;
            sNotification = null;
            if (sService != null) sService.stop();
            return;
        }

        boolean started = sService != null || sStarting;
        String shown = transferring + "/" + progress + "/" + title + "/" + body;
        if (started && shown.equals(sShown)) return;
        if (started && transferring && PalmSendBridge.now() - sLastUpdate < UPDATE_INTERVAL_MS) {
            return;
        }
        sShown = shown;
        sLastUpdate = PalmSendBridge.now();

        Notification.Builder builder =
                PalmSendBridge.createNotification(
                                PalmSendBridge.CHANNEL_SERVICE,
                                channelName,
                                NotificationManager.IMPORTANCE_LOW)
                        .setContentTitle(title)
                        .setContentText(body)
                        .setOngoing(true)
                        .setShowWhen(false)
                        .setOnlyAlertOnce(true);
        if (transferring) {
            builder.setProgress(100, Math.max(progress, 0), progress < 0);
        } else {
            Intent send =
                    new Intent(context, PalmSendActivity.class)
                            .setAction(PalmSendActivity.ACTION_SEND_CLIPBOARD);
            builder.addAction(
                    new Notification.Action.Builder(
                                    null, sendClipboard, PalmSendBridge.activityIntent(send, 1))
                            .build());
            builder.addAction(
                    PalmSendBridge.broadcastAction(turnOff, PalmSendReceiver.ACTION_TURN_OFF, 0));
        }
        sNotification = builder.build();

        if (sService != null) {
            PalmSendBridge.getNotificationManager().notify(NOTIFICATION_ID, sNotification);
            return;
        }
        if (sStarting) return;
        try {
            context.startForegroundService(new Intent(context, PalmSendForegroundService.class));
            sStarting = true;
        } catch (IllegalStateException e) {
            // Not allowed from the background; tried again with the next change.
            Log.w(TAG, "Can't start the service", e);
            sShown = null;
        }
    }

    @Override
    public int onStartCommand(@Nullable Intent intent, int flags, int startId) {
        sStarting = false;
        sService = this;
        if (sNotification == null && intent == null) {
            // Restarted by the system after our process was killed.
            sStarting = true;
            ChromeBrowserInitializer.getInstance().handleSynchronousStartup();
            PalmSendBridge.start();
            sStarting = false;
        }
        Notification notification = sNotification;
        // Even if no longer wanted: the system insists once a start was requested.
        if (notification == null) {
            notification =
                    PalmSendBridge.createNotification(
                                    PalmSendBridge.CHANNEL_SERVICE,
                                    "PalmSend",
                                    NotificationManager.IMPORTANCE_LOW)
                            .setContentTitle("PalmSend")
                            .build();
        }
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                startForeground(
                        NOTIFICATION_ID,
                        notification,
                        ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE);
            } else {
                startForeground(NOTIFICATION_ID, notification);
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "Can't enter the foreground", e);
            stop();
            return START_NOT_STICKY;
        }
        // After a restart native decides within moments whether it still wants the service.
        if (sNotification == null && intent != null) {
            stop();
            return START_NOT_STICKY;
        }
        return START_STICKY;
    }

    private void stop() {
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
        if (sService == this) sService = null;
    }

    @Override
    public void onDestroy() {
        if (sService == this) sService = null;
        super.onDestroy();
    }

    @Override
    public @Nullable IBinder onBind(Intent intent) {
        return null;
    }
}
