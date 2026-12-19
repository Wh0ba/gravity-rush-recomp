package com.gravityport.app;

import android.app.Dialog;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.drawable.ColorDrawable;
import android.os.Build;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.LayoutInflater;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.util.HashMap;
import java.util.Map;

final class SavePicker {
    private static final int HAT_HELD = 1;
    private static final int STICK_HELD = 2;
    private static final int ICON_MAX_BYTES = 2 * 1024 * 1024;
    private static final int ICON_MAX_SOURCE_EDGE = 2048;
    private static final int ICON_MAX_BITMAP_EDGE = 256;

    private enum Page { LIST, INFO, OVERWRITE }

    interface Result {
        void accept(int slot, boolean overwriteConfirmed);
    }

    final long request;
    private final MainActivity activity;
    private final boolean saving;
    private final Slot[] slots;
    private final Result result;
    private PickerDialog dialog;
    private FrameLayout pages;
    private ScrollView list;
    private ScrollView info;
    private View confirmation;
    private Button close;
    private Button decline;
    private TextView heading;
    private View infoHint;
    private Page page;
    private int selectedRow;
    private int horizontalHeld;
    private int verticalHeld;
    private int lastController = Integer.MIN_VALUE;
    private Thread thumbnailLoader;

    SavePicker(MainActivity activity, long request, boolean saving, int focusId,
            int[] ids, int[] occupied, byte[][] metadata, Result result) {
        this.activity = activity;
        this.request = request;
        this.saving = saving;
        this.result = result;
        slots = new Slot[ids.length];
        for (int i = 0; i < ids.length; i++) {
            if (ids[i] == focusId) selectedRow = i;
            slots[i] = new Slot(ids[i], occupied[i] != 0, metadata[i]);
        }
    }

    void show() {
        PickerDialog picker = new PickerDialog();
        dialog = picker;
        picker.setContentView(R.layout.save_picker_overlay);
        pages = picker.findViewById(R.id.save_picker_pages);
        list = picker.findViewById(R.id.save_picker_list);
        confirmation = picker.findViewById(R.id.save_picker_confirmation);
        close = picker.findViewById(R.id.save_picker_close);
        decline = picker.findViewById(R.id.save_picker_decline);
        heading = picker.findViewById(R.id.save_picker_title);
        infoHint = picker.findViewById(R.id.save_picker_info_hint);
        close.setOnClickListener(view -> back());
        decline.setOnClickListener(view -> back());
        picker.findViewById(R.id.save_picker_overwrite).setOnClickListener(view -> {
            if (dialog == picker && page == Page.OVERWRITE) {
                result.accept(slots[selectedRow].id, true);
            }
        });

        LinearLayout rows = picker.findViewById(R.id.save_picker_rows);
        LayoutInflater inflater = picker.getLayoutInflater();
        for (int i = 0; i < slots.length; i++) {
            Slot slot = slots[i];
            int position = i;
            slot.row = inflater.inflate(R.layout.save_picker_row, rows, false);
            slot.summary = slot.row.findViewById(R.id.save_picker_select_slot);
            slot.icon = slot.row.findViewById(R.id.save_picker_slot_icon);
            slot.infoButton = slot.row.findViewById(R.id.save_picker_info);
            ((TextView) slot.row.findViewById(R.id.save_picker_slot_title)).setText(slot.displayTitle());
            setOptionalText(slot.row.findViewById(R.id.save_picker_slot_date), slot.date);
            setOptionalText(slot.row.findViewById(R.id.save_picker_slot_subtitle), slot.subtitle);
            slot.summary.setOnClickListener(view -> select(position));
            slot.summary.setOnFocusChangeListener((view, hasFocus) -> {
                if (hasFocus && page == Page.LIST) markRow(position);
            });
            slot.infoButton.setVisibility(slot.occupied ? View.VISIBLE : View.GONE);
            slot.infoButton.setContentDescription(activity.getString(R.string.save_picker_info_slot, slot.id));
            slot.infoButton.setOnClickListener(view -> showInfo(position));
            slot.infoButton.setOnFocusChangeListener((view, hasFocus) -> {
                if (hasFocus && page == Page.LIST) markRow(position);
            });
            rows.addView(slot.row);
        }

        View content = picker.findViewById(R.id.save_picker_content);
        content.setOnApplyWindowInsetsListener((view, insets) -> {
            var cutout = insets.getDisplayCutout();
            if (cutout != null) {
                view.setPadding(cutout.getSafeInsetLeft(), cutout.getSafeInsetTop(),
                        cutout.getSafeInsetRight(), cutout.getSafeInsetBottom());
            } else {
                view.setPadding(0, 0, 0, 0);
            }
            return insets;
        });
        setPage(Page.LIST);
        markRow(selectedRow);
        list.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override
            public void onLayoutChange(View view, int left, int top, int right, int bottom,
                    int oldLeft, int oldTop, int oldRight, int oldBottom) {
                view.removeOnLayoutChangeListener(this);
                if (dialog == picker && page == Page.LIST) focusRow(selectedRow);
            }
        });
        try {
            picker.show();
            picker.applyImmersiveMode();
        } catch (WindowManager.BadTokenException | WindowManager.InvalidDisplayException e) {
            Log.w("GravityPort", "Could not show the save picker", e);
            result.accept(-1, false);
            return;
        }
        loadThumbnails(picker);
    }

    void dismiss() {
        PickerDialog picker = dialog;
        dialog = null;
        if (thumbnailLoader != null) {
            thumbnailLoader.interrupt();
            thumbnailLoader = null;
        }
        if (picker != null) picker.dismiss();
    }

    private void setPage(Page next) {
        page = next;
        dialog.pressedKey = KeyEvent.KEYCODE_UNKNOWN;
        list.setVisibility(next == Page.LIST ? View.VISIBLE : View.GONE);
        confirmation.setVisibility(next == Page.OVERWRITE ? View.VISIBLE : View.GONE);
        heading.setText(switch (next) {
            case LIST -> saving ? R.string.save_picker_save : R.string.save_picker_load;
            case INFO -> R.string.save_picker_info_title;
            case OVERWRITE -> R.string.save_picker_overwrite_title;
        });
        close.setVisibility(next == Page.OVERWRITE ? View.GONE : View.VISIBLE);
        close.setText(next == Page.LIST ? R.string.save_picker_close : R.string.save_picker_back);
        infoHint.setVisibility(next == Page.LIST && slots[selectedRow].occupied ? View.VISIBLE : View.GONE);
    }

    private void markRow(int position) {
        if (selectedRow != position) {
            slots[selectedRow].row.setSelected(false);
            selectedRow = position;
        }
        Slot slot = slots[position];
        slot.row.setSelected(true);
        infoHint.setVisibility(page == Page.LIST && slot.occupied ? View.VISIBLE : View.GONE);
    }

    private void focusRow(int position) {
        markRow(position);
        Slot slot = slots[position];
        slot.summary.requestFocusFromTouch();
        slot.row.requestRectangleOnScreen(new Rect(0, 0, slot.row.getWidth(), slot.row.getHeight()), true);
    }

    private boolean keepListFocusVisible(View focused) {
        Slot selected = slots[selectedRow];
        View target = focused == selected.infoButton ? focused : selected.summary;
        Rect visible = new Rect();
        if (target.getLocalVisibleRect(visible)) {
            if (focused == target) return true;
            focusRow(selectedRow);
        } else {
            for (int i = 0; i < slots.length; i++) {
                if (slots[i].summary.getLocalVisibleRect(visible)) {
                    focusRow(i);
                    break;
                }
            }
        }
        return false;
    }

    private void select(int position) {
        if (dialog == null || page != Page.LIST) return;
        Slot slot = slots[position];
        if (!saving || !slot.occupied) {
            result.accept(slot.id, false);
            return;
        }
        markRow(position);
        String title = slot.displayTitle();
        ((TextView) dialog.findViewById(R.id.save_picker_overwrite_slot))
                .setText(slot.subtitle.isEmpty() ? title : title + "\n" + slot.subtitle);
        setPage(Page.OVERWRITE);
        decline.requestFocusFromTouch();
    }

    private void showInfo(int position) {
        if (dialog == null || page != Page.LIST || !slots[position].occupied) return;
        markRow(position);
        Slot slot = slots[position];
        // A fresh ScrollView starts at the top even if the previous one was flinging.
        info = (ScrollView) dialog.getLayoutInflater().inflate(R.layout.save_picker_details, pages, false);
        ((TextView) info.findViewById(R.id.save_picker_detail_title)).setText(slot.displayTitle());
        setOptionalText(info.findViewById(R.id.save_picker_detail_date), slot.date);
        setOptionalText(info.findViewById(R.id.save_picker_detail_text), slot.detail);
        updateInfoIcon(slot);
        setPage(Page.INFO);
        pages.addView(info);
        close.requestFocusFromTouch();
    }

    private void back() {
        if (dialog == null) return;
        if (page == Page.LIST) {
            result.accept(-1, false);
        } else {
            int row = selectedRow;
            if (page == Page.INFO) {
                pages.removeView(info);
                info = null;
            }
            setPage(Page.LIST);
            focusRow(row);
        }
    }

    private static void setOptionalText(TextView view, String value) {
        view.setText(value);
        view.setVisibility(value.isEmpty() ? View.GONE : View.VISIBLE);
    }

    private void updateInfoIcon(Slot slot) {
        ImageView image = info.findViewById(R.id.save_picker_detail_icon);
        image.setImageBitmap(slot.thumbnail);
        image.setVisibility(slot.thumbnail == null ? View.GONE : View.VISIBLE);
    }

    private void loadThumbnails(PickerDialog picker) {
        Map<String, Bitmap> images = new HashMap<>();
        for (Slot slot : slots) {
            if (slot.iconName != null) images.put(slot.iconName, null);
        }
        if (images.isEmpty()) return;
        thumbnailLoader = new Thread(() -> {
            File files = activity.getExternalFilesDir(null);
            if (files != null) {
                // Keep the app0 root in sync with platform_android.cpp (only the ELF has a fallback).
                String app = BuildConfig.GR_BOOTSTRAP ? "decrypted-game" : "ux0/app/PCSA00011";
                for (Map.Entry<String, Bitmap> entry : images.entrySet()) {
                    if (Thread.currentThread().isInterrupted()) return;
                    entry.setValue(readThumbnail(files, app, entry.getKey()));
                }
            }
            activity.runOnUiThread(() -> {
                if (dialog != picker) return;
                thumbnailLoader = null;
                for (Slot slot : slots) {
                    if (slot.iconName == null) continue;
                    slot.thumbnail = images.get(slot.iconName);
                    if (slot.thumbnail != null) slot.icon.setImageBitmap(slot.thumbnail);
                }
                if (page == Page.INFO) updateInfoIcon(slots[selectedRow]);
            });
        }, "save-thumbnails");
        thumbnailLoader.start();
    }

    private static Bitmap readThumbnail(File files, String app, String icon) {
        try {
            File file = new File(files.getCanonicalFile(), app + "/sysdata/" + icon);
            if (!file.equals(file.getCanonicalFile()) || !file.isFile()) return null;
            try (FileInputStream input = new FileInputStream(file)) {
                long size = input.getChannel().size();
                if (size == 0 || size > ICON_MAX_BYTES) return null;
                BitmapFactory.Options options = new BitmapFactory.Options();
                options.inJustDecodeBounds = true;
                BitmapFactory.decodeFileDescriptor(input.getFD(), null, options);
                int edge = Math.max(options.outWidth, options.outHeight);
                if (!"image/png".equals(options.outMimeType) || options.outWidth < 1
                        || options.outHeight < 1 || edge > ICON_MAX_SOURCE_EDGE) return null;
                options.inSampleSize = 1;
                while (edge > ICON_MAX_BITMAP_EDGE * options.inSampleSize) options.inSampleSize *= 2;
                options.inJustDecodeBounds = false;
                return BitmapFactory.decodeFileDescriptor(input.getFD(), null, options);
            }
        } catch (IOException | SecurityException ignored) {
            return null;
        }
    }

    private final class Slot {
        final int id;
        final boolean occupied;
        final String title;
        final String subtitle;
        final String date;
        final String detail;
        final String iconName;
        View row;
        View summary;
        ImageView icon;
        Button infoButton;
        Bitmap thumbnail;

        Slot(int id, boolean occupied, byte[] metadata) {
            this.id = id;
            this.occupied = occupied;
            title = occupied ? SaveTransfer.slotText(metadata, 0x04, 64) : "";
            subtitle = occupied ? SaveTransfer.slotText(metadata, 0x44, 128) : "";
            date = occupied ? SaveTransfer.formatSlotDate(SaveTransfer.slotDate(metadata)) : "";
            detail = occupied ? SaveTransfer.slotString(metadata, 0xc4, 512) : "";
            iconName = occupied ? switch (SaveTransfer.slotString(metadata, 0x2c4, 64)) {
                case "app0:/sysdata/icon.png" -> "icon.png";
                case "app0:/sysdata/icon_autosave.png" -> "icon_autosave.png";
                case "app0:/sysdata/icon_empty.png" -> "icon_empty.png";
                default -> null;
            } : null;
        }

        String displayTitle() {
            return title.isEmpty()
                    ? activity.getString(occupied ? R.string.save_picker_slot : R.string.save_picker_empty_slot, id)
                    : activity.getString(R.string.save_picker_named_slot, id, title);
        }
    }

    private final class PickerDialog extends Dialog {
        private int pressedKey = KeyEvent.KEYCODE_UNKNOWN;
        private int pressedDevice;
        private long pressedAt;

        PickerDialog() {
            super(SavePicker.this.activity, android.R.style.Theme_Material_NoActionBar);
            setOwnerActivity(activity);
            setCanceledOnTouchOutside(false);
            requestWindowFeature(Window.FEATURE_NO_TITLE);
            Window window = getWindow();
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setFormat(PixelFormat.TRANSLUCENT);
            window.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            window.setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT);
            WindowManager.LayoutParams attributes = window.getAttributes();
            attributes.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                    ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                    : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            window.setAttributes(attributes);
        }

        @SuppressWarnings("deprecation")
        private void applyImmersiveMode() {
            Window window = getWindow();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                window.setDecorFitsSystemWindows(false);
                WindowInsetsController controller = window.getInsetsController();
                if (controller != null) {
                    controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                    controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                }
            } else {
                window.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_FULLSCREEN);
            }
        }

        @Override
        public void onWindowFocusChanged(boolean hasFocus) {
            super.onWindowFocusChanged(hasFocus);
            if (!hasFocus) {
                pressedKey = KeyEvent.KEYCODE_UNKNOWN;
            } else if (dialog == this) {
                applyImmersiveMode();
                if (page == Page.OVERWRITE) decline.requestFocusFromTouch();
            }
        }

        @Override
        public void onBackPressed() {
            if (dialog == this) back();
        }

        @Override
        public boolean dispatchKeyEvent(KeyEvent event) {
            int code = event.getKeyCode();
            boolean cancel = code == KeyEvent.KEYCODE_BACK || code == KeyEvent.KEYCODE_BUTTON_B
                    || code == KeyEvent.KEYCODE_ESCAPE;
            boolean details = code == KeyEvent.KEYCODE_BUTTON_Y;
            boolean activate = code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_ENTER
                    || code == KeyEvent.KEYCODE_NUMPAD_ENTER || code == KeyEvent.KEYCODE_DPAD_CENTER;
            if (!cancel && !details && !activate) {
                if (dialog == this && moveDpad(event)) return true;
                return super.dispatchKeyEvent(event);
            }
            if (dialog != this) return true;
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                pressedKey = code;
                pressedDevice = event.getDeviceId();
                pressedAt = event.getDownTime();
            } else if (event.getAction() == KeyEvent.ACTION_UP && pressedKey == code
                    && pressedDevice == event.getDeviceId() && pressedAt == event.getDownTime()) {
                pressedKey = KeyEvent.KEYCODE_UNKNOWN;
                if (event.isCanceled()) return true;
                if (cancel) {
                    back();
                } else {
                    View focused = getCurrentFocus();
                    if (page == Page.LIST) {
                        if (focused == close) {
                            if (activate) close.performClick();
                        } else if (keepListFocusVisible(focused)) {
                            if (details) showInfo(selectedRow);
                            else focused.performClick();
                        }
                    } else if (activate) {
                        if (focused instanceof Button) focused.performClick();
                        else back();
                    }
                }
            }
            return true;
        }

        private boolean moveDpad(KeyEvent event) {
            int code = event.getKeyCode();
            boolean horizontal = code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT;
            if (!horizontal && code != KeyEvent.KEYCODE_DPAD_UP && code != KeyEvent.KEYCODE_DPAD_DOWN) return false;
            if (page == Page.OVERWRITE && !horizontal) return false;
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                moveFocus(code == KeyEvent.KEYCODE_DPAD_RIGHT || code == KeyEvent.KEYCODE_DPAD_DOWN, horizontal);
            }
            return true;
        }

        @Override
        public boolean dispatchGenericMotionEvent(MotionEvent event) {
            if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK) || event.getActionMasked() != MotionEvent.ACTION_MOVE) {
                return super.dispatchGenericMotionEvent(event);
            }
            if (dialog != this) return true;
            int device = event.getDeviceId();
            if (lastController != device) {
                activity.nativeObserveSavePickerController(request, device);
                lastController = device;
            }
            for (int i = 0; i < event.getHistorySize(); i++) {
                horizontalHeld = moveAxis(event.getHistoricalAxisValue(MotionEvent.AXIS_HAT_X, i),
                        event.getHistoricalAxisValue(MotionEvent.AXIS_X, i), horizontalHeld, true);
                verticalHeld = moveAxis(event.getHistoricalAxisValue(MotionEvent.AXIS_HAT_Y, i),
                        event.getHistoricalAxisValue(MotionEvent.AXIS_Y, i), verticalHeld, false);
            }
            horizontalHeld = moveAxis(event.getAxisValue(MotionEvent.AXIS_HAT_X),
                    event.getAxisValue(MotionEvent.AXIS_X), horizontalHeld, true);
            verticalHeld = moveAxis(event.getAxisValue(MotionEvent.AXIS_HAT_Y),
                    event.getAxisValue(MotionEvent.AXIS_Y), verticalHeld, false);
            return true;
        }

        private int moveAxis(float hat, float stick, int held, boolean horizontal) {
            int nextHeld = (isHeld(hat, (held & HAT_HELD) != 0) ? HAT_HELD : 0)
                    | (isHeld(stick, (held & STICK_HELD) != 0) ? STICK_HELD : 0);
            int direction = axisPress(hat, stick, nextHeld & ~held);
            if (direction != 0) moveFocus(direction > 0, horizontal);
            return nextHeld;
        }

        private void moveFocus(boolean forward, boolean horizontal) {
            if (page == Page.OVERWRITE && horizontal) {
                View focused = getCurrentFocus();
                View from = focused instanceof Button ? focused : decline;
                View next = from.focusSearch(forward ? View.FOCUS_RIGHT : View.FOCUS_LEFT);
                if (next instanceof Button) next.requestFocusFromTouch();
                else if (focused != from) decline.requestFocusFromTouch();
            } else if (page == Page.LIST) {
                if (horizontal) {
                    Slot slot = slots[selectedRow];
                    boolean rtl = list.getLayoutDirection() == View.LAYOUT_DIRECTION_RTL;
                    if (forward != rtl && slot.occupied) slot.infoButton.requestFocusFromTouch();
                    else slot.summary.requestFocusFromTouch();
                } else {
                    int next = selectedRow + (forward ? 1 : -1);
                    focusRow(Math.max(0, Math.min(slots.length - 1, next)));
                }
            } else if (page == Page.INFO && !horizontal) {
                info.smoothScrollBy(0, (forward ? 1 : -1) * info.getHeight() / 4);
            }
        }
    }

    static int axisPress(float hat, float stick, int pressed) {
        if (pressed == 0) return 0;
        boolean hatPressed = (pressed & HAT_HELD) != 0;
        float edge = hatPressed ? hat : stick;
        float other = hatPressed ? stick : hat;
        // A duplicate report can arrive in the next sample, not just the same
        // one. Sub-threshold drift must not suppress a real button press.
        if (pressed != (HAT_HELD | STICK_HELD) && Math.abs(other) >= 0.5f
                && (edge > 0) == (other > 0)) return 0;
        return edge > 0 ? 1 : -1;
    }

    private static boolean isHeld(float axis, boolean wasHeld) {
        float magnitude = Math.abs(axis);
        return wasHeld ? magnitude > 0.25f : magnitude >= 0.5f;
    }
}
