package org.qtproject.qt.android;

import android.app.Activity;
import android.content.Intent;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import java.util.HashMap;
import java.util.concurrent.ConcurrentHashMap;

/** Hosts a Qt Widgets window in a secondary activity within the existing Qt runtime. */
public final class DeltagramChatHost extends QtLayout {
    private static final HashMap<Long, DeltagramChatHost> hosts = new HashMap<>();
    private static volatile DeltagramChatHost focusedHost;
    private static Router router;
    private static int primaryState = QtNative.ApplicationState.ApplicationActive;

    private final long token;
    private final QtWindow chat;
    private boolean started;
    private boolean resumed;
    private volatile boolean keyboardVisible;

    private DeltagramChatHost(Activity activity, long token, QtWindow chat) {
        super(activity);
        this.token = token;
        this.chat = chat;
        ViewCompat.setOnApplyWindowInsetsListener(this, (view, insets) -> {
            boolean visible = insets.isVisible(WindowInsetsCompat.Type.ime());
            if (keyboardVisible != visible) {
                keyboardVisible = visible;
                if (focusedHost == this) QtInputDelegate.keyboardVisibilityChanged(visible);
            }
            return insets;
        });
    }

    public static DeltagramChatHost create(Activity activity, long token, View view) {
        if (!(view instanceof QtWindow chat) || !(QtNative.activity() instanceof QtActivityBase main)) {
            return null;
        }
        try {
            if (router == null) {
                // Qt 6.11 keeps the activity delegate private. Keep it as the backend
                // for windows that still belong to the launcher activity.
                var member = QtActivityBase.class.getDeclaredField("m_delegate");
                member.setAccessible(true);
                var delegate = (QtActivityDelegate) member.get(main);
                if (delegate == null || BackendRegister.isNull()) return null;
                var replacement = new Router(delegate);
                BackendRegister.registerBackend(QtWindowInterface.class, replacement);
                BackendRegister.registerBackend(QtInputInterface.class, new InputRouter(delegate.getInputDelegate()));
                router = replacement;
            }
        } catch (ReflectiveOperationException | RuntimeException error) {
            android.util.Log.e("DeltagramChat", "Cannot attach the Qt chat window", error);
            return null;
        }

        var host = new DeltagramChatHost(activity, token, chat);
        hosts.put(token, host);
        router.routed.put(chat.getId(), token);
        router.main.removeTopLevelWindow(chat.getId());
        QtNative.runAction(() -> {
            if (hosts.get(token) != host) return;
            if (chat.getParent() instanceof ViewGroup parent) parent.removeView(chat);
            host.addView(chat, 0, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
            chat.registerSafeAreaMarginsListener();
            chat.requestApplyInsets();
            if (focusedHost == host) host.focusChanged(true);
        });
        return host;
    }

    public void release() {
        started = false;
        resumed = false;
        hosts.remove(token);
        if (focusedHost == this) focusedHost = null;
        removeAllViews();
        syncApplicationState();
    }

    public static void primaryForeground(boolean visible, boolean active) {
        primaryState = active ? QtNative.ApplicationState.ApplicationActive
                : visible ? QtNative.ApplicationState.ApplicationInactive
                : QtNative.ApplicationState.ApplicationSuspended;
        syncApplicationState();
    }

    public static void primaryFocused() {
        focusedHost = null;
        if (router == null) return;
        for (var window : router.main.m_topLevelWindows.values()) {
            if (window.getParent() instanceof QtRootLayout layout) {
                for (int i = layout.getChildCount() - 1; i >= 0; --i) {
                    if (layout.getChildAt(i) instanceof QtWindow top && top.isShown()) {
                        QtWindow.windowFocusChanged(true, top.getId());
                        top.updateFocusedEditText();
                        return;
                    }
                }
                return;
            }
        }
    }

    public void stateChanged(boolean visible, boolean active) {
        started = visible;
        resumed = active;
        syncApplicationState();
    }

    public static void deliverActivityResult(int requestCode, int resultCode, Intent data) {
        if (QtNative.getStateDetails().isStarted) QtNative.onActivityResult(requestCode, resultCode, data);
    }

    private static void syncApplicationState() {
        if (router == null || !QtNative.getStateDetails().isStarted) return;
        int state = primaryState;
        for (var host : hosts.values()) {
            if (host.resumed) {
                state = QtNative.ApplicationState.ApplicationActive;
                break;
            }
            if (host.started && state == QtNative.ApplicationState.ApplicationSuspended) {
                state = QtNative.ApplicationState.ApplicationInactive;
            }
        }
        if (QtNative.getStateDetails().state != state) QtNative.setApplicationState(state);
    }

    public void focusChanged(boolean hasFocus) {
        if (hasFocus) {
            focusedHost = this;
            if (chat.getParent() == this) {
                QtWindow.windowFocusChanged(true, chat.getId());
                chat.updateFocusedEditText();
                QtWindow.updateWindows();
            }
        } else if (focusedHost == this) {
            focusedHost = null;
            if (chat.getParent() == this) QtWindow.windowFocusChanged(false, chat.getId());
        }
    }

    public boolean handleKey(int keyCode, KeyEvent event) {
        if (!QtNative.getStateDetails().nativePluginIntegrationReady) return false;
        var input = router.main.getInputDelegate();
        return event.getAction() == KeyEvent.ACTION_DOWN
                ? input.onKeyDown(keyCode, event) : input.onKeyUp(keyCode, event);
    }

    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        super.onMeasure(widthSpec, heightSpec);
        if (chat.getParent() == this) {
            chat.measure(MeasureSpec.makeMeasureSpec(getMeasuredWidth(), MeasureSpec.EXACTLY),
                    MeasureSpec.makeMeasureSpec(getMeasuredHeight(), MeasureSpec.EXACTLY));
        }
    }

    @Override
    protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
        for (int i = 0; i < getChildCount(); ++i) {
            View child = getChildAt(i);
            if (child == chat) {
                child.layout(0, 0, right - left, bottom - top);
            } else if (child.getVisibility() != GONE) {
                var bounds = (LayoutParams) child.getLayoutParams();
                child.layout(bounds.x, bounds.y, bounds.x + child.getMeasuredWidth(),
                        bounds.y + child.getMeasuredHeight());
            }
        }
    }

    private static native long popupOwner(View view, long focused);

    private static final class InputRouter implements QtInputInterface {
        private final QtInputDelegate main;

        InputRouter(QtInputDelegate main) {
            this.main = main;
        }

        @Override public void updateSelection(int start, int end, int candidatesStart, int candidatesEnd) {
            main.updateSelection(start, end, candidatesStart, candidatesEnd);
        }

        @Override
        public void showSoftwareKeyboard(Activity activity, int x, int y, int width, int height,
                int inputHints, int enterKeyType) {
            QtNative.runAction(() -> {
                var host = focusedHost;
                main.showSoftwareKeyboard(host != null ? (Activity) host.getContext() : activity,
                        x, y, width, height, inputHints, enterKeyType);
            });
        }

        @Override public void resetSoftwareKeyboard() {
            main.resetSoftwareKeyboard();
        }

        @Override public void hideSoftwareKeyboard() {
            QtNative.runAction(() -> {
                var host = focusedHost;
                if (host == null) {
                    main.hideSoftwareKeyboard();
                } else {
                    var activity = (Activity) host.getContext();
                    WindowCompat.getInsetsController(activity.getWindow(), host)
                            .hide(WindowInsetsCompat.Type.ime());
                }
            });
        }

        @Override public boolean isSoftwareKeyboardVisible() {
            var host = focusedHost;
            return host != null ? host.keyboardVisible : main.isSoftwareKeyboardVisible();
        }

        @Override public int getSelectionHandleWidth() {
            return main.getSelectionHandleWidth();
        }

        @Override
        public void updateHandles(int mode, int editX, int editY, int editButtons,
                int x1, int y1, int x2, int y2, boolean rtl) {
            main.updateHandles(mode, editX, editY, editButtons, x1, y1, x2, y2, rtl);
        }

        @Override public QtInputConnection.QtInputConnectionListener getInputConnectionListener() {
            return main.getInputConnectionListener();
        }
    }

    private static final class Router implements QtWindowInterface {
        final QtActivityDelegate main;
        final ConcurrentHashMap<Integer, Long> routed = new ConcurrentHashMap<>();

        Router(QtActivityDelegate main) {
            this.main = main;
        }

        @Override
        public void addTopLevelWindow(QtWindow window) {
            var hostAtCreation = focusedHost;
            long owner = popupOwner(window, hostAtCreation != null ? hostAtCreation.token : 0);
            if (owner == 0) {
                main.addTopLevelWindow(window);
                return;
            }
            routed.put(window.getId(), owner);
            QtNative.runAction(() -> {
                var host = hosts.get(owner);
                if (host != null) host.addView(window);
            }, false);
        }

        @Override
        public void removeTopLevelWindow(int id) {
            Long owner = routed.remove(id);
            if (owner == null) {
                main.removeTopLevelWindow(id);
                return;
            }
            QtNative.runAction(() -> {
                var host = hosts.get(owner);
                if (host == null) return;
                View view = host.findViewById(id);
                if (view != null && view.getParent() == host) host.removeView(view);
            }, false);
        }

        @Override
        public void bringChildToFront(int id) {
            move(id, true);
        }

        @Override
        public void bringChildToBack(int id) {
            move(id, false);
        }

        private void move(int id, boolean front) {
            Long owner = routed.get(id);
            if (owner == null) {
                if (front) main.bringChildToFront(id);
                else main.bringChildToBack(id);
                return;
            }
            QtNative.runAction(() -> {
                var host = hosts.get(owner);
                if (host == null) return;
                View view = host.findViewById(id);
                if (view != null && view != host.chat && view.getParent() == host) {
                    if (front) view.bringToFront();
                    else host.moveChild(view, Math.min(1, host.getChildCount() - 1));
                }
            }, false);
        }
    }
}
