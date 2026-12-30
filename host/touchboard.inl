// The quick menu's touch shape (Android): the Signboard look docked at the right edge, made for thumbs. Included by quickmenu.cpp after
// the Signboard's own pieces (namespace sb), which it is built from: the same wood, gold, parchment and lettering, on its own layout.
// Sizes are in units of a 720th of the screen's height, so a finger finds the same target on every phone. The painter knows nothing of
// the menu: it is given a Model, and it says where everything that can be touched ended up (Hits), so what is seen is what is tapped.
namespace touchboard {
using raster::Mask;
using raster::Pt;
using sb::Pen;

enum class Tabs { Top, Side };

struct Row {
    enum Kind { Head, Action, Value, Info } kind = Value;
    std::string label, value;
    int entry = -1;      // the menu's own number for it, handed back in the hits
    bool lit = false;    // a value that is switched on or differs from the usual one
    bool locked = false; // shown, cannot be changed now
};

struct Model {
    std::vector<std::string> tabs;
    int tab = 0;
    std::vector<Row> rows;
    int selected = -1;   // index into rows
    int pressed = -1;    // the row under the finger, drawn pushed in
    double scroll = 0;   // units
    std::string help_title, help;
    Tabs layout = Tabs::Top;
};

struct Box {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool has(double x, double y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
};
struct Hits {  // screen pixels
    Box board, close, list;
    std::vector<Box> tabs;
    struct RowHit {
        int entry;
        Box row, less, more;  // the whole row, and the two arrows of a value
    };
    std::vector<RowHit> rows;
    double scroll_max = 0;  // units
};

constexpr double kPitch = 68, kHeadPitch = 46, kRowH = 58;

// Lettering at any size: `px` is one font pixel in units, rounded to whole screen pixels so that it stays sharp.
inline int glyph_px(const Pen &pen, double px) { return std::max(1, static_cast<int>(std::lround(pen.L(px)))); }
inline double letters_w(const Pen &pen, const std::string &s, double px) { return (width_of(s) * 6 - 1) * glyph_px(pen, px) / pen.f; }
inline double letters_h(const Pen &pen, double px) { return 7.0 * glyph_px(pen, px) / pen.f; }
inline void letters_at(Pen &pen, double x, double y, const std::string &line, double px, std::uint32_t c, bool outline = false) {
    const int p = glyph_px(pen, px), x0 = static_cast<int>(std::lround(pen.X(x))), y0 = static_cast<int>(std::lround(pen.Y(y))), o = std::max(1, p * 2 / 3);
    for (int pass = outline ? 0 : 1; pass < 2; ++pass) {
        int lx = x0;
        for (unsigned code : letters(line)) {
            const char *g = glyph_of(code);
            for (int row = 0; row < 8; ++row)
                for (int col = 0; col < 5; ++col) {
                    if (g[row * 6 + col] != '#') continue;
                    if (pass == 0) pen.S.rect(lx + col * p - o, y0 + row * p - o, p + 2 * o, p + 2 * o, sb::kInk);
                    else pen.S.rect(lx + col * p, y0 + row * p, p, p, c);
                }
            lx += 6 * p;
        }
    }
}
// The largest of two sizes that fits; past that the text is cut with dots.
inline std::pair<std::string, double> fitted(const Pen &pen, std::string s, double big, double small, double room) {
    if (letters_w(pen, s, big) <= room) return {s, big};
    while (s.size() > 3 && letters_w(pen, s, small) > room) {
        std::size_t cut = s.size() - 1;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        s = s.substr(0, cut);
        if (letters_w(pen, s + "..", small) <= room) return {s + "..", small};
    }
    return {s, small};
}

inline void planks(Pen &pen, const std::vector<Pt> &outline, double x0, double y0, double x1, double y1, raster::Rand &rnd) {
    const Mask shape = pen.poly_mask(outline);
    sb::drop_shadow(pen, shape, -4, 8, 10, 150);
    std::vector<std::uint32_t> wood(static_cast<std::size_t>(pen.S.w) * pen.S.h, 0);
    Pen pp{{wood.data(), pen.S.w, pen.S.h}, pen.f, pen.ox, pen.oy};
    int n = 0;
    for (double y = y0; y < y1; y += 60, ++n) {
        const double h = std::min(60.0, y1 - y);
        pp.rrect(x0 - 4, y, x1 + 4, y + h, 0, sb::kWood[n % 4]);
        for (int g = 0; g < 6; ++g) {
            const double gy = y + rnd.range(5, std::max(6, static_cast<int>(h) - 5)), gx = rnd.range(static_cast<int>(x0), static_cast<int>(x1) - 60);
            pp.line(gx, gy, std::min(x1, gx + rnd.range(60, 260)), gy + rnd.range(-2, 2), 2, sb::kGrain);
        }
        pp.line(x0 - 4, y + h - 1, x1 + 4, y + h - 1, 2.5, sb::kSeam);
        pp.line(x0 - 4, y + 1, x1 + 4, y + 1, 1, rgba(196, 108, 58, 120));
        for (const double nx : {x0 + 13, x1 - 13}) {
            pp.ellipse(nx - 5, y + h / 2 - 5, nx + 5, y + h / 2 + 5, sb::kInk2);
            pp.ellipse(nx - 4, y + h / 2 - 5, nx + 2, y + h / 2 + 1, sb::kNail);
        }
    }
    for (int y = 0; y < shape.h; ++y)
        for (int x = 0; x < shape.w; ++x) {
            const int gx = shape.x + x, gy = shape.y + y, cov = shape.a[static_cast<std::size_t>(y) * shape.w + x];
            if (!cov || gx < 0 || gy < 0 || gx >= pen.S.w || gy >= pen.S.h) continue;
            const std::uint32_t c = wood[static_cast<std::size_t>(gy) * pen.S.w + gx];
            if (c >> 24) raster::over(pen.S.px[static_cast<std::size_t>(gy) * pen.S.w + gx], c | 0xFF000000u, cov);
        }
    pen.lines(outline, 6, sb::kInk, true);
}

inline void recess(Pen &pen, const Box &b) {
    pen.rrect(b.x0, b.y0, b.x1, b.y1, 14, sb::kInk);
    pen.rrect_v(b.x0 + 3, b.y0 + 3, b.x1 - 3, b.y1 - 3, 11, rgba(52, 18, 11, 255), sb::kRecess);
    pen.line(b.x0 + 14, b.y1 + 1, b.x1 - 14, b.y1 + 1, 2, rgba(190, 104, 56, 255));
}

inline void close_button(Pen &pen, const Box &b) {
    const double cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2, r = 27;
    pen.ellipse(cx - r + 2, cy - r + 5, cx + r + 2, cy + r + 5, rgba(20, 8, 4, 150));
    pen.ellipse(cx - r, cy - r, cx + r, cy + r, sb::kInk);
    pen.ellipse(cx - r + 4, cy - r + 4, cx + r - 4, cy + r - 4, sb::kRed);
    pen.ellipse(cx - r + 8, cy - r + 6, cx + r - 8, cy - 2, rgba(240, 92, 66, 255));
    for (const auto &[w, c] : {std::pair<double, std::uint32_t>{13, sb::kInk}, {7, sb::kWhite}}) {
        pen.line(cx - 9, cy - 9, cx + 9, cy + 9, w, c);
        pen.line(cx + 9, cy - 9, cx - 9, cy + 9, w, c);
    }
}

// A chunky value box: arrow, value, arrow. Each arrow's touch area is a third of the box and the full height of the row.
inline void value_box(Pen &pen, const Box &b, const Row &r, bool selected) {
    const std::uint32_t top = r.locked ? rgba(150, 118, 88, 255) : selected ? sb::kWhite : sb::kParch, bot = r.locked ? rgba(120, 90, 66, 255) : selected ? rgba(255, 236, 178, 255) : sb::kParchD;
    pen.rrect(b.x0, b.y0 + 3, b.x1, b.y1 + 3, 13, rgba(20, 8, 4, 160));
    pen.rrect(b.x0, b.y0, b.x1, b.y1, 13, sb::kInk);
    pen.rrect_v(b.x0 + 3.5, b.y0 + 3.5, b.x1 - 3.5, b.y1 - 3.5, 10, top, bot);
    const double cy = (b.y0 + b.y1) / 2, s = 11;
    if (!r.locked) {
        const std::uint32_t arrow = selected ? sb::kRed : rgba(150, 84, 40, 255);
        for (const bool left : {true, false}) {
            const double cx = left ? b.x0 + 23 : b.x1 - 23, d = left ? -1 : 1;
            pen.poly({{cx - d * s * 0.6, cy - s - 1}, {cx - d * s * 0.6, cy + s + 1}, {cx + d * s, cy}}, arrow);
        }
    }
    const auto [text, px] = fitted(pen, r.value, 2.7, 2.0, b.x1 - b.x0 - 84);
    letters_at(pen, (b.x0 + b.x1 - letters_w(pen, text, px)) / 2, cy - letters_h(pen, px) / 2, text, px, r.locked ? rgba(62, 40, 26, 255) : sb::kInk);
}

inline void tab_shape(Pen &pen, const Box &b, bool on, bool side) {
    const std::uint32_t top = on ? sb::kGoldT : rgba(128, 48, 30, 255), bot = on ? sb::kGoldB : rgba(98, 34, 22, 255);
    if (side) {  // a finger post: the lit one points at the list
        const double tip = on ? 16 : 0, cy = (b.y0 + b.y1) / 2;
        const std::vector<Pt> ink{{b.x0, b.y0}, {b.x1, b.y0}, {b.x1 + tip + (on ? 6 : 0), cy}, {b.x1, b.y1}, {b.x0, b.y1}};
        std::vector<Pt> shade(ink);
        for (Pt &p : shade) p.y += 5;
        pen.poly(shade, rgba(20, 8, 4, 150));
        pen.poly(ink, sb::kInk);
        const std::vector<Pt> in{{b.x0 + 4, b.y0 + 4}, {b.x1 - 2, b.y0 + 4}, {b.x1 + tip, cy}, {b.x1 - 2, b.y1 - 4}, {b.x0 + 4, b.y1 - 4}};
        pen.S.paint_v(pen.poly_mask(in), top, bot, pen.Y(b.y0), pen.Y(b.y1));
        return;
    }
    for (const double hx : {b.x0 + 20, b.x1 - 20}) pen.line(hx, b.y0 - 16, hx, b.y0 + 4, 4, sb::kInk), pen.line(hx, b.y0 - 16, hx, b.y0 + 4, 2, sb::kRope);
    pen.rrect(b.x0, b.y0 + 4, b.x1, b.y1 + 4, 10, rgba(20, 8, 4, 150));
    pen.rrect(b.x0, b.y0, b.x1, b.y1, 10, sb::kInk);
    pen.rrect_v(b.x0 + 3.5, b.y0 + 3.5, b.x1 - 3.5, b.y1 - 3.5, 7, top, bot);
}

// Paints the whole screen-sized layer `px` (W x H, transparent where the game shows through).
inline Hits paint(std::vector<std::uint32_t> &px, int W, int H, const Model &m) {
    px.assign(static_cast<std::size_t>(W) * H, 0);
    const double f = H / 720.0, w = W / f;
    Pen pen{{px.data(), W, H}, f, 0, 0};
    const auto out = [&](const Box &b) { return Box{pen.X(b.x0), pen.Y(b.y0), pen.X(b.x1), pen.Y(b.y1)}; };
    Hits hits;
    const bool side = m.layout == Tabs::Side;
    const double bw = std::clamp(w * 0.52, 640.0, 830.0);
    const Box board{w - bw - 18, 22, w - 18, 698};
    raster::Rand rnd{11};
    planks(pen, sb::wobble_poly(board.x0, board.y0, board.x1, board.y1, rnd, 2.5, 44), board.x0, board.y0, board.x1, board.y1, rnd);
    hits.board = out(board);

    // the head: the name, the open page, the red cross
    const double left = board.x0 + 30, right = board.x1 - 30;
    sb::title(pen, left + 4, board.y0 + 20, "CTTR", 4.6, sb::kGoldT, sb::kGoldB);
    sb::checker(pen, left + 178, board.y0 + 28, right - 82, 2, 8);
    const Box cross{right - 62, board.y0 + 4, right + 14, board.y0 + 72};
    close_button(pen, cross);
    hits.close = out({cross.x0 - 8, board.y0 - 22, w, cross.y1 + 4});

    // the tabs
    const int n = static_cast<int>(m.tabs.size());
    Box list, help;
    if (side) {
        const double x0 = board.x0 + 26, tw = 142, y0 = board.y0 + 86, room = board.y1 - 24 - y0, pitch = std::min(room / std::max(n, 1), 98.0);
        pen.rrect(x0 + tw / 2 - 9, y0 - 8, x0 + tw / 2 + 9, board.y1 - 18, 4, sb::kInk);
        pen.rrect(x0 + tw / 2 - 6, y0 - 5, x0 + tw / 2 + 6, board.y1 - 21, 3, sb::kRail);
        for (int i = 0; i < n; ++i) {
            const Box b{x0, y0 + i * pitch + 4, x0 + tw, y0 + (i + 1) * pitch - 12};
            tab_shape(pen, b, i == m.tab, true);
            const auto [text, tp] = fitted(pen, m.tabs[i], 2.7, 2.0, tw - 18);
            letters_at(pen, (b.x0 + b.x1 - letters_w(pen, text, tp)) / 2, (b.y0 + b.y1 - letters_h(pen, tp)) / 2, text, tp, i == m.tab ? sb::kInk : sb::kCream, i != m.tab);
            hits.tabs.push_back(out({board.x0, y0 + i * pitch, b.x1 + 14, y0 + (i + 1) * pitch}));
        }
        list = {x0 + tw + 26, board.y0 + 82, right + 6, board.y1 - 132};
    } else {
        const double rail = board.y0 + 82, gap = 8, tw = (right - left + 12 - gap * (n - 1)) / std::max(n, 1);
        pen.rrect(board.x0 + 14, rail - 7, board.x1 - 14, rail + 5, 6, sb::kInk);
        pen.rrect(board.x0 + 17, rail - 4, board.x1 - 17, rail + 2, 3, sb::kRailLit);
        for (int i = 0; i < n; ++i) {
            const double x = left - 6 + i * (tw + gap);
            const Box b{x, rail + 14, x + tw, rail + 62 + (i == m.tab ? 6 : 0)};
            tab_shape(pen, b, i == m.tab, false);
            const auto [text, tp] = fitted(pen, m.tabs[i], 2.7, 2.0, tw - 14);
            letters_at(pen, (b.x0 + b.x1 - letters_w(pen, text, tp)) / 2, (b.y0 + b.y1 - letters_h(pen, tp)) / 2, text, tp, i == m.tab ? sb::kInk : sb::kCream, i != m.tab);
            hits.tabs.push_back(out({x - gap / 2, rail - 6, x + tw + gap / 2, rail + 74}));
        }
        list = {left - 6, board.y0 + 162, right + 6, board.y1 - 132};
    }
    help = {list.x0, list.y1 + 14, list.x1, board.y1 - 20};
    recess(pen, list);
    hits.list = out(list);

    // the rows, clipped to the recess: painted on a layer of their own
    double total = 14;
    for (const Row &r : m.rows) total += r.kind == Row::Head ? kHeadPitch : kPitch;
    const double view = list.y1 - list.y0 - 8;
    hits.scroll_max = std::max(0.0, total + 6 - view);
    const double scroll = std::clamp(m.scroll, 0.0, hits.scroll_max);
    const bool bar = hits.scroll_max > 0;
    sb::Layer L;
    Pen lp = sb::layer_pen(pen, L, list.x0 + 4, list.y0 + 4, list.x1 - 4, list.y1 - 4);
    const double rx0 = list.x0 + 14, rx1 = list.x1 - (bar ? 30 : 14), vw = std::min(250.0, (rx1 - rx0) * 0.42);
    double y = list.y0 + 12 - scroll;
    for (int i = 0; i < static_cast<int>(m.rows.size()); ++i) {
        const Row &r = m.rows[i];
        const double pitch = r.kind == Row::Head ? kHeadPitch : kPitch;
        if (y + pitch > list.y0 && y < list.y1) {
            if (r.kind == Row::Head) {
                sb::bubble(lp, rx0 + 6, y + 12, upper(r.label), 2.9, sb::kGoldT, sb::kGoldB);
            } else {
                const bool on = i == m.selected;
                const double push = i == m.pressed ? 2 : 0;
                if (on) sb::swoosh(lp, rx0 + 2, y + 3 + push, rx1 - 6, y + kRowH + 5 + push);
                else lp.line(rx0 + 8, y + kPitch - 2, rx1 - 8, y + kPitch - 2, 1.5, rgba(120, 52, 34, 255));
                const Box vb{rx1 - vw - 8, y + 9 + push, rx1 - 10, y + kRowH - 1 + push};
                const double room = (r.kind == Row::Value ? vb.x0 - 14 : rx1 - 60) - rx0 - 16;
                const auto [text, tp] = fitted(lp, r.label, 2.7, 2.0, room);
                letters_at(lp, rx0 + 16, y + push + (kRowH + 8 - letters_h(lp, tp)) / 2, text, tp, on ? sb::kInk : r.locked || r.kind == Row::Info ? sb::kDimCream : sb::kCream, !on);
                if (r.kind == Row::Value) value_box(lp, vb, r, on);
                if (r.kind == Row::Action) {
                    const double cx = rx1 - 34, cy = y + push + (kRowH + 8) / 2;
                    lp.poly({{cx - 7, cy - 12}, {cx - 7, cy + 12}, {cx + 11, cy}}, on ? sb::kInk : sb::kGoldB);
                }
                const auto clip = [&](Box b) { b.y0 = std::max(b.y0, list.y0); b.y1 = std::min(b.y1, list.y1); return out(b); };
                Hits::RowHit h{r.entry, clip({list.x0, y, list.x1, y + kPitch}), {}, {}};
                if (r.kind == Row::Value && !r.locked) h.less = clip({vb.x0 - 8, y, vb.x0 + (vb.x1 - vb.x0) / 3, y + kPitch}), h.more = clip({vb.x1 - (vb.x1 - vb.x0) / 3, y, vb.x1 + 14, y + kPitch});
                hits.rows.push_back(h);
            }
        }
        y += pitch;
    }
    sb::blit_layer(pen.S, L, 0, 0);
    if (bar) {
        const double t0 = list.y0 + 14, t1 = list.y1 - 14, len = std::max(40.0, (t1 - t0) * view / (total + 6)), at = t0 + (t1 - t0 - len) * scroll / hits.scroll_max;
        pen.rrect(list.x1 - 21, t0, list.x1 - 11, t1, 5, rgba(28, 9, 5, 255));
        pen.rrect_v(list.x1 - 21, at, list.x1 - 11, at + len, 5, sb::kGoldT, sb::kGoldB);
    }

    // the parchment: what the chosen row does
    {
        raster::Rand rag{23};
        const std::vector<Pt> sheet = sb::wobble_poly(help.x0, help.y0, help.x1, help.y1, rag, 2.2, 20);
        const Mask k = pen.poly_mask(sheet);
        sb::drop_shadow(pen, k, 3, 5, 4, 130);
        pen.S.paint_v(k, sb::kParch, rgba(236, 210, 156, 255), pen.Y(help.y0), pen.Y(help.y1));
        pen.lines(sheet, 3, sb::kInk2, true);
        for (const double nx : {help.x0 + 12, help.x1 - 12}) pen.ellipse(nx - 4, help.y0 + 8, nx + 4, help.y0 + 16, sb::kInk2), pen.ellipse(nx - 3, help.y0 + 8, nx + 1, help.y0 + 12, sb::kNail);
        letters_at(pen, help.x0 + 26, help.y0 + 13, m.help_title, 2.3, rgba(176, 40, 22, 255));
        const double tp = 2.0, room = help.x1 - help.x0 - 48;
        std::vector<std::string> lines{""};
        std::size_t at = 0;
        while (at < m.help.size()) {
            std::size_t end = m.help.find(' ', at);
            if (end == std::string::npos) end = m.help.size();
            const std::string word = m.help.substr(at, end - at), next = lines.back().empty() ? word : lines.back() + " " + word;
            if (letters_w(pen, next, tp) > room) lines.push_back(word);
            else lines.back() = next;
            at = end + 1;
        }
        for (std::size_t i = 0; i < lines.size() && i < 3; ++i) letters_at(pen, help.x0 + 26, help.y0 + 38 + 21.0 * static_cast<double>(i), lines[i], tp, sb::kParchInk);
    }
    return hits;
}

}  // namespace touchboard
