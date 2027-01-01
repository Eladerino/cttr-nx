// The quick menu's touch shape (Android): the Signboard look docked at the right edge, made for thumbs. Included by quickmenu.cpp after
// the Signboard's own pieces (namespace sb), which it is built from: the same wood, gold, parchment and lettering, on its own layout.
// Sizes are in units of a 720th of the screen's height, so a finger finds the same target on every phone. The painter knows nothing of
// the menu: it is given a Model, and it says where everything that can be touched ended up (Hits), so what is seen is what is tapped.
namespace touchboard {
using raster::Mask;
using raster::Pt;
using sb::Pen;

struct Row {
    enum Kind { Head, Action, Value, Info } kind = Value;
    std::string label, value;
    int entry = -1;      // the menu's own number for it, handed back in the hits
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
    std::string warn;    // a red line under the help ("" none)
    // over the list, one at a time: the values of a row to pick from, or a question with two buttons
    struct Picker {
        std::vector<std::string> options;  // empty: closed
        std::string title;
        int index = 0, current = -1;       // the highlighted one, and the one in force
    } picker;
    struct Question {
        bool open = false;
        std::string title, body, yes, no;
        int focus = 0;  // 0 yes, 1 no
    } question;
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
    std::vector<Box> options;  // the picker's
    Box panel, yes, no;        // the picker's or the question's own panel, and the question's buttons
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
    if (letters_w(pen, s, small) <= room) return {s, small};
    while (s.size() > 3) {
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

inline void tab_shape(Pen &pen, const Box &b, bool on) {
    const std::uint32_t top = on ? sb::kGoldT : rgba(128, 48, 30, 255), bot = on ? sb::kGoldB : rgba(98, 34, 22, 255);
    for (const double hx : {b.x0 + 20, b.x1 - 20}) pen.line(hx, b.y0 - 16, hx, b.y0 + 4, 4, sb::kInk), pen.line(hx, b.y0 - 16, hx, b.y0 + 4, 2, sb::kRope);
    pen.rrect(b.x0, b.y0 + 4, b.x1, b.y1 + 4, 10, rgba(20, 8, 4, 150));
    pen.rrect(b.x0, b.y0, b.x1, b.y1, 10, sb::kInk);
    pen.rrect_v(b.x0 + 3.5, b.y0 + 3.5, b.x1 - 3.5, b.y1 - 3.5, 7, top, bot);
}

// A line of text cut into lines no wider than `room`.
inline std::vector<std::string> wrapped(const Pen &pen, const std::string &text, double px, double room) {
    std::vector<std::string> lines{""};
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find(' ', at);
        if (end == std::string::npos) end = text.size();
        const std::string word = text.substr(at, end - at), next = lines.back().empty() ? word : lines.back() + " " + word;
        if (letters_w(pen, next, px) > room && !lines.back().empty()) lines.push_back(word);
        else lines.back() = next;
        at = end + 1;
    }
    return lines;
}

inline void sheet(Pen &pen, const Box &b, int seed) {  // a piece of parchment with a nail in each top corner
    raster::Rand rag{static_cast<unsigned>(seed)};
    const std::vector<Pt> edge = sb::wobble_poly(b.x0, b.y0, b.x1, b.y1, rag, 2.2, 20);
    const Mask k = pen.poly_mask(edge);
    sb::drop_shadow(pen, k, 3, 5, 4, 130);
    pen.S.paint_v(k, sb::kParch, rgba(236, 210, 156, 255), pen.Y(b.y0), pen.Y(b.y1));
    pen.lines(edge, 3, sb::kInk2, true);
    for (const double nx : {b.x0 + 12, b.x1 - 12}) pen.ellipse(nx - 4, b.y0 + 8, nx + 4, b.y0 + 16, sb::kInk2), pen.ellipse(nx - 3, b.y0 + 8, nx + 1, b.y0 + 12, sb::kNail);
}

inline void big_button(Pen &pen, const Box &b, const std::string &label, bool lit) {
    pen.rrect(b.x0, b.y0 + 4, b.x1, b.y1 + 4, 13, rgba(20, 8, 4, 150));
    pen.rrect(b.x0, b.y0, b.x1, b.y1, 13, sb::kInk);
    pen.rrect_v(b.x0 + 4, b.y0 + 4, b.x1 - 4, b.y1 - 4, 10, lit ? sb::kGoldT : rgba(128, 48, 30, 255), lit ? sb::kGoldB : rgba(98, 34, 22, 255));
    const auto [text, px] = fitted(pen, label, 2.7, 2.0, b.x1 - b.x0 - 24);
    letters_at(pen, (b.x0 + b.x1 - letters_w(pen, text, px)) / 2, (b.y0 + b.y1 - letters_h(pen, px)) / 2, text, px, lit ? sb::kInk : sb::kCream, !lit);
}

// Where the board stands on a W x H screen: the picture holds only its part of the screen, from this pixel column to the right edge.
inline Box board_box(int W, int H) {
    const double w = W * 720.0 / H, bw = std::clamp(w * 0.52, 640.0, 830.0);
    return {w - bw - 18, 22, w - 18, 698};
}
inline int first_column(int W, int H) { return std::max(0, static_cast<int>((board_box(W, H).x0 - 34) * H / 720.0)); }

// The board without what changes under a finger: the wood, the name, the cross, the empty recess. Painting it takes far longer than
// the rest, so it is kept until the screen changes, and with the tabs on it until the tab or the language does.
inline void bare_board(Pen &pen, const Box &board, const Box &cross, const Box &list) {
    raster::Rand rnd{11};
    planks(pen, sb::wobble_poly(board.x0, board.y0, board.x1, board.y1, rnd, 2.5, 44), board.x0, board.y0, board.x1, board.y1, rnd);
    const double left = board.x0 + 30, right = board.x1 - 30, rail = board.y0 + 82;
    sb::title(pen, left + 4, board.y0 + 20, "CTTR", 4.6, sb::kGoldT, sb::kGoldB);
    sb::checker(pen, left + 178, board.y0 + 28, right - 82, 2, 8);
    close_button(pen, cross);
    pen.rrect(board.x0 + 14, rail - 7, board.x1 - 14, rail + 5, 6, sb::kInk);
    pen.rrect(board.x0 + 17, rail - 4, board.x1 - 17, rail + 2, 3, sb::kRailLit);
    recess(pen, list);
}
inline const std::vector<std::uint32_t> &standing(int W, int H, int first, const Model &m, const Box &board, const Box &cross, const Box &list, const std::vector<Box> &tabs) {
    static std::vector<std::uint32_t> bare, kept;
    static std::string bare_for, kept_for;
    const std::string size = std::to_string(W) + "x" + std::to_string(H);
    std::string key = size + ":" + std::to_string(m.tab);
    for (const std::string &t : m.tabs) key += "|" + t;
    if (key == kept_for) return kept;
    kept_for = key;
    if (size != bare_for) {
        bare_for = size;
        bare.assign(static_cast<std::size_t>(W - first) * H, 0);
        Pen wood{{bare.data(), W - first, H}, H / 720.0, -static_cast<double>(first), 0};
        bare_board(wood, board, cross, list);
    }
    kept = bare;
    Pen pen{{kept.data(), W - first, H}, H / 720.0, -static_cast<double>(first), 0};
    for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
        const Box &b = tabs[i];
        tab_shape(pen, b, i == m.tab);
        const auto [text, tp] = fitted(pen, m.tabs[i], 2.7, 2.0, b.x1 - b.x0 - 14);
        letters_at(pen, (b.x0 + b.x1 - letters_w(pen, text, tp)) / 2, (b.y0 + b.y1 - letters_h(pen, tp)) / 2, text, tp, i == m.tab ? sb::kInk : sb::kCream, i != m.tab);
    }
    return kept;
}

inline double view_height(int W, int H) { return board_box(W, H).y1 - 132 - (board_box(W, H).y0 + 162) - 8; }
inline double rows_height(const std::vector<Row> &rows) {
    double total = 20;
    for (const Row &r : rows) total += r.kind == Row::Head ? kHeadPitch : kPitch;
    return total;
}
// The top and the bottom of a row in the list, with the head above it when it is the first under one.
inline std::pair<double, double> row_span(const std::vector<Row> &rows, int row) {
    double y = 12, top = 0;
    for (int i = 0; i < row; ++i) {
        if (rows[static_cast<std::size_t>(i)].kind == Row::Head && i + 1 == row) return {i == 0 ? 0 : y, y + kHeadPitch + kPitch};
        y += rows[static_cast<std::size_t>(i)].kind == Row::Head ? kHeadPitch : kPitch;
        top = y;
    }
    return {top, y + kPitch};
}

// Pictures of the rows and the help as they were last painted: a list under a finger is the same few rows at other heights.
template <class Make> const sb::Layer &kept_picture(const std::string &key, Make &&make) {
    static std::vector<std::pair<std::string, sb::Layer>> kept;
    for (const auto &k : kept)
        if (k.first == key) return k.second;
    if (kept.size() >= 64) kept.clear();  // more than two tabs' worth
    kept.emplace_back(key, make());
    return kept.back().second;
}
// A picture `down` pixels lower than it was painted, its rows from `top` up to `bottom` only.
inline void lay(raster::Surface &dst, const sb::Layer &l, int down, int top, int bottom) {
    const int x0 = std::max(0, -l.x), x1 = std::min(l.w, dst.w - l.x);
    for (int y = std::max(0, std::max(top, 0) - l.y - down); y < l.h; ++y) {
        const int gy = l.y + down + y;
        if (gy >= std::min(bottom, dst.h)) break;
        const std::uint32_t *from = &l.px[static_cast<std::size_t>(y) * l.w];
        std::uint32_t *to = dst.px + static_cast<std::ptrdiff_t>(gy) * dst.w + l.x;
        for (int x = x0; x < x1; ++x) {
            const std::uint32_t c = from[x], a = c >> 24;
            if (a == 255) to[x] = c;
            else if (a) raster::over(to[x], c | 0xFF000000u, static_cast<int>(a));
        }
    }
}

// Paints the board into `px`, which is (W - first_column) x H pixels and transparent where the game shows through.
inline Hits paint(std::vector<std::uint32_t> &px, int W, int H, const Model &m) {
    const int first = first_column(W, H);
    const double f = H / 720.0, w = W / f;
    const auto out = [&](const Box &b) { return Box{b.x0 * f, b.y0 * f, b.x1 * f, b.y1 * f}; };  // on the screen, not in the picture
    Hits hits;
    const Box board = board_box(W, H);
    hits.board = out(board);
    const double left = board.x0 + 30, right = board.x1 - 30, rail = board.y0 + 82, gap = 8;
    const Box cross{right - 62, board.y0 + 4, right + 14, board.y0 + 72};
    hits.close = out({cross.x0 - 8, 0, w, cross.y1 + 4});
    const int n = static_cast<int>(m.tabs.size());
    const double tw = (right - left + 12 - gap * (n - 1)) / std::max(n, 1);
    std::vector<Box> tabs;
    for (int i = 0; i < n; ++i) {
        const double x = left - 6 + i * (tw + gap);
        tabs.push_back({x, rail + 14, x + tw, rail + 62 + (i == m.tab ? 6 : 0)});
        hits.tabs.push_back(out({x - gap / 2, rail - 6, x + tw + gap / 2, rail + 74}));
    }
    const Box list{left - 6, board.y0 + 162, right + 6, board.y1 - 132}, help{list.x0, list.y1 + 14, list.x1, board.y1 - 20};
    px = standing(W, H, first, m, board, cross, list, tabs);
    Pen pen{{px.data(), W - first, H}, f, -static_cast<double>(first), 0};
    hits.list = out(list);

    // the rows, clipped to the recess: painted on a layer of their own
    const double total = rows_height(m.rows), view = view_height(W, H);
    hits.scroll_max = std::max(0.0, total - view);
    const double scroll = std::clamp(m.scroll, 0.0, hits.scroll_max);
    const bool bar = hits.scroll_max > 0;
    const double rx0 = list.x0 + 14, rx1 = list.x1 - (bar ? 30 : 14), vw = std::min(250.0, (rx1 - rx0) * 0.42);
    const int shift = static_cast<int>(std::lround(scroll * f));  // whole pixels, so a row's picture is the same wherever it stands
    const int top = static_cast<int>(std::ceil((list.y0 + 4) * f)), bottom = static_cast<int>(std::floor((list.y1 - 4) * f));
    double y = list.y0 + 12;  // where the row would be with the list at its top
    for (int i = 0; i < static_cast<int>(m.rows.size()); ++i) {
        const Row &r = m.rows[i];
        const double pitch = r.kind == Row::Head ? kHeadPitch : kPitch, at = y - shift / f;
        y += pitch;
        if (at + pitch <= list.y0 || at >= list.y1) continue;
        const bool on = i == m.selected;
        const double push = i == m.pressed ? 2 : 0;
        const auto value_at = [&](double top_y) { return Box{rx1 - vw - 8, top_y + 9 + push, rx1 - 10, top_y + kRowH - 1 + push}; };
        const std::string key = std::to_string(W) + "x" + std::to_string(H) + (bar ? "b" : "-") + (on ? "o" : "-") + (push > 0 ? "p" : "-") + (r.locked ? "l" : "-") + std::to_string(r.kind) + "," +
                                std::to_string(static_cast<int>(std::lround((rx1 - rx0) * f))) + "," + r.label + "|" + r.value;
        const sb::Layer &picture = kept_picture(key, [&] {  // painted as if it stood at 0
            sb::Layer L;
            Pen lp = sb::layer_pen(pen, L, list.x0 + 4, -4, list.x1 - 4, pitch + 6);
            if (r.kind == Row::Head) {
                sb::bubble(lp, rx0 + 6, 12, upper(r.label), 2.9, sb::kGoldT, sb::kGoldB);
                return L;
            }
            if (on) sb::swoosh(lp, rx0 + 2, 3 + push, rx1 - 6, kRowH + 5 + push);
            else lp.line(rx0 + 8, kPitch - 2, rx1 - 8, kPitch - 2, 1.5, rgba(120, 52, 34, 255));
            const Box vb = value_at(0);
            const double room = (r.kind == Row::Value ? vb.x0 - 14 : rx1 - 60) - rx0 - 16;
            const auto [text, tp] = fitted(lp, r.label, 2.7, 2.0, room);
            letters_at(lp, rx0 + 16, push + (kRowH + 8 - letters_h(lp, tp)) / 2, text, tp, on ? sb::kInk : r.locked || r.kind == Row::Info ? sb::kDimCream : sb::kCream, !on);
            if (r.kind == Row::Value) value_box(lp, vb, r, on);
            if (r.kind == Row::Action) {
                const double cx = rx1 - 34, cy = push + (kRowH + 8) / 2;
                lp.poly({{cx - 7, cy - 12}, {cx - 7, cy + 12}, {cx + 11, cy}}, on ? sb::kInk : sb::kGoldB);
            }
            return L;
        });
        lay(pen.S, picture, static_cast<int>(std::lround((y - pitch) * f)) - shift, top, bottom);
        if (r.kind == Row::Head) continue;
        const auto clip = [&](Box b) { b.y0 = std::max(b.y0, list.y0); b.y1 = std::min(b.y1, list.y1); return out(b); };
        const Box vb = value_at(at);
        Hits::RowHit h{r.entry, clip({list.x0, at, list.x1, at + kPitch}), {}, {}};
        if (r.kind == Row::Value && !r.locked) h.less = clip({vb.x0 - 8, at, vb.x0 + (vb.x1 - vb.x0) / 3, at + kPitch}), h.more = clip({vb.x1 - (vb.x1 - vb.x0) / 3, at, vb.x1 + 14, at + kPitch});
        hits.rows.push_back(h);
    }
    if (bar) {
        const double t0 = list.y0 + 14, t1 = list.y1 - 14, len = std::max(40.0, (t1 - t0) * view / total), at = t0 + (t1 - t0 - len) * scroll / hits.scroll_max;
        pen.rrect(list.x1 - 21, t0, list.x1 - 11, t1, 5, rgba(28, 9, 5, 255));
        pen.rrect_v(list.x1 - 21, at, list.x1 - 11, at + len, 5, sb::kGoldT, sb::kGoldB);
    }

    // the parchment: what the chosen row does
    lay(pen.S, kept_picture(std::to_string(W) + "x" + std::to_string(H) + "help" + m.help_title + "|" + m.help + "|" + m.warn, [&] {
        sb::Layer L;
        Pen hp = sb::layer_pen(pen, L, help.x0 - 14, help.y0 - 12, help.x1 + 14, help.y1 + 16);
        sheet(hp, help, 23);
        const auto [head, size] = fitted(hp, m.help_title, 2.3, 2.0, help.x1 - help.x0 - 52);
        letters_at(hp, help.x0 + 26, help.y0 + 12, head, size, rgba(176, 40, 22, 255));
        const std::vector<std::string> lines = wrapped(hp, m.help, 2.0, help.x1 - help.x0 - 48);
        const std::size_t most = m.warn.empty() ? 3 : 2;
        for (std::size_t i = 0; i < lines.size() && i < most; ++i) {
            std::string line = lines[i];
            if (i + 1 == most && lines.size() > most) line += "...";
            letters_at(hp, help.x0 + 26, help.y0 + 34 + 19.0 * static_cast<double>(i), line, 2.0, sb::kParchInk);
        }
        if (!m.warn.empty()) letters_at(hp, help.x0 + 26, help.y0 + 34 + 19.0 * static_cast<double>(std::min(lines.size(), most)), m.warn, 2.0, rgba(196, 40, 20, 255));
        return L;
    }), 0, 0, H);

    // a list of values, or a question: over the recess, which is dimmed under it
    if (!m.picker.options.empty() || m.question.open) pen.rrect(list.x0 + 3, list.y0 + 3, list.x1 - 3, list.y1 - 3, 11, rgba(20, 6, 3, 170));
    if (!m.picker.options.empty()) {
        // a long list (a controller's ten buttons) stands in two columns, read down the first and then the second
        const int count = static_cast<int>(m.picker.options.size()), columns = count > 6 ? 2 : 1, down = (count + columns - 1) / columns;
        const double room = list.y1 - list.y0 - 20 - 48, each = std::min(62.0, room / down), high = 48 + each * down + 8;
        const Box b{list.x0 + 60, (list.y0 + list.y1 - high) / 2, list.x1 - 60, (list.y0 + list.y1 + high) / 2};
        hits.panel = out(b);
        pen.rrect(b.x0, b.y0 + 5, b.x1, b.y1 + 5, 14, rgba(10, 3, 2, 170));
        pen.rrect(b.x0, b.y0, b.x1, b.y1, 14, sb::kInk);
        pen.rrect_v(b.x0 + 4, b.y0 + 4, b.x1 - 4, b.y1 - 4, 11, sb::kParch, rgba(236, 210, 156, 255));
        letters_at(pen, b.x0 + 24, b.y0 + 17, upper(m.picker.title), 2.3, rgba(176, 40, 22, 255));
        for (int i = 0; i < count; ++i) {
            const double wide = (b.x1 - b.x0 - 24) / columns, left = b.x0 + 12 + wide * (i / down);
            const Box o{left, b.y0 + 48 + (i % down) * each, left + wide, b.y0 + 48 + (i % down + 1) * each - 4};
            hits.options.push_back(out({o.x0, o.y0 - 2, o.x1, o.y1 + 2}));
            const bool on = i == m.picker.index;
            if (on) {
                pen.rrect(o.x0, o.y0, o.x1, o.y1, 10, sb::kInk);
                pen.rrect_v(o.x0 + 3, o.y0 + 3, o.x1 - 3, o.y1 - 3, 8, sb::kGoldT, sb::kGoldB);
            }
            const auto [text, tp] = fitted(pen, m.picker.options[i], 2.7, 2.0, o.x1 - o.x0 - (columns > 1 ? 66 : 80));
            letters_at(pen, o.x0 + 20, (o.y0 + o.y1 - letters_h(pen, tp)) / 2, text, tp, sb::kInk);
            if (i == m.picker.current) {  // the one in force: a tick
                const double cx = o.x1 - 34, cy = (o.y0 + o.y1) / 2;
                pen.line(cx - 10, cy, cx - 3, cy + 8, 5, sb::kInk);
                pen.line(cx - 3, cy + 8, cx + 11, cy - 9, 5, sb::kInk);
            }
        }
    }
    if (m.question.open) {
        const Box b{list.x0 + 18, list.y0 + 12, list.x1 - 18, list.y1 - 12};
        hits.panel = out(b);
        sheet(pen, b, 41);
        const auto [head, hp] = fitted(pen, m.question.title, 3.0, 2.3, b.x1 - b.x0 - 60);
        letters_at(pen, b.x0 + 30, b.y0 + 24, head, hp, rgba(176, 40, 22, 255));
        const double bottom = b.y1 - 78;
        double ty = b.y0 + 62;
        for (const std::string &line : wrapped(pen, m.question.body, 2.0, b.x1 - b.x0 - 58)) {
            if (ty + 16 > bottom - 6) break;
            letters_at(pen, b.x0 + 30, ty, line, 2.0, sb::kParchInk);
            ty += 22;
        }
        const double mid = (b.x0 + b.x1) / 2;
        const Box no{b.x0 + 24, bottom, mid - 8, b.y1 - 18}, yes{mid + 8, bottom, b.x1 - 24, b.y1 - 18};
        big_button(pen, no, m.question.no, m.question.focus == 1);
        big_button(pen, yes, m.question.yes, m.question.focus == 0);
        hits.no = out({b.x0, no.y0 - 10, mid, b.y1});
        hits.yes = out({mid, yes.y0 - 10, b.x1, b.y1});
    }
    return hits;
}

}  // namespace touchboard
