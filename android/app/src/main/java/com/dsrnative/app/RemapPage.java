package com.dsrnative.app;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.List;
import java.util.Map;

/**
 * Controls > Controller > Remap buttons: for the connected controller, press the button (or push the trigger / stick)
 * that should do each Switch button's job. Saved per controller (its descriptor) in controllers.txt; applied at once.
 */
final class RemapPage {
    private RemapPage() {}

    /** The Switch buttons, in the order shown (name in controllers.txt, label). */
    private static final String[][] TARGETS = {
        {"A", "A"}, {"B", "B"}, {"X", "X"}, {"Y", "Y"}, {"L", "L"}, {"R", "R"}, {"ZL", "ZL"}, {"ZR", "ZR"},
        {"LS", "L3"}, {"RS", "R3"}, {"PLUS", "+"}, {"MINUS", "−"}, {"UP", "▲"}, {"DOWN", "▼"}, {"LEFT", "◀"},
        {"RIGHT", "▶"}, {"RSTICK", null},
    };

    private static final int BG = 0xF0181818, CARD = 0xFF2A2A2A, TEXT = 0xFFEDEDED, DIM = 0xFFA0A0A0, ACCENT = 0xFFE0B050;

    static void show(final Activity a) {
        List<InputDevice> pads = Controllers.connected();
        if (pads.isEmpty()) {
            android.widget.Toast.makeText(a, Strings.t("remap_none"), android.widget.Toast.LENGTH_LONG).show();
            return;
        }
        new RemapPage.Page(a, pads.get(0)).open();
    }

    private static final class Page {
        final Activity mA;
        final InputDevice mDev;
        final Map<String, String> mMap;
        Dialog mDialog;
        LinearLayout mList;
        TextView mPrompt;
        String mWaiting;  // the target being captured, or null
        float[] mRest;    // axis values when the capture started (index = axis id)

        Page(Activity a, InputDevice d) {
            mA = a;
            mDev = d;
            mMap = Controllers.parse(Controllers.mapFor(d.getDescriptor()));
        }

        int dp(float v) { return Math.round(v * mA.getResources().getDisplayMetrics().density); }

        TextView text(String s, int sp, int color, boolean bold) {
            TextView t = new TextView(mA);
            t.setText(s);
            t.setTextSize(sp);
            t.setTextColor(color);
            if (bold) t.setTypeface(t.getTypeface(), android.graphics.Typeface.BOLD);
            return t;
        }

        GradientDrawable rounded(int color) {
            GradientDrawable g = new GradientDrawable();
            g.setColor(color);
            g.setCornerRadius(dp(10));
            return g;
        }

        void open() {
            mDialog = new Dialog(mA, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
            mDialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
            LinearLayout root = new LinearLayout(mA);
            root.setOrientation(LinearLayout.VERTICAL);
            root.setBackgroundColor(BG);
            root.setPadding(dp(20), dp(16), dp(20), dp(16));
            root.addView(text(Strings.t("remap_title"), 20, TEXT, true));
            String name = mDev.getName() == null ? "" : mDev.getName();
            root.addView(text(Strings.t("remap_for", name), 13, DIM, false));
            mPrompt = text(Strings.t("remap_hint"), 14, ACCENT, true);
            mPrompt.setPadding(0, dp(8), 0, dp(8));
            root.addView(mPrompt);
            ScrollView sv = new ScrollView(mA);
            mList = new LinearLayout(mA);
            mList.setOrientation(LinearLayout.VERTICAL);
            sv.addView(mList);
            root.addView(sv, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
            LinearLayout buttons = new LinearLayout(mA);
            buttons.setOrientation(LinearLayout.HORIZONTAL);
            buttons.setPadding(0, dp(10), 0, 0);
            TextView reset = button(Strings.t("remap_reset"));
            reset.setOnClickListener(v -> {
                mMap.clear();
                mWaiting = null;
                save();
                mPrompt.setText(Strings.t("remap_reset_done"));
                fill();
            });
            TextView done = button(Strings.t("remap_done"));
            done.setOnClickListener(v -> mDialog.dismiss());
            LinearLayout.LayoutParams bl = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            bl.rightMargin = dp(8);
            buttons.addView(reset, bl);
            buttons.addView(done, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            root.addView(buttons);
            fill();
            mDialog.setContentView(root);
            // While a row waits: the next controller button, trigger or stick push is its new source. Otherwise the
            // controller moves through the page as usual (and B / Back closes it).
            mDialog.setOnKeyListener((dlg, code, ev) -> {
                if (mWaiting == null || !fromDevice(ev.getDeviceId())) return false;
                if (ev.getAction() != KeyEvent.ACTION_UP) return true;
                if (code == KeyEvent.KEYCODE_BACK && (ev.getSource() & InputDevice.SOURCE_GAMEPAD) != InputDevice.SOURCE_GAMEPAD) {
                    cancel();
                    return true;
                }
                assign("k" + code, KeyEvent.keyCodeToString(code).replace("KEYCODE_", ""));
                return true;
            });
            root.setFocusableInTouchMode(true);
            root.setOnGenericMotionListener((v, ev) -> onMotion(ev));
            GameActivity.showImmersive(mDialog);
            root.requestFocus();
        }

        boolean fromDevice(int id) { return id == mDev.getId(); }

        TextView button(String s) {
            TextView t = text(s, 15, TEXT, true);
            t.setGravity(Gravity.CENTER);
            t.setPadding(dp(12), dp(12), dp(12), dp(12));
            t.setBackground(rounded(CARD));
            t.setFocusable(true);
            t.setClickable(true);
            return t;
        }

        void fill() {
            mList.removeAllViews();
            for (final String[] t : TARGETS) {
                LinearLayout row = new LinearLayout(mA);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setPadding(dp(14), dp(10), dp(14), dp(10));
                row.setBackground(rounded(t[0].equals(mWaiting) ? 0xFF4A4030 : CARD));
                row.setFocusable(true);
                row.setClickable(true);
                String label = t[1] == null ? Strings.t("remap_rstick") : Strings.t("remap_button", t[1]);
                row.addView(text(label, 15, TEXT, true), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
                String src = mMap.get(t[0]);
                row.addView(text(src == null ? Strings.t("remap_default") : describe(src), 14, src == null ? DIM : ACCENT, false));
                row.setOnClickListener(v -> start(t[0], label));
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT);
                lp.topMargin = dp(6);
                mList.addView(row, lp);
            }
        }

        String describe(String src) {
            if (src.startsWith("k")) {
                try {
                    return KeyEvent.keyCodeToString(Integer.parseInt(src.substring(1))).replace("KEYCODE_", "");
                } catch (NumberFormatException e) {
                    return src;
                }
            }
            if (src.startsWith("a")) {
                try {
                    return MotionEvent.axisToString(Integer.parseInt(src.substring(1))).replace("AXIS_", "");
                } catch (NumberFormatException e) {
                    return src;
                }
            }
            return src;
        }

        void start(String target, String label) {
            mWaiting = target;
            mRest = null;
            mPrompt.setText("RSTICK".equals(target) ? Strings.t("remap_wait_stick") : Strings.t("remap_wait", label));
            fill();
            mList.getRootView().requestFocus();
        }

        void cancel() {
            mWaiting = null;
            mPrompt.setText(Strings.t("remap_hint"));
            fill();
        }

        boolean onMotion(MotionEvent ev) {
            if (mWaiting == null || !fromDevice(ev.getDeviceId())) return false;
            if ((ev.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) return false;
            List<InputDevice.MotionRange> ranges = mDev.getMotionRanges();
            if (mRest == null) {  // the first event: where each axis rests
                mRest = new float[64];
                for (InputDevice.MotionRange r : ranges) if (r.getAxis() < 64) mRest[r.getAxis()] = ev.getAxisValue(r.getAxis());
                return true;
            }
            boolean stick = "RSTICK".equals(mWaiting);
            int best = -1;
            float bestMove = 0;
            for (InputDevice.MotionRange r : ranges) {
                int ax = r.getAxis();
                if (ax >= 64 || (r.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) continue;
                if (ax == MotionEvent.AXIS_X || ax == MotionEvent.AXIS_Y) continue;  // the left stick stays the left stick
                if (stick && (ax == MotionEvent.AXIS_HAT_X || ax == MotionEvent.AXIS_HAT_Y)) continue;
                float span = Math.max(1e-3f, r.getMax() - r.getMin());
                float move = (ev.getAxisValue(ax) - mRest[ax]) / span;
                if (stick) move = Math.abs(move);  // the stick: pushed right (any way counts, X is picked below)
                if (move > bestMove) {
                    bestMove = move;
                    best = ax;
                }
            }
            if (best < 0 || bestMove < 0.4f) return true;
            if (stick) {
                // The stick's X axis: Z or RX (the partner, RZ or RY, is its Y).
                if (best == MotionEvent.AXIS_RZ) best = MotionEvent.AXIS_Z;
                else if (best == MotionEvent.AXIS_RY) best = MotionEvent.AXIS_RX;
            }
            assign("a" + best, MotionEvent.axisToString(best).replace("AXIS_", ""));
            return true;
        }

        void assign(String src, String label) {
            if (mWaiting == null) return;
            // One source per job: a source moved here leaves the button it did before.
            for (Map.Entry<String, String> e : new java.util.ArrayList<>(mMap.entrySet()))
                if (e.getValue().equals(src) && !e.getKey().equals(mWaiting)) mMap.remove(e.getKey());
            mMap.put(mWaiting, src);
            mWaiting = null;
            save();
            mPrompt.setText(Strings.t("remap_saved", label));
            fill();
        }

        void save() {
            if (!Controllers.save(mDev.getDescriptor(), Controllers.join(mMap))) {
                mPrompt.setText(Strings.t("remap_cant_save"));
                return;
            }
            Controllers.send(mDev.getId());
        }
    }
}
