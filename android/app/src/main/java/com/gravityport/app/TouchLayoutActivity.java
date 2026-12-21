package com.gravityport.app;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Insets;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.PopupWindow;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

public final class TouchLayoutActivity extends Activity implements TouchControls.Editor {
    private static final String STATE_LAYOUT = "touch_layout";
    private static final String STATE_VERSION = "layout_version";
    private static final String STATE_TOOLBAR_BOTTOM = "toolbar_bottom";
    private TouchLayout draft;
    private TouchControls controls;
    private FrameLayout preview;
    private LinearLayout toolbar;
    private PopupWindow toolbarPopup;
    private boolean toolbarBottom;
    private int toolbarTop;
    private SeekBar size;
    private SeekBar opacity;
    private TextView sizeLabel;
    private boolean resumed;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        float[] saved = state == null ? null : state.getFloatArray(STATE_LAYOUT);
        draft = saved == null ? TouchLayout.load(this)
                : new TouchLayout(saved, state.getInt(STATE_VERSION, state.getBoolean("legacy") ? 1 : 2));
        toolbarBottom = state != null && state.getBoolean(STATE_TOOLBAR_BOTTOM);
        controls = new TouchControls(this, null, draft, this);

        preview = new FrameLayout(this);
        preview.setBackgroundColor(0xFF101820);
        toolbar = new LinearLayout(this);
        toolbar.setGravity(Gravity.CENTER_VERTICAL);
        toolbar.setBackgroundColor(0xFF1B2A39);
        toolbar.setPadding(dp(8), 0, dp(8), 0);
        toolbarPopup = new PopupWindow(toolbar, 0, 0, false);
        toolbarPopup.setAnimationStyle(0);
        sizeLabel = label("Select a control to resize");
        size = slider("Selected control size", 100, 35, controls::resizeSelected, 65);
        size.setEnabled(false);
        opacity = slider("Control opacity", 75, Math.round(draft.opacity() * 100) - 25,
                controls::setOpacity, 25);
        toolbar.addView(sizeLabel);
        toolbar.addView(size, new LinearLayout.LayoutParams(0, dp(48), 1));
        toolbar.addView(label("Opacity"));
        toolbar.addView(opacity, new LinearLayout.LayoutParams(0, dp(48), 1));
        toolbar.addView(button("Move bar", this::moveToolbar));
        toolbar.addView(button("Reset", this::reset));
        toolbar.addView(button("Done", this::saveAndFinish));
        preview.addOnLayoutChangeListener((v, l, t, r, b, oldL, oldT, oldR, oldB) -> {
            if (r - l != oldR - oldL || b - t != oldB - oldT) v.post(this::showPreview);
        });
        preview.setOnApplyWindowInsetsListener((v, insets) -> {
            v.post(this::showPreview);
            return insets;
        });
        setContentView(preview);
        enterImmersiveMode();
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private TextView label(String text) {
        TextView label = new TextView(this);
        label.setText(text);
        label.setTextColor(Color.WHITE);
        label.setMaxLines(2);
        label.setMaxWidth(dp(116));
        return label;
    }

    private Button button(String text, Runnable action) {
        Button button = new Button(this);
        button.setText(text);
        button.setOnClickListener(v -> action.run());
        return button;
    }

    private SeekBar slider(String name, int max, int progress,
                           java.util.function.Consumer<Float> onChange, int offset) {
        SeekBar slider = new SeekBar(this);
        slider.setContentDescription(name);
        slider.setMax(max);
        slider.setProgress(progress);
        slider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar bar, int position, boolean fromUser) {
                if (fromUser) onChange.accept((position + offset) / 100f);
            }
            @Override public void onStartTrackingTouch(SeekBar bar) {}
            @Override public void onStopTrackingTouch(SeekBar bar) {}
        });
        return slider;
    }

    @Override public void select(int key) {
        sizeLabel.setText(TouchControls.controlName(key) + " size");
        size.setEnabled(true);
        size.setProgress(Math.round(draft.scale(key) * 100) - 65);
    }

    @Override public void drag(boolean active, int top, int bottom) {
        if (active) {
            toolbar.setVisibility(View.INVISIBLE);
        } else {
            if (top < toolbarTop + toolbarPopup.getHeight() && bottom > toolbarTop) moveToolbar();
            toolbar.setVisibility(View.VISIBLE);
        }
    }

    private void moveToolbar() {
        toolbarBottom = !toolbarBottom;
        showToolbar();
    }

    private void reset() {
        draft.reset();
        controls.clearSelection();
        sizeLabel.setText("Select a control to resize");
        size.setEnabled(false);
        size.setProgress(35);
        opacity.setProgress(75);
        showPreview();
    }

    private void saveAndFinish() {
        if (draft.save(this)) finish();
        else Toast.makeText(this, "Could not save the touch layout", Toast.LENGTH_LONG).show();
    }

    private void showPreview() {
        if (!resumed || isFinishing() || isDestroyed() || preview.getWindowToken() == null
                || preview.getWidth() <= 0 || preview.getHeight() <= 0) return;
        toolbarPopup.dismiss();
        toolbar.setVisibility(View.VISIBLE);
        controls.show();
        showToolbar();
    }

    private void showToolbar() {
        Insets safe = TouchControls.safeInsets(preview);
        int width = Math.max(1, preview.getWidth() - safe.left - safe.right);
        int height = Math.max(1, Math.min(dp(52), preview.getHeight() - safe.top - safe.bottom));
        toolbarTop = toolbarBottom ? Math.max(safe.top, preview.getHeight() - safe.bottom - height) : safe.top;
        if (toolbarPopup.isShowing()) {
            toolbarPopup.update(safe.left, toolbarTop, width, height);
        } else {
            toolbarPopup.setWidth(width);
            toolbarPopup.setHeight(height);
            toolbarPopup.showAtLocation(preview, Gravity.TOP | Gravity.LEFT, safe.left, toolbarTop);
        }
    }

    private void enterImmersiveMode() {
        View decor = getWindow().getDecorView();
        if (Build.VERSION.SDK_INT >= 30) {
            getWindow().setDecorFitsSystemWindows(false);
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.systemBars());
            }
        } else {
            decor.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        }
    }

    @Override protected void onResume() {
        super.onResume();
        resumed = true;
        enterImmersiveMode();
        preview.post(this::showPreview);
    }

    @Override protected void onPause() {
        resumed = false;
        toolbarPopup.dismiss();
        controls.hide();
        super.onPause();
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putFloatArray(STATE_LAYOUT, draft.snapshot());
        state.putInt(STATE_VERSION, draft.version());
        state.putBoolean(STATE_TOOLBAR_BOTTOM, toolbarBottom);
    }
}
