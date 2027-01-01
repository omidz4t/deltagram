package org.deltagram.android;

import android.Manifest;
import android.app.Activity;
import android.content.pm.PackageManager;
import android.content.MutableContextWrapper;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.WindowManager;
import android.webkit.GeolocationPermissions;
import android.webkit.PermissionRequest;
import android.webkit.ServiceWorkerClient;
import android.webkit.ServiceWorkerController;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebStorage;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import androidx.webkit.ProfileStore;
import androidx.webkit.WebViewCompat;
import androidx.webkit.WebViewFeature;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.IdentityHashMap;
import java.util.Map;
import java.util.Set;
import java.util.function.Consumer;

public final class EmbeddedBrowser extends WebView {
    private static final String WEBXDC_POLICY =
            "default-src 'self'; base-uri 'none'; form-action 'none'; "
            + "style-src 'self' 'unsafe-inline' blob:; font-src 'self' data: blob:; "
            + "script-src 'self' 'unsafe-inline' 'unsafe-eval' blob:; "
            + "connect-src 'self' data: blob:; img-src 'self' data: blob:; "
            + "media-src 'self' data: blob:; frame-src 'none'; object-src 'none'; "
            + "webrtc 'block'";
    private static final Set<String> obsoleteProfiles = new HashSet<>();
    private final Activity activity;
    private final MutableContextWrapper windowContext;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final String profile;
    private final long token;
    private final String origin;
    private final boolean offline;
    private final String offlinePolicy;
    private ServiceWorkerController serviceWorkers;
    private WebxdcActivity window;
    private String windowTitle = "";
    private String pendingWindowUrl;
    private boolean closed;
    private boolean destroyed;
    private final Map<Long, Consumer<Boolean>> permissionRequests = new HashMap<>();
    private final Map<PermissionRequest, Long> browserPermissions = new IdentityHashMap<>();
    private long nextPermission;

    public static boolean supported() {
        return WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)
                && WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_LISTENER);
    }

    public static boolean separateStorageSupported() {
        return WebViewFeature.isFeatureSupported(WebViewFeature.MULTI_PROFILE);
    }

    public EmbeddedBrowser(Activity activity, long token, String origin,
            String storageId, boolean offline, boolean thirdPartyCookies) {
        this(new MutableContextWrapper(activity), activity, token, origin, storageId,
                offline, thirdPartyCookies);
    }

    private EmbeddedBrowser(MutableContextWrapper context, Activity activity,
            long token, String origin, String storageId, boolean offline, boolean thirdPartyCookies) {
        super(context);
        windowContext = context;
        this.activity = activity;
        profile = separateStorageSupported() ? storageId : "";
        boolean protectedWorkers = false;
        if (!profile.isEmpty()) {
            WebViewCompat.setProfile(this, profile);
            if (offline && Build.VERSION.SDK_INT >= 24) {
                try {
                    var controller = WebViewCompat.getProfile(this).getServiceWorkerController();
                    if (controller != null) {
                        var workers = controller.getServiceWorkerWebSettings();
                        workers.setBlockNetworkLoads(true);
                        workers.setAllowFileAccess(false);
                        workers.setAllowContentAccess(false);
                        protectedWorkers = workers.getBlockNetworkLoads()
                                && !workers.getAllowFileAccess() && !workers.getAllowContentAccess();
                        if (protectedWorkers) serviceWorkers = controller;
                    }
                } catch (UnsupportedOperationException ignored) {
                }
            }
        }
        this.token = token;
        this.origin = origin;
        this.offline = offline;
        offlinePolicy = WEBXDC_POLICY + (protectedWorkers
                ? "; worker-src 'self' blob:" : "; worker-src 'none'");
        getSettings().setJavaScriptEnabled(true);
        getSettings().setDomStorageEnabled(true);
        getSettings().setAllowFileAccess(false);
        getSettings().setAllowContentAccess(false);
        getSettings().setBlockNetworkLoads(offline);
        getSettings().setJavaScriptCanOpenWindowsAutomatically(false);
        getSettings().setSupportMultipleWindows(false);
        android.webkit.CookieManager.getInstance()
                .setAcceptThirdPartyCookies(this, !offline && thirdPartyCookies);
        var client = new Client();
        setWebViewClient(client);
        if (serviceWorkers != null) {
            serviceWorkers.setServiceWorkerClient(new ServiceWorkerClient() {
                @Override
                public WebResourceResponse shouldInterceptRequest(WebResourceRequest request) {
                    return client.shouldInterceptRequest(EmbeddedBrowser.this, request);
                }
            });
        }
        setWebChromeClient(new WebChromeClient() {
            @Override
            public void onPermissionRequest(PermissionRequest request) {
                if (offline) {
                    if (window == null) request.deny();
                    else window.webxdcAccess().requestCapture(request);
                    return;
                }
                String[] resources = request.getResources();
                boolean audio = false, video = false;
                for (String resource : resources) {
                    if (PermissionRequest.RESOURCE_AUDIO_CAPTURE.equals(resource)) {
                        audio = true;
                    } else if (PermissionRequest.RESOURCE_VIDEO_CAPTURE.equals(resource)) {
                        video = true;
                    } else {
                        request.deny();
                        return;
                    }
                }
                if ((!audio && !video) || !isCurrentHttpsOrigin(request.getOrigin())) {
                    request.deny();
                    return;
                }
                final boolean needsAudio = audio, needsVideo = video;
                final long id = ++nextPermission;
                browserPermissions.put(request, id);
                permissionRequests.put(id, allowed -> {
                    browserPermissions.remove(request);
                    if (allowed && isCurrentHttpsOrigin(request.getOrigin())
                            && (!needsAudio || hasPermission(Manifest.permission.RECORD_AUDIO))
                            && (!needsVideo || hasPermission(Manifest.permission.CAMERA))) {
                        request.grant(resources);
                    } else {
                        request.deny();
                    }
                });
                checkPermission(token, id, audio && video ? 2 : video ? 1 : 0);
            }

            @Override
            public void onPermissionRequestCanceled(PermissionRequest request) {
                if (offline) {
                    if (window != null) window.webxdcAccess().cancelCapture(request, false);
                    return;
                }
                Long id = browserPermissions.remove(request);
                if (id != null) permissionRequests.remove(id);
            }

            @Override
            public boolean onShowFileChooser(WebView view, ValueCallback<Uri[]> callback,
                    FileChooserParams params) {
                if (!offline) return super.onShowFileChooser(view, callback, params);
                if (window == null) callback.onReceiveValue(null);
                else window.webxdcAccess().chooseFiles(callback, params);
                return true;
            }

            @Override
            public void onGeolocationPermissionsShowPrompt(String origin,
                    GeolocationPermissions.Callback callback) {
                if (offline || !isCurrentHttpsOrigin(Uri.parse(origin))) {
                    callback.invoke(origin, false, false);
                    return;
                }
                long id = ++nextPermission;
                permissionRequests.put(id, allowed ->
                        callback.invoke(origin, allowed && isCurrentHttpsOrigin(Uri.parse(origin))
                            && (hasPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                                || hasPermission(Manifest.permission.ACCESS_COARSE_LOCATION)), false));
                checkPermission(token, id, 3);
            }
        });
        WebViewCompat.addWebMessageListener(this, "deltagramBridge",
                Collections.singleton(offline ? origin : "*"),
                (view, message, source, mainFrame, reply) -> {
                    String scheme = source.getScheme();
                    if (mainFrame && ("https".equals(scheme) || "http".equals(scheme))
                            && (!offline || isLocal(source))
                            && message.getType() == androidx.webkit.WebMessageCompat.TYPE_STRING) {
                        delivered(token, message.getData(), source.toString());
                    }
                });
        addStartupScript("window.external={invoke:function(value){"
                + "if(window.deltagramBridge)window.deltagramBridge.postMessage(String(value));}};",
                true);
    }

    public void addStartupScript(String script, boolean mainFrameOnly) {
        WebViewCompat.addDocumentStartJavaScript(this,
                mainFrameOnly ? "if (window.top === window) {\n" + script + "\n}" : script,
                Collections.singleton(offline ? origin : "*"));
    }

    public void evaluate(String script) {
        evaluateJavascript(script, null);
    }

    private void runForWindow(Runnable action) {
        ui.post(() -> {
            if (!closed && !destroyed) action.run();
        });
    }

    public void startWindowScript(String script, boolean mainFrameOnly) {
        runForWindow(() -> addStartupScript(script, mainFrameOnly));
    }

    public void evaluateInWindow(String script) {
        runForWindow(() -> evaluate(script));
    }

    public void openInWindow(String url) {
        runForWindow(() -> {
            if (window == null || !window.isWebxdcWindowResumed()) {
                pendingWindowUrl = url;
            } else {
                open(url);
            }
        });
    }

    public void reloadWindow() {
        runForWindow(this::reload);
    }

    public void setWindowBackground(int color) {
        runForWindow(() -> setBackgroundColor(color));
    }

    public void setWindowTitle(String title) {
        runForWindow(() -> {
            windowTitle = title;
            if (window != null) window.setTitle(windowTitle);
        });
    }

    public void focusWindow() {
        runForWindow(() -> {
            setVisibility(View.VISIBLE);
            if (window == null) {
                WebxdcActivity.open(activity, token, this);
            } else {
                window.bringToFront();
                requestFocus();
            }
        });
    }

    public void setWindowVisible(boolean visible) {
        runForWindow(() -> {
            setVisibility(visible ? View.VISIBLE : View.INVISIBLE);
            if (!visible && window != null) {
                window.webxdcAccess().cancelPage();
                if (window.isWebxdcWindowResumed()) WebxdcActivity.showChat(window);
            }
        });
    }

    public void setWindowInputBlocked(boolean blocked) {
        runForWindow(() -> setInputBlocked(blocked));
    }

    void attachWindow(WebxdcActivity activity) {
        window = activity;
        windowContext.setBaseContext(activity);
        activity.setAppTitle(windowTitle);
    }

    void windowResumed() {
        if (pendingWindowUrl != null) {
            String url = pendingWindowUrl;
            pendingWindowUrl = null;
            open(url);
        }
    }

    boolean isCurrentWebxdcPage() {
        String url = getUrl();
        return offline && !closed && !destroyed && window != null
                && getVisibility() == View.VISIBLE && url != null && isLocal(Uri.parse(url));
    }

    boolean isCurrentWebxdcPage(Uri requestOrigin) {
        return requestOrigin != null && isLocal(requestOrigin) && isCurrentWebxdcPage();
    }

    boolean protectsScreen() {
        return (activity.getWindow().getAttributes().flags
                & WindowManager.LayoutParams.FLAG_SECURE) != 0;
    }

    void windowClosed() {
        window = null;
        if (!closed && !destroyed) {
            closed = true;
            notifyWindowClosed(token);
        }
    }

    public void destroyWindowBrowser() {
        ui.post(this::destroyBrowser);
    }

    public void open(String url) {
        Uri uri = Uri.parse(url);
        if (!offline || isLocal(uri)) {
            loadUrl(url);
        }
    }

    public void setInputBlocked(boolean blocked) {
        setEnabled(!blocked);
        setOnTouchListener(blocked ? (view, event) -> true : null);
    }

    public void destroyBrowser() {
        if (destroyed) return;
        destroyed = true;
        if (offline) {
            WebxdcActivity.cancel(token);
        }
        if (window != null) {
            window.closeFromOwner();
            window = null;
        }
        if (getParent() instanceof android.view.ViewGroup) {
            ((android.view.ViewGroup) getParent()).removeView(this);
        }
        // Complete blocked prompts before destroying the native browser.
        for (Long request : new java.util.ArrayList<>(permissionRequests.keySet())) {
            finishPermission(request, false);
        }
        stopLoading();
        if (serviceWorkers != null) {
            serviceWorkers.setServiceWorkerClient(null);
            serviceWorkers = null;
        }
        destroy();
        windowContext.setBaseContext(activity);
        if (!profile.isEmpty() && obsoleteProfiles.contains(profile)) {
            removeProfile(profile);
        }
    }

    public void finishPermission(long id, boolean allowed) {
        Consumer<Boolean> callback = permissionRequests.remove(id);
        if (callback != null) callback.accept(allowed);
    }

    private boolean hasPermission(String permission) {
        return activity.checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED;
    }

    private boolean isCurrentHttpsOrigin(Uri request) {
        String url = getUrl();
        if (url == null || request == null || !"https".equals(request.getScheme())) return false;
        Uri current = Uri.parse(url);
        if (!"https".equals(current.getScheme()) || current.getHost() == null
                || !current.getHost().equalsIgnoreCase(request.getHost())) return false;
        int port = request.getPort() < 0 ? 443 : request.getPort();
        return port == (current.getPort() < 0 ? 443 : current.getPort());
    }

    private static void removeProfile(String name) {
        try {
            ProfileStore.getInstance().deleteProfile(name);
            obsoleteProfiles.remove(name);
        } catch (IllegalStateException error) {
            // Android refuses to delete a profile while a WebView is using it.
            obsoleteProfiles.add(name);
        }
    }

    public static void clearLocalStorage(String origin, String storageId) {
        WebStorage.getInstance().deleteOrigin(origin);
        if (separateStorageSupported()) removeProfile(storageId);
    }

    public static boolean removeWebxdcStorage(String profile) {
        if (!separateStorageSupported()) return false;
        try {
            ProfileStore.getInstance().deleteProfile(profile);
            obsoleteProfiles.remove(profile);
            return true;
        } catch (IllegalStateException error) {
            return false;
        }
    }

    private boolean isLocal(Uri uri) {
        return "https".equals(uri.getScheme())
                && origin.equals("https://" + uri.getEncodedAuthority());
    }

    private WebResourceResponse errorResponse() {
        return new WebResourceResponse("text/plain", "UTF-8", 404, "Not Found",
                Collections.emptyMap(), new ByteArrayInputStream(new byte[0]));
    }

    private final class Client extends WebViewClient {
        @Override
        public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
            Uri url = request.getUrl();
            if (offline) {
                if (isLocal(url)) {
                    return false;
                }
                if (request.isForMainFrame() && request.hasGesture()) {
                    externalNavigation(token, url.toString());
                }
                return true;
            }
            return request.isForMainFrame() && !allowNavigation(token, url.toString());
        }

        @Override
        public WebResourceResponse shouldInterceptRequest(
                WebView view, WebResourceRequest request) {
            Uri url = request.getUrl();
            if (!isLocal(url)) {
                return offline ? errorResponse() : null;
            }
            if (!"GET".equals(request.getMethod())) {
                return errorResponse();
            }
            String range = request.getRequestHeaders().get("Range");
            if (range == null) {
                range = request.getRequestHeaders().get("range");
            }
            Resource file = openResource(token, url.getEncodedPath(), range);
            if (file == null) {
                return errorResponse();
            }
            Map<String, String> headers = new HashMap<>();
            headers.put("Content-Length", Long.toString(file.length));
            headers.put("Accept-Ranges", "bytes");
            headers.put("Cache-Control", "no-store");
            headers.put("X-Content-Type-Options", "nosniff");
            if (offline) {
                headers.put("Content-Security-Policy", offlinePolicy);
                headers.put("X-DNS-Prefetch-Control", "off");
            }
            if (file.partial) {
                headers.put("Content-Range", "bytes " + file.offset + "-"
                        + (file.offset + file.length - 1) + "/" + file.total);
            }
            String mime = file.mime;
            String encoding = null;
            int charset = mime.indexOf("; charset=");
            if (charset >= 0) {
                encoding = mime.substring(charset + "; charset=".length());
                mime = mime.substring(0, charset);
            }
            return new WebResourceResponse(mime, encoding,
                    file.partial ? 206 : 200, file.partial ? "Partial Content" : "OK",
                    headers, file);
        }

        @Override
        public void onPageStarted(WebView view, String url, android.graphics.Bitmap icon) {
            if (offline && window != null) window.webxdcAccess().cancelPage();
            started(token);
        }

        @Override
        public void onPageFinished(WebView view, String url) {
            finished(token, true, url, view.getTitle(), view.canGoBack(), view.canGoForward());
        }

        @Override
        public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {
            if (request.isForMainFrame()) {
                finished(token, false, request.getUrl().toString(), "", false, false);
            }
        }
    }

    public static final class Resource extends InputStream {
        private long handle;
        final String mime;
        final long offset;
        final long length;
        final long total;
        final boolean partial;

        public Resource(long handle, String mime, long offset, long length, long total,
                boolean partial) {
            this.handle = handle;
            this.mime = mime;
            this.offset = offset;
            this.length = length;
            this.total = total;
            this.partial = partial;
        }

        @Override
        public int read() throws IOException {
            byte[] one = new byte[1];
            return read(one, 0, 1) == 1 ? one[0] & 255 : -1;
        }

        @Override
        public synchronized int read(byte[] buffer, int offset, int count) throws IOException {
            if (offset < 0 || count < 0 || offset > buffer.length - count) {
                throw new IndexOutOfBoundsException();
            }
            if (count == 0) {
                return 0;
            }
            return handle == 0 ? -1 : readResource(handle, buffer, offset, count);
        }

        @Override
        public synchronized void close() {
            if (handle != 0) {
                closeResource(handle);
                handle = 0;
            }
        }
    }

    private static native void checkPermission(long token, long id, int type);
    private static native void delivered(long token, String text, String origin);
    private static native boolean allowNavigation(long token, String url);
    private static native void externalNavigation(long token, String url);
    private static native void notifyWindowClosed(long token);
    private static native void started(long token);
    private static native void finished(long token, boolean success, String url, String title,
            boolean backward, boolean forward);
    private static native Resource openResource(long token, String path, String range);
    private static native int readResource(long handle, byte[] buffer, int offset, int count);
    private static native void closeResource(long handle);
}
