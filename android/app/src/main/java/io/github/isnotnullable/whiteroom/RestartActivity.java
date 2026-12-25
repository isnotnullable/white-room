// SPDX-License-Identifier: MIT
package io.github.isnotnullable.whiteroom;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;

/** Runs in a process of its own: ends the app's process and starts the app again. */
public final class RestartActivity extends Activity {
    static final String OLD = "old";

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        int old = getIntent().getIntExtra(OLD, 0);
        if (old > 0) Process.killProcess(old);
        startActivity(new Intent(this, WhiteRoomActivity.class).setAction(Intent.ACTION_MAIN)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
        finish();
        Runtime.getRuntime().exit(0);
    }
}
