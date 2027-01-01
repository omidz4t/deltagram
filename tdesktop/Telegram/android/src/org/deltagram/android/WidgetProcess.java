package org.deltagram.android;

import android.app.Service;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Message;
import android.os.Messenger;
import android.os.ParcelFileDescriptor;
import android.os.Process;
import android.os.RemoteException;
import java.io.IOException;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

public final class WidgetProcess extends Service {
    private static final int SERVE = 1;
    private static final String CHANNEL = "channel";
    private boolean serving;

    @Override
    public IBinder onBind(Intent intent) {
        return new Messenger(new Handler(Looper.getMainLooper(), this::handle)).getBinder();
    }

    @SuppressWarnings("deprecation")
    private boolean handle(Message message) {
        if (message.what != SERVE) return false;
        ParcelFileDescriptor channel = message.getData().getParcelable(CHANNEL);
        if (channel == null) return true;
        try (ParcelFileDescriptor owned = channel) {
            if (serving || message.sendingUid != getApplicationInfo().uid
                    || Process.myUid() % 100000 < 90000) return true;
            System.loadLibrary("deltagram_widget");
            serving = true;
            int descriptor = owned.detachFd();
            new Thread(() -> {
                try {
                    serve(descriptor);
                } finally {
                    Process.killProcess(Process.myPid());
                }
            }, "widget-engine").start();
        } catch (IOException | LinkageError error) {
            Process.killProcess(Process.myPid());
        }
        return true;
    }

    @Override
    public boolean onUnbind(Intent intent) {
        Process.killProcess(Process.myPid());
        return false;
    }

    private static native void serve(int descriptor);

    static Connection open(Context activity, int descriptor) {
        if (Looper.myLooper() == Looper.getMainLooper()) return null;
        Connection connection;
        try {
            connection = new Connection(activity.getApplicationContext(),
                    ParcelFileDescriptor.fromFd(descriptor));
        } catch (IOException error) {
            return null;
        }
        try {
            connection.bind();
            if (connection.ready.await(5, TimeUnit.SECONDS) && connection.delivered) {
                return connection;
            }
        } catch (InterruptedException error) {
            Thread.currentThread().interrupt();
        } catch (RuntimeException error) {
            // Binding can fail during shutdown or after the controller is recreated.
        }
        connection.unbind();
        return null;
    }

    static final class Connection implements ServiceConnection {
        private final Context context;
        private final CountDownLatch ready = new CountDownLatch(1);
        private final CountDownLatch ended = new CountDownLatch(1);
        private ParcelFileDescriptor channel;
        private boolean bound;
        private boolean delivered;

        private Connection(Context context, ParcelFileDescriptor channel) {
            this.context = context;
            this.channel = channel;
        }

        private synchronized void bind() {
            bound = context.bindService(new Intent(context, WidgetProcess.class),
                    this, Context.BIND_AUTO_CREATE);
            if (!bound) ready.countDown();
        }

        private synchronized void unbind() {
            closeChannel();
            if (bound) {
                bound = false;
                context.unbindService(this);
            }
        }

        private void closeChannel() {
            if (channel == null) return;
            try {
                channel.close();
            } catch (IOException ignored) {
            }
            channel = null;
        }

        @Override
        public synchronized void onServiceConnected(ComponentName name, IBinder service) {
            try {
                if (!bound || channel == null) return;
                service.linkToDeath(ended::countDown, 0);
                Message request = Message.obtain(null, SERVE);
                Bundle data = new Bundle();
                data.putParcelable(CHANNEL, channel);
                request.setData(data);
                new Messenger(service).send(request);
                delivered = true;
            } catch (RemoteException error) {
                ended.countDown();
            } finally {
                closeChannel();
                ready.countDown();
            }
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            ended.countDown();
            ready.countDown();
        }

        @Override
        public void onBindingDied(ComponentName name) {
            onServiceDisconnected(name);
        }

        @Override
        public void onNullBinding(ComponentName name) {
            onServiceDisconnected(name);
        }

        boolean finish(long waitForExit, long waitAfterUnbind) {
            try {
                ended.await(Math.max(0, waitForExit), TimeUnit.MILLISECONDS);
            } catch (InterruptedException error) {
                Thread.currentThread().interrupt();
            } finally {
                unbind();
            }
            try {
                return ended.await(Math.max(0, waitAfterUnbind), TimeUnit.MILLISECONDS);
            } catch (InterruptedException error) {
                Thread.currentThread().interrupt();
                return false;
            }
        }
    }
}
