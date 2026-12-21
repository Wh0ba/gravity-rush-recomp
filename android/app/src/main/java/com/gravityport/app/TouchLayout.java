package com.gravityport.app;

import android.content.Context;
import android.util.AtomicFile;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.Arrays;

final class TouchLayout {
    private static final int VERSION = 2;
    private static final int CONTROL_COUNT = 13;
    private final float[] values;
    private boolean legacy;

    TouchLayout(float[] restored, boolean legacy) {
        this.legacy = legacy;
        values = restored != null && restored.length == 3 * CONTROL_COUNT + 1
                ? restored.clone() : new float[3 * CONTROL_COUNT + 1];
        if (restored == null || restored.length != values.length) reset();
    }

    void reset() {
        legacy = false;
        Arrays.fill(values, Float.NaN);
        setOpacity(1f);
    }

    float[] snapshot() { return values.clone(); }
    boolean isLegacy() { return legacy; }

    void migrateVerticalPositions(int safeHeight, int oldToolbarOffset) {
        if (!legacy) return;
        int offset = Math.min(oldToolbarOffset, safeHeight - 1);
        for (int key = 0; key < CONTROL_COUNT; key++) {
            if (Float.isFinite(y(key))) {
                values[key * 3 + 1] = (offset + y(key) * (safeHeight - offset)) / safeHeight;
            }
        }
        legacy = false;
    }
    float x(int key) { return values[key * 3]; }
    float y(int key) { return values[key * 3 + 1]; }
    float scale(int key) {
        float scale = values[key * 3 + 2];
        return Float.isFinite(scale) ? clamp(scale, 0.65f, 1.65f) : 1f;
    }
    float opacity() {
        float opacity = values[values.length - 1];
        return Float.isFinite(opacity) ? clamp(opacity, 0.25f, 1f) : 1f;
    }
    void setPosition(int key, float x, float y) {
        values[key * 3] = clamp(x, 0f, 1f);
        values[key * 3 + 1] = clamp(y, 0f, 1f);
    }
    void setScale(int key, float scale) { values[key * 3 + 2] = clamp(scale, 0.65f, 1.65f); }
    void setOpacity(float opacity) { values[values.length - 1] = clamp(opacity, 0.25f, 1f); }

    private static float clamp(float value, float low, float high) {
        return Math.max(low, Math.min(high, value));
    }

    private static AtomicFile file(Context context) {
        return new AtomicFile(new File(context.getFilesDir(), "touch_layout"));
    }

    static TouchLayout load(Context context) {
        try (DataInputStream in = new DataInputStream(file(context).openRead())) {
            int version = in.readInt();
            if (version == 1 || version == VERSION) {
                float[] data = new float[3 * CONTROL_COUNT + 1];
                for (int i = 0; i < data.length; i++) data[i] = in.readFloat();
                return new TouchLayout(data, version == 1);
            }
        } catch (IOException ignored) {
            // An absent or incomplete file uses the standard layout.
        }
        return new TouchLayout(null, false);
    }

    boolean save(Context context) {
        AtomicFile file = file(context);
        FileOutputStream stream = null;
        try {
            stream = file.startWrite();
            DataOutputStream out = new DataOutputStream(stream);
            out.writeInt(VERSION);
            for (float value : values) out.writeFloat(value);
            out.flush();
            file.finishWrite(stream);
            return true;
        } catch (IOException e) {
            if (stream != null) file.failWrite(stream);
            return false;
        }
    }
}
