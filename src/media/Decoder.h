// FFmpeg probing and video decoding (AVURLAsset / AVAssetReader on the Mac).
//
// Hardware decode first: VA-API, then Vulkan Video, then CUDA (NVDEC); software otherwise. Hardware frames
// come back to memory once (av_hwframe_transfer_data) as NV12 or P010 and are uploaded once to the GPU
// compositor. DMA-BUF import straight into Vulkan is not done yet (docs/PARITY.md); `path()` says which
// way frames came, for the benchmark lines.
#pragma once
#include "rendering/SourceColor.h"
#include "rendering/VideoFrame.h"
#include <QString>
#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

namespace er {

/// A recording past the first in a file goes by the file's path with "#recording=1" after it (MediaRuntime.soundURL),
/// so what's made from it (its waveform, transcript, reversed sound) is kept apart from the file's own.
namespace SoundPath {
QString of(const QString& file, int recording);
/// The file, and which of its recordings.
std::pair<QString, int> split(const QString& path);
} // namespace SoundPath

/// One of several recordings in a file: a camera's own mic, a clip-on mic, a computer's sound.
struct Recording {
    int stream = -1;
    double end = 0;
    int rate = 0, channels = 0;
    QString codec;
    /// Its name in the file, when it has one.
    QString name;
};

struct ProbeResult {
    bool hasVideo = false, hasAudio = false;
    double duration = 0;
    /// After rotation, as the Mac's naturalSize × preferredTransform.
    int width = 0, height = 0;
    double fps = 0;
    int orientation = 1;
    SourceColor color = SourceColor::standard;
    /// The video has an alpha channel (kept: such frames come as premultiplied RGBA).
    bool hasAlpha = false;
    double videoStart = 0, videoEnd = 0, audioEnd = 0;
    int audioRate = 0;
    int audioChannels = 0;
    QString videoCodec, audioCodec;
    /// Every recording in the file that can be played, the one the file itself plays first.
    std::vector<Recording> recordings;
    /// The same file with another of its recordings as its sound (the first when it has no such one).
    ProbeResult playing(int recording) const;
    /// What a recording is called in menus: its name in the file, if they all have their own, or its number.
    QString recordingName(int n) const;
};

/// Process-wide set-up for hardware video (call before any FFmpeg hardware device is made).
void prepareHardwareVideo();

namespace Probe {
/// Nil when FFmpeg can't open it or it has neither a decodable picture nor sound. Takes a SoundPath too: the sound
/// described is then that recording's.
std::optional<ProbeResult> file(const QString& path);
/// EXIF orientation for a display-matrix rotation (degrees counter-clockwise, as FFmpeg gives it).
int orientationForRotation(double degreesCCW);
} // namespace Probe

class VideoDecoder {
public:
    enum class Accel { automatic, software };
    static std::unique_ptr<VideoDecoder> open(const QString& path, Accel accel = Accel::automatic, QString* why = nullptr);
    ~VideoDecoder();

    /// The file stopped being readable (a drive that went away), which isn't the end of its picture.
    bool readError() const;
    /// Goes to the keyframe at or before `t` (file seconds); the next frames decoded start there.
    bool seek(double t);
    /// The next frame in decode order, as NV12 / P010 / YUV420P(10) planes. Nil at the end.
    std::optional<VideoFrame> next();
    /// Decodes from wherever it is to the frame showing at `t` (the last one starting at or before it).
    std::optional<VideoFrame> frameAt(double t);
    /// How far a frame's time in its file can be from where its rate puts it: MKV and WebM keep whole milliseconds
    /// (0.067 for the third frame at 30 fps), which would otherwise show the frame before.
    static double slack(double fps) { return std::min(1.1e-3, 0.25 / std::max(1.0, fps)); }

    /// "vaapi", "vulkan", "cuda" or "software".
    QString path() const;
    double fps() const;
    double position() const;
    int width() const;
    int height() const;

private:
    VideoDecoder();
    struct Impl;
    std::unique_ptr<Impl> d;
};

/// Audio decoded as interleaved float stereo at a chosen rate (for the mixer, waveforms, loudness).
class AudioDecoder {
public:
    static std::unique_ptr<AudioDecoder> open(const QString& path, int rate = 48000, QString* why = nullptr);
    ~AudioDecoder();
    bool seek(double t);
    /// Appends up to `frames` stereo frames to `out`; returns how many came (0 at the end).
    int read(std::vector<float>& out, int frames);
    /// Reading gave up partway (a damaged file, a drive that went away), which isn't the end of its sound.
    bool failed() const;
    /// It gave up because the file stopped being readable (a drive that went away), not because of what's in it.
    bool readError() const;
    /// The whole file from `t0` to `t1` (seconds).
    std::vector<float> readRange(double t0, double t1);
    int rate() const;
    double duration() const;
    /// Where the sound starts in the file's time (its stream's start; 0 when it doesn't say): reading from the start
    /// gives the sound from here, not from 0.
    double startTime() const;

private:
    AudioDecoder();
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace er
