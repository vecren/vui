package io.vui;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.os.Build;
import android.os.Bundle;
import android.text.Editable;
import android.text.Selection;
import android.text.SpannableStringBuilder;
import android.text.InputType;
import android.view.Choreographer;
import android.view.HapticFeedbackConstants;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.ViewConfiguration;
import android.view.WindowInsets;
import android.view.WindowInsetsAnimation;
import android.view.accessibility.AccessibilityNodeProvider;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.HashSet;
import java.util.List;

public final class VuiView extends SurfaceView implements SurfaceHolder.Callback2, Choreographer.FrameCallback {
    static { System.loadLibrary("vui_android"); }

    private final Handler handler = new Handler(Looper.getMainLooper());
    private static final int REQUEST_FRAME = 1 << 10;
    private static final int RENDERER_WAKE = 1, APPLICATION_WAKE = 2;
    private final AtomicInteger posted = new AtomicInteger();
    private final TimelineCallback timeline = Build.VERSION.SDK_INT >= 33 ? new TimelineCallback(this) : null;
    private final Runnable advance = () -> {
        pump(posted.getAndSet(0) == RENDERER_WAKE);
    };
    private final Runnable timedAdvance = () -> pump(true);
    private final RuntimeWatch runtimeWatch = new RuntimeWatch(this::scheduleRendererPump);
    private final Runnable hideTextInput = this::hideTextInputIfIdle;
    private final VuiAccessibility accessibility;
    private long handle;
    private long frameSequence;
    private boolean imeFramePending;
    private long imeSample, imeExpected, imeDeadline, imeVsyncId;
    private boolean framePending, surfaceAvailable;
    private long textSession, textRevision;
    private boolean textSearchAction, textSecure;
    private EditorConnection editor;
    private SecureEditorConnection secureEditor;
    private boolean applyingText, imeVisible;
    private final HashSet<WindowInsetsAnimation> keyboardAnimations = new HashSet<>();
    private android.graphics.Insets currentKeyboard = android.graphics.Insets.NONE;
    private android.graphics.Insets targetKeyboard = android.graphics.Insets.NONE;

    public VuiView(Context context) {
        super(context);
        accessibility = new VuiAccessibility(this);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
        setFocusable(true);
        setFocusableInTouchMode(true);
        getHolder().addCallback(this);
        handle = nativeCreate(this);
        if (handle == 0) throw new IllegalStateException("Vui application creation failed");
        setOnApplyWindowInsetsListener((view, insets) -> {
            if (handle == 0) return insets;
            long session = textSession;
            boolean visible = insets.isVisible(WindowInsets.Type.ime());
            applyMetrics(insets);
            boolean dismissed = imeVisible && !visible && session != 0;
            imeVisible = visible;
            if (dismissed) nativeImeDismissed(handle, session);
            schedulePump();
            return insets;
        });
        setWindowInsetsAnimationCallback(new WindowInsetsAnimation.Callback(WindowInsetsAnimation.Callback.DISPATCH_MODE_CONTINUE_ON_SUBTREE) {
            @Override public void onPrepare(WindowInsetsAnimation animation) {
                if ((animation.getTypeMask() & WindowInsets.Type.ime()) != 0) keyboardAnimations.add(animation);
            }

            @Override public void onEnd(WindowInsetsAnimation animation) {
                if (!keyboardAnimations.remove(animation) || !keyboardAnimations.isEmpty()) return;
                currentKeyboard = targetKeyboard;
                updateMetrics(getRootWindowInsets());
                schedulePump();
            }

            @Override public WindowInsets onProgress(WindowInsets insets, List<WindowInsetsAnimation> animations) {
                currentKeyboard = insets.getInsets(WindowInsets.Type.ime());
                if (keyboardAnimations.isEmpty()) targetKeyboard = currentKeyboard;
                updateMetrics(insets);
                // Keep a vsync available while the renderer finishes the previous IME frame.
                if (!keyboardAnimations.isEmpty()) requestFrame();
                schedulePump();
                return insets;
            }
        });
        requestFocus();
    }

    public void schedulePump() {
        schedulePump(APPLICATION_WAKE);
    }

    void setDiagnosticsEnabled(boolean enabled) {
        if (handle != 0) nativeDiagnostics(handle, enabled);
    }

    public void scheduleRendererPump() {
        schedulePump(RENDERER_WAKE);
    }

    int longPressTimeoutMillis() { return ViewConfiguration.getLongPressTimeout(); }

    boolean performLongPressFeedback() { return performHapticFeedback(HapticFeedbackConstants.LONG_PRESS); }

    private void schedulePump(int reason) {
        if (posted.getAndAccumulate(reason, Math::max) == 0) handler.post(advance);
    }

    private void pump() { pump(false); }

    private void pump(boolean technicalWake) {
        long now = System.nanoTime();
        if (imeFramePending) {
            imeFramePending = false;
            pump(now, imeSample, imeExpected, imeDeadline, imeVsyncId, ++frameSequence, technicalWake);
        } else {
            pump(now, now, 0, 0, -1, 0, technicalWake);
        }
    }

    private void pump(long now, long sample, long expected, long deadline, long vsyncId, long sequence,
                      boolean technicalWake) {
        if (handle == 0) return;
        handler.removeCallbacks(timedAdvance);
        long schedule = nativePump(handle, now, sample, expected, deadline, vsyncId, sequence, technicalWake);
        runtimeWatch.watch(schedule < 0 ? -1 : (int)(schedule >>> 32) - 1);
        if (getContext() instanceof VuiActivity) ((VuiActivity)getContext()).setBackEnabled(nativeCanBack(handle));
        if (schedule < 0 || !surfaceAvailable) accessibility.reset();
        else if (accessibility.enabled()) accessibility.publish(nativeSemantics(handle));
        if (schedule < 0) return;
        if ((schedule & REQUEST_FRAME) != 0) requestFrame();
        int wait = (int)schedule & (REQUEST_FRAME - 1);
        if (wait < 1000) handler.postDelayed(timedAdvance, Math.max(1, wait));
    }

    private void requestFrame() {
        if (framePending || !surfaceAvailable || handle == 0) return;
        framePending = true;
        if (timeline != null) timeline.post();
        else Choreographer.getInstance().postFrameCallback(this);
    }

    @Override
    public void doFrame(long time) {
        float refresh = getDisplay() == null ? 60 : getDisplay().getRefreshRate();
        pumpFrame(time, time + (long)(1_000_000_000.0 / Math.max(1, refresh)), 0, -1);
    }

    private void pumpFrame(long sample, long expected, long deadline, long vsyncId) {
        if (!framePending) return;
        framePending = false;
        if (!surfaceAvailable) return;
        if (keyboardAnimations.isEmpty()) {
            pump(System.nanoTime(), sample, expected, deadline, vsyncId, ++frameSequence, true);
            return;
        }
        // Choreographer dispatches vsync before this frame's animated insets.
        // Merge the two wakes so the renderer sees the latest keyboard position.
        imeFramePending = true;
        imeSample = sample;
        imeExpected = expected;
        imeDeadline = deadline;
        imeVsyncId = vsyncId;
        scheduleRendererPump();
    }

    private void cancelFrame() {
        imeFramePending = false;
        handler.removeCallbacks(timedAdvance);
        if (timeline != null) timeline.remove();
        else Choreographer.getInstance().removeFrameCallback(this);
        framePending = false;
    }

    private static final class TimelineCallback implements Choreographer.VsyncCallback {
        private final VuiView view;

        TimelineCallback(VuiView view) { this.view = view; }

        void post() { Choreographer.getInstance().postVsyncCallback(this); }
        void remove() { Choreographer.getInstance().removeVsyncCallback(this); }

        @Override
        public void onVsync(Choreographer.FrameData frame) {
            Choreographer.FrameTimeline preferred = frame.getPreferredFrameTimeline();
            view.pumpFrame(frame.getFrameTimeNanos(), preferred.getExpectedPresentationTimeNanos(),
                preferred.getDeadlineNanos(), preferred.getVsyncId());
        }
    }

    public void setActive(boolean active) {
        if (handle != 0) {
            if (!active) cancelFrame();
            nativeActive(handle, active);
            schedulePump();
        }
    }

    public boolean back() { return handle != 0 && nativeBack(handle); }

    void beginBackGesture() { if (handle != 0) nativeBackGesture(handle, 0, 0); }
    void progressBackGesture(float progress) { if (handle != 0) nativeBackGesture(handle, 1, progress); }
    void cancelBackGesture() { if (handle != 0) nativeBackGesture(handle, 2, 0); }

    public void close() {
        runtimeWatch.close();
        keyboardAnimations.clear();
        accessibility.detach();
        handler.removeCallbacksAndMessages(null);
        cancelFrame();
        posted.set(0);
        clearEditors();
        if (handle != 0) {
            long previous = handle;
            handle = 0;
            nativeDestroy(previous);
        }
        getHolder().removeCallback(this);
        setWindowInsetsAnimationCallback(null);
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (handle == 0) return;
        accessibility.attach();
        // A view added after the window gained focus may miss the original callbacks.
        nativeFocus(handle, isFocused());
        nativeWindowFocus(handle, hasWindowFocus());
        schedulePump();
    }

    @Override protected void onDetachedFromWindow() {
        if (handle != 0) nativeWindowFocus(handle, false);
        keyboardAnimations.clear();
        accessibility.detach();
        super.onDetachedFromWindow();
    }

    @Override public AccessibilityNodeProvider getAccessibilityNodeProvider() {
        return accessibility != null && accessibility.enabled() ? accessibility : super.getAccessibilityNodeProvider();
    }

    @Override public boolean dispatchHoverEvent(MotionEvent event) {
        return accessibility.hover(event) || super.dispatchHoverEvent(event);
    }

    boolean performSemantics(long session, int slot, long generation, long mount, long linkRevision, long link,
                             int action, int row, int column) {
        if (handle == 0 || !surfaceAvailable ||
            !nativePerformSemantics(handle, session, slot, generation, mount, linkRevision, link, action, row, column))
            return false;
        schedulePump();
        return true;
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        if (handle == 0) return;
        surfaceAvailable = nativeSurface(handle, holder.getSurface());
        applyMetrics(getRootWindowInsets());
        schedulePump();
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (handle == 0) return;
        nativeResize(handle, width, height);
        applyMetrics(getRootWindowInsets());
        schedulePump();
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        surfaceAvailable = false;
        cancelFrame();
        accessibility.reset();
        if (handle != 0) nativeSurface(handle, null);
    }

    @Override
    public void surfaceRedrawNeeded(SurfaceHolder holder) {
        if (handle != 0) nativeRedraw(handle);
        pump();
    }

    @Override
    public void surfaceRedrawNeededAsync(SurfaceHolder holder, Runnable done) {
        if (handle == 0 || !surfaceAvailable) {
            done.run();
            return;
        }
        nativeRedrawAsync(handle, done);
        pump();
    }

    private void applyMetrics(WindowInsets insets) {
        // Android dispatches the destination before the first animated inset.
        targetKeyboard = insets == null ? android.graphics.Insets.NONE : insets.getInsets(WindowInsets.Type.ime());
        if (keyboardAnimations.isEmpty()) currentKeyboard = targetKeyboard;
        updateMetrics(insets);
    }

    private void updateMetrics(WindowInsets insets) {
        if (handle == 0) return;
        android.graphics.Insets safe = insets == null ? android.graphics.Insets.NONE :
            insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
        float refresh = getDisplay() == null ? 60 : getDisplay().getRefreshRate();
        nativeMetrics(handle, getResources().getDisplayMetrics().density,
            getResources().getConfiguration().fontScale, refresh, safe.left, safe.top, safe.right, safe.bottom,
            currentKeyboard.left, currentKeyboard.top, currentKeyboard.right, currentKeyboard.bottom,
            targetKeyboard.left, targetKeyboard.top, targetKeyboard.right, targetKeyboard.bottom);
    }

    private void pointer(MotionEvent event, int index, int action, boolean history) {
        int count = history ? event.getHistorySize() : 0;
        long[] times = new long[count];
        float[] points = new float[count * 3];
        for (int i = 0; i < count; ++i) {
            times[i] = event.getHistoricalEventTime(i) * 1_000_000;
            points[i * 3] = event.getHistoricalX(index, i);
            points[i * 3 + 1] = event.getHistoricalY(index, i);
            points[i * 3 + 2] = event.getHistoricalPressure(index, i);
        }
        nativePointer(handle, action, event.getPointerId(index), event.getToolType(index),
            event.getDeviceId(), action == MotionEvent.ACTION_BUTTON_PRESS || action == MotionEvent.ACTION_BUTTON_RELEASE ?
                event.getActionButton() : event.getButtonState(), event.getMetaState(), event.getEventTime() * 1_000_000,
            event.getX(index), event.getY(index), event.getPressure(index), times, points);
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (handle == 0) return false;
        requestUnbufferedDispatch(event);
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN ||
            action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
                for (int i = 0; i < event.getPointerCount(); ++i)
                    if (i != event.getActionIndex()) pointer(event, i, MotionEvent.ACTION_MOVE, false);
            }
            pointer(event, event.getActionIndex(), action, false);
        } else {
            for (int i = 0; i < event.getPointerCount(); ++i) pointer(event, i, action, true);
        }
        if (action == MotionEvent.ACTION_DOWN) requestFocus();
        pump();
        return true;
    }

    @Override
    public boolean onGenericMotionEvent(MotionEvent event) {
        if (handle == 0) return false;
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_SCROLL) {
            ViewConfiguration configuration = ViewConfiguration.get(getContext());
            float horizontal = configuration.getScaledHorizontalScrollFactor();
            float vertical = configuration.getScaledVerticalScrollFactor();
            nativeWheel(handle, event.getDeviceId(), event.getX(), event.getY(),
                event.getAxisValue(MotionEvent.AXIS_HSCROLL) * horizontal,
                event.getAxisValue(MotionEvent.AXIS_VSCROLL) * vertical,
                event.getEventTime() * 1_000_000, event.getMetaState());
        } else if (action == MotionEvent.ACTION_HOVER_ENTER || action == MotionEvent.ACTION_HOVER_MOVE ||
                   action == MotionEvent.ACTION_HOVER_EXIT || action == MotionEvent.ACTION_BUTTON_PRESS ||
                   action == MotionEvent.ACTION_BUTTON_RELEASE) {
            pointer(event, event.getActionIndex(), action, true);
        } else return super.onGenericMotionEvent(event);
        pump();
        return true;
    }

    @Override
    public boolean onKeyDown(int code, KeyEvent event) {
        if (handle == 0 || code == KeyEvent.KEYCODE_BACK) return super.onKeyDown(code, event);
        boolean accepted = nativeKey(handle, code, true, event.getRepeatCount() != 0,
            event.getMetaState(), event.getDeviceId(), event.getEventTime() * 1_000_000);
        int character = event.getUnicodeChar();
        if (textSession != 0 && isTextKey(event, character)) {
            InputConnection connection = textSecure ? currentSecureEditor() : editor;
            if (connection == null) connection = onCreateInputConnection(new EditorInfo());
            if (connection != null)
                accepted |= connection.commitText(new String(Character.toChars(character)), 1);
        }
        pump();
        return accepted || super.onKeyDown(code, event);
    }

    private static boolean isTextKey(KeyEvent event, int character) {
        return character >= 32 && character <= Character.MAX_CODE_POINT &&
            !event.isCtrlPressed() && !event.isAltPressed();
    }

    @Override
    public boolean onKeyUp(int code, KeyEvent event) {
        if (handle == 0 || code == KeyEvent.KEYCODE_BACK) return super.onKeyUp(code, event);
        boolean accepted = nativeKey(handle, code, false, false, event.getMetaState(),
            event.getDeviceId(), event.getEventTime() * 1_000_000);
        pump();
        return accepted || super.onKeyUp(code, event);
    }

    @Override
    protected void onFocusChanged(boolean focused, int direction, android.graphics.Rect previous) {
        super.onFocusChanged(focused, direction, previous);
        if (handle != 0) {
            nativeFocus(handle, focused);
            schedulePump();
        }
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (handle != 0) {
            nativeWindowFocus(handle, focused);
            schedulePump();
        }
    }

    @Override
    public boolean onCheckIsTextEditor() { return textSession != 0; }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo attrs) {
        if (textSession == 0) return null;
        attrs.inputType = InputType.TYPE_CLASS_TEXT;
        attrs.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN |
            (textSearchAction ? EditorInfo.IME_ACTION_SEARCH : EditorInfo.IME_ACTION_DONE);
        if (textSecure) {
            attrs.inputType |= InputType.TYPE_TEXT_VARIATION_PASSWORD;
            attrs.imeOptions |= EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING;
            attrs.initialSelStart = attrs.initialSelEnd = 0;
            if (secureEditor != null) secureEditor.closeConnection();
            return currentSecureEditor();
        }
        if (editor == null) editor = new EditorConnection();
        attrs.initialSelStart = Selection.getSelectionStart(editor.editable);
        attrs.initialSelEnd = Selection.getSelectionEnd(editor.editable);
        attrs.extras = new Bundle();
        attrs.extras.putLong("io.vui.text.session", textSession);
        attrs.extras.putLong("io.vui.text.revision", textRevision);
        return editor;
    }

    private SecureEditorConnection currentSecureEditor() {
        if (secureEditor == null || !secureEditor.valid()) secureEditor = new SecureEditorConnection();
        return secureEditor;
    }

    private void clearEditors() {
        if (secureEditor != null) secureEditor.discard();
        secureEditor = null;
        editor = null;
    }

    private InputMethodManager inputMethod() {
        return (InputMethodManager)getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
    }

    private void hideTextInputIfIdle() {
        if (handle == 0 || textSession != 0) return;
        InputMethodManager imm = inputMethod();
        imm.hideSoftInputFromWindow(getWindowToken(), 0);
        imm.restartInput(this);
    }

    public void updateText(long session, long revision, String text, int anchor, int cursor, int composingStart,
                           int composingEnd, boolean searchAction, boolean secure) {
        if (handle == 0) return;
        boolean changed = textSession != session || textSecure != secure;
        boolean actionChanged = textSearchAction != searchAction;
        if (changed) clearEditors();
        textSession = session;
        textRevision = revision;
        textSearchAction = searchAction;
        textSecure = secure;
        handler.removeCallbacks(hideTextInput);
        if (session == 0) {
            // Focus handoff may replace this session in the same native pump.
            handler.post(hideTextInput);
            return;
        }
        InputMethodManager imm = inputMethod();
        if (!secure) {
            if (editor == null) editor = new EditorConnection();
            applyingText = true;
            BaseInputConnection.removeComposingSpans(editor.editable);
            editor.editable.replace(0, editor.editable.length(), text);
            Selection.setSelection(editor.editable, Math.max(0, Math.min(anchor, text.length())),
                Math.max(0, Math.min(cursor, text.length())));
            if (composingStart >= 0) editor.setComposingRegion(composingStart, composingEnd);
            applyingText = false;
        }
        if (changed || actionChanged) imm.restartInput(this);
        if (!secure)
            imm.updateSelection(this, anchor, cursor, BaseInputConnection.getComposingSpanStart(editor.editable),
                BaseInputConnection.getComposingSpanEnd(editor.editable));
        if (changed) imm.showSoftInput(this, InputMethodManager.SHOW_IMPLICIT);
    }

    public void updateTextRevision(long revision) { textRevision = revision; }

    public String readClipboard() {
        ClipboardManager clipboard = (ClipboardManager)getContext().getSystemService(Context.CLIPBOARD_SERVICE);
        ClipData data = clipboard.getPrimaryClip();
        return data == null || data.getItemCount() == 0 ? "" : data.getItemAt(0).coerceToText(getContext()).toString();
    }

    public void writeClipboard(String text) {
        ClipboardManager clipboard = (ClipboardManager)getContext().getSystemService(Context.CLIPBOARD_SERVICE);
        clipboard.setPrimaryClip(ClipData.newPlainText("", text));
    }

    public void finishHost() {
        if (getContext() instanceof Activity) ((Activity)getContext()).finish();
    }

    private void setSystemBarIcons(boolean darkStatus, boolean darkNavigation) {
        if (getContext() instanceof Activity)
            VuiActivity.setSystemBarIcons(((Activity)getContext()).getWindow(), darkStatus, darkNavigation);
    }

    private final class EditorConnection extends BaseInputConnection {
        final Editable editable = new SpannableStringBuilder();
        final long session = textSession;
        int batch;

        EditorConnection() {
            super(VuiView.this, true);
            Selection.setSelection(editable, 0);
        }

        private boolean valid() { return editor == this && session == textSession && handle != 0; }
        @Override public Editable getEditable() { return valid() ? editable : null; }
        @Override public boolean beginBatchEdit() { if (!valid()) return false; ++batch; return true; }
        @Override public boolean endBatchEdit() { if (!valid()) return false; if (batch > 0 && --batch == 0) changed(); return batch > 0; }

        private void changed() {
            if (applyingText || batch != 0 || !valid()) return;
            nativeText(handle, session, textRevision, editable.toString(),
                Selection.getSelectionStart(editable), Selection.getSelectionEnd(editable),
                getComposingSpanStart(editable), getComposingSpanEnd(editable));
            pump();
        }

        @Override public boolean commitText(CharSequence text, int cursor) {
            if (!beginBatchEdit()) return false;
            boolean result = super.commitText(text, cursor); endBatchEdit(); return result;
        }
        @Override public boolean setComposingText(CharSequence text, int cursor) {
            if (!beginBatchEdit()) return false;
            boolean result = super.setComposingText(text, cursor); endBatchEdit(); return result;
        }
        @Override public boolean setComposingRegion(int start, int end) {
            if (!beginBatchEdit()) return false;
            boolean result = super.setComposingRegion(start, end); endBatchEdit(); return result;
        }
        @Override public boolean finishComposingText() {
            if (!beginBatchEdit()) return false;
            boolean result = super.finishComposingText(); endBatchEdit(); return result;
        }
        @Override public boolean setSelection(int start, int end) {
            if (!beginBatchEdit()) return false;
            boolean result = super.setSelection(start, end); endBatchEdit(); return result;
        }
        @Override public boolean deleteSurroundingText(int before, int after) {
            if (!beginBatchEdit()) return false;
            boolean result = super.deleteSurroundingText(before, after); endBatchEdit(); return result;
        }
        @Override public boolean deleteSurroundingTextInCodePoints(int before, int after) {
            if (!beginBatchEdit()) return false;
            boolean result = super.deleteSurroundingTextInCodePoints(before, after); endBatchEdit(); return result;
        }
        @Override public boolean sendKeyEvent(KeyEvent event) {
            if (!valid()) return false;
            return event.getAction() == KeyEvent.ACTION_DOWN ? onKeyDown(event.getKeyCode(), event) :
                onKeyUp(event.getKeyCode(), event);
        }
        @Override public boolean performEditorAction(int action) {
            if (!valid()) return false;
            onKeyDown(KeyEvent.KEYCODE_ENTER, new KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_ENTER));
            onKeyUp(KeyEvent.KEYCODE_ENTER, new KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_ENTER));
            return true;
        }
    }

    private final class SecureEditorConnection extends BaseInputConnection {
        private final long session = textSession;
        private String composing;
        private int batch;
        private boolean closed;

        SecureEditorConnection() { super(VuiView.this, true); }

        private boolean valid() {
            return !closed && secureEditor == this && session == textSession && textSecure && handle != 0;
        }

        // BaseInputConnection reads surrounding text through getEditable().
        @Override public Editable getEditable() { return null; }
        @Override public boolean setComposingRegion(int start, int end) { return false; }
        @Override public boolean setSelection(int start, int end) { return false; }
        private void discard() { closed = true; composing = null; }
        @Override public void closeConnection() {
            boolean cancel = composing != null && valid();
            discard();
            if (cancel && nativeSecureText(handle, session, "", true, 0)) schedulePump();
        }
        @Override public boolean beginBatchEdit() {
            if (!valid()) return false;
            ++batch;
            return true;
        }
        @Override public boolean endBatchEdit() {
            if (!valid()) return false;
            if (batch > 0 && --batch == 0) pump();
            return batch > 0;
        }

        private void changed() {
            if (batch == 0) pump();
        }
        @Override public boolean commitText(CharSequence text, int cursor) {
            if (!valid() || text == null || !nativeSecureText(handle, session, text.toString(), false, 0))
                return false;
            composing = null;
            changed();
            return true;
        }
        @Override public boolean setComposingText(CharSequence text, int cursor) {
            if (!valid() || text == null) return false;
            String pending = text.toString();
            if (!nativeSecureText(handle, session, pending, true, cursor > 0 ? pending.length() : 0)) return false;
            composing = pending.isEmpty() ? null : pending;
            changed();
            return true;
        }
        @Override public boolean finishComposingText() {
            return valid() && (composing == null || commitText(composing, 1));
        }

        private boolean key(int code, boolean down, boolean repeat, int modifiers, int device, long time) {
            return valid() && nativeSecureKey(handle, session, code, down, repeat, modifiers, device, time);
        }
        private boolean tapKey(int code) {
            long now = System.nanoTime();
            if (!key(code, true, false, 0, 0, now)) return false;
            key(code, false, false, 0, 0, now);
            changed();
            return true;
        }
        @Override public boolean deleteSurroundingText(int before, int after) {
            if (!valid() || composing != null) return false;
            if (before == 1 && after == 0) return tapKey(KeyEvent.KEYCODE_DEL);
            if (before == 0 && after == 1) return tapKey(KeyEvent.KEYCODE_FORWARD_DEL);
            return before == 0 && after == 0;
        }
        @Override public boolean deleteSurroundingTextInCodePoints(int before, int after) {
            return deleteSurroundingText(before, after);
        }
        @Override public boolean sendKeyEvent(KeyEvent event) {
            if (!valid()) return false;
            int action = event.getAction();
            int character = event.getUnicodeChar();
            if (action == KeyEvent.ACTION_DOWN && isTextKey(event, character))
                return commitText(new String(Character.toChars(character)), 1);
            if (action != KeyEvent.ACTION_DOWN && action != KeyEvent.ACTION_UP) return false;
            if (!key(event.getKeyCode(), action == KeyEvent.ACTION_DOWN, event.getRepeatCount() != 0,
                     event.getMetaState(), event.getDeviceId(), event.getEventTime() * 1_000_000))
                return false;
            changed();
            return true;
        }
        @Override public boolean performEditorAction(int action) {
            return finishComposingText() && tapKey(KeyEvent.KEYCODE_ENTER);
        }
    }

    private static native long nativeCreate(VuiView view);
    private static native void nativeDestroy(long handle);
    private static native void nativeDiagnostics(long handle, boolean enabled);
    private static native boolean nativeSurface(long handle, Surface surface);
    private static native void nativeResize(long handle, int width, int height);
    private static native long nativePump(long handle, long now, long sample, long expected, long deadline, long vsyncId,
                                         long sequence, boolean technicalWake);
    private static native VuiAccessibility.Node[] nativeSemantics(long handle);
    private static native boolean nativePerformSemantics(long handle, long session, int slot, long generation,
        long mount, long linkRevision, long link, int action, int row, int column);
    private static native void nativeActive(long handle, boolean active);
    private static native void nativeFocus(long handle, boolean focused);
    private static native void nativeWindowFocus(long handle, boolean focused);
    private static native boolean nativeBack(long handle);
    private static native void nativeBackGesture(long handle, int phase, float progress);
    private static native boolean nativeCanBack(long handle);
    private static native void nativeRedraw(long handle);
    private static native void nativeRedrawAsync(long handle, Runnable done);
    private static native void nativeMetrics(long handle, float density, float fontScale, float refresh,
        int left, int top, int right, int bottom, int imeLeft, int imeTop, int imeRight, int imeBottom,
        int targetLeft, int targetTop, int targetRight, int targetBottom);
    private static native void nativePointer(long handle, int action, int pointer, int tool, int device,
        int buttons, int modifiers, long time, float x, float y, float pressure,
        long[] historyTimes, float[] history);
    private static native void nativeWheel(long handle, int device, float x, float y, float dxPixels, float dyPixels,
        long time, int modifiers);
    private static native boolean nativeKey(long handle, int code, boolean down, boolean repeat,
        int modifiers, int device, long time);
    private static native void nativeText(long handle, long session, long revision, String text,
        int anchor, int cursor, int composingStart, int composingEnd);
    private static native boolean nativeSecureText(long handle, long session, String text, boolean composing,
        int cursor);
    private static native boolean nativeSecureKey(long handle, long session, int code, boolean down, boolean repeat,
        int modifiers, int device, long time);
    private static native void nativeImeDismissed(long handle, long session);
}
