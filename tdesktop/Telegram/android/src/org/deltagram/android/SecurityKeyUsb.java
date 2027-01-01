package org.deltagram.android;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Looper;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

public final class SecurityKeyUsb {
    private static final int TIMEOUT_MS = 1000;

    private final UsbDeviceConnection connection;
    private final UsbInterface usbInterface;
    private final UsbEndpoint input;
    private final UsbEndpoint output;

    private SecurityKeyUsb(UsbDeviceConnection connection, UsbInterface usbInterface) {
        this.connection = connection;
        this.usbInterface = usbInterface;
        this.input = interruptEndpoint(usbInterface, UsbConstants.USB_DIR_IN);
        this.output = interruptEndpoint(usbInterface, UsbConstants.USB_DIR_OUT);
    }

    private static UsbEndpoint interruptEndpoint(UsbInterface usbInterface, int direction) {
        for (int i = 0; i < usbInterface.getEndpointCount(); i++) {
            UsbEndpoint endpoint = usbInterface.getEndpoint(i);
            if (endpoint.getType() == UsbConstants.USB_ENDPOINT_XFER_INT
                    && endpoint.getDirection() == direction) {
                return endpoint;
            }
        }
        return null;
    }

    private static boolean isCandidate(UsbInterface usbInterface) {
        return usbInterface.getInterfaceClass() == UsbConstants.USB_CLASS_HID
                && usbInterface.getInterfaceSubclass() == 0
                && usbInterface.getInterfaceProtocol() == 0
                && interruptEndpoint(usbInterface, UsbConstants.USB_DIR_IN) != null;
    }

    public static String[] candidates(Context context) {
        UsbManager manager = context.getSystemService(UsbManager.class);
        ArrayList<String> result = new ArrayList<>();
        if (manager != null) {
            for (UsbDevice device : manager.getDeviceList().values()) {
                for (int i = 0; i < device.getInterfaceCount(); i++) {
                    if (isCandidate(device.getInterface(i))) {
                        result.add(device.getDeviceName() + "#" + i);
                    }
                }
            }
        }
        return result.toArray(new String[0]);
    }

    private static synchronized boolean requestPermission(
            Context context, UsbManager manager, UsbDevice device) {
        if (manager.hasPermission(device)) {
            return true;
        }
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return false;
        }
        String action = context.getPackageName() + ".USB_PERMISSION." + UUID.randomUUID();
        CountDownLatch completed = new CountDownLatch(1);
        BroadcastReceiver receiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context ignored, Intent response) {
                if (action.equals(response.getAction())) {
                    completed.countDown();
                }
            }
        };
        IntentFilter filter = new IntentFilter(action);
        if (Build.VERSION.SDK_INT >= 33) {
            context.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED);
        } else {
            context.registerReceiver(receiver, filter);
        }
        PendingIntent pending = PendingIntent.getBroadcast(context, 0,
                new Intent(action).setPackage(context.getPackageName()),
                PendingIntent.FLAG_ONE_SHOT | PendingIntent.FLAG_MUTABLE);
        try {
            manager.requestPermission(device, pending);
            return completed.await(30, TimeUnit.SECONDS) && manager.hasPermission(device);
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
            return false;
        } finally {
            pending.cancel();
            context.unregisterReceiver(receiver);
        }
    }

    public static SecurityKeyUsb open(Context context, String path) {
        int separator = path.lastIndexOf('#');
        if (separator <= 0) {
            return null;
        }
        UsbManager manager = context.getSystemService(UsbManager.class);
        if (manager == null) {
            return null;
        }
        UsbDevice device = manager.getDeviceList().get(path.substring(0, separator));
        try {
            int index = Integer.parseInt(path.substring(separator + 1));
            if (device == null || index < 0 || index >= device.getInterfaceCount()) {
                return null;
            }
            UsbInterface usbInterface = device.getInterface(index);
            if (!isCandidate(usbInterface) || !requestPermission(context, manager, device)) {
                return null;
            }
            UsbDeviceConnection connection = manager.openDevice(device);
            if (connection == null) {
                return null;
            }
            boolean transferred = false;
            try {
                if (!connection.claimInterface(usbInterface, true)) {
                    return null;
                }
                SecurityKeyUsb key = new SecurityKeyUsb(connection, usbInterface);
                transferred = true;
                return key;
            } finally {
                if (!transferred) {
                    connection.close();
                }
            }
        } catch (IllegalArgumentException | SecurityException unavailable) {
            return null;
        }
    }

    public byte[] reportDescriptor() {
        byte[] report = new byte[4096];
        // Standard interface GET_DESCRIPTOR for the HID report descriptor.
        int size = connection.controlTransfer(0x81, 0x06, 0x2200,
                usbInterface.getId(), report, report.length, TIMEOUT_MS);
        return (size > 0) ? Arrays.copyOf(report, size) : null;
    }

    public byte[] read(int length, int timeout) {
        byte[] report = new byte[length];
        int size = connection.bulkTransfer(input, report, length,
                (timeout < 0) ? 0 : Math.max(timeout, 1));
        return (size == length) ? report : null;
    }

    public int write(byte[] report) {
        if (output != null) {
            return connection.bulkTransfer(output, report, report.length, TIMEOUT_MS);
        }
        // HID SET_REPORT (Output, report ID zero) for devices without interrupt OUT.
        return connection.controlTransfer(0x21, 0x09, 0x0200,
                usbInterface.getId(), report, report.length, TIMEOUT_MS);
    }

    public void close() {
        connection.releaseInterface(usbInterface);
        connection.close();
    }
}
