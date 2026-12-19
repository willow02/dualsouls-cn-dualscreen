package com.radit.hkaux;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Shader;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

/**
 * RP Duo pre-launch display controls.  This class is injected into the
 * official 1.0.3 ARM64 APK by the RP Duo packaging script; it is not part of the
 * upstream project.  The values live in the rpduo_display preferences and are
 * passed to libhkrpduo.so, whose exported getter is polled by libhkgpu.so.
 *
 * Output shapes: 0 = automatic 1240:1080, 1 = 4:3, 2 = 3:2, 3 = 16:10, 4 = 16:9.
 * Modes: 0 = fit (default), 1 = fill/centre crop, 2 = stretch.
 * Offsets are in bottom-panel pixels: +X moves the picture right, +Y down.
 */
public final class RpDuoDisplaySettings {
    private static final String PREFS = "rpduo_display";
    private static final int MODE_FIT = 0;
    private static final int MODE_FILL = 1;
    private static final int MODE_STRETCH = 2;
    private static final int ZOOM_MIN = 70;
    private static final int ZOOM_MAX = 150;
    private static final int ZOOM_DEFAULT = 100;
    private static final int DX_LIMIT = 160;
    private static final int DY_LIMIT = 120;
    private static final String TAG = "DualSoulsRP";
    private static final String UPSTREAM_URL = "https://github.com/igawa6/dualsouls";
    private static final String THIS_REPO_URL = "https://github.com/willow02/dualsouls-cn-dualscreen";

    private static Activity sActivity;
    private static Button sLauncher;
    private static View sRepositoryLinks;
    private static SharedPreferences sPrefs;
    private static volatile boolean sGameStarted;

    private static native void nativeConfigure(int mode, int zoom, int dx, int dy,
                                                int aspect);

    private RpDuoDisplaySettings() {
    }

    /**
     * Matches the native launcher's wide GUILayout buttons: a thin dark rim,
     * a bright top bevel and a charcoal gradient that brightens to the foot.
     * The launcher's screenshots were sampled at 1920x1080 to obtain the stops.
     * A pressed state adds a faint light veil as touch feedback.
     */
    private static final class LauncherPlate extends Drawable {
        private final Paint fill = new Paint();
        private final Paint veil = new Paint();
        private boolean pressed;

        @Override
        public void draw(Canvas canvas) {
            int h = getBounds().height();
            float inv = h > 0 ? 1.0f / h : 0.0f;
            fill.setShader(new LinearGradient(0, 0, 0, h,
                    new int[] {
                            0xff020203, 0xff535354, 0xff414142, 0xff373738,
                            0xff2d2d2e, 0xff0e0e0f, 0xff0e0e0f, 0xff202021,
                            0xff202021, 0xff020203
                    },
                    new float[] {
                            0.0f, inv, 2 * inv, 3 * inv, 4 * inv, 5 * inv,
                            28 * inv, 64 * inv, 87 * inv, 1.0f
                    }, Shader.TileMode.CLAMP));
            canvas.drawRect(getBounds(), fill);
            if (pressed) {
                veil.setColor(Color.argb(30, 255, 255, 255));
                canvas.drawRect(getBounds(), veil);
            }
        }

        @Override
        public boolean isStateful() {
            return true;
        }

        @Override
        protected boolean onStateChange(int[] state) {
            boolean down = false;
            for (int s : state) {
                if (s == android.R.attr.state_pressed) {
                    down = true;
                    break;
                }
            }
            if (down != pressed) {
                pressed = down;
                invalidateSelf();
            }
            return true;
        }

        @Override
        public void setAlpha(int alpha) {
            fill.setAlpha(alpha);
            veil.setAlpha(alpha);
            invalidateSelf();
        }

        @Override
        public void setColorFilter(android.graphics.ColorFilter colorFilter) {
            fill.setColorFilter(colorFilter);
            veil.setColorFilter(colorFilter);
            invalidateSelf();
        }

        @Override
        public int getOpacity() {
            return PixelFormat.OPAQUE;
        }
    }

    private static Drawable repositoryLinkBackground(Context c) {
        GradientDrawable normal = new GradientDrawable();
        normal.setColor(Color.rgb(25, 27, 31));
        normal.setCornerRadius(dp(c, 8));
        normal.setStroke(dp(c, 1), Color.rgb(92, 96, 104));
        GradientDrawable pressed = new GradientDrawable();
        pressed.setColor(Color.rgb(43, 47, 54));
        pressed.setCornerRadius(dp(c, 8));
        pressed.setStroke(dp(c, 1), Color.rgb(150, 157, 169));
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] { android.R.attr.state_pressed }, pressed);
        states.addState(new int[] {}, normal);
        return states;
    }

    /**
     * Opens a repository in the user's browser.  A broken/missing browser or
     * intent handler must never take down the game launcher.
     */
    private static void openRepository(final Activity activity, final String url) {
        Log.i(TAG, "repository link clicked: " + url);
        try {
            Intent view = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            activity.startActivity(view);
        } catch (ActivityNotFoundException e) {
            Log.w(TAG, "no browser available for repository link: " + url, e);
            Toast.makeText(activity.getApplicationContext(),
                    "无法打开浏览器，请手动访问：\n" + url, Toast.LENGTH_LONG).show();
        } catch (RuntimeException e) {
            Log.w(TAG, "could not open repository link: " + url, e);
            Toast.makeText(activity.getApplicationContext(),
                    "无法打开浏览器，请手动访问：\n" + url, Toast.LENGTH_LONG).show();
        }
    }

    private static Button repositoryButton(final Activity activity,
                                           final String label, final String description,
                                           final String url) {
        Button b = new Button(activity);
        b.setAllCaps(false);
        b.setText(label);
        b.setContentDescription(description);
        b.setTextColor(Color.rgb(222, 228, 235));
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        b.setSingleLine(true);
        b.setGravity(Gravity.CENTER);
        b.setMinWidth(0);
        b.setMinHeight(0);
        b.setMinimumWidth(0);
        b.setMinimumHeight(0);
        b.setPadding(dp(activity, 14), 0, dp(activity, 14), 0);
        b.setElevation(0);
        b.setStateListAnimator(null);
        b.setBackground(repositoryLinkBackground(activity));
        b.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                openRepository(activity, url);
            }
        });
        return b;
    }

    private static void installRepositoryLinks(final Activity activity) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER);
        Button upstream = repositoryButton(activity,
                "原仓库 (igawa6/dualsouls)",
                "在浏览器中打开原仓库 igawa6/dualsouls", UPSTREAM_URL);
        Button thisRepo = repositoryButton(activity,
                "本版仓库 (willow02/dualsouls-cn-dualscreen)",
                "在浏览器中打开本版仓库 willow02/dualsouls-cn-dualscreen", THIS_REPO_URL);
        LinearLayout.LayoutParams first = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(activity, 44));
        first.rightMargin = dp(activity, 10);
        row.addView(upstream, first);
        row.addView(thisRepo, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(activity, 44)));
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP);
        // A secondary footer directly below the wide launcher/settings buttons.
        // It occupies only the previously empty strip above the screen edge.
        lp.setMargins(0, dp(activity, 418), 0, 0);
        activity.addContentView(row, lp);
        row.setVisibility(View.INVISIBLE);
        sRepositoryLinks = row;
    }

    /** Called from the injected UnityPlayerActivity.onCreate. */
    public static void install(final Activity activity) {
        if (activity == null) return;
        sActivity = activity;
        sPrefs = activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        int[] saved = load(sPrefs);
        nativeConfigure(saved[0], saved[1], saved[2], saved[3], saved[4]);

        // StartGame calls hideLauncher once.  If Android recreates the
        // activity during that same game session, do not cover the game HUD
        // with a launcher button again.
        if (sGameStarted) return;
        try {
            Button b = new Button(activity);
            b.setAllCaps(false);
            b.setText("下屏显示设置");
            b.setContentDescription("打开下屏显示设置，在启动游戏前调整比例、缩放和位置");
            b.setTextColor(Color.WHITE);
            b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
            b.setSingleLine(true);
            b.setGravity(Gravity.CENTER);
            b.setMinWidth(0);
            b.setMinHeight(0);
            b.setMinimumWidth(0);
            b.setMinimumHeight(0);
            b.setPadding(0, 0, 0, 0);
            b.setElevation(0);
            b.setStateListAnimator(null);
            b.setBackground(new LauncherPlate());
            b.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    showDialog(activity);
                }
            });
            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    dp(activity, 38),
                    Gravity.TOP);
            // Align with the launcher's original wide buttons (x=461..1458 at
            // 1920 px, 88 px tall) and put the new entry under the update row.
            lp.setMargins(dp(activity, 200), dp(activity, 373),
                    dp(activity, 200), 0);
            activity.addContentView(b, lp);
            sLauncher = b;
            // Keep our native button out of the Unity splash / black loading
            // screen.  libhkrpduo calls showLauncher at the first launcher
            // OnGUI pass, when the Unity buttons are actually being drawn.
            b.setVisibility(View.INVISIBLE);
        } catch (Throwable t) {
            // A missing/odd window must never prevent the game's own UI from
            // starting.  Defaults remain active and nativeConfigure still ran.
            sLauncher = null;
        }
        try {
            installRepositoryLinks(activity);
        } catch (Throwable t) {
            sRepositoryLinks = null;
            Log.w(TAG, "repository links overlay unavailable", t);
        }
    }

    /**
     * Called through JNI from HKBoot.EnsureStyles on the first OnGUI pass.
     * Post to the Android UI thread because IMGUI runs on Unity's render
     * thread.  The guard also prevents a queued show from undoing StartGame.
     */
    public static void showLauncher() {
        if (sGameStarted) return;
        final Activity a = sActivity;
        final Button b = sLauncher;
        final View links = sRepositoryLinks;
        if (a == null || b == null) return;
        a.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                // HKBoot.OnGUI starts building the first hub frame before Unity
                // presents it.  An Android overlay is composited independently,
                // so unveiling it immediately here makes it lead the hub by a
                // several frames.  Building the first hub frame can take about
                // half a second on the RP Duo, so let Unity finish and present
                // it before revealing the independently composited overlay.
                b.postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        if (!sGameStarted && sLauncher == b) {
                            b.setVisibility(View.VISIBLE);
                            if (links != null && sRepositoryLinks == links) {
                                links.setVisibility(View.VISIBLE);
                            }
                        }
                    }
                }, 800L);
            }
        });
    }

    /**
     * Called through JNI when HKBoot.StartGame begins.  The settings remain
     * active during play; only the launcher button is removed from view.
     */
    public static void hideLauncher() {
        sGameStarted = true;
        final Activity a = sActivity;
        final Button b = sLauncher;
        final View links = sRepositoryLinks;
        if (a == null) return;
        a.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (b != null) b.setVisibility(View.GONE);
                if (links != null) links.setVisibility(View.GONE);
            }
        });
    }

    private static int clamp(int value, int low, int high) {
        return value < low ? low : (value > high ? high : value);
    }

    private static int[] load(SharedPreferences p) {
        int[] s = new int[5];
        s[0] = clamp(p.getInt("mode", MODE_FIT), MODE_FIT, MODE_STRETCH);
        s[1] = clamp(p.getInt("zoom", ZOOM_DEFAULT), ZOOM_MIN, ZOOM_MAX);
        s[2] = clamp(p.getInt("dx", 0), -DX_LIMIT, DX_LIMIT);
        s[3] = clamp(p.getInt("dy", 0), -DY_LIMIT, DY_LIMIT);
        s[4] = clamp(p.getInt("aspect", 0), 0, 4);
        return s;
    }

    private static void apply(int[] s) {
        nativeConfigure(s[0], s[1], s[2], s[3], s[4]);
        if (sPrefs != null) {
            sPrefs.edit()
                    .putInt("mode", s[0])
                    .putInt("zoom", s[1])
                    .putInt("dx", s[2])
                    .putInt("dy", s[3])
                    .putInt("aspect", s[4])
                    .apply();
        }
    }

    private static int dp(Context c, int value) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, value, c.getResources().getDisplayMetrics()));
    }

    private static TextView label(Context c, CharSequence text, int sp, int color) {
        TextView t = new TextView(c);
        t.setText(text);
        t.setTextColor(color);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setLineSpacing(0, 1.12f);
        return t;
    }

    private static Button smallButton(Context c, String text) {
        Button b = new Button(c);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Color.rgb(55, 66, 80));
        bg.setCornerRadius(dp(c, 8));
        bg.setStroke(dp(c, 1), Color.rgb(116, 139, 162));
        b.setBackground(bg);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setPadding(dp(c, 18), dp(c, 8), dp(c, 18), dp(c, 8));
        return b;
    }

    private static String modeName(int mode) {
        if (mode == MODE_FILL) return "等比铺满";
        if (mode == MODE_STRETCH) return "拉伸铺满";
        return "等比适应";
    }

    private static String aspectName(int aspect) {
        switch (aspect) {
            case 1: return "4:3";
            case 2: return "3:2";
            case 3: return "16:10";
            case 4: return "16:9";
            default: return "自动（1240:1080）";
        }
    }

    private static String signed(int value) {
        return value > 0 ? "+" + value : String.valueOf(value);
    }

    private static void showDialog(final Activity a) {
        LinearLayout root = new LinearLayout(a);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(a, 22), dp(a, 18), dp(a, 22), dp(a, 16));
        root.setBackgroundColor(Color.rgb(24, 27, 33));

        TextView heading = label(a, "下屏显示设置", 22, Color.WHITE);
        heading.setTypeface(null, android.graphics.Typeface.BOLD);
        root.addView(heading);
        TextView intro = label(a,
                "在启动游戏前调整下屏。每次更改立即生效并自动保存。",
                14, Color.rgb(196, 205, 216));
        LinearLayout.LayoutParams introLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        introLp.bottomMargin = dp(a, 10);
        root.addView(intro, introLp);

        final int[] state = load(sPrefs);
        final TextView status = label(a, "", 15, Color.rgb(122, 211, 172));
        root.addView(status);

        TextView aspectTitle = label(a, "画面比例", 16, Color.WHITE);
        aspectTitle.setPadding(0, dp(a, 8), 0, 0);
        aspectTitle.setTypeface(null, android.graphics.Typeface.BOLD);
        root.addView(aspectTitle);
        RadioGroup aspects = new RadioGroup(a);
        aspects.setOrientation(RadioGroup.VERTICAL);
        final int[] aspectIds = new int[5];
        final String[] aspectLabels = {
                "自动 — 原始 1240:1080，不变形",
                "4:3 — 铺成下屏同形（横向拉伸）",
                "3:2 — 比原始略宽（横向拉伸）",
                "16:10 — 宽屏形状（横向拉伸）",
                "16:9 — 最宽档（内容明显变形）"
        };
        for (int i = 0; i < 5; ++i) {
            RadioButton rb = new RadioButton(a);
            rb.setId(View.generateViewId());
            rb.setText(aspectLabels[i]);
            rb.setTextColor(Color.WHITE);
            rb.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
            rb.setPadding(0, dp(a, 3), 0, dp(a, 3));
            aspectIds[i] = rb.getId();
            aspects.addView(rb);
        }
        aspects.check(aspectIds[state[4]]);
        root.addView(aspects);

        TextView modeTitle = label(a, "适配方式", 16, Color.WHITE);
        modeTitle.setPadding(0, dp(a, 8), 0, 0);
        modeTitle.setTypeface(null, android.graphics.Typeface.BOLD);
        root.addView(modeTitle);
        RadioGroup modes = new RadioGroup(a);
        modes.setOrientation(RadioGroup.VERTICAL);
        final int[] modeIds = new int[3];
        final String[] modeLabels = {
                "等比适应（推荐）— 按比例完整显示，多余部分留黑边",
                "等比铺满 — 按比例放到最大，超出屏幕的边缘会被裁切",
                "拉伸铺满 — 强制铺满，可能变形"
        };
        for (int i = 0; i < 3; ++i) {
            RadioButton rb = new RadioButton(a);
            rb.setId(View.generateViewId());
            rb.setText(modeLabels[i]);
            rb.setTextColor(Color.WHITE);
            rb.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
            rb.setPadding(0, dp(a, 3), 0, dp(a, 3));
            modeIds[i] = rb.getId();
            modes.addView(rb);
        }
        modes.check(modeIds[state[0]]);

        final TextView zoomLabel = label(a, "", 15, Color.WHITE);
        final SeekBar zoomBar = new SeekBar(a);
        zoomBar.setMax(ZOOM_MAX - ZOOM_MIN);
        zoomBar.setProgress(state[1] - ZOOM_MIN);

        final TextView dxLabel = label(a, "", 15, Color.WHITE);
        final SeekBar dxBar = new SeekBar(a);
        dxBar.setMax(DX_LIMIT * 2);
        dxBar.setProgress(state[2] + DX_LIMIT);

        final TextView dyLabel = label(a, "", 15, Color.WHITE);
        final SeekBar dyBar = new SeekBar(a);
        dyBar.setMax(DY_LIMIT * 2);
        dyBar.setProgress(state[3] + DY_LIMIT);

        root.addView(modes);
        root.addView(zoomLabel);
        root.addView(zoomBar);
        root.addView(dxLabel);
        root.addView(dxBar);
        root.addView(dyLabel);
        root.addView(dyBar);

        final Runnable refresh = new Runnable() {
            @Override
            public void run() {
                status.setText("当前：" + aspectName(state[4]) + "  ·  "
                        + modeName(state[0]) + "  ·  " + state[1]
                        + "%  ·  左右 " + signed(state[2]) + " px  ·  上下 "
                        + signed(state[3]) + " px");
                zoomLabel.setText("缩放：" + state[1] + "%"
                        + (state[1] < 100 ? "（缩小）" : (state[1] > 100 ? "（放大）" : "（默认）")));
                dxLabel.setText("左右偏移：" + signed(state[2]) + " px（正值向右）");
                dyLabel.setText("上下偏移：" + signed(state[3]) + " px（正值向下）");
            }
        };
        final Runnable commit = new Runnable() {
            @Override
            public void run() {
                apply(state);
                refresh.run();
            }
        };

        modes.setOnCheckedChangeListener(new RadioGroup.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(RadioGroup group, int checkedId) {
                for (int i = 0; i < modeIds.length; ++i) {
                    if (checkedId == modeIds[i]) {
                        state[0] = i;
                        commit.run();
                        return;
                    }
                }
            }
        });
        aspects.setOnCheckedChangeListener(new RadioGroup.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(RadioGroup group, int checkedId) {
                for (int i = 0; i < aspectIds.length; ++i) {
                    if (checkedId == aspectIds[i]) {
                        state[4] = i;
                        commit.run();
                        return;
                    }
                }
            }
        });
        zoomBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                state[1] = progress + ZOOM_MIN;
                if (fromUser) commit.run();
            }
            @Override public void onStartTrackingTouch(SeekBar seekBar) { }
            @Override public void onStopTrackingTouch(SeekBar seekBar) { }
        });
        dxBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                state[2] = progress - DX_LIMIT;
                if (fromUser) commit.run();
            }
            @Override public void onStartTrackingTouch(SeekBar seekBar) { }
            @Override public void onStopTrackingTouch(SeekBar seekBar) { }
        });
        dyBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                state[3] = progress - DY_LIMIT;
                if (fromUser) commit.run();
            }
            @Override public void onStartTrackingTouch(SeekBar seekBar) { }
            @Override public void onStopTrackingTouch(SeekBar seekBar) { }
        });

        TextView help = label(a,
                "画面比例：决定下屏输出的宽高比，也就是把原始 1240×1080 画面拉伸成所选形状。自动保持原始比例、不变形；4:3、16:9 等选项会改变界面形状（横向拉伸），不是裁剪游戏画面。\n"
                + "适配方式：等比适应会完整显示所选形状，多余处留黑边；等比铺满会放大并裁掉超出物理屏幕的边缘；拉伸铺满则忽略所选比例，直接铺满下屏。\n"
                + "先选比例和方式；需要微调时再用缩放和偏移。设置立即生效并自动保存，触摸坐标会同步调整。\n"
                + "滑块范围：缩放 70–150%，左右 ±160 px，上下 ±120 px。",
                13, Color.rgb(183, 192, 204));
        LinearLayout.LayoutParams helpLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        helpLp.topMargin = dp(a, 10);
        root.addView(help, helpLp);

        LinearLayout buttons = new LinearLayout(a);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setGravity(Gravity.END);
        Button reset = smallButton(a, "恢复默认");
        reset.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                state[0] = MODE_FIT;
                state[1] = ZOOM_DEFAULT;
                state[2] = 0;
                state[3] = 0;
                state[4] = 0;
                modes.check(modeIds[MODE_FIT]);
                aspects.check(aspectIds[0]);
                zoomBar.setProgress(ZOOM_DEFAULT - ZOOM_MIN);
                dxBar.setProgress(DX_LIMIT);
                dyBar.setProgress(DY_LIMIT);
                commit.run();
            }
        });
        LinearLayout.LayoutParams resetLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        resetLp.rightMargin = dp(a, 10);
        buttons.addView(reset, resetLp);
        root.addView(buttons, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        ScrollView scroll = new ScrollView(a);
        scroll.setFillViewport(true);
        scroll.addView(root, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setView(scroll)
                .setPositiveButton("完成", null)
                .setCancelable(true)
                .show();
        refresh.run();
    }
}
