package org.sandboxer.demo;

import android.content.Context;
import android.content.ComponentName;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.graphics.Insets;
import android.os.Build;
import android.os.Bundle;
import android.text.TextUtils;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.PopupMenu;
import android.widget.RelativeLayout;
import android.widget.TextView;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/** Touch controls outside the SDL surface, also usable with TalkBack. */
public class SandboxerActivity extends SDLActivity {
    private String variant;
    private float focusX = 0.5f;
    private float focusY = 0.5f;
    private boolean inspecting;
    private TextView inspector;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (mBrokenLibraries) return;
        try {
            // An activity alias may have separate metadata. The engine belongs to the concrete activity.
            ComponentName activity = new ComponentName(this, getClass());
            ActivityInfo info = getPackageManager().getActivityInfo(activity, PackageManager.GET_META_DATA);
            variant = info.metaData.getString("org.sandboxer.variant");
        } catch (PackageManager.NameNotFoundException error) {
            throw new IllegalStateException(error);
        }

        LinearLayout panel = new LinearLayout(this);
        panel.setId(View.generateViewId());
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(0xff172322);
        inspector = new TextView(this);
        inspector.setSingleLine();
        inspector.setEllipsize(TextUtils.TruncateAt.END);
        inspector.setPadding(dp(8), 0, dp(8), 0);
        inspector.setTextColor(0xffe6eded);
        inspector.setVisibility(View.GONE);
        panel.addView(inspector);

        LinearLayout row = new LinearLayout(this);
        panel.addView(row);
        addSimulationSelector(row);
        button(row, "Lecture / pause", v -> key(KeyEvent.KEYCODE_SPACE));
        button(row, "Un pas", v -> key(KeyEvent.KEYCODE_N));
        button(row, "Matière", this::materials);
        if (!"cpp-sdl2".equals(variant)) button(row, "Scène", this::scenes);
        button(row, "Réglages", this::settings);

        RelativeLayout.LayoutParams bottom = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bottom.addRule(RelativeLayout.ALIGN_PARENT_BOTTOM);
        mLayout.addView(panel, bottom);
        RelativeLayout.LayoutParams canvas = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        canvas.addRule(RelativeLayout.ABOVE, panel.getId());
        mSurface.setLayoutParams(canvas);
        if (Build.VERSION.SDK_INT >= 35) fitEdgeToEdgeWindow(mLayout);
    }

    // API 35 draws the target-35 activity behind the system bars and cutout.
    // Earlier versions already fit this window through its native decor.
    @android.annotation.TargetApi(35)
    private static void fitEdgeToEdgeWindow(View root) {
        root.setOnApplyWindowInsetsListener((view, insets) -> {
            Insets safe = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            view.setPadding(safe.left, safe.top, safe.right, safe.bottom);
            return insets;
        });
        root.requestApplyInsets();
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    protected final String simulationId() {
        return variant;
    }

    protected void addSimulationSelector(LinearLayout row) {}

    protected final void button(LinearLayout row, String title, View.OnClickListener listener) {
        Button control = new Button(this, null, android.R.attr.borderlessButtonStyle);
        control.setAllCaps(false);
        control.setText(title);
        control.setTextColor(0xffe6eded);
        control.setTextSize(14);
        control.setPadding(dp(2), 0, dp(2), 0);
        control.setOnClickListener(listener);
        row.addView(control, new LinearLayout.LayoutParams(0, dp(48), 1));
    }

    private static void key(int code) {
        onNativeKeyDown(code);
        onNativeKeyUp(code);
    }

    private static void action(PopupMenu menu, String title, Runnable run) {
        menu.getMenu().add(title).setOnMenuItemClickListener(item -> {
            run.run();
            return true;
        });
    }

    private void materials(View anchor) {
        PopupMenu menu = new PopupMenu(this, anchor);
        action(menu, "Sable", () -> key(KeyEvent.KEYCODE_1));
        action(menu, "Eau", () -> key(KeyEvent.KEYCODE_2));
        menu.show();
    }

    private void scenes(View anchor) {
        PopupMenu menu = new PopupMenu(this, anchor);
        if ("vases-communicants".equals(variant)) {
            action(menu, "U ouvert", () -> key(KeyEvent.KEYCODE_F1));
            action(menu, "U fermé", () -> key(KeyEvent.KEYCODE_F2));
            action(menu, "Sable", () -> key(KeyEvent.KEYCODE_F3));
            action(menu, "Basculer pression / gravité", () -> key(KeyEvent.KEYCODE_M));
        } else {
            action(menu, "Sable", () -> key(KeyEvent.KEYCODE_F1));
            action(menu, "Nuage", () -> key(KeyEvent.KEYCODE_F2));
            action(menu, "Basculer tuiles / grille entière", () -> key(KeyEvent.KEYCODE_M));
        }
        menu.show();
    }

    private void settings(View anchor) {
        PopupMenu menu = new PopupMenu(this, anchor);
        action(menu, "Accélérer", () -> key(KeyEvent.KEYCODE_EQUALS));
        action(menu, "Ralentir", () -> key(KeyEvent.KEYCODE_MINUS));
        action(menu, "Zoom avant", () -> zoom(1));
        action(menu, "Zoom arrière", () -> zoom(-1));
        action(menu, "Vue entière", () -> key(KeyEvent.KEYCODE_0));
        if (!"cpp-sdl2".equals(variant)) {
            action(menu, inspecting ? "Reprendre le pinceau" : "Inspecter un pixel", () -> {
                inspecting = !inspecting;
                showPixelInfo(getTitle());
                inspector.setVisibility(inspecting ? View.VISIBLE : View.GONE);
            });
        }
        action(menu, "Réinitialiser la scène", () -> key(KeyEvent.KEYCODE_R));
        menu.show();
    }

    private void zoom(int direction) {
        onNativeMouse(0, MotionEvent.ACTION_HOVER_MOVE,
                focusX * mSurface.getWidth(), focusY * mSurface.getHeight(), false);
        onNativeMouse(0, MotionEvent.ACTION_SCROLL, 0f, direction, false);
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new SDLSurface(context) {
            @Override
            public boolean onTouch(View view, MotionEvent event) {
                int action = event.getActionMasked();
                if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE) {
                    focusX = event.getX() / Math.max(1, getWidth());
                    focusY = event.getY() / Math.max(1, getHeight());
                    if (inspecting) {
                        onNativeMouse(0, MotionEvent.ACTION_HOVER_MOVE, event.getX(), event.getY(), false);
                    }
                }
                return inspecting || super.onTouch(view, event);
            }
        };
    }

    @Override
    protected void onTitleChanged(CharSequence title, int color) {
        super.onTitleChanged(title, color);
        if (inspector != null && inspecting) showPixelInfo(title);
    }

    private void showPixelInfo(CharSequence title) {
        String text = title == null ? "" : title.toString();
        int start = text.indexOf(" | ");
        inspector.setText(start >= 0 ? text.substring(start + 3) : "Touchez le pixel à inspecter");
    }
}
