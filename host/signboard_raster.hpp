// Anti-aliased shapes for the Signboard menu look (quickmenu.cpp). Header-only so the NRO's host source list
// does not change. Signboard is drawn on the CPU into the menu's RGBA panel like every other look, but where the
// Classic and Cartoon painters fill whole pixels, a hand-inked signboard needs soft edges: a wobbly board outline
// or a tilted tab with stair-stepped edges reads as a bug, not as wood. So every shape here is first turned into a
// coverage mask (0..255 per pixel, computed from four sub-scanlines per row) and the mask is then painted with a
// colour. Shapes are combined by taking the larger coverage, which is close enough to a true union at these sizes
// and needs no polygon clipping.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace quickmenu {
namespace raster {

struct Pt {
    double x, y;
};

// A coverage mask over a rectangle of the panel (x, y, w, h in panel pixels). Masks are sized to the shape so
// a small stamp does not clear and walk a full-panel buffer.
struct Mask {
    int x = 0, y = 0, w = 0, h = 0;
    std::vector<std::uint8_t> a;
    Mask() = default;
    Mask(int x_, int y_, int w_, int h_) : x(x_), y(y_), w(std::max(0, w_)), h(std::max(0, h_)), a(static_cast<std::size_t>(w) * h, 0) {}
    std::uint8_t at(int gx, int gy) const {
        const int lx = gx - x, ly = gy - y;
        if (lx < 0 || ly < 0 || lx >= w || ly >= h) return 0;
        return a[static_cast<std::size_t>(ly) * w + lx];
    }
};

inline Mask mask_around(const Pt *pts, int n, double grow) {
    double x0 = pts[0].x, y0 = pts[0].y, x1 = x0, y1 = y0;
    for (int i = 1; i < n; ++i) {
        x0 = std::min(x0, pts[i].x); y0 = std::min(y0, pts[i].y);
        x1 = std::max(x1, pts[i].x); y1 = std::max(y1, pts[i].y);
    }
    const int ix = static_cast<int>(std::floor(x0 - grow)) - 1, iy = static_cast<int>(std::floor(y0 - grow)) - 1;
    return Mask(ix, iy, static_cast<int>(std::ceil(x1 + grow)) + 2 - ix, static_cast<int>(std::ceil(y1 + grow)) + 2 - iy);
}

// Even-odd polygon coverage, max-combined into m. Four sub-scanlines per pixel row give 4 vertical levels; the
// horizontal edge of each span is fractional, so slopes still come out smooth.
inline void cover_poly(Mask &m, const Pt *pts, int n) {
    if (n < 3 || m.w == 0 || m.h == 0) return;
    // Work only over the rows and columns the polygon touches: a thick polyline is many small quads inside one
    // big mask, and walking the whole mask for each of them is what made the first build slow.
    double px0 = pts[0].x, px1 = px0, py0 = pts[0].y, py1 = py0;
    for (int i = 1; i < n; ++i) {
        px0 = std::min(px0, pts[i].x); px1 = std::max(px1, pts[i].x);
        py0 = std::min(py0, pts[i].y); py1 = std::max(py1, pts[i].y);
    }
    const int r0 = std::max(0, static_cast<int>(std::floor(py0)) - m.y), r1 = std::min(m.h, static_cast<int>(std::ceil(py1)) + 1 - m.y);
    const int c0 = std::max(0, static_cast<int>(std::floor(px0)) - m.x), c1 = std::min(m.w, static_cast<int>(std::ceil(px1)) + 2 - m.x);
    if (r0 >= r1 || c0 >= c1) return;
    std::vector<double> acc(static_cast<std::size_t>(m.w));
    std::vector<double> xs;
    xs.reserve(static_cast<std::size_t>(n));
    for (int row = r0; row < r1; ++row) {
        std::fill(acc.begin() + c0, acc.begin() + c1, 0.0);
        bool any = false;
        for (int sub = 0; sub < 4; ++sub) {
            const double yy = m.y + row + (sub + 0.5) / 4.0;
            xs.clear();
            for (int i = 0; i < n; ++i) {
                const Pt &p = pts[i], &q = pts[(i + 1) % n];
                if ((p.y <= yy && yy < q.y) || (q.y <= yy && yy < p.y)) xs.push_back(p.x + (q.x - p.x) * (yy - p.y) / (q.y - p.y));
            }
            std::sort(xs.begin(), xs.end());
            for (std::size_t k = 0; k + 1 < xs.size(); k += 2) {
                const double a = std::max<double>(xs[k] - m.x, 0.0), b = std::min<double>(xs[k + 1] - m.x, m.w);
                if (b <= a) continue;
                any = true;
                const int ia = static_cast<int>(a), ib = static_cast<int>(b);
                if (ia == ib) { acc[static_cast<std::size_t>(ia)] += (b - a) / 4.0; continue; }
                acc[static_cast<std::size_t>(ia)] += (ia + 1 - a) / 4.0;
                for (int c = ia + 1; c < ib && c < m.w; ++c) acc[static_cast<std::size_t>(c)] += 0.25;
                if (ib < m.w) acc[static_cast<std::size_t>(ib)] += (b - ib) / 4.0;
            }
        }
        if (!any) continue;
        std::uint8_t *dst = &m.a[static_cast<std::size_t>(row) * m.w];
        for (int c = c0; c < c1; ++c) {
            const int v = static_cast<int>(std::lround(std::min(1.0, acc[static_cast<std::size_t>(c)]) * 255.0));
            if (v > dst[c]) dst[c] = static_cast<std::uint8_t>(v);
        }
    }
}

inline void cover_circle(Mask &m, double cx, double cy, double r) {
    if (r <= 0) return;
    const int seg = std::clamp(static_cast<int>(r * 1.6), 12, 64);  // enough sides that the rim never shows facets
    std::vector<Pt> p(static_cast<std::size_t>(seg));
    for (int i = 0; i < seg; ++i) p[static_cast<std::size_t>(i)] = {cx + std::cos(6.283185307 * i / seg) * r, cy + std::sin(6.283185307 * i / seg) * r};
    cover_poly(m, p.data(), seg);
}

inline void cover_ellipse(Mask &m, double cx, double cy, double rx, double ry) {
    const int seg = std::clamp(static_cast<int>(std::max(rx, ry) * 1.6), 12, 64);
    std::vector<Pt> p(static_cast<std::size_t>(seg));
    for (int i = 0; i < seg; ++i) p[static_cast<std::size_t>(i)] = {cx + std::cos(6.283185307 * i / seg) * rx, cy + std::sin(6.283185307 * i / seg) * ry};
    cover_poly(m, p.data(), seg);
}

// A thick segment with round caps: a quad plus a disc at each end, which is also what makes polylines join round.
inline void cover_line(Mask &m, Pt a, Pt b, double width) {
    const double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy), r = width / 2;
    if (len > 1e-6) {
        const double nx = -dy / len * r, ny = dx / len * r;
        const Pt q[4] = {{a.x + nx, a.y + ny}, {b.x + nx, b.y + ny}, {b.x - nx, b.y - ny}, {a.x - nx, a.y - ny}};
        cover_poly(m, q, 4);
    }
    cover_circle(m, a.x, a.y, r);
    cover_circle(m, b.x, b.y, r);
}

inline void cover_polyline(Mask &m, const Pt *pts, int n, double width, bool closed = false) {
    for (int i = 0; i + 1 < n; ++i) cover_line(m, pts[i], pts[i + 1], width);
    if (closed && n > 2) cover_line(m, pts[n - 1], pts[0], width);
}

inline void cover_rrect(Mask &m, double x0, double y0, double x1, double y1, double r) {
    r = std::max(0.0, std::min(r, std::min(x1 - x0, y1 - y0) / 2));
    std::vector<Pt> p;
    const double cxs[4] = {x1 - r, x1 - r, x0 + r, x0 + r}, cys[4] = {y0 + r, y1 - r, y1 - r, y0 + r};
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i <= 6; ++i) {
            const double t = (k * 90.0 - 90.0 + i * 15.0) * 3.14159265 / 180.0;
            p.push_back({cxs[k] + std::cos(t) * r, cys[k] + std::sin(t) * r});
        }
    cover_poly(m, p.data(), static_cast<int>(p.size()));
}

// Three box passes approximate a Gaussian. Used once per cached layer (shadows, the parchment's burnt edge),
// never per frame.
inline void blur(Mask &m, int radius) {
    if (radius <= 0 || m.w == 0) return;
    std::vector<int> tmp(static_cast<std::size_t>(m.w));
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < m.h; ++y) {
            std::uint8_t *r = &m.a[static_cast<std::size_t>(y) * m.w];
            int sum = 0;
            for (int x = -radius; x <= radius; ++x) sum += r[std::clamp(x, 0, m.w - 1)];
            for (int x = 0; x < m.w; ++x) {
                tmp[static_cast<std::size_t>(x)] = sum / (2 * radius + 1);
                sum += r[std::min(m.w - 1, x + radius + 1)] - r[std::max(0, x - radius)];
            }
            for (int x = 0; x < m.w; ++x) r[x] = static_cast<std::uint8_t>(tmp[static_cast<std::size_t>(x)]);
        }
        // the vertical pass walks rows with one running sum per column, so it reads memory in order
        std::vector<int> sum(static_cast<std::size_t>(m.w), 0);
        std::vector<std::uint8_t> out(m.a.size());
        const auto row = [&](int y) { return &m.a[static_cast<std::size_t>(std::clamp(y, 0, m.h - 1)) * m.w]; };
        for (int y = -radius; y <= radius; ++y) {
            const std::uint8_t *r = row(y);
            for (int x = 0; x < m.w; ++x) sum[static_cast<std::size_t>(x)] += r[x];
        }
        for (int y = 0; y < m.h; ++y) {
            std::uint8_t *o = &out[static_cast<std::size_t>(y) * m.w];
            const std::uint8_t *add = row(y + radius + 1), *sub = row(y - radius);
            for (int x = 0; x < m.w; ++x) {
                o[x] = static_cast<std::uint8_t>(sum[static_cast<std::size_t>(x)] / (2 * radius + 1));
                sum[static_cast<std::size_t>(x)] += add[x] - sub[x];
            }
        }
        m.a.swap(out);
    }
}

// Grow a mask by r pixels (a square max filter, separable). Used for the title's ink ring and cyan rim.
inline Mask grown(const Mask &src, int r) {
    Mask m(src.x - r, src.y - r, src.w + 2 * r, src.h + 2 * r), t(m.x, m.y, m.w, m.h);
    for (int y = 0; y < src.h; ++y)
        for (int x = 0; x < src.w; ++x) {
            const std::uint8_t v = src.a[static_cast<std::size_t>(y) * src.w + x];
            if (!v) continue;
            for (int k = 0; k <= 2 * r; ++k) {
                std::uint8_t &d = t.a[static_cast<std::size_t>(y + r) * t.w + x + k];
                d = std::max(d, v);
            }
        }
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            const std::uint8_t v = t.a[static_cast<std::size_t>(y) * t.w + x];
            if (!v) continue;
            for (int k = -r; k <= r; ++k) {
                if (y + k < 0 || y + k >= m.h) continue;
                std::uint8_t &d = m.a[static_cast<std::size_t>(y + k) * m.w + x];
                d = std::max(d, v);
            }
        }
    return m;
}

inline std::uint32_t pack(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
}

// Straight-alpha "over" of one colour at coverage `cov` (0..255) onto the panel pixel.
inline void over(std::uint32_t &d, std::uint32_t c, int cov) {
    const int sa = static_cast<int>((c >> 24) & 0xFF) * cov / 255;
    if (sa <= 0) return;
    if (sa >= 255) {  // opaque paint: the common case inside every shape
        d = c | 0xFF000000u;
        return;
    }
    const int da = static_cast<int>((d >> 24) & 0xFF);
    if (da == 255) {  // onto the opaque board: a plain mix, no alpha to carry
        const int ia = 255 - sa;
        const auto mix = [&](int sh) { return ((static_cast<int>((c >> sh) & 0xFF) * sa + static_cast<int>((d >> sh) & 0xFF) * ia) * 257 + 32896) >> 16; };
        d = pack(mix(0), mix(8), mix(16), 255);
        return;
    }
    const int oa = sa + da * (255 - sa) / 255;
    if (oa <= 0) return;
    const auto ch = [&](int sh) {
        const int sc = static_cast<int>((c >> sh) & 0xFF), dc = static_cast<int>((d >> sh) & 0xFF);
        return (sc * sa + dc * da * (255 - sa) / 255) / oa;
    };
    d = pack(ch(0), ch(8), ch(16), oa);
}

// The surface everything paints onto: a panel-sized straight-RGBA buffer (the Picture's pixels).
struct Surface {
    std::uint32_t *px;
    int w, h;
    // Paint a mask in one colour; dx, dy shift it (drop shadows reuse the shape's own mask).
    void paint(const Mask &m, std::uint32_t c, int dx = 0, int dy = 0) {
        for (int y = 0; y < m.h; ++y) {
            const int gy = m.y + y + dy;
            if (gy < 0 || gy >= h) continue;
            for (int x = 0; x < m.w; ++x) {
                const int gx = m.x + x + dx;
                if (gx < 0 || gx >= w) continue;
                const int cov = m.a[static_cast<std::size_t>(y) * m.w + x];
                if (cov) over(px[static_cast<std::size_t>(gy) * w + gx], c, cov);
            }
        }
    }
    // Paint a mask with a vertical blend from `top` at y0 to `bot` at y1 (letters, pills, coins).
    void paint_v(const Mask &m, std::uint32_t top, std::uint32_t bot, double y0, double y1) {
        for (int y = 0; y < m.h; ++y) {
            const int gy = m.y + y;
            if (gy < 0 || gy >= h) continue;
            const double t = std::clamp((gy - y0) / std::max(1.0, y1 - y0), 0.0, 1.0);
            const auto mix = [&](int sh) {
                return static_cast<int>(((top >> sh) & 0xFF) * (1 - t) + ((bot >> sh) & 0xFF) * t);
            };
            const std::uint32_t c = pack(mix(0), mix(8), mix(16), mix(24));
            for (int x = 0; x < m.w; ++x) {
                const int gx = m.x + x;
                if (gx < 0 || gx >= w) continue;
                const int cov = m.a[static_cast<std::size_t>(y) * m.w + x];
                if (cov) over(px[static_cast<std::size_t>(gy) * w + gx], c, cov);
            }
        }
    }
    // A rectangle with fractional edges, each pixel covered by its overlap (font pixels on the turned parchment).
    void rect_aa(double x0, double y0, double x1, double y1, std::uint32_t c) {
        for (int j = std::max(0, static_cast<int>(std::floor(y0))); j < std::min(h, static_cast<int>(std::ceil(y1))); ++j) {
            const double cy = std::min(y1, j + 1.0) - std::max(y0, static_cast<double>(j));
            for (int i = std::max(0, static_cast<int>(std::floor(x0))); i < std::min(w, static_cast<int>(std::ceil(x1))); ++i) {
                const double cx = std::min(x1, i + 1.0) - std::max(x0, static_cast<double>(i));
                const int cov = static_cast<int>(cx * cy * 255 + 0.5);
                if (cov > 0) over(px[static_cast<std::size_t>(j) * w + i], c, cov);
            }
        }
    }
    void rect(int x, int y, int rw, int rh, std::uint32_t c) {
        for (int j = std::max(0, y); j < std::min(h, y + rh); ++j)
            for (int i = std::max(0, x); i < std::min(w, x + rw); ++i) over(px[static_cast<std::size_t>(j) * w + i], c, 255);
    }
};

// Composite `src` (a w x h straight-RGBA layer whose (0, 0) sits at panel (ox, oy)) onto `dst`, turned by
// `deg` degrees counter-clockwise about panel point (cx, cy), with bilinear sampling. Tilted tabs, the RESTART
// stamp and the pinned parchment are each painted flat in their own layer first, then turned here, so the
// shapes and the letters on them tilt together.
inline void over_rotated(Surface &dst, const std::vector<std::uint32_t> &src, int sw, int sh, int ox, int oy, double deg, double cx, double cy) {
    const double t = deg * 3.14159265358979 / 180.0, cs = std::cos(t), sn = std::sin(t);
    // the turned layer's bounding box in panel pixels
    double bx0 = 1e9, by0 = 1e9, bx1 = -1e9, by1 = -1e9;
    for (const Pt c : {Pt{double(ox), double(oy)}, Pt{double(ox + sw), double(oy)}, Pt{double(ox), double(oy + sh)}, Pt{double(ox + sw), double(oy + sh)}}) {
        const double rx = cx + (c.x - cx) * cs + (c.y - cy) * sn, ry = cy - (c.x - cx) * sn + (c.y - cy) * cs;
        bx0 = std::min(bx0, rx); by0 = std::min(by0, ry); bx1 = std::max(bx1, rx); by1 = std::max(by1, ry);
    }
    const auto sample = [&](int x, int y) -> std::uint32_t {
        if (x < 0 || y < 0 || x >= sw || y >= sh) return 0;
        return src[static_cast<std::size_t>(y) * sw + x];
    };
    for (int y = std::max(0, static_cast<int>(by0) - 1); y < std::min(dst.h, static_cast<int>(by1) + 2); ++y)
        for (int x = std::max(0, static_cast<int>(bx0) - 1); x < std::min(dst.w, static_cast<int>(bx1) + 2); ++x) {
            // inverse turn: where in the flat layer this panel pixel's centre comes from
            const double px = x + 0.5 - cx, py = y + 0.5 - cy;
            const double sx = cx + px * cs - py * sn - ox - 0.5, sy = cy + px * sn + py * cs - oy - 0.5;
            const int ix = static_cast<int>(std::floor(sx)), iy = static_cast<int>(std::floor(sy));
            if (ix < -1 || iy < -1 || ix >= sw || iy >= sh) continue;
            const double fx = sx - ix, fy = sy - iy;
            const std::uint32_t q[4] = {sample(ix, iy), sample(ix + 1, iy), sample(ix, iy + 1), sample(ix + 1, iy + 1)};
            const double wq[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
            // premultiplied average, so transparent neighbours do not darken the edge
            double a = 0, r = 0, g = 0, b = 0;
            for (int k = 0; k < 4; ++k) {
                const double qa = ((q[k] >> 24) & 0xFF) * wq[k];
                a += qa; r += (q[k] & 0xFF) * qa; g += ((q[k] >> 8) & 0xFF) * qa; b += ((q[k] >> 16) & 0xFF) * qa;
            }
            if (a < 0.5) continue;
            over(dst.px[static_cast<std::size_t>(y) * dst.w + x],
                 pack(static_cast<int>(r / a), static_cast<int>(g / a), static_cast<int>(b / a), 255), static_cast<int>(a));
        }
}

// A small deterministic generator for the board's grain and wobble: the same picture every time the menu opens.
struct Rand {
    std::uint32_t s;
    double next() {
        s = s * 1664525u + 1013904223u;
        return (s >> 8) / 16777216.0;
    }
    double uniform(double a, double b) { return a + (b - a) * next(); }
    int range(int a, int b) { return a + static_cast<int>(next() * (b - a + 1)) % (b - a + 1); }
};

}  // namespace raster
}  // namespace quickmenu
