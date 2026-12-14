#include "Effects.h"
#include <QRegularExpression>
#include <cmath>
#include <mutex>
#include <unordered_map>

namespace er {

std::pair<double, double> TextShadow::offset(double scale) const {
    // Straight down exactly, as before angles, rather than what sin and cos give for 180°.
    if (!angle) return {0, distance * scale};
    const double a = *angle * M_PI / 180;
    // The Mac's y-up (sin·d, cos·d), flipped for y-down.
    return {std::sin(a) * distance * scale, -std::cos(a) * distance * scale};
}

std::optional<TextShadow> ClipMask::dropShadow() const {
    if (!shadow || *shadow <= 0) return std::nullopt;
    const double k = std::min(100.0, *shadow) / 100;
    TextShadow s;
    s.opacity = 0.8 * k; s.blur = 12 + 48 * k; s.distance = 4 + 14 * k;
    return s;
}

// MARK: HueSaturation

QString HueSaturation::key(Range r) {
    switch (r) {
    case Range::master: return QStringLiteral("master");
    case Range::reds: return QStringLiteral("reds");
    case Range::yellows: return QStringLiteral("yellows");
    case Range::greens: return QStringLiteral("greens");
    case Range::cyans: return QStringLiteral("cyans");
    case Range::blues: return QStringLiteral("blues");
    case Range::magentas: return QStringLiteral("magentas");
    }
    return {};
}
QString HueSaturation::label(Range r) { QString k = key(r); k[0] = k[0].toUpper(); return k; }
std::optional<HueSaturation::Range> HueSaturation::range(const QString& k) {
    for (Range r : allRanges) if (key(r) == k) return r;
    return std::nullopt;
}
std::optional<double> HueSaturation::hue(Range r) {
    switch (r) {
    case Range::master: return std::nullopt;
    case Range::reds: return 0.0;
    case Range::yellows: return 60.0;
    case Range::greens: return 120.0;
    case Range::cyans: return 180.0;
    case Range::blues: return 240.0;
    case Range::magentas: return 300.0;
    }
    return std::nullopt;
}
bool HueSaturation::isNeutral() const {
    for (const auto& [r, s] : shifts) if (!s.isZero()) return false;
    return true;
}

// MARK: Levels

double LevelsAdjust::gamma() const { return std::min(std::max(midtones.value_or(1), midtoneMin), midtoneMax); }
bool LevelsAdjust::isNeutral() const { return black <= 0 && white >= 255 && std::abs(gamma() - 1) < 0.005; }
double LevelsAdjust::midPoint() const { return black + (white - black) * std::pow(0.5, gamma()); }
std::pair<double, double> LevelsAdjust::midRange() const {
    const double gap = std::min(2.0, (white - black) / 4);
    return {black + gap, white - gap};
}
std::optional<double> LevelsAdjust::midtonesAt(double x) const {
    const auto [lo, hi] = midRange();
    x = std::min(std::max(x, lo), hi);
    if (std::abs(x - (black + white) / 2) <= 0.5) return std::nullopt;
    const double u = (x - black) / std::max(white - black, 1e-6);
    return std::min(std::max(std::log(u) / std::log(0.5), midtoneMin), midtoneMax);
}

// MARK: Blend modes

namespace Blend {
namespace {
struct Row { BlendMode m; const char* raw; const char* label; };
const Row rows[] = {
    {BlendMode::normal, "normal", "Normal"}, {BlendMode::darken, "darken", "Darken"},
    {BlendMode::multiply, "multiply", "Multiply"}, {BlendMode::colorBurn, "colorBurn", "Color Burn"},
    {BlendMode::linearBurn, "linearBurn", "Linear Burn"}, {BlendMode::lighten, "lighten", "Lighten"},
    {BlendMode::screen, "screen", "Screen"}, {BlendMode::colorDodge, "colorDodge", "Color Dodge"},
    {BlendMode::add, "add", "Add"}, {BlendMode::overlay, "overlay", "Overlay"},
    {BlendMode::softLight, "softLight", "Soft Light"}, {BlendMode::hardLight, "hardLight", "Hard Light"},
    {BlendMode::difference, "difference", "Difference"}, {BlendMode::exclusion, "exclusion", "Exclusion"},
    {BlendMode::hue, "hue", "Hue"}, {BlendMode::saturation, "saturation", "Saturation"},
    {BlendMode::color, "color", "Color"}, {BlendMode::luminosity, "luminosity", "Luminosity"},
};
} // namespace
QString raw(BlendMode m) { for (const auto& r : rows) if (r.m == m) return QString::fromLatin1(r.raw); return {}; }
std::optional<BlendMode> fromRaw(const QString& s) {
    for (const auto& r : rows) if (s == QLatin1String(r.raw)) return r.m;
    return std::nullopt;
}
QString label(BlendMode m) { for (const auto& r : rows) if (r.m == m) return QString::fromLatin1(r.label); return {}; }
QString key(BlendMode m) {
    static const QRegularExpression caps(QStringLiteral("([A-Z])"));
    return raw(m).replace(caps, QStringLiteral("_\\1")).toLower();
}
std::optional<BlendMode> fromKey(const QString& k) {
    const QString want = k.toLower().replace(u' ', u'_');
    for (const auto& r : rows) if (key(r.m) == want) return r.m;
    return std::nullopt;
}
const std::vector<std::vector<BlendMode>>& groups() {
    using B = BlendMode;
    static const std::vector<std::vector<BlendMode>> g = {
        {B::normal}, {B::darken, B::multiply, B::colorBurn, B::linearBurn}, {B::lighten, B::screen, B::colorDodge, B::add},
        {B::overlay, B::softLight, B::hardLight}, {B::difference, B::exclusion}, {B::hue, B::saturation, B::color, B::luminosity}};
    return g;
}
const std::vector<BlendMode>& all() {
    static const std::vector<BlendMode> a = [] { std::vector<BlendMode> v; for (const auto& r : rows) v.push_back(r.m); return v; }();
    return a;
}
} // namespace Blend

// MARK: Equalizer

QString Equalizer::title(Preset p) {
    switch (p) {
    case Preset::clearerVoice: return QStringLiteral("Clearer Voice");
    case Preset::backgroundMusic: return QStringLiteral("Background Music");
    case Preset::phoneCall: return QStringLiteral("Phone Call");
    case Preset::fuller: return QStringLiteral("Fuller");
    case Preset::crisper: return QStringLiteral("Crisper");
    }
    return {};
}
QString Equalizer::key(Preset p) { return title(p).toLower().replace(u' ', u'_'); }
Equalizer Equalizer::equalizer(Preset p) {
    switch (p) {
    case Preset::clearerVoice: return Equalizer(-2, 1.5, 2.5, true);
    case Preset::backgroundMusic: return Equalizer(1, -4, 1.5);
    case Preset::phoneCall: return Equalizer(-12, 4, -12, true);
    case Preset::fuller: return Equalizer(3, -1, -3);
    case Preset::crisper: return Equalizer(-1, 1, 4);
    }
    return {};
}
bool Equalizer::active() const {
    if (!on) return false;
    if (cutRumble) return true;
    for (const auto& b : bands()) if (std::abs(b.db) > 0.001) return true;
    return false;
}
std::optional<Equalizer::Preset> Equalizer::preset() const {
    Equalizer self = *this;
    self.on = true;
    for (Preset p : allPresets) if (equalizer(p).same(self)) return p;
    return std::nullopt;
}

// MARK: Colour tables (ClipEffects.swift)

namespace ClipEffectsMath {
namespace {

void hsl(double r, double g, double b, double& h, double& s, double& l) {
    const double mx = std::max({r, g, b}), mn = std::min({r, g, b});
    l = (mx + mn) / 2;
    if (!(mx - mn > 1e-9)) { h = 0; s = 0; return; }
    const double d = mx - mn;
    s = l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
    if (mx == r) h = (g - b) / d + (g < b ? 6 : 0);
    else if (mx == g) h = (b - r) / d + 2;
    else h = (r - g) / d + 4;
    h *= 60;
}

void rgb(double h, double s, double l, double& r, double& g, double& b) {
    if (!(s > 1e-9)) { r = g = b = l; return; }
    const double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    auto f = [&](double t) {
        if (t < 0) t += 1;
        if (t > 1) t -= 1;
        if (t < 1.0 / 6) return p + (q - p) * 6 * t;
        if (t < 1.0 / 2) return q;
        if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
        return p;
    };
    const double hh = h / 360;
    r = f(hh + 1.0 / 3); g = f(hh); b = f(hh - 1.0 / 3);
}

double smoothstep(double a, double b, double x) {
    if (!(b > a)) return x >= a ? 1 : 0;
    const double t = std::min(1.0, std::max(0.0, (x - a) / (b - a)));
    return t * t * (3 - 2 * t);
}

QByteArray keyOf(std::initializer_list<double> v) {
    return QByteArray(reinterpret_cast<const char*>(std::data(v)), qsizetype(v.size() * sizeof(double)));
}

std::mutex lock;

} // namespace

void adjust(double& r, double& g, double& b, const HueSaturation& hs) {
    double h, s, l;
    hsl(r, g, b, h, s, l);
    double dh = 0, ds = 0, dl = 0;
    for (auto range : HueSaturation::allRanges) {
        const auto shift = hs.shift(range);
        if (shift.isZero()) continue;
        double w = 1.0;
        if (auto centre = HueSaturation::hue(range)) {
            const double d = std::abs(std::fmod(h - *centre + 540, 360) - 180);
            w = d <= 15 ? 1 : d >= 45 ? 0 : 1 - (d - 15) / 30;
            if (w <= 0) continue;
        }
        dh += shift.hue * w;
        ds += shift.saturation / 100 * w;
        dl += shift.lightness / 100 * w;
    }
    ds = std::min(1.0, std::max(-1.0, ds)); dl = std::min(1.0, std::max(-1.0, dl));
    h = std::fmod(h + dh + 720, 360);
    s = ds < 0 ? s * (1 + ds) : s + (1 - s) * ds;
    l = dl < 0 ? l * (1 + dl) : l + (1 - l) * dl;
    rgb(h, std::min(1.0, std::max(0.0, s)), std::min(1.0, std::max(0.0, l)), r, g, b);
}

std::vector<float> adjustTable(const std::optional<HueSaturation>& hsIn, const std::optional<LevelsAdjust>& lvIn) {
    const HueSaturation* hs = hsIn && !hsIn->isNeutral() ? &*hsIn : nullptr;
    const LevelsAdjust* lv = lvIn && !lvIn->isNeutral() ? &*lvIn : nullptr;
    if (!hs && !lv) return {};
    QByteArray key;
    if (hs) for (auto r : HueSaturation::allRanges) { auto s = hs->shift(r); key += keyOf({s.hue, s.saturation, s.lightness}); }
    key += '|';
    if (lv) key += keyOf({lv->black, lv->white, lv->gamma()});
    static std::unordered_map<QByteArray, std::vector<float>> cache;
    {
        std::lock_guard g(lock);
        if (auto it = cache.find(key); it != cache.end()) return it->second;
    }
    const int n = adjustDimension;
    std::vector<float> cube(size_t(n) * n * n * 4, 1.0f);
    for (int b = 0; b < n; ++b)
        for (int g = 0; g < n; ++g)
            for (int r = 0; r < n; ++r) {
                double c0 = double(r) / (n - 1), c1 = double(g) / (n - 1), c2 = double(b) / (n - 1);
                if (hs) adjust(c0, c1, c2, *hs);
                if (lv) {
                    const double lo = lv->black / 255, hi = std::max(lo + 1.0 / 255, lv->white / 255);
                    const double power = 1 / lv->gamma();
                    auto level = [&](double v) { return std::pow(std::min(1.0, std::max(0.0, (v - lo) / (hi - lo))), power); };
                    c0 = level(c0); c1 = level(c1); c2 = level(c2);
                }
                const size_t i = ((size_t(b) * n + g) * n + r) * 4;
                cube[i] = float(c0); cube[i + 1] = float(c1); cube[i + 2] = float(c2);
            }
    std::lock_guard g(lock);
    if (cache.size() > 32) cache.clear();
    cache[key] = cube;
    return cube;
}

std::vector<float> keyTable(const ChromaKey& key) {
    const QByteArray k = keyOf({key.blue ? 1.0 : 0.0, key.threshold, key.feather});
    static std::unordered_map<QByteArray, std::vector<float>> cache;
    {
        std::lock_guard g(lock);
        if (auto it = cache.find(k); it != cache.end()) return it->second;
    }
    const int n = keyDimension;
    // More threshold takes out more: colours less strongly the screen's go too.
    const double low = 0.32 * (1 - key.threshold / 100) + 0.02;
    const double width = 0.01 + key.feather / 100 * 0.3;
    std::vector<float> cube(size_t(n) * n * n * 4, 0.0f);
    for (int b = 0; b < n; ++b)
        for (int g = 0; g < n; ++g)
            for (int r = 0; r < n; ++r) {
                const double rf = double(r) / (n - 1), gf = double(g) / (n - 1), bf = double(b) / (n - 1);
                const double screen = key.blue ? bf : gf;
                const double others = key.blue ? std::max(rf, gf) : std::max(rf, bf);
                const double amount = screen - others;
                const double gone = smoothstep(low, low + width, amount);
                const double alpha = 1 - gone;
                // What's kept loses the screen's tint where it's near the screen's colour.
                const double spill = amount > 0 ? smoothstep(0, low + width, amount) : 0;
                const double cleaned = screen - (screen - others) * spill;
                double outR = rf, outG = gf, outB = bf;
                if (key.blue) outB = cleaned; else outG = cleaned;
                const size_t i = ((size_t(b) * n + g) * n + r) * 4;
                // Premultiplied, as Core Image works.
                cube[i] = float(outR * alpha); cube[i + 1] = float(outG * alpha); cube[i + 2] = float(outB * alpha);
                cube[i + 3] = float(alpha);
            }
    std::lock_guard g(lock);
    if (cache.size() > 16) cache.clear();
    cache[k] = cube;
    return cube;
}

quint64 scramble(quint64 x) {
    quint64 z = x + 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

} // namespace ClipEffectsMath

} // namespace er
