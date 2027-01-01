package org.deltagram.android;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Process;
import android.webkit.MimeTypeMap;
import android.webkit.PermissionRequest;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient.FileChooserParams;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.Locale;

final class WebxdcAccess {
    static final int CAPTURE_REQUEST = 201;
    static final int FILE_REQUEST = 202;

    private final WebxdcActivity activity;
    private final EmbeddedBrowser browser;
    private AlertDialog prompt;
    private PermissionRequest capture;
    private boolean captureApproved;
    private boolean systemPrompt;
    private ValueCallback<Uri[]> files;
    private boolean filePicker;
    private boolean filesReady;
    private boolean multiple;
    private Uri[] chosenFiles;

    WebxdcAccess(WebxdcActivity activity, EmbeddedBrowser browser) {
        this.activity = activity;
        this.browser = browser;
    }

    private boolean busy() {
        return capture != null || systemPrompt || files != null || filePicker;
    }

    void requestCapture(PermissionRequest request) {
        if (busy() || !activity.isWebxdcWindowResumed() || !browser.isCurrentWebxdcPage(request.getOrigin())) {
            request.deny();
            return;
        }
        boolean audio = false;
        boolean video = false;
        for (String resource : request.getResources()) {
            if (PermissionRequest.RESOURCE_AUDIO_CAPTURE.equals(resource)) {
                audio = true;
            } else if (PermissionRequest.RESOURCE_VIDEO_CAPTURE.equals(resource)) {
                video = true;
            } else {
                request.deny();
                return;
            }
        }
        if (!audio && !video) {
            request.deny();
            return;
        }
        capture = request;
        String device = audio && video ? "your camera and microphone"
                : audio ? "your microphone" : "your camera";
        prompt = new AlertDialog.Builder(activity)
                .setTitle(activity.getTitle())
                .setMessage("Allow this mini-app to use " + device + "?")
                .setPositiveButton("Allow", (dialog, button) -> approveCapture(request))
                .setNegativeButton("Deny", (dialog, button) -> cancelCapture(request, true))
                .setOnCancelListener(dialog -> cancelCapture(request, true))
                .show();
    }

    private String androidPermission(String resource) {
        return PermissionRequest.RESOURCE_AUDIO_CAPTURE.equals(resource)
                ? Manifest.permission.RECORD_AUDIO : Manifest.permission.CAMERA;
    }

    private void approveCapture(PermissionRequest request) {
        if (capture != request) return;
        prompt = null;
        if (!activity.isWebxdcWindowResumed() || !browser.isCurrentWebxdcPage(request.getOrigin())) {
            cancelCapture(request, true);
            return;
        }
        captureApproved = true;
        var missing = new LinkedHashSet<String>();
        for (String resource : request.getResources()) {
            String permission = androidPermission(resource);
            if (activity.checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) {
                missing.add(permission);
            }
        }
        if (!missing.isEmpty()) {
            systemPrompt = true;
            try {
                activity.requestPermissions(missing.toArray(new String[0]), CAPTURE_REQUEST);
            } catch (RuntimeException error) {
                systemPrompt = false;
                cancelCapture(request, true);
            }
        } else {
            complete();
        }
    }

    void onCaptureResult() {
        systemPrompt = false;
        complete();
    }

    void cancelCapture(PermissionRequest request, boolean deny) {
        if (request == null || request != capture) return;
        capture = null;
        captureApproved = false;
        if (prompt != null) {
            prompt.dismiss();
            prompt = null;
        }
        if (deny) request.deny();
    }

    void chooseFiles(ValueCallback<Uri[]> callback, FileChooserParams params) {
        int mode = params.getMode();
        if (busy() || !activity.isWebxdcWindowResumed() || !browser.isCurrentWebxdcPage()
                || (mode != FileChooserParams.MODE_OPEN && mode != FileChooserParams.MODE_OPEN_MULTIPLE)) {
            callback.onReceiveValue(null);
            return;
        }
        var types = new LinkedHashSet<String>();
        for (String accepted : params.getAcceptTypes()) {
            for (String value : accepted.split(",")) {
                String type = value.trim().toLowerCase(Locale.ROOT);
                if (type.startsWith(".")) {
                    type = MimeTypeMap.getSingleton().getMimeTypeFromExtension(type.substring(1));
                }
                if (type != null && type.matches("[a-z0-9!#$&^_.+*-]+/[a-z0-9!#$&^_.+*-]+")) {
                    types.add(type);
                }
            }
        }
        multiple = mode == FileChooserParams.MODE_OPEN_MULTIPLE;
        Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType(types.size() == 1 ? types.iterator().next() : "*/*")
                .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, multiple);
        if (types.size() > 1) pick.putExtra(Intent.EXTRA_MIME_TYPES, types.toArray(new String[0]));
        files = callback;
        filePicker = true;
        try {
            activity.startActivityForResult(pick, FILE_REQUEST);
        } catch (RuntimeException error) {
            filePicker = false;
            cancelFiles();
        }
    }

    private void accept(LinkedHashSet<Uri> uris, Uri uri) {
        if (uri != null && "content".equals(uri.getScheme())
                && activity.checkUriPermission(uri, Process.myPid(), Process.myUid(),
                        Intent.FLAG_GRANT_READ_URI_PERMISSION) == PackageManager.PERMISSION_GRANTED) {
            uris.add(uri);
        }
    }

    void onFileResult(int result, Intent data) {
        filePicker = false;
        if (files == null) return;
        var uris = new LinkedHashSet<Uri>();
        if (result == Activity.RESULT_OK && data != null) {
            ClipData clip = data.getClipData();
            if (clip == null) {
                accept(uris, data.getData());
            } else {
                for (int i = 0; i < clip.getItemCount(); ++i) {
                    accept(uris, clip.getItemAt(i).getUri());
                    if (!multiple && !uris.isEmpty()) break;
                }
            }
        }
        chosenFiles = uris.isEmpty() ? null : uris.toArray(new Uri[0]);
        filesReady = true;
        complete();
    }

    void complete() {
        if (!activity.isWebxdcWindowResumed()) return;
        if (capture != null && captureApproved && !systemPrompt) {
            PermissionRequest request = capture;
            capture = null;
            captureApproved = false;
            var granted = new ArrayList<String>();
            if (browser.isCurrentWebxdcPage(request.getOrigin())) {
                for (String resource : request.getResources()) {
                    if (activity.checkSelfPermission(androidPermission(resource))
                            == PackageManager.PERMISSION_GRANTED) {
                        granted.add(resource);
                    }
                }
            }
            if (granted.isEmpty()) request.deny();
            else request.grant(granted.toArray(new String[0]));
        }
        if (files != null && filesReady) {
            ValueCallback<Uri[]> callback = files;
            Uri[] result = browser.isCurrentWebxdcPage() ? chosenFiles : null;
            files = null;
            filesReady = false;
            chosenFiles = null;
            callback.onReceiveValue(result);
        }
    }

    private void cancelFiles() {
        ValueCallback<Uri[]> callback = files;
        files = null;
        filesReady = false;
        chosenFiles = null;
        if (callback != null) callback.onReceiveValue(null);
    }

    void cancelPage() {
        cancelCapture(capture, true);
        cancelFiles();
    }
}
