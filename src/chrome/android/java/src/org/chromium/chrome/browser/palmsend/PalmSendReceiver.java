// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

package org.chromium.chrome.browser.palmsend;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

import org.chromium.build.annotations.NullMarked;
import org.chromium.chrome.browser.init.ChromeBrowserInitializer;

/** Handles the buttons of PalmSend's notifications. Not exported. */
@NullMarked
public class PalmSendReceiver extends BroadcastReceiver {
    static final String ACTION_ACCEPT = "org.palmoland.palmium.palmsend.ACCEPT";
    static final String ACTION_REJECT = "org.palmoland.palmium.palmsend.REJECT";
    static final String ACTION_TURN_OFF = "org.palmoland.palmium.palmsend.TURN_OFF";
    static final String EXTRA_ID = "id";

    @Override
    public void onReceive(Context context, Intent intent) {
        String action = intent.getAction();
        int id = intent.getIntExtra(EXTRA_ID, 0);
        if (action == null) return;
        ChromeBrowserInitializer initializer = ChromeBrowserInitializer.getInstance();
        if (!initializer.isFullBrowserInitialized()) {
            // The request died with the process that received it.
            if (id != 0) PalmSendBridge.hideRequest(id);
            if (!action.equals(ACTION_TURN_OFF)) return;
            initializer.handleSynchronousStartup();
        }
        PalmSendBridge.start();
        if (action.equals(ACTION_TURN_OFF)) {
            PalmSendBridgeJni.get().turnOffBackground();
        } else {
            PalmSendBridge.hideRequest(id);
            PalmSendBridgeJni.get().answerRequest(id, action.equals(ACTION_ACCEPT));
        }
    }
}
