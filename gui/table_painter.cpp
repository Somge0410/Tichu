#include "table_window.h"
#include "ace_poems.h"
#include "table_exchange.h"
#include "cards.h"

#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace table {
namespace gp = Gdiplus;
namespace {
using Ink = gp::Color;
const Ink page(12, 24, 42), panel(21, 42, 62), raised(32, 57, 76), edge(83, 113, 124);
const Ink gold(238, 194, 119), turquoise(108, 207, 194), ivory(253, 244, 224), mist(203, 219, 219);
const Ink dark(27, 39, 52), paper(246, 234, 211), paper_ink(34, 49, 65), paper_muted(82, 88, 91);
const Ink paper_rule(192, 162, 111), cinnabar(155, 59, 54), peacock(27, 103, 102), clear(0, 0, 0, 0);
const Ink suit_inks[] = {Ink(30, 65, 106), Ink(24, 78, 58), Ink(132, 40, 43), Ink(46, 39, 44)};
using Box = gp::RectF;
constexpr auto left = gp::StringAlignmentNear, center = gp::StringAlignmentCenter,
               right = gp::StringAlignmentFar;
constexpr float base_width = 1200, canvas_height = 780;
constexpr float margin = 24, score_width = 200, column_gap = 14;
constexpr float hand_card_width = 86, hand_card_height = 129;
constexpr float surface_top = 84, hand_panel_height = 220;
constexpr float hand_top = canvas_height - margin - hand_panel_height;
constexpr float action_height = 36, action_y = canvas_height - margin - 5 - action_height;
constexpr float hand_cards_y = action_y - 5 - hand_card_height;

void set_quality(gp::Graphics& canvas) {
    canvas.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    canvas.SetTextRenderingHint(gp::TextRenderingHintAntiAliasGridFit);
    canvas.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
}

void rounded(gp::GraphicsPath& p, Box b, float radius) {
    const float d = std::min({radius * 2, b.Width, b.Height});
    p.AddArc(b.X, b.Y, d, d, 180.f, 90.f);
    p.AddArc(b.GetRight() - d, b.Y, d, d, 270.f, 90.f);
    p.AddArc(b.GetRight() - d, b.GetBottom() - d, d, d, 0.f, 90.f);
    p.AddArc(b.X, b.GetBottom() - d, d, d, 90.f, 90.f);
    p.CloseFigure();
}

void eight_point_star(gp::GraphicsPath& path, float x, float y, float radius) {
    gp::PointF star[16];
    for (int i = 0; i < 16; ++i) {
        const float angle = i * 3.14159265f / 8;
        const float r = i % 2 ? .78f * radius : radius;
        star[i] = {x + r * std::sin(angle), y - r * std::cos(angle)};
    }
    path.AddPolygon(star, 16);
}

std::wstring signed_score(int score) { return (score > 0 ? L"+" : L"") + std::to_wstring(score); }

std::wstring team_name(PlayerID team, const wchar_t* joiner) {
    return seat_name(team) + joiner + seat_name(team + 2);
}

std::wstring elo_change(double change) {
    const long rounded = std::lround(change);
    if (!rounded) return L"±0";
    return (rounded > 0 ? L"+" : L"−") + std::to_wstring(std::labs(rounded));
}

std::wstring elo_summary(const PlayerRating& rating) {
    const auto elo = std::to_wstring(std::lround(rating.elo)) + L" Elo";
    if (rating.provisional()) return elo + L"  ·  provisional";
    return elo + L"  ± " + std::to_wstring(std::lround(1.96 * rating.spread));
}

} // namespace

class TablePainter {
public:
    TablePainter(TableWindow& window, gp::Graphics& graphics, float logical_width)
        : s(window), g(graphics), canvas_width(logical_width),
          surface(margin, surface_top, canvas_width - 2 * margin - score_width - column_gap,
                  window.screen_ == Screen::Lobby || !window.view_ ? 412.f : hand_top - 8 - surface_top),
          mid(surface.X + surface.Width / 2), mid_y(surface.Y + surface.Height / 2) {}
    void draw();
    void flying_cards();
    void call_announcement();

private:
    void box(Box b, Ink fill, Ink border, float radius = 8, float width = 1);
    void cartouche(Box b, Ink fill, Ink border, float cut = 6, float width = 1);
    void seal(float x, float y, float radius, Ink fill, Ink outline);
    void divider(float x1, float x2, float y, Ink ink);
    void floral_rule(float x1, float x2, float y, float height, Ink ink);
    void line(float x1, float y1, float x2, float y2, Ink ink, float width = 1);
    void circle(float x, float y, float radius, Ink ink);
    void text(const std::wstring& value, Box b, float size, Ink ink, bool display = false,
              gp::StringAlignment alignment = left, bool bold = false, const gp::FontFamily* family = nullptr);
    void scoreboard_names(const std::wstring& names, Box b, float size, Ink ink, gp::StringAlignment alignment);
    void persian_text(const std::wstring& words, Box b, float size, Ink ink, bool bold = false);
    void target(Box b, Action a, int value = 0);
    void button(Box b, const std::wstring& label, Action a, int value = 0, bool primary = false,
                bool enabled = true, bool active = false);
    void sigil(int suit, float x, float y, float r, Ink ink);
    void miniature(gp::Image& image, Box bounds, float opacity = 1);
    float device_scale() const;
    void blit(gp::Bitmap& image, float x, float y, float k);
    template <class Paint>
    void cached(const std::tuple<int, int, int, int, bool>& key, Box b, const Paint& paint);
    gp::Image& special_art(Cards c) const;
    void rank_medallion(float x, float y, float radius);
    void card_paper(Box b, gp::Image& image, bool selected = false);
    void ace_face(int suit, Box b);
    void card(Cards c, Box b, bool selected = false, const MoveInfo* played = nullptr);
    void card_face(Cards c, Box b, bool selected, const MoveInfo* played);
    Box seat_bounds(PlayerID id) const;
    void seat(PlayerID id);
    bool last_played(PlayerID id) const;
    void playing_surface();
    void lobby();
    void bot_menu();
    void rail();
    void recent_plays(Box area);
    void prompt();
    void trick();
    void played_cards(CardStack bits, const MoveInfo& face);
    void hand();
    void hand_status(Box area);
    void controls();
    void help();
    void folio(Box b);
    void poetry();
    void recipients();
    TableWindow& s;
    gp::Graphics& g;
    const float canvas_width;
    const Box surface;
    const float mid, mid_y;
    gp::FontFamily serif{L"Baskervville"}, fallback_serif{L"Baskerville Old Face"};
    gp::FontFamily sans{L"DM Sans"}, fallback_sans{L"Segoe UI"};
    gp::FontFamily indices{L"Georgia"}, persian{L"Tahoma"}, verse_family{L"Times New Roman"};
    const gp::FontFamily* display_font =
        serif.GetLastStatus() == gp::Ok
            ? &serif
            : (fallback_serif.GetLastStatus() == gp::Ok ? &fallback_serif : gp::FontFamily::GenericSerif());
    const gp::FontFamily* body_font =
        sans.GetLastStatus() == gp::Ok
            ? &sans
            : (fallback_sans.GetLastStatus() == gp::Ok ? &fallback_sans : gp::FontFamily::GenericSansSerif());
    const gp::FontFamily* index_font = indices.GetLastStatus() == gp::Ok ? &indices : display_font;
    const gp::FontFamily* numeral_font = persian.GetLastStatus() == gp::Ok ? &persian : body_font;
    const gp::FontFamily* verse_font = verse_family.GetLastStatus() == gp::Ok ? &verse_family : numeral_font;
};

void TablePainter::box(Box b, Ink fill, Ink border, float radius, float width) {
    gp::GraphicsPath path;
    rounded(path, b, radius);
    gp::SolidBrush brush(fill);
    g.FillPath(&brush, &path);
    if (border.GetA()) {
        gp::Pen pen(border, width);
        g.DrawPath(&pen, &path);
    }
}

void TablePainter::cartouche(Box b, Ink fill, Ink border, float cut, float width) {
    cut = std::min({cut, b.Width / 3, b.Height / 3});
    const float x = b.X, y = b.Y, r = b.GetRight(), d = b.GetBottom();
    const gp::PointF corners[] = {{x + cut, y}, {r - cut, y}, {r, y + cut}, {r, d - cut},
                                  {r - cut, d}, {x + cut, d}, {x, d - cut}, {x, y + cut}};
    if (fill.GetA()) {
        gp::SolidBrush brush(fill);
        g.FillPolygon(&brush, corners, 8);
    }
    if (border.GetA()) {
        gp::Pen pen(border, width);
        g.DrawPolygon(&pen, corners, 8);
    }
}

void TablePainter::seal(float x, float y, float radius, Ink fill, Ink outline) {
    gp::GraphicsPath star;
    eight_point_star(star, x, y, radius);
    gp::SolidBrush brush(fill);
    gp::Pen pen(outline, std::max(.7f, radius * .055f));
    g.FillPath(&brush, &star);
    g.DrawPath(&pen, &star);
    const float ring = radius * .55f;
    g.DrawEllipse(&pen, x - ring, y - ring, ring * 2, ring * 2);
    circle(x, y, radius * .16f, outline);
}

void TablePainter::divider(float x1, float x2, float y, Ink ink) {
    const float mid = (x1 + x2) / 2;
    line(x1, y, mid - 8, y, ink);
    sigil(Blue, mid, y, 3.5f, ink);
    line(mid + 8, y, x2, y, ink);
}

void TablePainter::floral_rule(float x1, float x2, float y, float height, Ink ink) {
    auto& flower = *s.floral_divider_;
    const float width = std::min((x2 - x1) * .8f, height * flower.GetWidth() / flower.GetHeight());
    const float x = (x1 + x2 - width) / 2;
    line(x1, y, x - 4, y, ink);
    miniature(flower, {x, y - height / 2, width, height});
    line(x + width + 4, y, x2, y, ink);
}

void TablePainter::line(float x1, float y1, float x2, float y2, Ink ink, float width) {
    gp::Pen p(ink, width);
    g.DrawLine(&p, x1, y1, x2, y2);
}

void TablePainter::circle(float x, float y, float radius, Ink ink) {
    gp::SolidBrush b(ink);
    g.FillEllipse(&b, x - radius, y - radius, 2 * radius, 2 * radius);
}

void TablePainter::text(const std::wstring& value, Box b, float size, Ink ink, bool display,
                        gp::StringAlignment alignment, bool bold, const gp::FontFamily* family) {
    const gp::FontFamily* face = family ? family : (display ? display_font : body_font);
    const INT style = bold ? gp::FontStyleBold : gp::FontStyleRegular;
    gp::Font font(face, size, style, gp::UnitPixel);
    gp::StringFormat fmt;
    fmt.SetAlignment(alignment);
    fmt.SetLineAlignment(center);
    fmt.SetFormatFlags(gp::StringFormatFlagsNoWrap);
    if (family)
        fmt.SetDigitSubstitution(LANG_NEUTRAL, gp::StringDigitSubstituteNone);
    fmt.SetTrimming(gp::StringTrimmingEllipsisCharacter);
    gp::SolidBrush brush(ink);
    std::wstring plain = value;
    std::vector<gp::CharacterRange> macrons;
    // Baskerville Old Face has no macron vowels, and GDI+ would substitute another typeface for them.
    // Draw the plain letter instead and set the bar above it in the same ink.
    if (face == &fallback_serif) {
        for (INT i = 0; i < static_cast<INT>(plain.size()) && macrons.size() < 32; ++i) {
            if (plain[i] != L'\u0101' && plain[i] != L'\u0100') continue;
            plain[i] = plain[i] == L'\u0101' ? L'a' : L'A';
            macrons.push_back({i, 1});
        }
    }
    if (macrons.empty()) {
        g.DrawString(value.c_str(), static_cast<INT>(value.size()), &font, b, &fmt, &brush);
        return;
    }
    // Unhinted layout scales exactly, so positions measured without the view transform match the drawing.
    const auto hint = g.GetTextRenderingHint();
    g.SetTextRenderingHint(gp::TextRenderingHintAntiAlias);
    g.DrawString(plain.c_str(), static_cast<INT>(plain.size()), &font, b, &fmt, &brush);
    g.SetTextRenderingHint(hint);
    gp::Bitmap probe(1, 1, PixelFormat32bppPARGB);
    gp::Graphics measure(&probe);
    measure.SetTextRenderingHint(gp::TextRenderingHintAntiAlias);
    fmt.SetMeasurableCharacterRanges(static_cast<INT>(macrons.size()), macrons.data());
    std::vector<gp::Region> cells(macrons.size());
    measure.MeasureCharacterRanges(plain.c_str(), static_cast<INT>(plain.size()), &font, b, &fmt,
                                   static_cast<INT>(cells.size()), cells.data());
    for (std::size_t k = 0; k < cells.size(); ++k) {
        Box cell;
        cells[k].GetBounds(&cell, &measure);
        if (cell.Width <= 0) continue;  // Trimmed by the ellipsis.
        const wchar_t letter = plain[macrons[k].First];
        gp::GraphicsPath outline;
        outline.AddString(&letter, 1, face, style, size, gp::PointF(0, 0), gp::StringFormat::GenericTypographic());
        Box glyph;
        outline.GetBounds(&glyph);
        const float thickness = size * (bold ? .075f : .058f), width = glyph.Width * .92f;
        const float bar_bottom = cell.Y + glyph.Y - size * .055f;
        g.FillRectangle(&brush, cell.X + cell.Width / 2 - width / 2, bar_bottom - thickness, width, thickness);
    }
}

void TablePainter::persian_text(const std::wstring& words, Box b, float size, Ink ink, bool bold) {
    gp::StringFormat format(gp::StringFormatFlagsDirectionRightToLeft | gp::StringFormatFlagsNoWrap,
                            MAKELANGID(LANG_PERSIAN, SUBLANG_DEFAULT));
    format.SetAlignment(center);
    format.SetLineAlignment(center);
    format.SetTrimming(gp::StringTrimmingNone);
    const int length = static_cast<int>(words.size());
    const auto style = bold ? gp::FontStyleBold : gp::FontStyleRegular;
    gp::Font preferred(verse_font, size, style, gp::UnitPixel);
    Box measured;
    g.MeasureString(words.c_str(), length, &preferred, gp::PointF(0, 0), &format, &measured);
    const float fit = std::min({1.f, b.Width / std::max(1.f, measured.Width),
                                b.Height / std::max(1.f, measured.Height)});
    gp::Font font(verse_font, size * fit, style, gp::UnitPixel);
    gp::SolidBrush brush(ink);
    g.DrawString(words.c_str(), length, &font, b, &format, &brush);
}

void TablePainter::scoreboard_names(const std::wstring& names, Box b, float size, Ink ink,
                                    gp::StringAlignment alignment) {
    gp::StringFormat format(gp::StringFormat::GenericTypographic());
    gp::Font preferred(body_font, size, gp::FontStyleBold, gp::UnitPixel);
    Box measured;
    g.MeasureString(names.c_str(), -1, &preferred, gp::PointF(0, 0), &format, &measured);
    const float fit = std::min(1.f, (b.Width - 4) / std::max(1.f, measured.Width));
    gp::Font font(body_font, size * fit, gp::FontStyleBold, gp::UnitPixel);
    gp::SolidBrush brush(ink);
    format.SetAlignment(alignment);
    format.SetLineAlignment(center);
    const float x = alignment == right ? b.GetRight() : alignment == center ? b.X + b.Width / 2 : b.X;
    g.DrawString(names.c_str(), -1, &font, gp::PointF(x, b.Y + b.Height / 2), &format, &brush);
}

void TablePainter::target(Box b, Action a, int value) {
    s.hits_.push_back({b.X, b.Y, b.Width, b.Height, {a, value}});
}

void TablePainter::button(Box b, const std::wstring& label, Action a, int value, bool primary, bool enabled,
                          bool active) {
    if (s.suggestion_.button.action != Action::None &&
        (a == Action::Accept || a == Action::Decline || a == Action::Rank || a == Action::Opponent))
        primary = s.suggestion_.button == Target{a, value};
    const bool hot = enabled && s.hover_ == Target{a, value};
    Ink fill = primary ? gold : (active ? Ink(30, 83, 87) : raised);
    Ink stroke = primary ? gold : (active ? turquoise : edge);
    Ink fg = primary ? dark : ivory;
    if (hot) {
        fill = primary ? Ink(255, 219, 147) : Ink(43, 83, 99);
        stroke = primary ? ivory : turquoise;
    }
    if (!enabled) {
        fill = Ink(31, 45, 61);
        stroke = Ink(61, 77, 90);
        fg = Ink(153, 166, 174);
    }
    cartouche(b, fill, stroke);
    if (enabled && (primary || active))
        cartouche({b.X + 3, b.Y + 3, b.Width - 6, b.Height - 6}, clear,
                  primary ? Ink(145, 107, 56) : Ink(93, 158, 157), 4, .8f);
    text(label, b, 15, fg, false, center, primary);
    if (enabled)
        target(b, a, value);
}

// Each ink has a distinct pip silhouette, visible even when cards overlap.
void TablePainter::sigil(int suit, float x, float y, float r, Ink ink) {
    gp::GraphicsPath path;
    gp::SolidBrush brush(ink);
    if (suit == Blue) {
        gp::PointF points[] = {{x, y - r}, {x + r * .73f, y}, {x, y + r}, {x - r * .73f, y}};
        path.AddPolygon(points, 4);
    } else if (suit == Green) {
        path.AddBezier(x - r * .7f, y + r * .6f, x - r, y - r * .2f, x - r * .3f, y - r, x + r * .85f, y - r);
        path.AddBezier(x + r * .85f, y - r, x + r, y + r * .05f, x + r * .4f, y + r, x - r * .7f,
                       y + r * .6f);
        path.CloseFigure();
    } else if (suit == Red) {
        path.AddBezier(x, y + r, x - r * 2, y - r * .4f, x - r * .6f, y - r * 1.5f, x, y - r * .5f);
        path.AddBezier(x, y - r * .5f, x + r * .7f, y - r * 1.5f, x + r * 1.9f, y - r * .4f, x, y + r);
        path.CloseFigure();
    } else {
        circle(x, y - r * .44f, r * .53f, ink);
        circle(x - r * .46f, y + r * .12f, r * .53f, ink);
        circle(x + r * .46f, y + r * .12f, r * .53f, ink);
        gp::PointF stem[] = {{x, y}, {x + r * .34f, y + r}, {x - r * .34f, y + r}};
        path.AddPolygon(stem, 3);
    }
    g.FillPath(&brush, &path);
}

void TablePainter::miniature(gp::Image& image, Box bounds, float opacity) {
    const float sw = static_cast<float>(image.GetWidth()), sh = static_cast<float>(image.GetHeight());
    const float scale = std::min(bounds.Width / sw, bounds.Height / sh);
    const float w = sw * scale, h = sh * scale;
    const Box dest(bounds.X + (bounds.Width - w) / 2, bounds.Y + (bounds.Height - h) / 2, w, h);
    if (opacity == 1) {
        g.DrawImage(&image, dest);
        return;
    }
    gp::ColorMatrix matrix = {
        {{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, opacity, 0}, {0, 0, 0, 0, 1}}};
    gp::ImageAttributes attrs;
    attrs.SetColorMatrix(&matrix);
    g.DrawImage(&image, dest, 0.f, 0.f, sw, sh, gp::UnitPixel, &attrs);
}

// Card art takes milliseconds of vector shapes, scaled textures and text. It is painted once per key and device
// size into an image at display resolution and copied afterwards. The image leaves room for the binding's
// outer edge and for the shadow below and to the right.
template <class Paint>
void TablePainter::cached(const std::tuple<int, int, int, int, bool>& base, Box b, const Paint& paint) {
    constexpr float pad = 2;
    const float k = device_scale();
    auto key = base;
    std::get<1>(key) = static_cast<int>(std::lround(b.Width * k * 4));
    std::get<2>(key) = static_cast<int>(std::lround(b.Height * k * 4));
    auto found = s.face_cache_.find(key);
    if (found == s.face_cache_.end()) {
        if (s.face_cache_.size() >= 512) s.face_cache_.clear();
        const int width = std::max(1, static_cast<int>(std::ceil((b.Width + 2 * pad + 3) * k)));
        const int height = std::max(1, static_cast<int>(std::ceil((b.Height + 2 * pad + 5) * k)));
        auto art = std::make_unique<gp::Bitmap>(width, height, PixelFormat32bppPARGB);
        gp::Graphics ink(art.get());
        ink.Clear(clear);
        set_quality(ink);
        ink.ScaleTransform(k, k);
        ink.TranslateTransform(pad, pad);
        TablePainter painter(s, ink, canvas_width);
        paint(painter, Box(0, 0, b.Width, b.Height));
        found = s.face_cache_.emplace(key, std::move(art)).first;
    }
    blit(*found->second, b.X - pad, b.Y - pad, k);
}

float TablePainter::device_scale() const {
    gp::Matrix m;
    g.GetTransform(&m);
    gp::REAL e[6];
    m.GetElements(e);
    return std::sqrt(e[0] * e[0] + e[1] * e[1]);
}

// Draws an image painted at k device pixels per unit with its top left corner at (x, y).
void TablePainter::blit(gp::Bitmap& image, float x, float y, float k) {
    gp::Matrix m;
    g.GetTransform(&m);
    gp::REAL e[6];
    m.GetElements(e);
    const int sw = static_cast<int>(image.GetWidth()), sh = static_cast<int>(image.GetHeight());
    if (e[1] != 0 || e[2] != 0) {
        // Turned cards are resampled.
        g.DrawImage(&image, Box(x, y, sw / k, sh / k), 0.f, 0.f, static_cast<float>(sw), static_cast<float>(sh),
                    gp::UnitPixel);
        return;
    }
    // On whole device pixels, the copy needs no resampling.
    const int dx = static_cast<int>(std::lround(e[0] * x + e[4])), dy = static_cast<int>(std::lround(e[3] * y + e[5]));
    const auto state = g.Save();
    g.ResetTransform();
    g.SetInterpolationMode(gp::InterpolationModeNearestNeighbor);
    g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    g.DrawImage(&image, gp::Rect(dx, dy, sw, sh), 0, 0, sw, sh, gp::UnitPixel);
    g.Restore(state);
}

void TablePainter::rank_medallion(float x, float y, float radius) {
    gp::GraphicsPath star;
    eight_point_star(star, x, y, radius);
    gp::SolidBrush wash(Ink(197, 236, 203, 144));
    gp::Pen gilt(Ink(151, 109, 55), radius * .032f);
    g.FillPath(&wash, &star);
    g.DrawPath(&gilt, &star);
    const float inner = radius * .70f;
    g.DrawEllipse(&gilt, x - inner, y - inner, 2 * inner, 2 * inner);
}

void TablePainter::card_paper(Box b, gp::Image& image, bool selected) {
    box({b.X + 2, b.Y + 4, b.Width, b.Height}, Ink(85, 5, 14, 28), clear, 6);
    gp::GraphicsPath outline;
    rounded(outline, b, b.Width * .065f);
    const auto state = g.Save();
    g.SetClip(&outline, gp::CombineModeIntersect);
    const float sw = static_cast<float>(image.GetWidth()), sh = static_cast<float>(image.GetHeight());
    const float natural_height = b.Width * sh / sw;
    if (b.Height > natural_height + 1) {
        // On the tall scorecard, extend the plain paper between the two illuminated corners.
        const float band = sh / 3, cap = natural_height / 3;
        g.DrawImage(&image, Box(b.X, b.Y, b.Width, cap), 0.f, 0.f, sw, band, gp::UnitPixel);
        g.DrawImage(&image, Box(b.X, b.Y + cap, b.Width, b.Height - 2 * cap), 0.f, band, sw, band, gp::UnitPixel);
        g.DrawImage(&image, Box(b.X, b.GetBottom() - cap, b.Width, cap), 0.f, sh - band, sw, band, gp::UnitPixel);
    } else {
        g.DrawImage(&image, b);
    }
    if (selected) {
        gp::SolidBrush glaze(Ink(42, 255, 214, 141));
        g.FillPath(&glaze, &outline);
    }
    g.Restore(state);
    gp::Pen binding(selected ? turquoise : Ink(146, 107, 60), selected ? 3.f : 1.f);
    g.DrawPath(&binding, &outline);
}

void TablePainter::ace_face(int suit, Box b) {
    const float w = b.Width, h = b.Height;
    const float x = b.X + w * .485f, y = b.Y + h * .327f;
    rank_medallion(x, y, w * .162f);
    sigil(suit, x, y, w * .083f, suit_inks[suit]);
    const Box verse(b.X + w * .105f, b.Y + h * .439f, w * .79f, h * .249f);
    persian_text(ace_poems[suit].inscription, verse, w * .145f, suit_inks[suit], true);
    const Box credit(b.X + w * .49f, b.Y + h * .718f, w * .30f, h * .083f);
    persian_text(L"حافظ", credit, w * .104f, suit_inks[suit]);
}

gp::Image& TablePainter::special_art(Cards c) const {
    switch (c) {
    case Cards::Dog: return *s.saluki_;
    case Cards::Phoenix: return *s.simurgh_;
    case Cards::Mahjong: return *s.cypress_;
    case Cards::Dragon: return *s.dragon_;
    default: throw std::invalid_argument("Expected a special card");
    }
}

void TablePainter::card(Cards c, Box b, bool selected, const MoveInfo* played) {
    if (s.screen_ != Screen::Trading) {
        int variant = 0;
        if (c == Cards::Phoenix && played)
            variant = played->type == MoveType::Single ? 1000 + static_cast<int>(played->beat_value)
                                                       : 1 + static_cast<int>(played->cards >> 60);
        cached({static_cast<int>(c), 0, 0, variant, selected}, b, [&](TablePainter& painter, Box at) {
            painter.card_face(c, at, selected, played);
        });
        return;
    }
    // A face is used in both the hand and its flight. Paint the miniature only once at display resolution.
    auto& face = s.exchange_art_.faces[static_cast<int>(c)];
    const int pixels = std::max(1, static_cast<int>(std::lround(hand_card_width * s.scale_)));
    if (!face || static_cast<int>(face->GetWidth()) != pixels) {
        const int height = std::max(1, static_cast<int>(std::lround(hand_card_height * s.scale_)));
        face = std::make_unique<gp::Bitmap>(pixels, height, PixelFormat32bppPARGB);
        gp::Graphics ink(face.get());
        ink.Clear(clear);
        set_quality(ink);
        ink.ScaleTransform(pixels / hand_card_width, height / hand_card_height);
        TablePainter(s, ink, canvas_width).card_face(c, {0, 0, hand_card_width, hand_card_height}, false, nullptr);
    }
    g.DrawImage(face.get(), b, 0.f, 0.f, static_cast<float>(face->GetWidth()),
                static_cast<float>(face->GetHeight()), gp::UnitPixel);
}

void TablePainter::card_face(Cards c, Box b, bool selected, const MoveInfo* played) {
    const auto suit = color(c);
    const bool special = suit == None;
    const Ink ink = special ? (c == Cards::Phoenix ? Ink(130, 49, 31) : Ink(94, 58, 27)) : suit_inks[suit];
    card_paper(b, special ? *s.card_paper_ : *s.suit_papers_[suit], selected);
    const float w = b.Width, h = b.Height;
    const Box corner(b.X + 4, b.Y + 3, w * .54f, h * .27f);
    if (!special) {
        const auto rank = get_CardType(c);
        const auto index_label = rank_name(static_cast<int>(rank));
        text(index_label, corner, h * .195f, ink, true, left, true, index_font);
        sigil(suit, b.X + w * .50f, b.Y + h * .163f, w * .075f, ink);
        if (rank >= CardType::Jack && rank <= CardType::King) {
            const auto index = static_cast<int>(rank) - static_cast<int>(CardType::Jack);
            const Box portrait(b.X + w * .155f, b.Y + h * .249f, w * .70f, h * .48f);
            miniature(*s.court_[index][suit], portrait);
        } else if (rank == CardType::Ace) {
            ace_face(suit, b);
        } else {
            const float x = b.X + w * .49f, y = b.Y + h * .53f;
            rank_medallion(x, y, w * .36f);
            const int n = static_cast<int>(rank);
            const std::wstring numeral = n == 10 ? L"\u06f1\u06f0"
                                                 : std::wstring(1, static_cast<wchar_t>(L'\u06f0' + n));
            text(numeral, {x - w * .34f, y - h * .20f, w * .68f, h * .40f}, w * .37f, ink,
                 false, center, false, numeral_font);
        }
        const Box lower = rank == CardType::Ace ? Box(b.X + w * .65f, b.Y + h * .84f, w * .27f, h * .13f)
                                                : Box(b.X + w * .48f, b.Y + h * .77f, w * .44f, h * .19f);
        text(index_label, lower, lower.Height * .75f, ink, true, right, false, index_font);
    } else {
        const auto& names = special_card_label(c);
        std::wstring index = names.corner;
        if (c == Cards::Phoenix && played) {
            index = played->type == MoveType::Single
                        ? std::to_wstring(static_cast<int>(played->beat_value)) + L".5"
                        : rank_name(static_cast<int>(played->cards >> 60));
        }
        text(index, corner, h * (index.size() > 2 ? .153f : .22f), ink, true);
        miniature(special_art(c), {b.X + w * .04f, b.Y + h * .208f, w * .92f, h * .50f});
        if (c == Cards::Mahjong) {
            const float x = b.X + w * .72f, y = b.Y + h * .16f;
            circle(x, y, w * .101f, Ink(239, 208, 155));
            text(L"\u06f1", {x - w * .10f, y - h * .087f, w * .20f, h * .174f}, h * .125f, ink,
                 false, center, false, numeral_font);
        }
        const Box caption(b.X + w * .065f, b.Y + h * .713f, w * .87f, h * .238f);
        cartouche(caption, Ink(238, 206, 149), Ink(158, 116, 61), w * .045f, w * .009f);
        text(names.name, {caption.X, caption.Y, caption.Width, h * .127f}, h * .090f, ink, false, center, true);
        persian_text(names.persian, {caption.X, caption.Y + h * .119f, caption.Width, h * .111f},
                     h * .100f, ink);
    }
}

void TablePainter::playing_surface() {
    // Scaling the carpet is slow, so it is scaled once per window size and copied after.
    constexpr float pad = 1;
    const float k = device_scale();
    const int width = std::max(1, static_cast<int>(std::ceil((surface.Width + 2 * pad) * k)));
    const int height = std::max(1, static_cast<int>(std::ceil((surface.Height + 2 * pad) * k)));
    auto& art = s.carpet_art_;
    if (!art || static_cast<int>(art->GetWidth()) != width || static_cast<int>(art->GetHeight()) != height) {
        art = std::make_unique<gp::Bitmap>(width, height, PixelFormat32bppPARGB);
        gp::Graphics ink(art.get());
        ink.Clear(clear);
        set_quality(ink);
        ink.ScaleTransform(k, k);
        ink.TranslateTransform(pad - surface.X, pad - surface.Y);
        gp::GraphicsPath frame;
        rounded(frame, surface, 10);
        const auto state = ink.Save();
        ink.SetClip(&frame, gp::CombineModeIntersect);
        ink.DrawImage(s.carpet_.get(), surface, 0.f, 0.f, static_cast<float>(s.carpet_->GetWidth()),
                      static_cast<float>(s.carpet_->GetHeight()), gp::UnitPixel);
        ink.Restore(state);
        gp::Pen binding(paper_rule, 1.5f);
        ink.DrawPath(&binding, &frame);
    }
    blit(*art, surface.X - pad, surface.Y - pad, k);
}

bool TablePainter::last_played(PlayerID id) const {
    const auto& view = *s.view_;
    return view.get_last_player() == id &&
           (view.get_table_face().cards || (s.dog_play_ && s.dog_play_->awaiting_play));
}

Box TablePainter::seat_bounds(PlayerID id) const {
    constexpr float height = 50, end_inset = 45, side_width = 168;
    if (id == 2) return {mid - 92, surface.Y + end_inset, 184, height};
    if (id == 0) return {mid - 83, surface.GetBottom() - end_inset - height, 166, height};
    const float side_inset = surface.Width * .05f;
    const float x = id == 3 ? surface.X + side_inset : surface.GetRight() - side_inset - side_width;
    return {x, mid_y - height / 2, side_width, height};
}

void TablePainter::seat(PlayerID id) {
    const Box b = seat_bounds(id);
    const auto& v = *s.view_;
    const bool trading = s.screen_ == Screen::Trading;
    const bool active = !trading && v.get_turn() == id;
    const bool grand = v.get_grand_peyman()[id], call = v.get_peyman()[id];
    cartouche(b, panel, active ? turquoise : grand || call ? gold : edge, 8, active || grand || call ? 1.8f : 1.f);
    if (grand || call) {
        const float tag_width = grand ? 108.f : 72.f;
        const Box tag(b.GetRight() - tag_width - 8, b.Y - 12, tag_width, 21);
        cartouche(tag, gold, gold, 4);
        text(grand ? L"Grand Peymān" : L"Peymān", tag, 11.5f, dark, false, center, true);
    }
    if (id)
        miniature(*s.seat_emblems_[id - 1], {b.X + 5, b.Y + 2, 46, b.Height - 4});
    else
        seal(b.X + 28, b.Y + b.Height / 2, 15, peacock, gold);
    const bool last = last_played(id);
    const float x = b.X + 56;
    if (last)
        cartouche({x - 4, b.Y + 4, 78, 23}, gold, gold, 3);
    text(seat_name(id), {x, b.Y + 3, b.Width - 60, 25}, 17, last ? dark : ivory, false, left, true);
    if (trading) {
        static const wchar_t* const places[] = {L"South", L"East", L"North / Partner", L"West"};
        text(places[id], {x, b.Y + 25, b.Width - 59, 21}, 12, mist);
        return;
    }
    const int count = v.get_cards_in_hands()[id];
    const std::wstring detail = (count ? std::to_wstring(count) + (count == 1 ? L" card" : L" cards")
                                 : v.get_turn() < 0 ? L"Awaiting deal"
                                                    : L"Out") +
                                (grand     ? L" / Grand"
                                 : call    ? L" / Peymān"
                                 : id == 2 ? L" / Partner"
                                           : L"");
    text(detail, {x, b.Y + 25, b.Width - 59, 21}, 12, grand || call ? gold : mist);
}

void TablePainter::lobby() {
    const float x = surface.X + surface.Width * .745f, y = 288;
    gp::GraphicsPath medallion;
    eight_point_star(medallion, x, y, 151);
    gp::SolidBrush tile(Ink(28, 79, 87));
    gp::Pen gilt(paper_rule, 1.6f);
    g.FillPath(&tile, &medallion);
    g.DrawPath(&gilt, &medallion);
    gp::GraphicsPath inner;
    eight_point_star(inner, x, y, 140);
    gp::Pen hairline(paper_rule, .8f);
    g.DrawPath(&hairline, &inner);
    for (int i = 0; i < 8; ++i) {
        const float angle = i * 3.14159265f / 4;
        circle(x + 128 * std::sin(angle), y + 128 * std::cos(angle), 2.1f, gold);
    }
    circle(x, y, 116, paper_rule);
    circle(x, y, 113, paper);
    miniature(*s.dragon_, {x - 101, y - 101, 202, 202});
    text(L"Four players. Two teams.", {95, 142, 377, 34}, 19, mist);
    text(L"Chahar Toranj", {90, 174, 456, 87}, 60, ivory, true);
    text(L"Take the South seat. " + seat_name(2) + L" plays opposite you.", {95, 260, 392, 31}, 17, ivory);
    text(L"Play to", {95, 301, 70, 34}, 15, mist);
    button({173, 301, 80, 34}, L"500", Action::Limit, 500, false, true, s.limit_ == 500);
    button({262, 301, 98, 34}, L"1,000", Action::Limit, 1000, false, true, s.limit_ == 1000);
    text(L"Bots", {95, 343, 70, 34}, 15, mist);
    button({173, 343, 310, 34}, s.bots_.get(s.bot_id_).label() + L"    \u25be", Action::BotMenu, 0,
           false, true, s.bot_menu_);
    button({97, 394, 190, 44}, L"Deal me in", Action::Accept, 0, true);
    text(L"Your rating", {305, 392, 190, 20}, 13, mist);
    text(elo_summary(s.rating_), {305, 411, 190, 26}, 16, ivory);

    text(L"The special cards", {28, 503, 305, 51}, 32, ivory, true);
    floral_rule(284, surface.GetRight() - 4, 532, 23, edge);
    cartouche({surface.X, 554, surface.Width, 199}, panel, paper_rule, 10);
    cartouche({surface.X + 5, 559, surface.Width - 10, 189}, clear, edge, 7, .8f);
    const Cards specials[] = {Cards::Dragon, Cards::Phoenix, Cards::Mahjong, Cards::Dog};
    const wchar_t* notes[][2] = {{L"Wins a single.", L"Gift the trick."},
                                 {L"A wildcard", L"worth \u221225 points."},
                                 {L"Its holder leads.", L"Make a wish."},
                                 {L"Give the lead", L"to your partner."}};
    const float column_width = (surface.Width - 16) / 4;
    for (int i = 0; i < 4; ++i) {
        const float column = surface.X + 8 + i * column_width;
        if (i)
            line(column - 2, 584, column - 2, 722, edge);
        card(specials[i], {column + 9, 587, 82, 123});
        text(card_name(specials[i]), {column + 100, 599, column_width - 105, 34}, 23, ivory, true);
        text(notes[i][0], {column + 100, 643, column_width - 105, 22}, 13, mist);
        text(notes[i][1], {column + 100, 665, column_width - 105, 22}, 13, mist);
    }
}

void TablePainter::bot_menu() {
    s.hits_.clear();
    target({0, 0, canvas_width, canvas_height}, Action::BotMenu);
    const auto& options = s.bots_.options();
    const int count = static_cast<int>(options.size());
    const int first = s.bot_page_ * s.bots_per_page;
    const int rows = std::min(s.bots_per_page, count - first);
    const bool paged = count > s.bots_per_page;
    cartouche({172, 381, 315, 46.f + 37 * rows + (paged ? 38 : 0)}, panel, gold, 8);
    text(L"Game Elo  /  Hand planner 1500", {183, 386, 290, 28}, 14, mist);
    for (int i = 0; i < rows; ++i) {
        const auto& bot = options[first + i];
        button({179, 417.f + 37 * i, 301, 33}, bot.label(), Action::BotMode, bot.id,
               false, true, bot.id == s.bots_.get(s.bot_id_).id);
    }
    if (paged) {
        const float y = 417.f + 37 * rows;
        button({179, y, 124, 31}, L"Previous", Action::BotPage, s.bot_page_ - 1, false, first > 0);
        button({356, y, 124, 31}, L"Next", Action::BotPage, s.bot_page_ + 1, false, first + rows < count);
    }
}

void TablePainter::rail() {
    const bool lobby = s.screen_ == Screen::Lobby || !s.view_;
    const Box sheet(surface.GetRight() + column_gap, surface.Y, score_width, lobby ? 500.f : 669.f);
    cached({-1, 0, 0, 0, false}, sheet, [&](TablePainter& painter, Box at) { painter.card_paper(at, *s.card_paper_); });
    text(L"Scoreboard", {sheet.X + 11, 104, 131, 31}, 23, paper_ink, true);

    const Standings scores = s.view_ ? s.view_->get_standings() : Standings{};
    for (int i = 0; i < 2; ++i) {
        const float x = sheet.X + 53 + i * 94;
        const int suit = i ? Red : Green;
        const auto value = std::to_wstring(scores[i]);
        rank_medallion(x, 166, 29);
        sigil(suit, x, 145, 3.5f, suit_inks[suit]);
        const float number_size = std::min(29.f, 92.f / static_cast<float>(value.size()));
        text(value, {x - 43, 148, 86, 37}, number_size, suit_inks[suit],
             true, center, false, index_font);
        scoreboard_names(team_name(i, L" + "), {x - 46, 194, 92, 23}, 14, paper_ink, center);
        text(i ? L"Opponents" : L"Your team", {x - 46, 215, 92, 18}, 12, paper_muted, false, center);
    }
    const Box stake(sheet.X + 25, 236, sheet.Width - 50, 23);
    cartouche(stake, Ink(238, 206, 149), Ink(158, 116, 61), 5);
    text(L"First to " + std::to_wstring(s.limit_) + L" points", stake, 13, paper_ink, false, center);

    constexpr float writing_top = 270;
    const Box writing(sheet.X + 8, writing_top, sheet.Width - 16, sheet.GetBottom() - writing_top - 21);
    cartouche(writing, Ink(222, 247, 226, 186), Ink(156, 114, 58), 6);
    const float x = writing.X + 8, w = writing.Width - 16;
    float y = writing.Y + 7;
    if (lobby) {
        text(L"At the table", {x, y, w, 33}, 23, paper_ink, true);
        const wchar_t* detail[] = {L"South / You", L"East / Opponent", L"North / Partner",
                                   L"West / Opponent"};
        y += 44;
        for (int i = 0; i < 4; ++i) {
            if (i) miniature(*s.seat_emblems_[i - 1], {x - 2, y + 2, 34, 34});
            else seal(x + 15, y + 19, 12, peacock, paper_rule);
            text(seat_name(i), {x + 39, y, w - 39, 23}, 16, paper_ink, false, left, true);
            text(detail[i], {x + 39, y + 21, w - 39, 20}, 13, paper_muted);
            y += 57;
        }
        return;
    }
    text(L"Round calls", {x, y, w, 28}, 21, paper_ink, true);
    y += 31;
    const auto call_row = [&](const wchar_t* label, const std::array<bool, 4>& callers) {
        std::wstring names;
        int count = 0;
        for (PlayerID id = 0; id < 4; ++id) {
            if (callers[id]) {
                if (!names.empty()) names += L", ";
                names += seat_name(id);
                ++count;
            }
        }
        text(label, {x, y, 96, 20}, 13, paper_ink);
        const bool stacked = count > 1;
        if (stacked) y += 17;
        const float indent = stacked ? 0.f : 94.f;
        scoreboard_names(names.empty() ? L"\u2014" : names, {x + indent, y, w - indent, 20}, 14,
                         names.empty() ? paper_muted : suit_inks[Green], stacked ? left : right);
        y += 21;
    };
    call_row(L"Grand Peymān", s.view_->get_grand_peyman());
    call_row(L"Peymān", s.view_->get_peyman());
    if (s.dog_play_) {
        const auto& dog = *s.dog_play_;
        std::wstring handoff = seat_name(dog.player);
        if (dog.lead) handoff += L" \u2192 " + seat_name(*dog.lead);
        cartouche({x, y + 2, w, 25}, Ink(238, 206, 149), Ink(158, 116, 61), 4);
        text(card_name(Cards::Dog) + L" played", {x + 3, y + 2, 79, 25}, 13, paper_ink);
        scoreboard_names(handoff, {x + 80, y + 2, w - 83, 25}, 13, suit_inks[Green], right);
        y += 30;
    }
    divider(x, x + w, y + 5, Ink(165, 125, 67));
    y += 12;
    recent_plays({x, y, w, writing.GetBottom() - 4 - y});
}

void TablePainter::recent_plays(Box area) {
    text(L"Recent plays", {area.X, area.Y, area.Width, 28}, 21, paper_ink, true);
    float y = area.Y + 31;
    if (s.entries_.empty()) {
        text(s.screen_ == Screen::Trading ? L"Awaiting first play." : L"The round is being dealt.",
             {area.X, y, area.Width, 26}, 13, paper_muted);
        return;
    }
    gp::Font font(body_font, 12.5f, gp::FontStyleRegular, gp::UnitPixel);
    gp::SolidBrush ink(paper_ink);
    gp::StringFormat wrap;
    const float step = std::min(54.f, (area.GetBottom() - y) / 6);
    bool newest = true;
    for (const auto& entry : s.entries_) {
        sigil(Blue, area.X + 4, y + 8, 3.5f, newest ? cinnabar : paper_rule);
        text(entry.actor, {area.X + 13, y - 2, area.Width - 13, 19}, 14, newest ? cinnabar : paper_ink,
             false, left, true);
        const Box detail(area.X + 12, y + 15, area.Width - 12, step - 15);
        g.DrawString(entry.detail.c_str(), -1, &font, detail, &wrap, &ink);
        y += step;
        newest = false;
    }
}

void TablePainter::recipients() {
    const auto grands = s.view_->get_grand_peyman();
    const auto calls = s.view_->get_peyman();
    constexpr float gap = 16;
    const float slot_width = std::min(248.f, (surface.Width - 188 - 2 * gap) / 3);
    const float start = mid - (3 * slot_width + 2 * gap) / 2;
    for (int i = 0; i < 3; ++i) {
        const float x = start + (slot_width + gap) * i;
        const Box b(x, mid_y, slot_width, 73);
        const bool focus = i == s.slot_;
        cartouche(b, focus ? Ink(27, 75, 84) : panel, focus ? turquoise : edge, 8, focus ? 1.8f : 1.f);
        const auto bit = s.exchange_[i];
        const PlayerID recipient = 3 - i;
        std::wstring label = L"To " + seat_name(recipient);
        if (grands[recipient]) label += L" \u00b7 Grand Peymān";
        else if (calls[recipient]) label += L" \u00b7 Peymān";
        const bool called = grands[recipient] || calls[recipient];
        text(label, {x + 4, b.Y + 8, slot_width - 8, 23}, 14, called ? gold : mist, false, center, called);
        text(bit ? card_name(static_cast<Cards>(lsb(bit))) : L"Choose a card", {x + 5, b.Y + 34, slot_width - 10, 28}, 19,
             focus ? gold : ivory, false, center, true);
        target(b, Action::Slot, i);
    }
}

void TablePainter::prompt() {
    const auto p = s.screen_;
    std::wstring title, caption;
    switch (p) {
    case Screen::Grand:
        title = L"Call Grand Peymān?";
        caption = L"Go out first with this hand to earn 200 points. Miss and your team loses 200.";
        break;
    case Screen::Peyman:
        title = L"Call Peymān?";
        caption = L"Going out first is worth 100 points. You can also call before your first play.";
        break;
    case Screen::Exchange:
        title = L"Exchange three cards";
        caption = L"Pick one card for each seat. Click a recipient to change your selection.";
        break;
    case Screen::Wish:
        title = L"Make a wish with " + card_name(Cards::Mahjong);
        caption = L"Players must play the wished rank whenever they legally can.";
        break;
    case Screen::Dragon:
        title = L"Give away the " + card_name(Cards::Dragon) + L" trick";
        caption = L"Choose the opponent who receives this trick and its points.";
        break;
    case Screen::RoundEnd:
        title = L"Round complete";
        break;
    case Screen::MatchEnd: {
        const auto scores = s.view_->get_standings();
        title = team_name(scores[0] > scores[1] ? 0 : 1, L" and ") + L" win";
        break;
    }
    default:
        return;
    }
    const bool score = p == Screen::RoundEnd || p == Screen::MatchEnd;
    if (score)
        caption = L"This round    /    Your team " + signed_score(s.round_points_[0]) +
                  L"     \u00b7     Opponents " + signed_score(s.round_points_[1]);
    const float crest_y = mid_y - 137;
    line(mid - 68, crest_y, mid - 39, crest_y, gold);
    line(mid + 39, crest_y, mid + 68, crest_y, gold);
    if (p == Screen::Wish)
        miniature(*s.cypress_, {mid - 25, crest_y - 25, 50, 49});
    else if (p == Screen::Dragon)
        miniature(*s.dragon_, {mid - 25, crest_y - 25, 50, 49});
    else
        seal(mid, crest_y, 17, peacock, gold);
    text(title, {surface.X + 40, crest_y + 18, surface.Width - 80, 68}, 49, ivory, true, center);
    text(caption, {surface.X + 30, crest_y + 87, surface.Width - 60, 36}, 17, mist, false, center);
    if (p == Screen::Exchange)
        recipients();
    if (p == Screen::Wish) {
        for (int i = 0; i < 13; ++i)
            button({mid - 342 + i * 53, mid_y + 20, 48, 44}, rank_name(i + 2), Action::Rank, i + 2);
    }
    if (p == Screen::Dragon) {
        button({mid - 183, mid_y + 17, 170, 46}, seat_name(3) + L" / West", Action::Opponent, 3);
        button({mid + 13, mid_y + 17, 170, 46}, seat_name(1) + L" / East", Action::Opponent, 1);
    }
    if (score) {
        const auto totals = s.view_->get_standings();
        text(std::to_wstring(totals[0]) + L"    /    " + std::to_wstring(totals[1]), {mid - 241, mid_y - 5, 482, 67}, 46,
             gold, true, center);
        const bool match = p == Screen::MatchEnd;
        std::wstring note;
        if (!s.rated_bots_)
            note = L"Unrated: these bots have no rating";
        else if (!match && s.round_rating_ == TableWindow::RoundRating::Assisted)
            note = L"Unrated round: you asked for advice";
        else
            note = L"Your rating  " + std::to_wstring(std::lround(s.rating_.elo)) + L" Elo   (" +
                   elo_change(match ? s.match_change_ : s.round_change_) + (match ? L" this match)" : L")");
        text(note, {surface.X + 30, mid_y + 64, surface.Width - 60, 28}, 16, mist, false, center);
    }
}

void TablePainter::flying_cards() {
    const ExchangeFrame frame(s.exchange_phase_);
    if (frame.travel == 0 || frame.travel == 1) return;
    const std::array<gp::PointF, 4> anchors = {{
        {mid, seat_bounds(0).Y - 18}, {seat_bounds(1).X - 26, mid_y},
        {mid, seat_bounds(2).GetBottom() + 18}, {seat_bounds(3).GetRight() + 26, mid_y}
    }};
    const float t = frame.travel * frame.travel * (3.f - 2.f * frame.travel);
    const float arc = 4.f * t * (1.f - t);
    for (PlayerID from = 0; from < 4; ++from) {
        const auto& start = anchors[from];
        const auto& end = anchors[frame.recipient(from)];
        const float dx = end.X - start.X, dy = end.Y - start.Y;
        const float bend = (frame.slot == 1 ? 58.f : 22.f) * arc / std::hypot(dx, dy);
        const float x = start.X + t * dx - bend * dy, y = start.Y + t * dy + bend * dx;
        const auto state = g.Save();
        g.TranslateTransform(x, y);
        g.RotateTransform((dx < 0 || (dx == 0 && dy < 0) ? -7.f : 7.f) * arc);
        const Box b(-24, -36, 48, 72);
        const auto visible = frame.face(from, s.exchange_, s.received_);
        if (visible) {
            card(static_cast<Cards>(lsb(visible)), b);
        } else {
            cartouche(b, panel, gold, 4, 1.5f);
            cartouche({-20, -32, 40, 64}, raised, paper_rule, 4);
            seal(0, 0, 12, peacock, gold);
        }
        g.Restore(state);
    }
}

void TablePainter::call_announcement() {
    const auto& a = *s.announcement_;
    const float p = a.phase;
    const float in = std::clamp(p / .16f, 0.f, 1.f), out = std::clamp((1.f - p) / .18f, 0.f, 1.f);
    const float alpha = std::min(in, out);
    const auto fade = [&](Ink ink, float strength = 1.f) {
        return Ink(static_cast<BYTE>(ink.GetA() * alpha * strength), ink.GetR(), ink.GetG(), ink.GetB());
    };
    gp::GraphicsPath frame;
    rounded(frame, surface, 10);
    gp::SolidBrush shade(fade(Ink(150, 6, 14, 26)));
    g.FillPath(&shade, &frame);
    // Ripples spread from the seat that pledged, in the colour of its team. Your own seat is the hand
    // panel, so your pledge ripples from the call banner above it instead.
    const Box footer_banner(mid - 139, surface.GetBottom() - 100, 278, 47);
    const Box seat_box = a.caller == 0 ? footer_banner : seat_bounds(a.caller);
    const float cx = seat_box.X + seat_box.Width / 2, cy = seat_box.Y + seat_box.Height / 2;
    const Ink team = a.caller % 2 ? cinnabar : turquoise;
    for (int k = 0; k < 3; ++k) {
        const float r = std::fmod(p * 2.4f + k / 3.f, 1.f);
        gp::Pen ring(fade(r < .5f ? gold : team, 1.f - r), 1.f + 3.f * (1.f - r));
        const float rx = seat_box.Width / 2 + 12 + 80 * r, ry = seat_box.Height / 2 + 10 + 48 * r;
        g.DrawEllipse(&ring, cx - rx, cy - ry, 2 * rx, 2 * ry);
    }
    if (a.caller == 0) {
        cartouche(footer_banner, raised, gold, 10, 1.8f);
        text(a.grand ? L"You called Grand Peymān" : L"You called Peymān", footer_banner, 18, gold, false, center, true);
    } else {
        seat(a.caller);
    }
    // The banner springs open, then rests until the pledge fades.
    const float c1 = 1.70158f, x = in - 1.f;
    const float scale = .55f + .45f * (1.f + (c1 + 1.f) * x * x * x + c1 * x * x);
    const float width = a.grand ? 470.f : 420.f, height = 168.f;
    const auto state = g.Save();
    g.TranslateTransform(mid, mid_y);
    g.ScaleTransform(scale, scale);
    const Box banner(-width / 2, -height / 2, width, height);
    cartouche(banner, fade(panel), fade(gold), 14, 2.4f);
    cartouche({banner.X + 7, banner.Y + 7, banner.Width - 14, banner.Height - 14}, clear, fade(paper_rule), 10, 1.f);
    for (float side : {-1.f, 1.f}) {
        gp::GraphicsPath star;
        const float sx = side * (width / 2 - 44), spin = 22.f * p * side;
        const auto star_state = g.Save();
        g.TranslateTransform(sx, -8);
        g.RotateTransform(spin);
        eight_point_star(star, 0, 0, 20);
        gp::SolidBrush star_fill(fade(gold));
        g.FillPath(&star_fill, &star);
        g.Restore(star_state);
        seal(sx, -8, 7, fade(peacock), fade(gold));
    }
    const std::wstring who = a.caller == 0 ? std::wstring(L"You pledge")
                             : a.caller == 2 ? seat_name(2) + L", your partner, pledges"
                                             : seat_name(a.caller) + L", an opponent, pledges";
    text(who, {banner.X, banner.Y + 14, width, 24}, 16, fade(mist), false, center, true);
    text(a.grand ? L"Grand Peymān" : L"Peymān", {banner.X + 70, banner.Y + 36, width - 140, 62},
         a.grand ? 44.f : 50.f, fade(gold), true, center);
    persian_text(a.grand ? L"پیمان بزرگ" : L"پیمان", {banner.X + 90, banner.Y + 96, width - 180, 36}, 26,
                 fade(gold));
    text(a.grand ? L"200 points at stake" : L"100 points at stake", {banner.X, banner.Y + 132, width, 22}, 14,
         fade(ivory), false, center);
    g.Restore(state);
}

void TablePainter::played_cards(CardStack bits, const MoveInfo& face) {
    constexpr float full_width = 128, compact_width = 100, aspect = 1.5f, seat_gap = 14;
    const float available = seat_bounds(1).X - seat_bounds(3).GetRight() - 2 * seat_gap;
    const int count = popcount(bits);
    // Expose the rank and suit in the upper left corner of every overlapping card.
    const float single_row_width = available / (1 + (count - 1) * .60f);
    const bool wrap = single_row_width < compact_width;
    const float width = wrap ? compact_width : std::min(full_width, single_row_width);
    const float height = width * aspect;
    const auto draw_row = [&](int n, float y) {
        const float step = n > 1 ? std::min(width + 5, (available - width) / (n - 1)) : 0;
        float x = mid - (width + (n - 1) * step) / 2;
        for (int i = 0; i < n; ++i, x += step)
            card(static_cast<Cards>(pop_lsb(bits)), {x, y, width, height}, false, &face);
    };
    if (wrap) {
        const int first_row = (count + 1) / 2;
        draw_row(first_row, seat_bounds(2).GetBottom() + 8);
        draw_row(count - first_row, mid_y + full_width * aspect / 2 - height);
    } else {
        draw_row(count, mid_y - height / 2);
    }
}

void TablePainter::trick() {
    const auto& v = *s.view_;
    for (PlayerID id = 1; id < 4; ++id) seat(id);
    const auto& face = v.get_table_face();
    const bool dog = s.dog_play_ && s.dog_play_->awaiting_play;
    if (face.cards || dog) {
        played_cards(face.cards ? face.cards & CARD_BITS_MASK : cardBit(Cards::Dog), face);
    } else {
        miniature(*s.dragon_, {mid - 56, mid_y - 99, 112, 112}, .78f);
        const auto who = v.get_turn();
        const std::wstring lead = who < 0    ? L"Dealing"
                                  : who == 0 ? L"Your lead"
                                             : seat_name(who) + L" to lead";
        text(lead, {mid - 179, mid_y + 27, 358, 39}, 26, ivory, true, center);
    }
    const float footer_y = surface.GetBottom() - 96;
    floral_rule(mid - 77, mid + 77, footer_y - 10, 15, paper_rule);
    const float footer_inset = surface.Width * .10f;
    const auto wish = v.get_wish();
    text(wish ? L"Wish  /  " + rank_name(static_cast<int>(*wish)) : L"",
         {surface.X + footer_inset, footer_y + 7, 211, 30}, 16, gold, false, left, true);
    text(L"Trick  /  " + std::to_wstring(v.get_points_in_Location(Locations::Table)) + L" pts",
         {surface.GetRight() - footer_inset - 205, footer_y + 7, 205, 30}, 15, mist, false, right);
    const auto& history = v.get_history();
    const auto* latest = history.empty() ? nullptr : &history.back();
    const auto* grand = std::get_if<GrandPeymanCalled>(latest);
    const auto* call = std::get_if<PeymanCalled>(latest);
    if (grand || call) {
        const std::wstring announcement = seat_name(grand ? grand->player : call->player) +
                                          (grand ? L" called Grand Peymān" : L" called Peymān");
        const Box banner(mid - 139, footer_y - 4, 278, 47);
        cartouche(banner, raised, gold, 10, 1.8f);
        text(announcement, banner, 18, gold, false, center, true);
        return;
    }
    if (s.dog_play_ && !s.dog_play_->lead) return;
    const auto active = v.get_turn();
    const std::wstring turn = s.screen_ == Screen::Bomb ? L"Choose your bomb"
                              : active == 0             ? L"Your turn"
                              : active < 0              ? L"Dealing"
                                                        : seat_name(active) + L"'s turn";
    const Box badge(mid - 90, footer_y, 180, 43);
    cartouche(badge, panel, s.screen_ == Screen::Watching ? edge : gold, 12);
    text(turn, badge, 16, s.screen_ == Screen::Watching ? mist : gold, false, center, true);
}

void TablePainter::hand_status(Box area) {
    const auto& v = *s.view_;
    std::wstring status;
    if (!s.suggestion_.text.empty()) {
        status = L"AI suggests  ·  " + s.suggestion_.text;
    } else if (s.advice_requested_) {
        status = L"Advice requested for your next decision.";
    } else if (s.screen_ == Screen::Turn || s.screen_ == Screen::Bomb) {
        if (!s.matches_.empty())
            status = describe((*s.legal_)[s.matches_[s.variant_]], &v.get_table_face());
        else if (s.selected_)
            status = L"Choose a different card or combination.";
        else if (s.legal_->size() == 1 && s.pass_index_ == 0)
            status = L"No legal play. Pass to continue.";
        else if (v.get_wish() && s.pass_index_ < 0 && contains_rank(s.legal_->front().cards, *v.get_wish()))
            status = L"Your play must include the wished rank " + rank_name(static_cast<int>(*v.get_wish())) + L".";
        else
            status = L"Click cards to select your play.";
    } else if (s.screen_ == Screen::Trading) {
        // Wave n sends your gift to relative seat 3 - n and brings the card from seat n + 1.
        const int wave = ExchangeFrame(s.exchange_phase_).slot;
        status = L"Exchange " + std::to_wstring(wave + 1) + L" of 3  \u00b7  " +
                 (wave == 1 ? L"Swap with " + seat_name(2)
                            : L"To " + seat_name(3 - wave) + L", from " + seat_name(wave + 1));
    } else if (s.screen_ == Screen::Exchange)
        status = L"Choosing a card for " + seat_name(3 - s.slot_);
    if (status.empty()) return;
    gp::Font font(body_font, 14.f, gp::FontStyleRegular, gp::UnitPixel);
    gp::SolidBrush ink(s.selected_ || !s.suggestion_.text.empty() ? gold : mist);
    gp::StringFormat format;
    format.SetAlignment(right);
    format.SetLineAlignment(center);
    g.DrawString(status.c_str(), -1, &font, area, &format, &ink);
}

void TablePainter::hand() {
    const auto& v = *s.view_;
    CardStack bits = v.get_cards_in_Location(Locations::P0Hand);
    if (s.screen_ == Screen::Trading)
        bits = ExchangeFrame(s.exchange_phase_).hand(bits, s.exchange_, s.received_);
    const int count = popcount(bits);
    const bool last = last_played(0);
    const float left_x = surface.X + 9;
    if (last) cartouche({left_x, hand_top + 1, 112, 21}, gold, gold, 4);
    text(L"Your hand", {left_x + 3, hand_top, 122, 23}, 21, last ? dark : ivory, true);
    const std::wstring count_label = std::to_wstring(count) + (count == 1 ? L" card" : L" cards") +
                                     (v.get_grand_peyman()[0] ? L"  /  Grand"
                                      : v.get_peyman()[0]     ? L"  /  Peymān"
                                                             : L"");
    text(count_label, {left_x + 3, hand_top + 18, 137, 16}, 12, mist);
    float header_x = left_x + 144;
    if (!s.waiting_for_exchange_) {
        line(header_x - 7, hand_top + 5, header_x - 7, hand_top + 30, edge);
        for (int i = 0; i < 3; ++i) {
            const auto gift = s.received_[i];
            if (!gift) continue;
            text(L"From " + seat_name(3 - i), {header_x, hand_top + 1, 90, 16}, 12, mist);
            text(card_name(static_cast<Cards>(lsb(gift))), {header_x, hand_top + 15, 90, 18}, 14, ivory, false, left, true);
            header_x += 94;
        }
    }
    hand_status({header_x + 6, hand_top + 1, surface.GetRight() - header_x - 15, 33});
    if (!count) {
        text(L"Your hand is empty.", {surface.X, hand_cards_y, surface.Width, hand_card_height}, 23, mist, true, center);
        return;
    }
    const float step = count > 1 ? std::min(hand_card_width + 10, (surface.Width - 24 - hand_card_width) / (count - 1)) : 0;
    float x = mid - (hand_card_width + (count - 1) * step) / 2;
    const bool clickable =
        s.screen_ == Screen::Turn || s.screen_ == Screen::Bomb || s.screen_ == Screen::Exchange;
    while (bits) {
        const int index = pop_lsb(bits);
        const bool selected = (s.selected_ & cardBit(static_cast<unsigned>(index))) != 0;
        const bool hot = s.hover_ == Target{Action::Card, index};
        const Box b(x, hand_cards_y - (selected ? 12 : hot ? 6 : 0), hand_card_width, hand_card_height);
        card(static_cast<Cards>(index), b, selected);
        if (clickable) {
            Box hit = b;
            if (hot && !selected) hit.Height += 6;
            target(hit, Action::Card, index);
        }
        x += step;
    }
}

void TablePainter::controls() {
    const float end = surface.GetRight() - 4;
    const Box pass(end - 296, action_y, 121, action_height);
    if (s.can_suggest())
        button({29, action_y, 99, action_height}, s.advice_requested_ ? L"Cancel hint" : L"Suggest", Action::Suggest,
               0, false, true, s.advice_requested_);
    if (s.bomb_.holds_bomb() && (s.screen_ == Screen::Turn || s.screen_ == Screen::Watching))
        button({pass.X - 120, pass.Y, 112, pass.Height}, s.bomb_.requested() ? L"Cancel bomb" : L"Bomb",
               Action::RequestBomb, 0, true, s.bomb_available(), s.bomb_.requested());
    if (s.can_call_ && s.screen_ == Screen::Watching && !s.waiting_for_exchange_)
        button({136, action_y, 143, action_height}, s.pending_call_ ? L"Peymān selected" : L"Call Peymān", Action::Call, 0,
               false, true, s.pending_call_);
    switch (s.screen_) {
    case Screen::Grand:
    case Screen::Peyman:
        button({end - 352, action_y, 143, action_height}, L"Skip call", Action::Decline);
        button({end - 198, action_y, 198, action_height}, s.screen_ == Screen::Grand ? L"Call Grand Peymān" : L"Call Peymān",
               Action::Accept, 0, true);
        break;
    case Screen::Exchange:
        button({136, action_y, 80, action_height}, L"Clear", Action::Clear, 0, false, s.selected_ != 0);
        button({end - 223, action_y, 223, action_height}, L"Confirm exchange", Action::Accept, 0, true, popcount(s.selected_) == 3);
        break;
    case Screen::RoundEnd:
    case Screen::MatchEnd:
        button({end - 193, action_y, 193, action_height}, s.screen_ == Screen::RoundEnd ? L"Next round" : L"New match",
               Action::Accept, 0, true);
        break;
    case Screen::Wish:
        button({end - 184, action_y, 184, action_height}, L"Skip wish", Action::Decline);
        break;
    case Screen::Turn:
    case Screen::Bomb: {
        const bool bomb = s.screen_ == Screen::Bomb;
        button({136, action_y, 80, action_height}, L"Clear", Action::Clear, 0, false,
               s.selected_ != 0 || s.suggestion_.button.action != Action::None);
        if (s.can_call_)
            button({225, action_y, 134, action_height}, s.pending_call_ ? L"Peymān selected" : L"Call Peymān", Action::Call, 0,
                   false, true, s.pending_call_);
        if (s.matches_.size() > 1)
            button({369, action_y, 162, action_height}, L"Change meaning", Action::Variant);
        const wchar_t* pass_label = bomb ? L"Skip bomb" : L"Pass";
        const wchar_t* play_label = bomb ? L"Play bomb" : L"Play cards";
        if (s.can_call_ && s.pending_call_) {
            if (s.pass_index_ >= 0) pass_label = L"Pass + Peymān";
            play_label = bomb ? L"Bomb + Peymān" : L"Play + Peymān";
        }
        if (bomb && s.move_window_ == MoveOpportunity::Turn) pass_label = L"Cancel";
        button(pass, pass_label, Action::Decline, 0, false, bomb || s.pass_index_ >= 0);
        button({end - 164, action_y, 164, action_height}, play_label, Action::Accept, 0, true, !s.matches_.empty());
        break;
    }
    default:
        break;
    }
}

void TablePainter::folio(Box b) {
    s.hits_.clear();
    gp::SolidBrush shade(Ink(208, 9, 17, 32));
    g.FillRectangle(&shade, 0.f, 0.f, canvas_width, canvas_height);
    cartouche(b, paper, gold, 14);
    cartouche({b.X + 7, b.Y + 7, b.Width - 14, b.Height - 14}, clear, paper_rule, 10);
}

void TablePainter::help() {
    const float x = (canvas_width - 768) / 2;
    folio({x, 88, 768, 604});
    text(L"How to play", {x + 34, 107, 600, 62}, 43, paper_ink, true);
    seal(x + 708, 139, 19, peacock, gold);
    floral_rule(x + 37, x + 730, 177, 18, paper_rule);
    const std::wstring rows[][2] = {
        {L"Your team", team_name(0, L" and ") + L" play against " + team_name(1, L" and ") + L"."},
        {L"AI advice", L"Suggest shows the strongest bot’s choice. You decide whether to follow it."},
        {L"Exchange", L"Click a card for each recipient, then confirm the three cards."},
        {L"Play a trick", L"Beat the combination or pass. Click Bomb to interrupt another turn."},
        {card_name(Cards::Mahjong) + L" / Mahjong", L"Its holder leads. A wished rank must be played when legally possible."},
        {card_name(Cards::Phoenix) + L" / Phoenix", L"A wildcard worth −25 points. Change meaning cycles its legal ranks."},
        {card_name(Cards::Dragon) + L" / Dragon", L"The highest single. Give the trick it wins to an opponent."},
        {card_name(Cards::Dog) + L" / Dog", L"Play the saluki to give the lead to your partner."},
        {L"Peymān / Grand Peymān", L"Pledge to go out first. Peymān stakes 100 points and Grand Peymān stakes 200."}};
    float y = 191;
    for (const auto& row : rows) {
        text(row[0], {x + 36, y, 174, 41}, 16, peacock, false, left, true);
        text(row[1], {x + 215, y, 517, 41}, 14, paper_ink);
        y += 46;
    }
    button({x + 535, 617, 193, 46}, L"Back to table", Action::Help, 0, true);
}

void TablePainter::poetry() {
    const float sheet_x = (canvas_width - 990) / 2;
    folio({sheet_x, 65, 990, 648});
    text(L"The four Aces", {sheet_x + 40, 86, 555, 55}, 42, paper_ink, true);
    text(L"Verses from the Divan of Hafez", {sheet_x + 44, 139, 540, 30}, 17, paper_muted);
    miniature(*s.floral_divider_, {sheet_x + 680, 100, 250, 50});
    divider(sheet_x + 43, sheet_x + 947, 186, paper_rule);
    line(canvas_width / 2, 206, canvas_width / 2, 598, paper_rule, .8f);
    divider(sheet_x + 43, sheet_x + 470, 404, paper_rule);
    divider(sheet_x + 520, sheet_x + 947, 404, paper_rule);
    for (int suit = 0; suit < static_cast<int>(ace_poems.size()); ++suit) {
        const auto& poem = ace_poems[suit];
        const float x = sheet_x + (suit % 2 ? 523.f : 43.f), y = suit / 2 ? 423.f : 206.f;
        constexpr float column_width = 424;
        sigil(suit, x + 11, y + 15, 8, suit_inks[suit]);
        text(poem.suit, {x + 26, y, 186, 30}, 19, suit_inks[suit], false, left, true);
        text(L"Ghazal " + std::to_wstring(poem.ghazal), {x + column_width - 116, y, 115, 30}, 14, paper_muted,
             false, right);
        std::wstring couplet = poem.inscription;
        std::replace(couplet.begin(), couplet.end(), L'\n', L' ');
        couplet += L'\n';
        couplet += poem.second_hemistich;
        persian_text(couplet, {x, y + 32, column_width, 80}, 23, suit_inks[suit]);
        text(poem.english[0], {x, y + 121, column_width, 22}, 15, suit_inks[suit], false, center);
        text(poem.english[1], {x, y + 146, column_width, 22}, 15, suit_inks[suit], false, center);
    }
    floral_rule(sheet_x + 45, sheet_x + 642, 656, 29, paper_rule);
    button({sheet_x + 743, 635, 200, 45}, L"Back to table", Action::AcePoems, 0, true);
}

void TablePainter::draw() {
    s.hits_.clear();
    gp::SolidBrush header(panel);
    g.FillRectangle(&header, 0.f, 0.f, canvas_width, 72.f);
    seal(46, 37, 19, peacock, gold);
    text(L"Chahar Toranj", {67, 9, 219, 54}, 32, ivory, true);
    line(290, 22, 290, 54, edge);
    if (s.screen_ == Screen::Lobby)
        persian_text(L"چهار ترنج", {302, 16, 102, 42}, 24, gold);
    else
        text(L"Round " + std::to_wstring(s.round_), {307, 20, 99, 37}, 16, mist);
    miniature(*s.floral_divider_, {423, 15, 200, 43});
    button({canvas_width - 560, 19, 100, 39}, s.sound_ ? L"Sound on" : L"Sound off", Action::Sound, 0, false, true,
           !s.sound_);
    button({canvas_width - 450, 19, 128, 39}, L"Ace poems", Action::AcePoems);
    const wchar_t* speed = s.speed_ == TableSpeed::Slow ? L"Speed / Slow" :
                           s.speed_ == TableSpeed::Fast ? L"Speed / Fast" : L"Speed / Normal";
    button({canvas_width - 312, 19, 140, 39}, speed, Action::Speed, 0, false, true, s.speed_ != TableSpeed::Normal);
    button({canvas_width - 162, 19, 138, 39}, L"How to play", Action::Help);
    divider(margin, canvas_width - margin, 71, paper_rule);
    playing_surface();
    if (s.screen_ == Screen::Lobby || !s.view_)
        lobby();
    else {
        // A gold frame keeps your own pledge in view for the whole round.
        const bool pledged = s.view_->get_peyman()[0] || s.view_->get_grand_peyman()[0];
        cartouche({surface.X, hand_top, surface.Width, hand_panel_height}, panel, pledged ? gold : edge, 9,
                  pledged ? 1.8f : 1.f);
        if (s.screen_ == Screen::Trading) {
            for (PlayerID id = 0; id < 4; ++id) seat(id);
        } else if (s.screen_ == Screen::Turn || s.screen_ == Screen::Bomb || s.screen_ == Screen::Watching)
            trick();
        else
            prompt();
        hand();
        controls();
    }
    rail();
    if (s.screen_ == Screen::Lobby && s.bot_menu_)
        bot_menu();
    if (s.overlay_ == Action::Help)
        help();
    else if (s.overlay_ == Action::AcePoems)
        poetry();
}

void TableWindow::paint(HDC dc) {
    RECT client;
    GetClientRect(window_, &client);
    const int w = client.right, h = client.bottom;
    if (w <= 0 || h <= 0)
        return;
    scale_ = std::min(w / base_width, h / canvas_height);
    const float logical_width = w / scale_;
    origin_y_ = (h - canvas_height * scale_) / 2;
    if (!frame_.canvas || frame_.width != w || frame_.height != h) {
        frame_.canvas.reset();
        if (frame_.dib) DeleteObject(frame_.dib);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;  // rows top down, as GDI+ lays them out
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        frame_.dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        frame_.width = frame_.height = 0;
        if (!frame_.dib) return;
        frame_.canvas = std::make_unique<gp::Bitmap>(w, h, w * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
        frame_.width = w;
        frame_.height = h;
        // Faces painted for another window size would only be copied blurred.
        face_cache_.clear();
        carpet_art_.reset();
    }
    gp::Bitmap& buffer = *frame_.canvas;
    const auto position = [&](gp::Graphics& canvas) {
        set_quality(canvas);
        canvas.TranslateTransform(0, origin_y_);
        canvas.ScaleTransform(scale_, scale_);
    };
    const auto draw_table = [&](gp::Bitmap& destination) {
        gp::Graphics canvas(&destination);
        canvas.Clear(page);
        position(canvas);
        TablePainter(*this, canvas, logical_width).draw();
    };
    if (announcement_ && overlay_ == Action::None && screen_ != Screen::Lobby && view_) {
        auto& art = announcement_art_;
        const bool resized = !art.backdrop || art.backdrop->GetWidth() != static_cast<UINT>(w) ||
                             art.backdrop->GetHeight() != static_cast<UINT>(h);
        if (resized || !(art.hover == hover_)) {
            if (resized) art.backdrop = std::make_unique<gp::Bitmap>(w, h, PixelFormat32bppPARGB);
            draw_table(*art.backdrop);
            art.hover = hover_;
        }
        gp::Graphics canvas(&buffer);
        canvas.DrawImage(art.backdrop.get(), 0, 0, w, h);
        position(canvas);
        TablePainter(*this, canvas, logical_width).call_announcement();
    } else if (screen_ == Screen::Trading && overlay_ == Action::None) {
        auto& art = exchange_art_;
        const ExchangeFrame frame(exchange_phase_);
        const auto hand = frame.hand(view_->get_cards_in_Location(P0Hand), exchange_, received_);
        const bool resized = !art.backdrop || art.backdrop->GetWidth() != static_cast<UINT>(w) ||
                             art.backdrop->GetHeight() != static_cast<UINT>(h);
        if (resized || art.hand != hand || art.speed != speed_ || !(art.hover == hover_) || art.slot != frame.slot) {
            if (resized) art.backdrop = std::make_unique<gp::Bitmap>(w, h, PixelFormat32bppPARGB);
            draw_table(*art.backdrop);
            art.hand = hand;
            art.speed = speed_;
            art.hover = hover_;
            art.slot = frame.slot;
        }
        gp::Graphics canvas(&buffer);
        canvas.DrawImage(art.backdrop.get(), 0, 0, w, h);
        position(canvas);
        TablePainter(*this, canvas, logical_width).flying_cards();
    } else {
        exchange_art_.backdrop.reset();  // An overlay replaces the table's mouse targets.
        draw_table(buffer);
    }
    HDC memory = CreateCompatibleDC(dc);
    const auto previous = SelectObject(memory, frame_.dib);
    BitBlt(dc, 0, 0, w, h, memory, 0, 0, SRCCOPY);
    SelectObject(memory, previous);
    DeleteDC(memory);
}
} // namespace table
