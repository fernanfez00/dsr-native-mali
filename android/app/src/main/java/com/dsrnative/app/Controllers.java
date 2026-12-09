package com.dsrnative.app;

import android.app.Activity;
import android.content.Context;
import android.hardware.input.InputManager;
import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Controllers: tells the native side about each one when it connects or changes (its name, ids, axes and their ranges,
 * and the remapping the player saved for it), so the right stick and triggers are read from the axes that controller
 * really uses (#148) and remapped buttons apply. The remapping lives in controllers.txt next to settings.txt, one line
 * per controller: its descriptor, a tab, then "A=k96,ZL=a17,RSTICK=a12,..." (k: key code, a: axis).
 */
final class Controllers {
    private Controllers() {}

    private static String sPath;  // controllers.txt
    private static InputManager sIm;
    private static InputManager.InputDeviceListener sListener;

    /** From SettingsMenu.configure (each activity): where the file is; sends every connected controller. */
    static void init(Activity a, String settingsPath) {
        File dir = new File(settingsPath).getParentFile();
        sPath = new File(dir, "controllers.txt").getPath();
        InputManager im = (InputManager) a.getSystemService(Context.INPUT_SERVICE);
        if (im == null) return;
        if (sIm != null && sListener != null) sIm.unregisterInputDeviceListener(sListener);
        sIm = im;
        sListener = new InputManager.InputDeviceListener() {
            @Override public void onInputDeviceAdded(int id) { send(id); }
            @Override public void onInputDeviceChanged(int id) { send(id); }
            @Override public void onInputDeviceRemoved(int id) { nativeSend(id, ""); }
        };
        im.registerInputDeviceListener(sListener, new Handler(Looper.getMainLooper()));
        for (int id : InputDevice.getDeviceIds()) send(id);
    }

    static void activityDestroyed() {
        if (sIm != null && sListener != null) sIm.unregisterInputDeviceListener(sListener);
        sIm = null;
        sListener = null;
    }

    static boolean isController(InputDevice d) {
        if (d == null || d.isVirtual()) return false;
        int s = d.getSources();
        return (s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    /** The connected controllers (for the remapping page). */
    static List<InputDevice> connected() {
        List<InputDevice> out = new ArrayList<>();
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (isController(d)) out.add(d);
        }
        return out;
    }

    static void send(int id) {
        InputDevice d = InputDevice.getDevice(id);
        if (!isController(d)) return;
        nativeSend(id, profile(d));
    }

    /** Sends every connected controller again (after the remapping changed). */
    static void sendAll() {
        for (InputDevice d : connected()) nativeSend(d.getId(), profile(d));
    }

    private static void nativeSend(int id, String p) {
        try {
            SettingsMenu.nativeControllerProfile(id, p);
        } catch (UnsatisfiedLinkError e) {
            // the native side is not loaded yet (before the game starts): it gets them at configure
        }
    }

    static String profile(InputDevice d) {
        StringBuilder axes = new StringBuilder();
        for (InputDevice.MotionRange r : d.getMotionRanges()) {
            if ((r.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) continue;
            if (axes.length() > 0) axes.append(',');
            axes.append(r.getAxis()).append(':').append(r.getMin()).append(':').append(r.getMax());
        }
        String name = d.getName() == null ? "" : d.getName().replace('\n', ' ');
        return "name=" + name + "\nvendor=" + String.format("%04x", d.getVendorId()) + "\nproduct="
                + String.format("%04x", d.getProductId()) + "\ndesc=" + d.getDescriptor() + "\naxes=" + axes
                + "\nmap=" + mapFor(d.getDescriptor());
    }

    // ---- controllers.txt -------------------------------------------------------------------------------------------

    static Map<String, String> loadAll() {
        Map<String, String> m = new LinkedHashMap<>();
        if (sPath == null) return m;
        File f = new File(sPath);
        if (!f.exists()) return m;
        try (FileInputStream in = new FileInputStream(f)) {
            byte[] b = new byte[(int) Math.min(f.length(), 1 << 20)];
            int n = 0, r;
            while (n < b.length && (r = in.read(b, n, b.length - n)) > 0) n += r;
            for (String line : new String(b, 0, n, StandardCharsets.UTF_8).split("\n")) {
                if (line.startsWith("#")) continue;
                int tab = line.indexOf('\t');
                if (tab > 0) m.put(line.substring(0, tab), line.substring(tab + 1).trim());
            }
        } catch (Exception e) {
            android.util.Log.w("DSRNative", "controllers.txt: could not read", e);
        }
        return m;
    }

    static String mapFor(String descriptor) {
        String v = loadAll().get(descriptor);
        return v == null ? "" : v;
    }

    /** Saves one controller's remapping ("" removes it); false when the file cannot be written. */
    static boolean save(String descriptor, String map) {
        if (sPath == null) return false;
        Map<String, String> all = loadAll();
        if (map == null || map.isEmpty()) all.remove(descriptor);
        else all.put(descriptor, map);
        StringBuilder sb = new StringBuilder(
                "# DSR Native controller remapping (Controls > Controller > Remap buttons): descriptor, tab, then\n"
                        + "# Switch button=k<Android key code> or a<axis>; RSTICK=a<axis> moves the right stick.\n");
        for (Map.Entry<String, String> e : all.entrySet()) sb.append(e.getKey()).append('\t').append(e.getValue()).append('\n');
        try (FileOutputStream out = new FileOutputStream(sPath)) {
            out.write(sb.toString().getBytes(StandardCharsets.UTF_8));
            return true;
        } catch (Exception e) {
            android.util.Log.w("DSRNative", "controllers.txt: could not write", e);
            return false;
        }
    }

    /** "A=k96,B=k97" -> ordered map. */
    static Map<String, String> parse(String map) {
        Map<String, String> m = new LinkedHashMap<>();
        if (map == null) return m;
        for (String e : map.split(",")) {
            int eq = e.indexOf('=');
            if (eq > 0 && eq + 1 < e.length()) m.put(e.substring(0, eq).trim(), e.substring(eq + 1).trim());
        }
        return m;
    }

    static String join(Map<String, String> m) {
        StringBuilder sb = new StringBuilder();
        for (Map.Entry<String, String> e : m.entrySet()) {
            if (sb.length() > 0) sb.append(',');
            sb.append(e.getKey()).append('=').append(e.getValue());
        }
        return sb.toString();
    }
}
