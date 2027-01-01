package org.deltagram.android;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowManager;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;
import java.util.HashMap;
import java.util.UUID;
import org.qtproject.qt.android.DeltagramChatHost;

public final class ChatActivity extends Activity {
    private static final String TOKEN = "org.deltagram.android.chat.token";
    private static final String PROCESS = "org.deltagram.android.chat.process";
    private static final String process = UUID.randomUUID().toString();
    private static final Handler ui = new Handler(Looper.getMainLooper());
    private static final HashMap<Long, View> pending = new HashMap<>();
    private static final HashMap<Long, ChatActivity> active = new HashMap<>();

    private DeltagramChatHost host;
    private long token;
    private boolean closedFromQt;

    public static boolean openWindow(Activity parent, long token, View view) {
        if (!(parent instanceof DeltagramActivity) || view == null) return false;
        return ui.post(() -> {
            pending.put(token, view);
            try {
                parent.startActivity(new Intent(parent, ChatActivity.class)
                        .putExtra(TOKEN, token)
                        .putExtra(PROCESS, process)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_DOCUMENT | Intent.FLAG_ACTIVITY_MULTIPLE_TASK));
            } catch (RuntimeException error) {
                pending.remove(token);
                windowClosed(token, false);
            }
        });
    }

    public static void showWindow(long token) {
        ui.post(() -> {
            var activity = active.get(token);
            if (activity == null || activity.hasWindowFocus() || activity.isFinishing()) return;
            var manager = activity.getSystemService(ActivityManager.class);
            if (manager == null) return;
            try {
                for (var task : manager.getAppTasks()) {
                    @SuppressWarnings("deprecation")
                    var info = task.getTaskInfo();
                    int id = Build.VERSION.SDK_INT >= 29 ? info.taskId : info.id;
                    if (id == activity.getTaskId()) {
                        task.moveToFront();
                        break;
                    }
                }
            } catch (RuntimeException ignored) {
            }
        });
    }

    public static void closeWindow(long token) {
        ui.post(() -> {
            pending.remove(token);
            var activity = active.get(token);
            if (activity != null) {
                activity.closedFromQt = true;
                activity.finishAndRemoveTask();
            }
        });
    }

    public static void updateSecureFlags(boolean secure) {
        ui.post(() -> {
            for (var activity : active.values()) activity.setSecure(secure);
        });
    }

    static boolean startDocumentPicker(Intent intent, int requestCode, Bundle options) {
        if (Looper.myLooper() != Looper.getMainLooper() || requestCode < 0 || intent == null) return false;
        String action = intent.getAction();
        if (!Intent.ACTION_OPEN_DOCUMENT.equals(action) && !Intent.ACTION_GET_CONTENT.equals(action)
                && !Intent.ACTION_CREATE_DOCUMENT.equals(action) && !Intent.ACTION_OPEN_DOCUMENT_TREE.equals(action)) {
            return false;
        }
        for (var activity : active.values()) {
            if (activity.hasWindowFocus() && !activity.isFinishing()) {
                activity.startActivityForResult(intent, requestCode, options);
                return true;
            }
        }
        return false;
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        long requested = getIntent().getLongExtra(TOKEN, 0);
        View view = process.equals(getIntent().getStringExtra(PROCESS)) ? pending.remove(requested) : null;
        if (view == null) {
            finishAndRemoveTask();
            return;
        }
        host = DeltagramChatHost.create(this, requested, view);
        if (host == null) {
            windowClosed(requested, false);
            finishAndRemoveTask();
            return;
        }
        token = requested;
        active.put(token, this);
        if (view.getContext() instanceof Activity parent) {
            setSecure((parent.getWindow().getAttributes().flags & WindowManager.LayoutParams.FLAG_SECURE) != 0);
        }
        host.addOnLayoutChangeListener((v, l, t, r, b, oldL, oldT, oldR, oldB) -> {
            int width = r - l;
            int height = b - t;
            if (width > 0 && height > 0 && (width != oldR - oldL || height != oldB - oldT)) {
                windowSizeChanged(token, width, height);
            }
        });
        setContentView(host);
        var insets = WindowCompat.getInsetsController(getWindow(), host);
        insets.setSystemBarsBehavior(WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        insets.hide(WindowInsetsCompat.Type.statusBars());
    }

    private void setSecure(boolean secure) {
        if (secure) getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_SECURE);
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (host != null) host.stateChanged(true, false);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (host != null) host.stateChanged(true, true);
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (host != null) host.stateChanged(true, false);
    }

    @Override
    protected void onStop() {
        super.onStop();
        if (host != null) host.stateChanged(false, false);
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (host != null) host.focusChanged(focused);
    }

    @Override
    public boolean onKeyDown(int code, KeyEvent event) {
        return (code != KeyEvent.KEYCODE_BACK && host != null && host.handleKey(code, event))
                || super.onKeyDown(code, event);
    }

    @Override
    public boolean onKeyUp(int code, KeyEvent event) {
        return (code != KeyEvent.KEYCODE_BACK && host != null && host.handleKey(code, event))
                || super.onKeyUp(code, event);
    }

    @Override
    public void onBackPressed() {
        if (token != 0) windowClosed(token, true);
        else finishAndRemoveTask();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        DeltagramChatHost.deliverActivityResult(requestCode, resultCode, data);
    }

    @Override
    protected void onDestroy() {
        if (host != null) host.release();
        if (token != 0) {
            active.remove(token);
            if (!closedFromQt) windowClosed(token, false);
        }
        super.onDestroy();
    }

    private static native void windowSizeChanged(long token, int width, int height);
    private static native void windowClosed(long token, boolean fromBack);
}
