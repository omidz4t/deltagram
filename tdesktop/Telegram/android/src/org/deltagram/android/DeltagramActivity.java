package org.deltagram.android;

import android.Manifest;
import android.app.KeyguardManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.hardware.biometrics.BiometricManager;
import android.hardware.biometrics.BiometricPrompt;
import android.provider.OpenableColumns;
import androidx.core.content.FileProvider;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;
import java.io.File;
import java.util.ArrayDeque;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.CancellationSignal;
import java.util.UUID;
import org.qtproject.qt.android.DeltagramChatHost;
import org.qtproject.qt.android.bindings.QtActivity;

public final class DeltagramActivity extends QtActivity {
    private static final String CHANNEL = "deltagram.messages";
    private static final String NOTIFICATION_TAG = "deltagram.message." + UUID.randomUUID();
    private static final ArrayDeque<String> links = new ArrayDeque<>();
    private boolean requestedNotifications;
    private CancellationSignal unlockSignal;

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        if (state == null) {
            handleLink(getIntent());
            WebxdcShortcut.receive(this, getIntent());
        }
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (!focused) return;
        DeltagramChatHost.primaryFocused();
        var decor = getWindow().getDecorView();
        // Qt updates the system bars when its window receives focus.
        decor.post(() -> {
            if (!hasWindowFocus()) return;
            var insets = WindowCompat.getInsetsController(getWindow(), decor);
            insets.setSystemBarsBehavior(
                    WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            insets.hide(WindowInsetsCompat.Type.statusBars());
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        DeltagramChatHost.primaryForeground(true, true);
    }

    @Override
    protected void onPause() {
        super.onPause();
        DeltagramChatHost.primaryForeground(true, false);
    }

    @Override
    protected void onStop() {
        super.onStop();
        DeltagramChatHost.primaryForeground(false, false);
    }

    @Override
    public void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleLink(intent);
        WebxdcShortcut.receive(this, intent);
    }

    @Override
    public void startActivityForResult(Intent intent, int requestCode, Bundle options) {
        if (!ChatActivity.startDocumentPicker(intent, requestCode, options)) {
            super.startActivityForResult(intent, requestCode, options);
        }
    }

    private static synchronized void handleLink(Intent intent) {
        if (intent == null || !Intent.ACTION_VIEW.equals(intent.getAction())) return;
        Uri uri = intent.getData();
        if (uri == null) return;
        String link = uri.toString();
        String scheme = uri.getScheme();
        if (link.length() > 8192 || !("tg".equals(scheme) || "ton".equals(scheme)
                || "tonsite".equals(scheme))) return;
        if (links.size() == 16) links.removeFirst();
        links.addLast(link);
    }

    public static synchronized String nextLink() {
        return links.pollFirst();
    }

    public static int[] nextWebxdcShortcut() {
        return WebxdcShortcut.next();
    }

    public boolean pinWebxdcShortcut(int account, int message, String name, String iconPath) {
        return WebxdcShortcut.pin(this, account, message, name, iconPath);
    }

    public boolean showMessageNotification(int id, String title, String body, long[] target) {
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED) {
            runOnUiThread(() -> {
                if (!requestedNotifications && hasWindowFocus()) {
                    requestedNotifications = true;
                    requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 29);
                }
            });
            return false;
        }
        NotificationManager manager = getSystemService(NotificationManager.class);
        if (manager == null || !manager.areNotificationsEnabled()) {
            return false;
        }
        manager.createNotificationChannel(new NotificationChannel(
                CHANNEL, getApplicationInfo().loadLabel(getPackageManager()),
                NotificationManager.IMPORTANCE_DEFAULT));
        Intent intent = new Intent(this, NotificationTap.class)
                .setData(Uri.parse("deltagram-notification:" + NOTIFICATION_TAG + ":" + id))
                .putExtra(NotificationTap.TARGET, target);
        PendingIntent open = PendingIntent.getActivity(this, id, intent,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification notification = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_notify_chat)
                .setContentTitle(title)
                .setContentText(body)
                .setStyle(new Notification.BigTextStyle().bigText(body))
                .setCategory(Notification.CATEGORY_MESSAGE)
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setContentIntent(open)
                .setAutoCancel(true)
                .build();
        manager.notify(NOTIFICATION_TAG, id, notification);
        return true;
    }


    public String documentName(String document) {
        Uri uri = Uri.parse(document);
        try (Cursor cursor = getContentResolver().query(uri,
                new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            return cursor != null && cursor.moveToFirst() ? cursor.getString(0) : "";
        } catch (RuntimeException error) {
            return "";
        }
    }

    public boolean openFileWith(String path) {
        try {
            Uri uri = path.startsWith("content:") ? Uri.parse(path)
                    : FileProvider.getUriForFile(this, getPackageName() + ".qtprovider",
                            new File(path));
            String type = getContentResolver().getType(uri);
            Intent view = new Intent(Intent.ACTION_VIEW)
                    .setDataAndType(uri, type == null ? "application/octet-stream" : type)
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivity(Intent.createChooser(view, null));
            return true;
        } catch (RuntimeException error) {
            return false;
        }
    }

    public boolean canConfirmDeviceUnlock() {
        KeyguardManager keyguard = getSystemService(KeyguardManager.class);
        return Build.VERSION.SDK_INT >= 30 && keyguard != null && keyguard.isDeviceSecure();
    }

    public boolean confirmDeviceUnlock(String message, long token) {
        if (unlockSignal != null || isFinishing() || !canConfirmDeviceUnlock()) return false;
        CancellationSignal signal = new CancellationSignal();
        unlockSignal = signal;
        try {
            BiometricPrompt prompt = new BiometricPrompt.Builder(this)
                    .setTitle(getApplicationInfo().loadLabel(getPackageManager()))
                    .setSubtitle(message)
                    .setAllowedAuthenticators(BiometricManager.Authenticators.DEVICE_CREDENTIAL)
                    .build();
            prompt.authenticate(signal, getMainExecutor(), new BiometricPrompt.AuthenticationCallback() {
                @Override
                public void onAuthenticationSucceeded(BiometricPrompt.AuthenticationResult result) {
                    finish(true);
                }

                @Override
                public void onAuthenticationError(int code, CharSequence error) {
                    finish(false);
                }

                private void finish(boolean confirmed) {
                    if (unlockSignal == signal) {
                        unlockSignal = null;
                        deviceUnlockResult(token, confirmed);
                    }
                }
            });
            return true;
        } catch (RuntimeException error) {
            unlockSignal = null;
            return false;
        }
    }

    @Override
    public void onDestroy() {
        if (unlockSignal != null) unlockSignal.cancel();
        super.onDestroy();
    }

    private static native void deviceUnlockResult(long token, boolean confirmed);

    public void cancelMessageNotification(int id) {
        NotificationManager manager = getSystemService(NotificationManager.class);
        if (manager != null) {
            manager.cancel(NOTIFICATION_TAG, id);
        }
    }
}
