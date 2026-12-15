// SourceColor.swift: how a video file's picture is encoded, and the 64³ cubes that turn HDR and Log
// pixel values straight into Rec.709 ones, ported literally.
#pragma once
#include <memory>
#include <tuple>
#include <vector>

namespace er {

enum class SourceColor {
    /// Rec.709 / sRGB: shown as is.
    standard,
    /// HDR with the HLG curve (iPhone HDR, including Dolby Vision 8.4).
    hlg,
    /// HDR10 / PQ.
    pq,
    /// Apple Log (iPhone 15 Pro and 16 Pro), in Rec.2020 colours.
    appleLog,
    /// Apple Log 2 (iPhone 17 Pro): the same curve, in Apple Wide Gamut colours.
    appleLog2,
    /// HLG or PQ with Dolby Vision (as iPhones write it): converted with the curve fitted to macOS's own conversion
    /// of iPhone HDR, which uses the Dolby Vision metadata. Plain HLG and PQ keep the BT.2408 mapping.
    hlgVision,
    pqVision,
};

/// A Log clip's Exposure, Temperature and Highlights (SourceColor.Camera), applied to the camera's full range before
/// the conversion, so a bright sky pulled down gets its detail back instead of turning grey. Lowered Highlights also
/// pull back what's brighter than white here. The grade skips Exposure and Temperature for Log clips.
struct SourceCamera {
    double exposure = 0, temperature = 0, recover = 0;
    bool operator==(const SourceCamera&) const = default;
    bool isNone() const { return *this == SourceCamera(); }
    /// Exposure in stops, white balance as channel gains.
    void gains(double out[3]) const;
    /// Linear light in, linear light out: the gains, then recovery bending everything above 0.6 down, smoothly.
    void apply(double c[3]) const;
};

namespace SourceColors {
inline constexpr int dimension = 64;
inline bool isLog(SourceColor k) { return k == SourceColor::appleLog || k == SourceColor::appleLog2; }
/// The same with a Log clip's camera settings (none for other kinds, or when they change nothing).
std::tuple<double, double, double> convert(SourceColor kind, double r, double g, double b, const SourceCamera& camera);
std::shared_ptr<const std::vector<float>> cube(SourceColor kind, const SourceCamera& camera);
/// One encoded colour to encoded Rec.709, with white (diffuse, not peak) at 1.
std::tuple<double, double, double> convert(SourceColor kind, double r, double g, double b);
/// RGBA float data (64³·4, red fastest), or null for `standard`. Made once per kind.
std::shared_ptr<const std::vector<float>> cube(SourceColor kind);
const char* name(SourceColor kind);
/// Points per axis of the camera table for frames already in Rec.709.
inline constexpr int cameraOnRec709Dimension = 33;
/// A Log clip's camera settings, roughly, for frames already converted to Rec.709 (the timeline's thumbnails), so
/// they follow the viewer (SourceColor.Camera.onRec709): RGBA float, 33³, red fastest. Null when it changes nothing.
std::shared_ptr<const std::vector<float>> cameraOnRec709(const SourceCamera& camera);
/// HDR that an HDR project keeps as HDR (HLG and PQ, with Dolby Vision or not).
inline bool isHDR(SourceColor k) { return k == SourceColor::hlg || k == SourceColor::pq || k == SourceColor::hlgVision || k == SourceColor::pqVision; }
inline bool isPQ(SourceColor k) { return k == SourceColor::pq || k == SourceColor::pqVision; }
} // namespace SourceColors

} // namespace er
