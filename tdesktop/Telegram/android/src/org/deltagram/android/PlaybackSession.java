package org.deltagram.android;

import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.media.MediaMetadata;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;

final class PlaybackSession {
    private static final String CHANNEL = "deltagram.playback";
    private static final String ACTION = "org.deltagram.android.PLAYBACK";
    private static final int NOTICE = 1;
    private static final String TAG = "playback";
    private static final int PLAY = 1, PAUSE = 2, NEXT = 3, PREVIOUS = 4;
    private static final int STOP = 5, SEEK = 6;
    private final Context context;
    private final MediaSession session;
    private final NotificationManager notifications;
    private final long token;
    private boolean enabled;
    private int playbackState = PlaybackState.STATE_STOPPED;
    private boolean toggle, next, previous, stop, seek;
    private String title = "", artist = "";
    private long position, duration;
    private float rate = 1;
    private Bitmap art;
    private final BroadcastReceiver receiver = new BroadcastReceiver() {
        public void onReceive(Context ignored, Intent intent) {
            if (enabled && intent.getLongExtra("session", 0) == token) {
                dispatch(token, intent.getIntExtra("command", 0), 0);
            }
        }
    };

    PlaybackSession(Activity activity, long token, String name) {
        this.context = activity.getApplicationContext();
        this.token = token;
        session = new MediaSession(context, "Deltagram");
        notifications = context.getSystemService(NotificationManager.class);
        session.setCallback(new MediaSession.Callback() {
            public void onPlay() { if (enabled && toggle) dispatch(token, PLAY, 0); }
            public void onPause() { if (enabled && toggle) dispatch(token, PAUSE, 0); }
            public void onSkipToNext() { if (enabled && next) dispatch(token, NEXT, 0); }
            public void onSkipToPrevious() { if (enabled && previous) dispatch(token, PREVIOUS, 0); }
            public void onStop() { if (enabled && stop) dispatch(token, STOP, 0); }
            public void onSeekTo(long where) {
                if (enabled && seek) dispatch(token, SEEK, Math.max(0, Math.min(duration, where)));
            }
        }, new Handler(Looper.getMainLooper()));
        PendingIntent open = PendingIntent.getActivity(context, 0,
                new Intent(context, DeltagramActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
                PendingIntent.FLAG_IMMUTABLE);
        session.setSessionActivity(open);
        if (notifications != null) {
            notifications.createNotificationChannel(new NotificationChannel(
                    CHANNEL, name, NotificationManager.IMPORTANCE_LOW));
        }
        IntentFilter filter = new IntentFilter(ACTION);
        if (Build.VERSION.SDK_INT >= 33) {
            context.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED);
        } else {
            // Require a signature permission so other apps cannot send playback broadcasts.
            context.registerReceiver(receiver, filter,
                    "org.deltagram.android.permission.PLAYBACK", null);
        }
    }

    void release() {
        setEnabled(false);
        context.unregisterReceiver(receiver);
        session.release();
    }

    void setEnabled(boolean enabled) {
        this.enabled = enabled;
        session.setActive(enabled);
        updateDisplay();
    }

    void controls(boolean play, boolean next, boolean previous, boolean stop, boolean seek) {
        this.toggle = play;
        this.next = next;
        this.previous = previous;
        this.stop = stop;
        this.seek = seek;
        updateState();
    }

    void setPlayback(int state, float rate, long position) {
        int old = playbackState;
        playbackState = state;
        this.rate = rate;
        this.position = position;
        updateState();
        if (old != state) updateDisplay();
    }

    void setMetadata(String title, String artist, long duration) {
        this.title = title;
        this.artist = artist;
        this.duration = duration;
        updateDisplay();
    }

    void setArt(byte[] bytes) {
        art = bytes.length == 0 ? null : BitmapFactory.decodeByteArray(bytes, 0, bytes.length);
        updateDisplay();
    }

    private void updateState() {
        long allowed = 0;
        if (toggle) allowed |= PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE
                | PlaybackState.ACTION_PLAY_PAUSE;
        if (next) allowed |= PlaybackState.ACTION_SKIP_TO_NEXT;
        if (previous) allowed |= PlaybackState.ACTION_SKIP_TO_PREVIOUS;
        if (stop) allowed |= PlaybackState.ACTION_STOP;
        if (seek) allowed |= PlaybackState.ACTION_SEEK_TO;
        session.setPlaybackState(new PlaybackState.Builder().setActions(allowed)
                .setState(playbackState, position,
                        playbackState == PlaybackState.STATE_PLAYING ? rate : 0f,
                        SystemClock.elapsedRealtime()).build());
    }

    private PendingIntent action(int command) {
        return PendingIntent.getBroadcast(context, command, new Intent(ACTION)
                .setPackage(context.getPackageName())
                .putExtra("session", token).putExtra("command", command),
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    void updateDisplay() {
        session.setMetadata(new MediaMetadata.Builder()
                .putString(MediaMetadata.METADATA_KEY_TITLE, title)
                .putString(MediaMetadata.METADATA_KEY_ARTIST, artist)
                .putLong(MediaMetadata.METADATA_KEY_DURATION, duration)
                .putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, art)
                .build());
        if (notifications == null) return;
        if (!enabled || title.isEmpty() || playbackState == PlaybackState.STATE_STOPPED) {
            notifications.cancel(TAG, NOTICE);
            return;
        }
        boolean playing = playbackState == PlaybackState.STATE_PLAYING;
        Notification.MediaStyle style = new Notification.MediaStyle().setMediaSession(session.getSessionToken());
        Notification.Builder builder = new Notification.Builder(context, CHANNEL)
                .setSmallIcon(android.R.drawable.ic_media_play)
                .setOnlyAlertOnce(true)
                .setContentIntent(session.getController().getSessionActivity())
                .setContentTitle(title).setContentText(artist)
                .setLargeIcon(art).setOngoing(playing).setStyle(style)
                .setVisibility(Notification.VISIBILITY_PRIVATE);
        int compactIndex = 0;
        if (previous) {
            builder.addAction(new Notification.Action.Builder(
                    android.R.drawable.ic_media_previous, "Previous", action(PREVIOUS)).build());
            compactIndex++;
        }
        if (toggle) {
            builder.addAction(new Notification.Action.Builder(
                    playing ? android.R.drawable.ic_media_pause : android.R.drawable.ic_media_play,
                    playing ? "Pause" : "Play", action(playing ? PAUSE : PLAY)).build());
            style.setShowActionsInCompactView(compactIndex);
        }
        if (next) {
            builder.addAction(new Notification.Action.Builder(
                    android.R.drawable.ic_media_next, "Next", action(NEXT)).build());
        }
        notifications.notify(TAG, NOTICE, builder.build());
    }

    private static native void dispatch(long token, int command, long position);
}
