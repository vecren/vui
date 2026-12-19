package io.vui;

import android.app.Activity;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Build;
import android.view.Window;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.window.BackEvent;
import android.window.OnBackAnimationCallback;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;

public class VuiActivity extends Activity {
    private VuiView view;
    private boolean resumed;
    private OnBackInvokedCallback backCallback;

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().requestFeature(Window.FEATURE_NO_TITLE);
        enableEdgeToEdge();
        onCreateContent();
    }

    protected void onCreateContent() {
        attachVuiView();
    }

    protected final void attachVuiView() {
        if (view != null) return;
        view = new VuiView(this);
        if (getIntent().getBooleanExtra("vui.diagnostics", false)) view.setDiagnosticsEnabled(true);
        setContentView(view);
        if (resumed) view.setActive(true);
    }

    @SuppressWarnings("deprecation")
    private void enableEdgeToEdge() {
        Window window = getWindow();
        window.addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS);
        window.clearFlags(WindowManager.LayoutParams.FLAG_TRANSLUCENT_STATUS |
            WindowManager.LayoutParams.FLAG_TRANSLUCENT_NAVIGATION);
        window.setStatusBarColor(Color.TRANSPARENT);
        window.setNavigationBarColor(Color.TRANSPARENT);
        window.setNavigationBarDividerColor(Color.TRANSPARENT);
        window.setStatusBarContrastEnforced(false);
        window.setNavigationBarContrastEnforced(false);
        WindowManager.LayoutParams attributes = window.getAttributes();
        window.setDecorFitsSystemWindows(false);
        attributes.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        window.setAttributes(attributes);
    }

    static void setSystemBarIcons(Window window, boolean darkStatus, boolean darkNavigation) {
        // The native application can set the icons before the view is attached.
        window.getDecorView();
        WindowInsetsController controller = window.getInsetsController();
        if (controller == null) return;
        int status = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS;
        int navigation = WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
        controller.setSystemBarsAppearance((darkStatus ? status : 0) | (darkNavigation ? navigation : 0),
            status | navigation);
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        if (view != null) view.setActive(true);
    }

    @Override
    protected void onPause() {
        resumed = false;
        if (view != null) {
            view.cancelBackGesture();
            view.setActive(false);
        }
        super.onPause();
    }

    protected final void detachVuiView() {
        if (view == null) return;
        setBackEnabled(false);
        view.cancelBackGesture();
        if (resumed) view.setActive(false);
        view.close();
        if (view.getParent() instanceof android.view.ViewGroup)
            ((android.view.ViewGroup) view.getParent()).removeView(view);
        view = null;
    }

    @Override
    protected void onDestroy() {
        detachVuiView();
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        if (view == null || !view.back()) super.onBackPressed();
    }

    void setBackEnabled(boolean enabled) {
        if (Build.VERSION.SDK_INT < 33) return;
        if (enabled && backCallback == null) {
            backCallback = Build.VERSION.SDK_INT >= 34 ? animatedBackCallback() : this::invokeBack;
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, backCallback);
        } else if (!enabled && backCallback != null) {
            getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(backCallback);
            backCallback = null;
        }
    }

    private void invokeBack() {
        if (view == null || !view.back()) finish();
    }

    private OnBackInvokedCallback animatedBackCallback() {
        return new OnBackAnimationCallback() {
            @Override public void onBackStarted(BackEvent event) {
                if (view != null) view.beginBackGesture();
            }

            @Override public void onBackProgressed(BackEvent event) {
                if (view != null) view.progressBackGesture(event.getProgress());
            }

            @Override public void onBackCancelled() {
                if (view != null) view.cancelBackGesture();
            }

            @Override public void onBackInvoked() { invokeBack(); }
        };
    }
}
