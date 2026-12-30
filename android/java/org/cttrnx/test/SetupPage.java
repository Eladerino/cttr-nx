package org.cttrnx.test;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Build;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * The setup page, upright, after SPM's start page: the three steps that
 * get the player's own disc in, with the button in the third. While the
 * copy runs the steps give way to its progress; what went wrong is a note
 * above the button. Only the look lives here, SetupActivity does the work.
 */
final class SetupPage {
    interface Actions {
        void pick();
        void cancel();
    }

    private static final int FILL = LinearLayout.LayoutParams.MATCH_PARENT, WRAP = LinearLayout.LayoutParams.WRAP_CONTENT;

    final ScrollView view;
    private final Context context;
    private final float dp;
    private final LinearLayout steps, before, work;
    private final TextView note, doing, pick, cancel;
    private final ProgressBar bar;

    SetupPage(Context context, final Actions on, String version) {
        this.context = context;
        dp = context.getResources().getDisplayMetrics().density;
        final LinearLayout column = column();
        column.setPadding(dp(20), dp(18), dp(20), dp(18));

        final View logo = new View(context);
        logo.setBackground(Boards.logo(dp));
        logo.setContentDescription("CTTR");
        column.addView(logo, new LinearLayout.LayoutParams(FILL, dp(84)));
        final TextView under = text("Crash Tag Team Racing, from your own disc", 16, Boards.CREAM, true);
        under.setGravity(Gravity.CENTER);
        column.addView(under, at(6));
        final View flag = new View(context);
        flag.setBackground(Boards.checker(dp));
        final LinearLayout.LayoutParams strip = new LinearLayout.LayoutParams(FILL, dp(12));
        strip.topMargin = dp(12);
        column.addView(flag, strip);

        note = text("", 15, Boards.HEAD_INK, false);
        note.setBackground(Boards.parchment(dp, 11));
        note.setPadding(dp(24), dp(16), dp(24), dp(20));
        note.setVisibility(View.GONE);
        column.addView(note, at(14));

        steps = column();
        before = column();
        before.addView(step("1", Boards.WHITE, Boards.disc(dp, Color.rgb(236, 84, 58), Boards.RED), "Make a disc image",
            "On a computer with a DVD drive, as one .iso file. It has to be the US disc, SLUS-21191.", null), at(14));
        before.addView(step("2", Boards.WHITE, Boards.disc(dp, Color.rgb(96, 188, 78), Boards.GREEN), "Copy it to this phone",
            "By USB cable, or through your cloud drive. Downloads is a fine place for it.", null), at(8));
        steps.addView(before, at(0));
        pick = button("Choose the disc image", Boards.gold(dp), Boards.INK, new Runnable() {
            @Override
            public void run() { on.pick(); }
        });
        steps.addView(step("3", Boards.INK, Boards.disc(dp, Boards.GOLD, Boards.GOLD_LOW), "Bring it into the app",
            "The app keeps its own copy, so it needs about as much free space again. It checks that it's the "
            + "right game, then the game starts.", pick), at(8));
        column.addView(steps, at(0));

        work = column();
        work.setBackground(Boards.parchment(dp, 5));
        work.setPadding(dp(24), dp(22), dp(24), dp(26));
        work.addView(text("Bringing your game in", 19, Boards.HEAD_INK, true));
        doing = text("", 15, Boards.PARCH_INK, false);
        work.addView(doing, at(6));
        bar = new ProgressBar(context, null, android.R.attr.progressBarStyleHorizontal);
        bar.setProgressTintList(ColorStateList.valueOf(Boards.RED));
        bar.setIndeterminateTintList(ColorStateList.valueOf(Boards.RED));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(Boards.PARCH_INK));
        work.addView(bar, at(12));
        cancel = button("Cancel", Boards.board(dp), Boards.CREAM, new Runnable() {
            @Override
            public void run() { on.cancel(); }
        });
        work.addView(cancel, at(14));
        work.setVisibility(View.GONE);
        column.addView(work, at(14));

        final TextView foot = text("Setup never touches your saves.\n" + version, 13, Boards.CREAM, false);
        foot.setGravity(Gravity.CENTER);
        column.addView(foot, at(16));

        // A wide screen keeps the page a readable width, in the middle.
        final LinearLayout middle = new LinearLayout(context);
        middle.setGravity(Gravity.CENTER_HORIZONTAL);
        final int wide = Math.min(context.getResources().getDisplayMetrics().widthPixels, dp(600));
        middle.addView(column, new LinearLayout.LayoutParams(wide, WRAP));
        view = new ScrollView(context);
        view.setBackground(Boards.wall(dp));
        view.setClipToPadding(false);
        view.addView(middle);
        // Clear of the camera hole and the system bars, with the boards still behind them.
        view.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override
            public WindowInsets onApplyWindowInsets(View v, WindowInsets in) {
                int left = in.getSystemWindowInsetLeft(), top = in.getSystemWindowInsetTop();
                int right = in.getSystemWindowInsetRight(), bottom = in.getSystemWindowInsetBottom();
                if (Build.VERSION.SDK_INT >= 28 && in.getDisplayCutout() != null) {
                    left = Math.max(left, in.getDisplayCutout().getSafeInsetLeft());
                    top = Math.max(top, in.getDisplayCutout().getSafeInsetTop());
                    right = Math.max(right, in.getDisplayCutout().getSafeInsetRight());
                    bottom = Math.max(bottom, in.getDisplayCutout().getSafeInsetBottom());
                }
                v.setPadding(left, top, right, bottom);
                return in;
            }
        });
    }

    /** The steps; or what went wrong, with only the last one under it, so the button to try again is in sight. */
    void ready(String problem) {
        work.setVisibility(View.GONE);
        steps.setVisibility(View.VISIBLE);
        before.setVisibility(problem == null ? View.VISIBLE : View.GONE);
        note.setText(problem == null ? "" : problem);
        note.setVisibility(problem == null ? View.GONE : View.VISIBLE);
        view.scrollTo(0, 0);
    }

    /** The app cannot set anything up: why, and nothing to press. */
    void broken(String problem) {
        ready(problem);
        steps.setVisibility(View.GONE);
    }

    /** The copy or the check is running. Percent below zero: how far is not known. */
    void busy(String what, int percent, boolean canCancel) {
        if (work.getVisibility() != View.VISIBLE) {
            steps.setVisibility(View.GONE);
            note.setVisibility(View.GONE);
            work.setVisibility(View.VISIBLE);
            cancel.setEnabled(true);
            cancel.setText("Cancel");
            view.scrollTo(0, 0);
        }
        doing.setText(what);
        bar.setIndeterminate(percent < 0);
        if (percent >= 0) bar.setProgress(percent);
        cancel.setVisibility(canCancel ? View.VISIBLE : View.GONE);
    }

    void cancelling() {
        cancel.setEnabled(false);
        cancel.setText("Cancelling...");
    }

    private LinearLayout step(String number, int ink, Boards plate, String title, String body, View more) {
        final LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.HORIZONTAL);
        card.setBackground(Boards.parchment(dp, number.charAt(0)));
        card.setPadding(dp(18), dp(20), dp(22), dp(22));
        final TextView disc = text(number, 20, ink, true);
        disc.setGravity(Gravity.CENTER);
        disc.setIncludeFontPadding(false);
        disc.setPadding(0, 0, 0, dp(3));
        disc.setBackground(plate);
        card.addView(disc, new LinearLayout.LayoutParams(dp(44), dp(46)));
        final LinearLayout words = column();
        words.addView(text(title, 19, Boards.HEAD_INK, true));
        words.addView(text(body, 15, Boards.PARCH_INK, false), at(3));
        if (more != null) words.addView(more, at(12));
        final LinearLayout.LayoutParams beside = new LinearLayout.LayoutParams(0, WRAP, 1f);
        beside.leftMargin = dp(12);
        card.addView(words, beside);
        return card;
    }

    private TextView button(String label, Boards plate, int ink, final Runnable act) {
        final TextView b = text(label, 17, ink, true);
        b.setGravity(Gravity.CENTER);
        b.setMinHeight(dp(56));
        b.setPadding(dp(12), dp(10), dp(12), dp(14));
        b.setBackground(plate);
        b.setFocusable(true);
        b.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { act.run(); }
        });
        return b;
    }

    private LinearLayout column() {
        final LinearLayout column = new LinearLayout(context);
        column.setOrientation(LinearLayout.VERTICAL);
        return column;
    }

    private TextView text(String value, int sp, int colour, boolean bold) {
        final TextView t = new TextView(context);
        t.setText(value);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(colour);
        t.setLineSpacing(dp(2), 1f);
        if (bold) t.setTypeface(Typeface.create("sans-serif-rounded", Typeface.BOLD));
        return t;
    }

    private LinearLayout.LayoutParams at(int above) {
        final LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(FILL, WRAP);
        params.topMargin = dp(above);
        return params;
    }

    private int dp(int value) { return Math.round(value * dp); }
}
