package org.deltagram.android;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.text.BidiFormatter;
import android.view.ViewGroup;
import android.view.WindowManager;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;
import java.util.HashMap;
import java.util.Map;

public final class WebxdcActivity extends Activity {
    private static final String TOKEN = "org.deltagram.android.webxdc.window";
    private static final Map<Long, EmbeddedBrowser> pending = new HashMap<>();
    private EmbeddedBrowser browser;
    private WebxdcAccess access;
    private boolean resumed;

    static void open(Activity parent, long token, EmbeddedBrowser browser) {
        if (pending.putIfAbsent(token, browser) != null) return;
        try {
            parent.startActivity(new Intent(parent, WebxdcActivity.class)
                    .putExtra(TOKEN, token)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_DOCUMENT | Intent.FLAG_ACTIVITY_MULTIPLE_TASK));
        } catch (RuntimeException error) {
            pending.remove(token);
            browser.windowClosed();
        }
    }

    static void cancel(long token) {
        pending.remove(token);
    }

    static void showChat(Activity parent) {
        parent.startActivity(new Intent(parent, DeltagramActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT));
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        browser = pending.remove(getIntent().getLongExtra(TOKEN, 0));
        if (browser == null) {
            finishAndRemoveTask();
            return;
        }
        if (browser.protectsScreen()) {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        }
        access = new WebxdcAccess(this, browser);
        browser.attachWindow(this);
        setContentView(browser);
        var insets = WindowCompat.getInsetsController(getWindow(), browser);
        insets.setSystemBarsBehavior(WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        insets.hide(WindowInsetsCompat.Type.statusBars());
    }

    void bringToFront() {
        if (hasWindowFocus() || isFinishing()) return;
        ActivityManager manager = getSystemService(ActivityManager.class);
        if (manager == null) return;
        try {
            for (ActivityManager.AppTask task : manager.getAppTasks()) {
                var info = task.getTaskInfo();
                int id = Build.VERSION.SDK_INT >= 29 ? info.taskId : info.id;
                if (id == getTaskId()) {
                    task.moveToFront();
                    return;
                }
            }
        } catch (RuntimeException ignored) {
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        if (browser != null) {
            browser.onResume();
            browser.windowResumed();
        }
        if (access != null) access.complete();
    }

    @Override
    protected void onPause() {
        resumed = false;
        if (browser != null) browser.onPause();
        super.onPause();
    }

    boolean isWebxdcWindowResumed() {
        return resumed && !isFinishing();
    }

    WebxdcAccess webxdcAccess() {
        return access;
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(code, permissions, results);
        if (code == WebxdcAccess.CAPTURE_REQUEST && access != null) access.onCaptureResult();
    }

    @Override
    protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        if (code == WebxdcAccess.FILE_REQUEST && access != null) access.onFileResult(result, data);
    }

    @SuppressWarnings("deprecation") // TaskDescription.Builder starts at API 33.
    void setAppTitle(String title) {
        // The mini-app supplies its name. Android's task identity comes from Deltagram.
        String name = title.replaceAll("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]+", " ").trim();
        int length = name.codePointCount(0, name.length());
        if (length > 80) name = name.substring(0, name.offsetByCodePoints(0, 80)).trim() + "…";
        String label = name.isEmpty()
                ? getString(R.string.webxdc_task_label)
                : getString(R.string.webxdc_task_with_name, BidiFormatter.getInstance().unicodeWrap(name));
        int icon = R.drawable.webxdc_task_icon;
        setTitle(label);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            setTaskDescription(new ActivityManager.TaskDescription.Builder()
                    .setLabel(label)
                    .setIcon(icon)
                    .build());
        } else {
            setTaskDescription(new ActivityManager.TaskDescription(label, icon));
        }
    }

    void closeFromOwner() {
        if (access != null) access.cancelPage();
        browser = null;
        finishAndRemoveTask();
    }

    @Override
    public void onBackPressed() {
        if (browser != null && browser.canGoBack()) {
            browser.goBack();
        } else {
            finishAndRemoveTask();
        }
    }

    @Override
    protected void onDestroy() {
        if (access != null) access.cancelPage();
        if (browser != null) {
            if (browser.getParent() instanceof ViewGroup parent) parent.removeView(browser);
            browser.windowClosed();
            browser = null;
        }
        super.onDestroy();
    }
}
