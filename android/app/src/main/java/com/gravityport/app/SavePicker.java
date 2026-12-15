package com.gravityport.app;

import android.app.AlertDialog;
import android.content.DialogInterface;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.ListView;

final class SavePicker {
    interface Result {
        void accept(int slot, boolean overwriteConfirmed);
    }

    final long request;
    private final MainActivity activity;
    private final boolean saving;
    private final int[] ids;
    private final int[] occupied;
    private final String[] labels;
    private final int initialRow;
    private final Result result;
    private PickerDialog listDialog;
    private PickerDialog confirmDialog;
    private ListView list;
    private int overwriteRow;
    private boolean horizontalHeld;
    private boolean verticalHeld;

    SavePicker(MainActivity activity, long request, boolean saving, int focusId,
            int[] ids, int[] occupied, byte[][] metadata, Result result) {
        this.activity = activity;
        this.request = request;
        this.saving = saving;
        this.ids = ids;
        this.occupied = occupied;
        this.result = result;
        labels = new String[ids.length];
        int focus = 0;
        for (int i = 0; i < ids.length; i++) {
            if (ids[i] == focusId) focus = i;
            if (saving && occupied[i] == 0) {
                labels[i] = "Slot " + ids[i] + " (empty)";
            } else {
                String title = SaveTransfer.slotText(metadata[i], 0, 64);
                String subtitle = SaveTransfer.slotText(metadata[i], 64, 128);
                labels[i] = (title.isEmpty() ? "Slot " + ids[i] : title + " (slot " + ids[i] + ")")
                        + (subtitle.isEmpty() ? "" : "\n" + subtitle);
            }
        }
        initialRow = focus;
    }

    void show() {
        PickerDialog dialog = new PickerDialog();
        listDialog = dialog;
        dialog.setTitle(saving ? "Save game" : "Load game");
        list = new ListView(dialog.getContext());
        list.setAdapter(new ArrayAdapter<>(dialog.getContext(), android.R.layout.simple_list_item_1, labels));
        list.setOnItemClickListener((parent, view, position, id) -> {
            if (activeDialog() == dialog) select(position);
        });
        dialog.setView(list);
        dialog.setButton(AlertDialog.BUTTON_NEGATIVE, activity.getText(android.R.string.cancel),
                (DialogInterface.OnClickListener) null);
        if (!present(dialog)) return;
        dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setOnClickListener(view -> back(dialog));
        focusRow(initialRow);
    }

    void dismiss() {
        PickerDialog confirm = confirmDialog;
        PickerDialog picker = listDialog;
        confirmDialog = null;
        listDialog = null;
        if (confirm != null) confirm.dismiss();
        if (picker != null) picker.dismiss();
    }

    private PickerDialog activeDialog() {
        return confirmDialog != null ? confirmDialog : listDialog;
    }

    private boolean present(PickerDialog dialog) {
        try {
            dialog.show();
            return true;
        } catch (WindowManager.BadTokenException | WindowManager.InvalidDisplayException e) {
            Log.w("GravityPort", "Could not show the save picker", e);
            result.accept(-1, false);
            return false;
        }
    }

    private void focusRow(int position) {
        list.requestFocusFromTouch();
        list.setSelection(position);
    }

    private int focusedRow() {
        int position = list.getSelectedItemPosition();
        return position != ListView.INVALID_POSITION ? position : list.getFirstVisiblePosition();
    }

    private void select(int position) {
        if (!saving || occupied[position] == 0) {
            result.accept(ids[position], false);
            return;
        }
        overwriteRow = position;
        PickerDialog dialog = new PickerDialog();
        confirmDialog = dialog;
        dialog.setTitle("Overwrite save?");
        dialog.setMessage(labels[position]);
        dialog.setButton(AlertDialog.BUTTON_POSITIVE, "Overwrite", (DialogInterface.OnClickListener) null);
        dialog.setButton(AlertDialog.BUTTON_NEGATIVE, "Back", (DialogInterface.OnClickListener) null);
        if (!present(dialog)) return;
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(view -> {
            if (confirmDialog == dialog) result.accept(ids[position], true);
        });
        Button back = dialog.getButton(AlertDialog.BUTTON_NEGATIVE);
        back.setOnClickListener(view -> back(dialog));
        back.requestFocusFromTouch();
    }

    private void back(PickerDialog dialog) {
        if (activeDialog() != dialog) return;
        if (dialog == confirmDialog) {
            confirmDialog = null;
            dialog.dismiss();
            focusRow(overwriteRow);
        } else {
            result.accept(-1, false);
        }
    }

    private final class PickerDialog extends AlertDialog {
        private int pressedKey = KeyEvent.KEYCODE_UNKNOWN;
        private int pressedDevice;
        private long pressedAt;

        PickerDialog() {
            super(SavePicker.this.activity);
            setOwnerActivity(activity);
            setCanceledOnTouchOutside(false);
            setOnCancelListener(ignored -> back(this));
        }

        @Override
        public void onWindowFocusChanged(boolean hasFocus) {
            super.onWindowFocusChanged(hasFocus);
            if (!hasFocus) pressedKey = KeyEvent.KEYCODE_UNKNOWN;
        }

        @Override
        public boolean dispatchKeyEvent(KeyEvent event) {
            int code = event.getKeyCode();
            boolean cancel = code == KeyEvent.KEYCODE_BACK || code == KeyEvent.KEYCODE_BUTTON_B
                    || code == KeyEvent.KEYCODE_ESCAPE;
            if (!cancel && code != KeyEvent.KEYCODE_BUTTON_A && code != KeyEvent.KEYCODE_ENTER
                    && code != KeyEvent.KEYCODE_NUMPAD_ENTER && code != KeyEvent.KEYCODE_DPAD_CENTER) {
                return super.dispatchKeyEvent(event);
            }
            if (activeDialog() != this) return true;
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                pressedKey = code;
                pressedDevice = event.getDeviceId();
                pressedAt = event.getDownTime();
            } else if (event.getAction() == KeyEvent.ACTION_UP && pressedKey == code
                    && pressedDevice == event.getDeviceId() && pressedAt == event.getDownTime()) {
                pressedKey = KeyEvent.KEYCODE_UNKNOWN;
                if (event.isCanceled()) return true;
                if (cancel) {
                    back(this);
                } else {
                    View focused = getCurrentFocus();
                    if (focused instanceof Button) focused.performClick();
                    else if (this == listDialog) select(focusedRow());
                }
            }
            return true;
        }

        @Override
        public boolean dispatchGenericMotionEvent(MotionEvent event) {
            if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK) || event.getActionMasked() != MotionEvent.ACTION_MOVE) {
                return super.dispatchGenericMotionEvent(event);
            }
            if (activeDialog() != this) return true;
            for (int i = 0; i < event.getHistorySize(); i++) {
                horizontalHeld = moveStick(event.getHistoricalAxisValue(MotionEvent.AXIS_HAT_X, i),
                        event.getHistoricalAxisValue(MotionEvent.AXIS_X, i), horizontalHeld, true);
                verticalHeld = moveStick(event.getHistoricalAxisValue(MotionEvent.AXIS_HAT_Y, i),
                        event.getHistoricalAxisValue(MotionEvent.AXIS_Y, i), verticalHeld, false);
            }
            horizontalHeld = moveStick(event.getAxisValue(MotionEvent.AXIS_HAT_X),
                    event.getAxisValue(MotionEvent.AXIS_X), horizontalHeld, true);
            verticalHeld = moveStick(event.getAxisValue(MotionEvent.AXIS_HAT_Y),
                    event.getAxisValue(MotionEvent.AXIS_Y), verticalHeld, false);
            return true;
        }

        private boolean moveStick(float hat, float stick, boolean held, boolean horizontal) {
            if (Math.abs(hat) <= 0.25f && Math.abs(stick) <= 0.25f) return false;
            float axis = Math.abs(hat) >= 0.5f ? hat : stick;
            if (held || Math.abs(axis) < 0.5f) return held;
            if (horizontal && this == confirmDialog) {
                View focused = getCurrentFocus();
                if (focused instanceof Button) {
                    View next = focused.focusSearch(axis > 0 ? View.FOCUS_RIGHT : View.FOCUS_LEFT);
                    if (next instanceof Button) next.requestFocusFromTouch();
                }
            } else if (!horizontal && this == listDialog) {
                int next = focusedRow() + (axis > 0 ? 1 : -1);
                focusRow(Math.max(0, Math.min(ids.length - 1, next)));
            }
            return true;
        }
    }
}
