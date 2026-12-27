#include "Exporter.h"
#include "ExportFrames.h"
#include "FCPXMLExporter.h"
#include "MediaWriter.h"
#include "media/Decoder.h"
#include "audio/Loudness.h"
#include "audio/Equalizer.h"
#include "audio/Mixer.h"
#include "rendering/CpuRenderer.h"
#include <QFileInfo>
#include <QLoggingCategory>
#include <chrono>
#include <cmath>
#include <future>

namespace er {

qint64 steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ExportResult runExport(const Project& whole, MediaStore& media, SoundStore& sound, GpuRenderer* gpu,
                       const ExportSettings& settings, const QString& path,
                       const std::function<void(double)>& progress, const std::atomic<bool>& cancel, std::atomic<qint64>* aliveAt) {
    ExportResult res;
    auto alive = [&] { if (aliveAt) *aliveAt = steadyMs(); };
    auto resting = [&] { if (aliveAt) *aliveAt = 0; };
    resting();
    auto cantRead = [](const QString& soundPath) {
        return QStringLiteral("Export failed: “%1” can't be read.").arg(QFileInfo(SoundPath::split(soundPath).first).fileName());
    };
    const auto t0 = std::chrono::steady_clock::now();
    Project project = settings.output(whole);
    if (settings.format == ExportSettings::Format::fcpxml) {
        // A timeline file that points at the original media: nothing rendered.
        QString why;
        if (!FCPXMLExporter::exportTo(project, QFileInfo(path).completeBaseName(), path, &why)) { res.error = why; return res; }
        if (progress) progress(1);
        res.ok = true;
        res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        return res;
    }
    const bool wav = settings.format == ExportSettings::Format::wav;
    const bool wantsAudio = wav || settings.includeAudio;
    const auto [w, h] = settings.renderSize(project);
    if (!(project.duration() > 0)) { res.error = QStringLiteral("The timeline is empty."); return res; }

    // Sound (reversed clips' sound made first, waveforms read for ducking).
    AudioPlan audio;
    // A loudness target's gain, put on the samples as they're written, and the true-peak limiter's ceiling.
    double audioGainDB = 0;
    std::optional<double> limitDB;
    if (wantsAudio) {
        audio = AudioPlanBuilder::build(project, sound.sources(true));
        bool equalized = false;
        for (const auto& l : audio.lanes) equalized = equalized || !l.equalizer.empty();
        const double ceiling = LoudnessMeter::ceiling(wav);
        // An equalizer can lift peaks past full, so sound that goes through one always goes through the limiter too.
        if (equalized) limitDB = ceiling;
        if (settings.loudness && !audio.isEmpty()) {
            // As Premiere does: every track turned by the same amount to reach the target, and where that takes peaks
            // over the ceiling, a true-peak limiter on the way out keeps them under it. The mix is read a stretch at a
            // time (never all at once), each round from the start.
            const double total = project.duration();
            QString unread;
            auto measureWith = [&](double gainDB, std::optional<double> limit) -> std::optional<LoudnessMeter::Result> {
                Mixer meter;
                meter.setPlan(audio);
                meter.setExact([&] { return cancel.load(); });
                LoudnessMeter::Meter m(gainDB, limit);
                for (double t = 0; t < total; t += 10) {
                    if (cancel) return std::nullopt;
                    alive();
                    const auto mix = meter.renderRange(t, std::min(total, t + 10));
                    m.push(mix.data(), mix.size() / 2);
                    if (!meter.failed().isEmpty()) { unread = meter.failed(); return std::nullopt; }
                }
                return m.finish();
            };
            const auto [g, l] = LoudnessMeter::targetGain(*settings.loudness, ceiling, equalized, measureWith);
            if (cancel) { res.cancelled = true; return res; }
            if (!unread.isEmpty()) { res.error = cantRead(unread); return res; }
            resting();
            audioGainDB = g;
            limitDB = l;
        }
    }
    if (wav && audio.isEmpty()) { res.error = QStringLiteral("There's no audio on the timeline."); return res; }

    WriterSettings ws;
    std::optional<RenderPlan> plan;
    const auto fd = CompositionBuilder::frameDuration(project.fps);
    if (!wav) {
        BuildOptions o;
        o.renderW = w;
        o.renderH = h;
        if (settings.crops(project)) o.reframe = std::make_pair(settings.reframeX, settings.reframeY);
        // Video drawn bigger than its pixels (a 1080p sequence at 4K) is upscaled, not stretched.
        o.upscale = true;
        // An HDR project's frames are HLG.
        o.hdrOutput = true;
        plan = CompositionBuilder::build(project, media, o);
        if (!plan) { res.error = QStringLiteral("The timeline is empty."); return res; }
        WriterSettings::Video v;
        v.width = w;
        v.height = h;
        v.fpsNum = fd.first;
        v.fpsDen = fd.second;
        v.hevc = settings.codec == ExportSettings::Codec::hevc;
        // An HDR project: 10-bit HEVC in HLG, Rec.2020 (H.264 can't carry HDR), as an iPhone records it.
        v.hdr = project.isHDR();
        if (v.hdr) v.hevc = true;
        v.bitrate = settings.videoBitrate(w, h, project.fps);
        v.gop = int(std::round(project.fps * 2));
        ws.video = v;
    }
    if (!audio.isEmpty()) {
        WriterSettings::Audio a;
        a.wav = wav;
        a.bitrate = settings.quality == ExportSettings::Quality::high ? 256000 : 160000;
        ws.audio = a;
    }
    QString why;
    auto writer = MediaWriter::open(path, ws, &why);
    if (!writer) { res.error = why; return res; }
    res.encoder = writer->encoderName();
    res.renderer = gpu ? gpu->info().device : QStringLiteral("CPU (OpenMP)");

    Mixer mixer;
    mixer.setPlan(audio);
    mixer.setExact([&] { return cancel.load(); });
    const double duration = project.duration();
    const double frameSeconds = double(fd.first) / fd.second;
    // Audio can go on a little past the last video boundary: that doesn't make another (black) frame.
    const long long frames = wav ? 0 : CompositionBuilder::frameCount(plan->duration, project.fps);
    const int limit = std::max(w, h);
    std::optional<ExportFrames> pictures;
    if (plan) pictures.emplace(*plan, media, std::max(limit, std::max(plan->canvasW, plan->canvasH)), fd, frames, cancel, alive);
    long long audioFrames = 0;
    const long long totalAudio = (long long)std::llround(duration * 48000);
    const float audioGain = float(std::pow(10.0, audioGainDB / 20));
    std::optional<PeakLimiter> limiter;
    if (limitDB) limiter.emplace(*limitDB);
    // Frames through the limiter, and frames handed to the writer: the first `latency` out are it filling up.
    long long limitedFrames = 0, emitted = 0;
    auto writeAudioUntil = [&](double t) {
        const long long until = std::min(totalAudio, (long long)std::llround(t * 48000));
        while (audioFrames < until && !audio.isEmpty()) {
            const int n = int(std::min<long long>(4800, until - audioFrames));
            std::vector<float> buf;
            mixer.render(double(audioFrames) / 48000, n, buf);
            if (!mixer.failed().isEmpty()) return false;
            alive();
            audioFrames += n;
            if (audioGain != 1) for (float& v : buf) v *= audioGain;
            if (!limiter) {
                if (!writer->writeAudio(buf.data(), n)) return false;
                emitted += n;
                continue;
            }
            limiter->process(buf.data(), size_t(n));
            const long long skip = std::max<long long>(0, limiter->latency() - limitedFrames);
            limitedFrames += n;
            if (skip >= n) continue;
            if (!writer->writeAudio(buf.data() + skip * 2, int(n - skip))) return false;
            emitted += n - skip;
        }
        return true;
    };
    // The limiter's last frames: as many come out as went in.
    auto writeLimiterTail = [&]() {
        if (!limiter || limitedFrames == 0) return true;
        const auto rest = limiter->flush();
        const long long owed = std::min<long long>((long long)rest.size() / 2, std::max<long long>(0, limitedFrames - emitted));
        if (owed <= 0) return true;
        return writer->writeAudio(rest.data() + rest.size() - size_t(owed) * 2, int(owed));
    };
    auto stop = [&](const QString& why) {
        writer->abort();
        res.error = mixer.failed().isEmpty() ? why : cantRead(mixer.failed());
        return res;
    };
    double lastReported = -1;
    alive();
    for (long long k = 0; k < frames; ++k) {
        std::optional<FrameJob> next = pictures->next();
        if (cancel) { writer->abort(); res.cancelled = true; return res; }
        if (!next) return stop(pictures->error());
        const FrameJob& job = *next;
        alive();
        bool wrote;
        if (writer->isHDR()) {
            // Composed and packed as 10-bit (P010) on the GPU, one read back; the CPU does the same without one.
            std::vector<uint16_t> p010 = gpu ? gpu->renderP010(job) : std::vector<uint16_t>();
            if (p010.empty()) p010 = CpuRenderer::renderP010(job);
            wrote = writer->writeVideo10(p010.data(), k);
        } else {
            std::vector<uint8_t> nv12 = gpu ? gpu->renderNV12(job) : std::vector<uint8_t>();
            if (nv12.empty()) nv12 = CpuRenderer::renderNV12(job);
            wrote = writer->writeVideo(nv12.data(), k);
        }
        if (!wrote) return stop(QStringLiteral("The encoder stopped."));
        alive();
        if (!writeAudioUntil(double(k + 1) * frameSeconds)) return stop(QStringLiteral("The encoder stopped."));
        const double p = double(k + 1) / double(frames);
        if (p - lastReported >= 0.005) { lastReported = p; if (progress) progress(std::min(1.0, p)); }
        if (k == 0 && !job.pictures.empty()) {
            for (const auto& l : plan->layers) if (l.kind == PlanLayer::Kind::video) { res.decode = media.decodePath(l.asset); break; }
        }
    }
    // The sound (all of it, for WAV; the rest, for video).
    while (audioFrames < totalAudio && !audio.isEmpty()) {
        if (cancel) { writer->abort(); res.cancelled = true; return res; }
        if (!writeAudioUntil(double(audioFrames + 48000) / 48000)) return stop(QStringLiteral("The encoder stopped."));
        if (wav && progress) progress(double(audioFrames) / std::max<long long>(1, totalAudio));
    }
    if (cancel) { writer->abort(); res.cancelled = true; return res; }
    if (!writeLimiterTail()) return stop(QStringLiteral("The encoder stopped."));
    // Finishing moves the file's index to its start, which rewrites a big file: as long as that takes.
    resting();
    if (!writer->finish()) return stop(QStringLiteral("Couldn't finish the file."));
    if (settings.loudness && !audio.isEmpty()) {
        // What the file came out at, to say so (and whether the target was met), read a stretch at a time.
        if (auto dec = AudioDecoder::open(path, 48000)) {
            LoudnessMeter::Meter m;
            std::vector<float> buf;
            while (!cancel) {
                buf.clear();
                const int n = dec->read(buf, 48000);
                if (n <= 0) break;
                m.push(buf.data(), size_t(n));
            }
            if (auto r = m.finish()) { res.reachedLUFS = r->lufs; res.reachedPeak = r->truePeakDB; }
        }
    }
    if (progress) progress(1);
    res.ok = true;
    res.frames = frames;
    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return res;
}

// MARK: Queue

QString ExportQueue::Item::name() const { return QFileInfo(path).fileName(); }

std::optional<QString> ExportQueue::Item::loudnessNote() const {
    if (!settings.loudness || !reached) return std::nullopt;
    QString got = QString::asprintf("%.1f LUFS", *reached).replace(u'-', QChar(0x2212));
    if (std::abs(*reached - *settings.loudness) > 1)
        got += QStringLiteral(" (target %1)").arg(int(std::round(*settings.loudness))).replace(u'-', QChar(0x2212));
    return got;
}

ExportQueue::ExportQueue(MediaStore& media, SoundStore& sound, QObject* parent) : QObject(parent), media_(media), sound_(sound) {
    clearTimer_.setSingleShot(true);
    clearTimer_.setInterval(12000);
    connect(&clearTimer_, &QTimer::timeout, this, [this] {
        if (!isBusy() && !holdOpen_) clearFinished();
    });
    watchdog_.setInterval(5000);
    connect(&watchdog_, &QTimer::timeout, this, &ExportQueue::watch);
}

void ExportQueue::setPatience(double stall, double stop, int checkEveryMs) {
    stallAfter_ = stall;
    stopWithin_ = stop;
    watchdog_.setInterval(checkEveryMs);
}

QString ExportQueue::Run::stalledMessage() const {
    return QStringLiteral("Export stalled — the video encoder stopped responding. Try exporting at a lower resolution or shorter segment.");
}

/// Every 5 s: an export that has finished no frame and no sound for 90 s has stalled, and is stopped and said so. One
/// that's stuck in a call that never returns is left behind, and reported as over.
void ExportQueue::watch() {
    const Item* job = current();
    if (!job || !run_) { watchdog_.stop(); return; }
    const qint64 now = steadyMs(), alive = run_->aliveAt;
    if (!run_->stalled) {
        if (alive == 0 || now - alive < stallAfter_ * 1000) return;
        run_->stalled = true;
        run_->stalledAt = now;
        run_->cancel = true;
    } else if (now - run_->stalledAt >= stopWithin_ * 1000) {
        left_.push_back(std::move(worker_));
        // It may be the GPU that's stuck: the next export has its own.
        gpu_.reset();
        gpuTried_ = false;
        over(job->id, run_, ExportResult());
    }
}

/// An export has ended, or has been given up on.
void ExportQueue::over(Uuid id, std::shared_ptr<Run> run, ExportResult res) {
    if (run != run_) return;   // left behind, and reported then
    run_.reset();
    watchdog_.stop();
    if (run->stalled && !res.ok) { res.cancelled = false; res.error = run->stalledMessage(); }
    QString path;
    for (auto& i : items_) {
        if (i.id != id) continue;
        i.status = res.ok ? Status::done : res.cancelled ? Status::cancelled : Status::failed;
        i.message = res.error;
        i.reached = res.reachedLUFS;
        i.reachedPeak = res.reachedPeak;
        path = i.path;
    }
    emit finished(path, res.ok, res.error);
    emit changed();
    startNext();
}

ExportQueue::~ExportQueue() {
    if (run_) run_->cancel = true;
    if (worker_.joinable()) worker_.join();
    // (What they use goes with this queue, so they're waited for.)
    for (auto& t : left_) if (t.joinable()) t.join();
}

const ExportQueue::Item* ExportQueue::current() const {
    for (const auto& i : items_) if (i.status == Status::running) return &i;
    return nullptr;
}

int ExportQueue::waiting() const {
    int n = 0;
    for (const auto& i : items_) if (i.status == Status::waiting) ++n;
    return n;
}

bool ExportQueue::isBusy() const {
    for (const auto& i : items_) if (i.status == Status::running || i.status == Status::waiting) return true;
    return false;
}

std::optional<double> ExportQueue::timeLeft() const {
    if (!current() || !(progress_ > 0.03)) return std::nullopt;
    const double elapsed = startedAt_.msecsTo(QDateTime::currentDateTime()) / 1000.0;
    return elapsed / progress_ * (1 - progress_);
}

void ExportQueue::add(const Project& project, const ExportSettings& settings, const QString& path) {
    clearTimer_.stop();
    Item item;
    item.path = path;
    item.project = project;
    item.settings = settings;
    items_.push_back(item);
    emit changed();
    startNext();
}

void ExportQueue::cancel(const Uuid& id) {
    for (auto& i : items_) {
        if (i.id != id) continue;
        if (i.status == Status::running) { if (run_) run_->cancel = true; }
        else if (i.status == Status::waiting) { i.status = Status::cancelled; emit changed(); }
    }
}

void ExportQueue::clearFinished() {
    std::erase_if(items_, [](const Item& i) { return i.status != Status::running && i.status != Status::waiting; });
    emit changed();
}

void ExportQueue::setHoldOpen(bool hold) {
    holdOpen_ = hold;
    if (!hold && !isBusy()) scheduleClear();
}

void ExportQueue::scheduleClear() {
    // Only cancelled ones: gone sooner, as there's nothing to look at.
    const bool allCancelled = std::all_of(items_.begin(), items_.end(), [](const Item& i) { return i.status == Status::cancelled; });
    clearTimer_.start(allCancelled ? 4000 : 12000);
}

void ExportQueue::startNext() {
    if (current()) return;
    Item* next = nullptr;
    for (auto& i : items_) if (i.status == Status::waiting) { next = &i; break; }
    if (!next) {
        if (!isBusy() && !items_.empty()) scheduleClear();
        return;
    }
    if (worker_.joinable()) worker_.join();
    if (!gpuTried_) { gpuTried_ = true; gpu_ = GpuRenderer::create(); }
    next->status = Status::running;
    progress_ = 0;
    startedAt_ = QDateTime::currentDateTime();
    auto run = run_ = std::make_shared<Run>();
    watchdog_.start();
    const Item job = *next;
    emit changed();
    worker_ = std::thread([this, job, run, gpu = gpu_] {
        auto progress = [this, run](double p) {
            QMetaObject::invokeMethod(this, [this, run, p] {
                if (run != run_) return;
                progress_ = std::max(progress_, p);
                emit changed();
            }, Qt::QueuedConnection);
        };
        auto res = runExport(job.project, media_, sound_, gpu.get(), job.settings, job.path, progress, run->cancel, &run->aliveAt);
        QMetaObject::invokeMethod(this, [this, id = job.id, run, res] { over(id, run, res); }, Qt::QueuedConnection);
    });
}

} // namespace er
