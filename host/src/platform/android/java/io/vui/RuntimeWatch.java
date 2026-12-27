package io.vui;

import android.os.Looper;
import android.os.MessageQueue;
import android.os.ParcelFileDescriptor;
import java.io.FileDescriptor;
import java.io.IOException;

final class RuntimeWatch implements MessageQueue.OnFileDescriptorEventListener {
    private final MessageQueue queue = Looper.getMainLooper().getQueue();
    private final Runnable wake;
    private ParcelFileDescriptor descriptor;
    private int source = -1;
    private boolean armed;

    RuntimeWatch(Runnable wake) { this.wake = wake; }

    void watch(int fd) {
        if (fd != source) {
            close();
            if (fd < 0) return;
            try {
                descriptor = ParcelFileDescriptor.fromFd(fd);
            } catch (IOException error) {
                throw new IllegalStateException("Unable to watch the UI runtime", error);
            }
            source = fd;
        }
        if (descriptor == null || armed) return;
        queue.addOnFileDescriptorEventListener(descriptor.getFileDescriptor(), EVENT_INPUT, this);
        armed = true;
    }

    @Override public int onFileDescriptorEvents(FileDescriptor fd, int events) {
        // Disarm until the next pump has consumed the runtime events.
        armed = false;
        wake.run();
        return 0;
    }

    void close() {
        if (descriptor == null) return;
        if (armed) queue.removeOnFileDescriptorEventListener(descriptor.getFileDescriptor());
        try {
            descriptor.close();
        } catch (IOException ignored) {
        }
        descriptor = null;
        source = -1;
        armed = false;
    }
}
