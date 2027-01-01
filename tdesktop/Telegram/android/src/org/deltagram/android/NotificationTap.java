package org.deltagram.android;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import java.util.ArrayDeque;

public final class NotificationTap extends Activity {
    static final String TARGET = "org.deltagram.android.notification_target";
    private static final ArrayDeque<long[]> opened = new ArrayDeque<>();

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        long[] target = getIntent().getLongArrayExtra(TARGET);
        if (state == null && target != null && target.length == 6) {
            synchronized (opened) {
                if (opened.size() == 32) opened.removeFirst();
                opened.addLast(target);
            }
            startActivity(new Intent(this, DeltagramActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP));
        }
        finish();
    }

    static long[] nextTarget() {
        synchronized (opened) {
            return opened.pollFirst();
        }
    }
}
