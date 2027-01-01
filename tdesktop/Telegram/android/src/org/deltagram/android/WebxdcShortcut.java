package org.deltagram.android;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.BitmapFactory;
import android.graphics.drawable.Icon;
import android.net.Uri;
import java.util.ArrayDeque;
import java.util.UUID;

final class WebxdcShortcut {
    private static final String ACTION = "org.deltagram.android.OPEN_WEBXDC_SHORTCUT";
    private static final String SCHEME = "deltagram-webxdc";
    private static final ArrayDeque<int[]> pending = new ArrayDeque<>();

    static boolean pin(Context context, int account, int message, String name, String iconPath) {
        ShortcutManager manager = context.getSystemService(ShortcutManager.class);
        if (manager == null || !manager.isRequestPinShortcutSupported()) return false;
        String id = "webxdc-" + account + "-" + message;
        SharedPreferences store = context.getSharedPreferences("webxdc-shortcuts", Context.MODE_PRIVATE);
        String token = store.getString(id, null);
        if (token == null) {
            token = UUID.randomUUID().toString();
            if (!store.edit().putString(id, token)
                    .putString(token, account + ":" + message).commit()) return false;
        }
        Intent launch = new Intent(context, DeltagramActivity.class)
                .setAction(ACTION)
                .setData(Uri.fromParts(SCHEME, token, null));
        ShortcutInfo.Builder shortcut = new ShortcutInfo.Builder(context, id)
                .setActivity(new ComponentName(context, DeltagramActivity.class))
                .setShortLabel(name)
                .setIntent(launch);
        var bitmap = iconPath.isEmpty() ? null : BitmapFactory.decodeFile(iconPath);
        if (bitmap != null) {
            shortcut.setIcon(Icon.createWithBitmap(bitmap));
        } else if (context.getApplicationInfo().icon != 0) {
            shortcut.setIcon(Icon.createWithResource(context, context.getApplicationInfo().icon));
        }
        try {
            return manager.requestPinShortcut(shortcut.build(), null);
        } catch (RuntimeException error) {
            return false;
        }
    }

    static synchronized void receive(Context context, Intent intent) {
        if (intent == null || !ACTION.equals(intent.getAction())) return;
        Uri uri = intent.getData();
        if (uri == null || !SCHEME.equals(uri.getScheme())) return;
        String token = uri.getSchemeSpecificPart();
        if (token == null || token.length() != 36) return;
        String saved = context.getSharedPreferences("webxdc-shortcuts", Context.MODE_PRIVATE)
                .getString(token, "");
        String[] parts = saved.split(":", -1);
        if (parts.length != 2) return;
        try {
            int account = Integer.parseInt(parts[0]);
            int message = Integer.parseInt(parts[1]);
            if (account <= 0 || message <= 0) return;
            if (pending.size() == 16) pending.removeFirst();
            pending.addLast(new int[]{account, message});
        } catch (NumberFormatException ignored) {
        }
    }

    static synchronized int[] next() {
        int[] target = pending.pollFirst();
        return target == null ? new int[0] : target;
    }
}
