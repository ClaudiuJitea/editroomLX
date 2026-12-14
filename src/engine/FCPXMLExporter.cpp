#include "FCPXMLExporter.h"
#include "model/Json.h"
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>

namespace er::FCPXMLExporter {

namespace {

/// Exact reduced rational time for FCPXML (`num/den` + `"s"`).
struct Rational {
    long long num = 0, den = 1;
    Rational() = default;
    Rational(long long n, long long d) {
        d = std::max<long long>(1, d);
        long long g = std::gcd(std::llabs(n), d);
        if (g < 1) g = 1;
        num = n / g;
        den = d / g;
    }
    double seconds() const { return double(num) / double(den); }
    QString fcpxml() const {
        if (num == 0) return QStringLiteral("0s");
        if (den == 1) return QStringLiteral("%1s").arg(num);
        return QStringLiteral("%1/%2s").arg(num).arg(den);
    }
    static Rational frameDuration(double fps) {
        struct C { double fps; long long n, d; };
        static const C candidates[] = {{23.976, 1001, 24000}, {24.0, 100, 2400}, {25.0, 100, 2500}, {29.97, 1001, 30000}, {30.0, 100, 3000},
                                       {50.0, 100, 5000}, {59.94, 1001, 60000}, {60.0, 100, 6000}, {120.0, 100, 12000}};
        for (const auto& c : candidates) if (std::abs(c.fps - fps) < 0.05) return Rational(c.n, c.d);
        const long long r = std::max<long long>(1, std::llround(fps));
        return Rational(100, r * 100);
    }
    static Rational ofSeconds(double s) { return Rational(std::llround(s * 60000), 60000); }
    friend Rational operator+(Rational l, Rational r) { return Rational(l.num * r.den + r.num * l.den, l.den * r.den); }
    friend Rational operator-(Rational l, Rational r) { return Rational(l.num * r.den - r.num * l.den, l.den * r.den); }
    friend bool operator<(Rational l, Rational r) { return l.num * r.den < r.num * l.den; }
    friend bool operator>(Rational l, Rational r) { return r < l; }
    friend bool operator<=(Rational l, Rational r) { return !(r < l); }
};

Rational rmax(Rational a, Rational b) { return a < b ? b : a; }

QString xmlEscape(const QString& s) {
    QString o = s;
    o.replace(u'&', QStringLiteral("&amp;"));
    o.replace(u'<', QStringLiteral("&lt;"));
    o.replace(u'>', QStringLiteral("&gt;"));
    o.replace(u'"', QStringLiteral("&quot;"));
    o.replace(u'\'', QStringLiteral("&apos;"));
    return o;
}

QString fmt(double v) {
    const double rounded = std::round(v * 1000) / 1000;
    if (std::abs(rounded - std::round(rounded)) < 1e-6) return QString::number((long long)std::llround(rounded));
    QString s = QString::asprintf("%.3f", rounded);
    while (s.endsWith(u'0')) s.chop(1);
    if (s.endsWith(u'.')) s.chop(1);
    return s;
}

QString fmtFPS(double fps) { return std::abs(fps - std::round(fps)) < 0.01 ? QString::number(std::llround(fps)) : QString::asprintf("%.2f", fps); }

struct Child { Clip clip; int lane; };

struct SpineSegment {
    Rational offset, duration;
    std::optional<Clip> clip; // none => gap
    std::optional<Transition> transitionIn;
    std::vector<Child> children;
    std::vector<Marker> markers;
};

} // namespace

QString generate(const Project& project, const QString& title) {
    const QString seqName = title.isEmpty() ? QStringLiteral("Untitled") : title;
    const Rational seqFD = Rational::frameDuration(project.fps);
    const double totalDuration = std::max(project.duration(), seqFD.seconds());
    const long long totalFrames = std::max<long long>(1, std::llround(totalDuration / seqFD.seconds()));
    const Rational seqDuration(totalFrames * seqFD.num, seqFD.den);

    // Linked video+audio pairs that share identical timing/asset export as a single synced `<asset-clip>` instead of
    // playing double audio.
    std::map<Uuid, Clip> linkedAudioByVideo;
    std::set<Uuid> consumedAudioIDs;
    std::vector<const Clip*> audioClips;
    for (const auto& c : project.clips) if (c.kind == ClipKind::audio) audioClips.push_back(&c);
    for (const auto& v : project.clips) {
        if (v.kind != ClipKind::video || !v.linkID || !v.assetID) continue;
        for (const Clip* a : audioClips) {
            if (a->linkID == v.linkID && a->assetID == v.assetID && !consumedAudioIDs.count(a->id) && std::abs(a->start - v.start) < 1e-4 &&
                std::abs(a->duration - v.duration) < 1e-4 && std::abs(a->sourceStart - v.sourceStart) < 1e-4 &&
                std::abs(a->speed - v.speed) < 1e-4 && a->playsBackwards() == v.playsBackwards() && !a->isFreeze() && !v.isFreeze()) {
                linkedAudioByVideo[v.id] = *a;
                consumedAudioIDs.insert(a->id);
                break;
            }
        }
    }

    std::map<Uuid, int> videoTrackIndex, audioTrackIndex;
    std::map<Uuid, const Track*> videoTrackByID, audioTrackByID;
    for (size_t i = 0; i < project.videoTracks.size(); ++i) { videoTrackIndex[project.videoTracks[i].id] = int(i); videoTrackByID[project.videoTracks[i].id] = &project.videoTracks[i]; }
    for (size_t i = 0; i < project.audioTracks.size(); ++i) { audioTrackIndex[project.audioTracks[i].id] = int(i); audioTrackByID[project.audioTracks[i].id] = &project.audioTracks[i]; }

    // Used resources. r1 is the sequence format.
    int nextResourceID = 2;
    auto allocID = [&] { return QStringLiteral("r%1").arg(nextResourceID++); };
    std::map<Uuid, QString> assetResourceID, assetFormatID;
    std::vector<const MediaAsset*> usedAssets;
    std::set<Uuid> usedAssetIDs;
    for (const auto& c : project.clips) if (c.assetID) usedAssetIDs.insert(*c.assetID);
    for (const auto& asset : project.assets) {
        if (!usedAssetIDs.count(asset.id)) continue;
        usedAssets.push_back(&asset);
        if (asset.kind == MediaKind::video || asset.kind == MediaKind::image) {
            if (asset.width == project.width && asset.height == project.height && std::abs(asset.fps - project.fps) < 0.05) assetFormatID[asset.id] = QStringLiteral("r1");
            else assetFormatID[asset.id] = allocID();
        }
        assetResourceID[asset.id] = allocID();
    }
    auto any = [&](auto pred) { return std::any_of(project.clips.begin(), project.clips.end(), pred); };
    const bool needsDissolve = any([](const Clip& c) { return c.transitionIn.has_value(); });
    const bool needsTitle = any([](const Clip& c) { return c.kind == ClipKind::text; });
    const bool needsSolid = any([](const Clip& c) { return c.kind == ClipKind::solid; });
    const std::optional<QString> dissolveID = needsDissolve ? std::optional<QString>(allocID()) : std::nullopt;
    const std::optional<QString> titleID = needsTitle ? std::optional<QString>(allocID()) : std::nullopt;
    const std::optional<QString> solidID = needsSolid ? std::optional<QString>(allocID()) : std::nullopt;

    // V1 forms the primary storyline (`<spine>`); V2+ become positive lanes (+1, +2…), standalone A1/A2+ clips
    // negative lanes (−1, −2…).
    const std::optional<Uuid> v1ID = project.videoTracks.empty() ? std::nullopt : std::optional<Uuid>(project.videoTracks.front().id);
    std::vector<Clip> v1Clips;
    for (const auto& c : project.clips) if (c.kind != ClipKind::audio && v1ID && c.trackID == *v1ID) v1Clips.push_back(c);
    std::stable_sort(v1Clips.begin(), v1Clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });

    std::vector<Child> connectedClips;
    for (const auto& clip : project.clips) {
        if (clip.kind == ClipKind::audio) {
            if (consumedAudioIDs.count(clip.id)) continue;
            const int idx = audioTrackIndex.count(clip.trackID) ? audioTrackIndex[clip.trackID] : 0;
            connectedClips.push_back({clip, -(idx + 1)});
        } else if (!v1ID || clip.trackID != *v1ID) {
            const int idx = videoTrackIndex.count(clip.trackID) ? videoTrackIndex[clip.trackID] : 1;
            connectedClips.push_back({clip, std::max(1, idx)});
        }
    }
    std::stable_sort(connectedClips.begin(), connectedClips.end(), [](const Child& a, const Child& b) {
        if (std::abs(a.clip.start - b.clip.start) > 1e-6) return a.clip.start < b.clip.start;
        return a.lane < b.lane;
    });

    auto snap = [&](double seconds) {
        const long long frames = std::llround(std::max(0.0, seconds) / seqFD.seconds());
        return Rational(frames * seqFD.num, seqFD.den);
    };

    // Primary storyline items (clips + gaps covering 0 … seqDuration).
    std::vector<SpineSegment> segments;
    Rational cursor(0, seqFD.den);
    for (const auto& clip : v1Clips) {
        const Rational start = snap(clip.start);
        const Rational end = rmax(Rational(start.num * seqFD.den + seqFD.num * start.den, start.den * seqFD.den), snap(clip.end()));
        if (start > cursor) {
            segments.push_back({cursor, start - cursor, std::nullopt, std::nullopt, {}, {}});
            cursor = start;
        }
        const Rational actualStart = rmax(start, cursor);
        const Rational dur = rmax(seqFD, end - actualStart);
        const std::optional<Transition> trans = clip.transitionIn && !segments.empty() && segments.back().clip ? clip.transitionIn : std::nullopt;
        segments.push_back({actualStart, dur, clip, trans, {}, {}});
        cursor = actualStart + dur;
    }
    if (cursor < seqDuration) segments.push_back({cursor, seqDuration - cursor, std::nullopt, std::nullopt, {}, {}});
    if (segments.empty()) segments.push_back({Rational(0, seqFD.den), seqDuration, std::nullopt, std::nullopt, {}, {}});

    auto segmentAt = [&](Rational t) {
        size_t idx = 0;
        for (size_t i = 0; i < segments.size(); ++i) if (segments[i].offset <= t) idx = i;
        return idx;
    };
    // Connected clips go on the spine segment that spans their start time, markers likewise.
    for (const auto& item : connectedClips) segments[segmentAt(snap(item.clip.start))].children.push_back(item);
    if (project.markers) {
        std::vector<Marker> ms = *project.markers;
        std::stable_sort(ms.begin(), ms.end(), [](const Marker& a, const Marker& b) { return a.time < b.time; });
        for (const auto& m : ms) segments[segmentAt(snap(m.time))].markers.push_back(m);
    }

    // One clip element (primary or connected).
    auto emitClip = [&](const Clip& clip, Rational offset, Rational duration, std::optional<int> lane, const QString& nestedXML, const QString& indent) -> QString {
        const QString laneAttr = lane ? QStringLiteral(" lane=\"%1\"").arg(*lane) : QString();
        QString enabledAttr;
        if (clip.kind == ClipKind::audio) {
            auto it = audioTrackByID.find(clip.trackID);
            const bool audible = it == audioTrackByID.end() || project.isAudible(*it->second);
            if (!audible) enabledAttr = QStringLiteral(" enabled=\"0\"");
        } else {
            auto it = videoTrackByID.find(clip.trackID);
            if (it != videoTrackByID.end() && it->second->hidden) enabledAttr = QStringLiteral(" enabled=\"0\"");
        }

        QString inner;
        if (clip.isTransformable() && clip.transform && !clip.transform->isIdentity()) {
            // FCPXML position is in percent of frame height (+X right, +Y up); Editroom's a fraction of frame width
            // and height (+X right, +Y down).
            const ClipTransform& tr = *clip.transform;
            const double aspect = double(project.width) / double(std::max(1, project.height));
            const double px = tr.x * 100.0 * aspect;
            const double py = -tr.y * 100.0;
            inner += indent + QStringLiteral("    <adjust-transform position=\"%1 %2\" scale=\"%3 %3\"/>\n").arg(fmt(px), fmt(py), fmt(tr.scale));
        }
        // Speed / freeze timeMap.
        if (clip.isFreeze() || (clip.playsSource() && std::abs(clip.speed - 1) > 1e-4)) {
            const Rational srcStart = Rational::ofSeconds(clip.sourceStart);
            const Rational srcEnd = clip.isFreeze() ? srcStart : Rational::ofSeconds(clip.sourceStart + clip.duration * clip.speed);
            inner += indent + QStringLiteral("    <timeMap>\n");
            inner += indent + QStringLiteral("        <timept time=\"0s\" value=\"%1\" interp=\"smooth2\"/>\n").arg(srcStart.fcpxml());
            inner += indent + QStringLiteral("        <timept time=\"%1\" value=\"%2\" interp=\"smooth2\"/>\n").arg(duration.fcpxml(), srcEnd.fcpxml());
            inner += indent + QStringLiteral("    </timeMap>\n");
        }
        auto appendVolume = [&](double gainDB, bool muted) {
            if (muted) inner += indent + QStringLiteral("    <adjust-volume amount=\"-96dB\"/>\n");
            else if (std::abs(gainDB) > 0.05) inner += indent + QStringLiteral("    <adjust-volume amount=\"%1dB\"/>\n").arg(fmt(gainDB));
        };
        auto rgba = [](const RGBA& c) { return QStringLiteral("%1 %2 %3 %4").arg(fmt(c.r), fmt(c.g), fmt(c.b), fmt(c.a)); };
        const QString gap = indent + QStringLiteral("<gap offset=\"%1\" duration=\"%2\"/>\n").arg(offset.fcpxml(), duration.fcpxml());

        switch (clip.kind) {
        case ClipKind::text: {
            const QString ref = titleID.value_or(QStringLiteral("rTitle"));
            const QString styleID = QStringLiteral("ts_") + json::uuidString(clip.id).left(8);
            const QString text = xmlEscape(clip.text.string);
            const QString font = xmlEscape(clip.text.fontName.isEmpty() ? QStringLiteral("Helvetica") : clip.text.fontName);
            const QString boldAttr = clip.text.bold ? QStringLiteral(" bold=\"1\"") : QString();
            QString out = indent + QStringLiteral("<title ref=\"%1\"%2 offset=\"%3\" name=\"%4\" duration=\"%5\" start=\"0s\"%6>\n")
                                       .arg(ref, laneAttr, offset.fcpxml(), xmlEscape(clip.text.string), duration.fcpxml(), enabledAttr);
            out += indent + QStringLiteral("    <text>\n");
            out += indent + QStringLiteral("        <text-style ref=\"%1\">%2</text-style>\n").arg(styleID, text);
            out += indent + QStringLiteral("    </text>\n");
            out += indent + QStringLiteral("    <text-style-def id=\"%1\">\n").arg(styleID);
            out += indent + QStringLiteral("        <text-style font=\"%1\" fontSize=\"%2\" fontColor=\"%3\"%4 alignment=\"center\"/>\n")
                                .arg(font, fmt(clip.text.size), rgba(clip.text.color), boldAttr);
            out += indent + QStringLiteral("    </text-style-def>\n");
            out += inner + nestedXML;
            out += indent + QStringLiteral("</title>\n");
            return out;
        }
        case ClipKind::solid: {
            const QString ref = solidID.value_or(QStringLiteral("rSolid"));
            QString out = indent + QStringLiteral("<video ref=\"%1\"%2 offset=\"%3\" name=\"Solid\" duration=\"%4\" start=\"0s\"%5>\n")
                                       .arg(ref, laneAttr, offset.fcpxml(), duration.fcpxml(), enabledAttr);
            out += indent + QStringLiteral("    <param name=\"Color\" key=\"9999/999166631/999166633/5/999166635\" value=\"%1\"/>\n").arg(rgba(clip.color));
            out += inner + nestedXML;
            out += indent + QStringLiteral("</video>\n");
            return out;
        }
        case ClipKind::image: {
            const MediaAsset* asset = clip.assetID ? project.asset(clip.assetID) : nullptr;
            if (!asset || !assetResourceID.count(asset->id)) return gap;
            const QString head = indent + QStringLiteral("<video ref=\"%1\"%2 offset=\"%3\" name=\"%4\" duration=\"%5\" start=\"0s\"%6")
                                              .arg(assetResourceID[asset->id], laneAttr, offset.fcpxml(), xmlEscape(asset->name), duration.fcpxml(), enabledAttr);
            if (inner.isEmpty() && nestedXML.isEmpty()) return head + QStringLiteral("/>\n");
            return head + QStringLiteral(">\n") + inner + nestedXML + indent + QStringLiteral("</video>\n");
        }
        case ClipKind::video: {
            const MediaAsset* asset = clip.assetID ? project.asset(clip.assetID) : nullptr;
            if (!asset || !assetResourceID.count(asset->id)) return gap;
            const Rational srcStart = clip.isFreeze() ? Rational(0, seqFD.den) : snap(clip.sourceStart);
            // Linked audio bundled with the video: `<asset-clip>` with the audio clip's gain. Otherwise (audio
            // detached, deleted or shifted), `<video>`, so FCP and Resolve don't play unlinked audio.
            QString tag;
            if (auto it = linkedAudioByVideo.find(clip.id); it != linkedAudioByVideo.end()) {
                tag = QStringLiteral("asset-clip");
                auto tt = audioTrackByID.find(it->second.trackID);
                const Track* track = tt == audioTrackByID.end() ? nullptr : tt->second;
                const bool audible = !track || project.isAudible(*track);
                appendVolume(it->second.gainDB + (track ? track->gainDB : 0), !audible);
            } else if (!asset->hasAudio) {
                tag = QStringLiteral("asset-clip");
            } else {
                tag = QStringLiteral("video");
            }
            const QString formatAttr = assetFormatID.count(asset->id) ? QStringLiteral(" format=\"%1\"").arg(assetFormatID[asset->id]) : QString();
            const QString head = indent + QStringLiteral("<%1 ref=\"%2\"%3 offset=\"%4\" name=\"%5\" duration=\"%6\" start=\"%7\"%8%9")
                                              .arg(tag, assetResourceID[asset->id], laneAttr, offset.fcpxml(), xmlEscape(asset->name), duration.fcpxml(),
                                                   srcStart.fcpxml(), formatAttr, enabledAttr);
            if (inner.isEmpty() && nestedXML.isEmpty()) return head + QStringLiteral("/>\n");
            return head + QStringLiteral(">\n") + inner + nestedXML + indent + QStringLiteral("</%1>\n").arg(tag);
        }
        case ClipKind::audio: {
            const MediaAsset* asset = clip.assetID ? project.asset(clip.assetID) : nullptr;
            if (!asset || !assetResourceID.count(asset->id)) return QString();
            const Rational srcStart = snap(clip.sourceStart);
            auto tt = audioTrackByID.find(clip.trackID);
            const Track* track = tt == audioTrackByID.end() ? nullptr : tt->second;
            const bool audible = !track || project.isAudible(*track);
            appendVolume(clip.gainDB + (track ? track->gainDB : 0), !audible);
            // `<audio>` when the sound comes from a video file, so it doesn't show picture on an audio lane.
            const QString tag = asset->kind == MediaKind::audio ? QStringLiteral("asset-clip") : QStringLiteral("audio");
            const QString head = indent + QStringLiteral("<%1 ref=\"%2\"%3 offset=\"%4\" name=\"%5\" duration=\"%6\" start=\"%7\" role=\"dialogue\"%8")
                                              .arg(tag, assetResourceID[asset->id], laneAttr, offset.fcpxml(), xmlEscape(asset->name), duration.fcpxml(),
                                                   srcStart.fcpxml(), enabledAttr);
            if (inner.isEmpty() && nestedXML.isEmpty()) return head + QStringLiteral("/>\n");
            return head + QStringLiteral(">\n") + inner + nestedXML + indent + QStringLiteral("</%1>\n").arg(tag);
        }
        }
        return QString();
    };

    QString xml = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    xml += QStringLiteral("<!DOCTYPE fcpxml>\n");
    xml += QStringLiteral("<fcpxml version=\"1.10\">\n");
    xml += QStringLiteral("    <resources>\n");
    const QString colorSpace = project.isHDR() ? QStringLiteral("9-18-9 (Rec. 2020 HLG)") : QStringLiteral("1-1-1 (Rec. 709)");
    xml += QStringLiteral("        <format id=\"r1\" name=\"FFVideoFormat%1p%2\" frameDuration=\"%3\" width=\"%4\" height=\"%5\" colorSpace=\"%6\"/>\n")
               .arg(project.height).arg(fmtFPS(project.fps), seqFD.fcpxml()).arg(project.width).arg(project.height).arg(colorSpace);
    // Formats of assets that differ from the sequence's.
    for (const MediaAsset* asset : usedAssets) {
        auto it = assetFormatID.find(asset->id);
        if (it == assetFormatID.end() || it->second == QLatin1String("r1")) continue;
        const Rational fd = Rational::frameDuration(asset->fps > 0 ? asset->fps : project.fps);
        xml += QStringLiteral("        <format id=\"%1\" frameDuration=\"%2\" width=\"%3\" height=\"%4\"/>\n")
                   .arg(it->second, fd.fcpxml()).arg(std::max(2, asset->width)).arg(std::max(2, asset->height));
    }
    // Media.
    for (const MediaAsset* asset : usedAssets) {
        auto rid = assetResourceID.find(asset->id);
        if (rid == assetResourceID.end()) continue;
        const QString src = xmlEscape(QUrl::fromLocalFile(QFileInfo(asset->path).absoluteFilePath()).toString(QUrl::FullyEncoded));
        const Rational dur = asset->kind == MediaKind::image ? Rational(0, seqFD.den) : snap(std::max(asset->duration, seqFD.seconds()));
        const bool hasVideo = asset->kind == MediaKind::video || asset->kind == MediaKind::image;
        const bool hasAudio = asset->kind == MediaKind::audio || asset->hasAudio;
        QString attrs = QStringLiteral("id=\"%1\" name=\"%2\" start=\"0s\" duration=\"%3\"").arg(rid->second, xmlEscape(asset->name), dur.fcpxml());
        if (hasVideo) {
            attrs += QStringLiteral(" hasVideo=\"1\"");
            if (auto f = assetFormatID.find(asset->id); f != assetFormatID.end()) attrs += QStringLiteral(" format=\"%1\"").arg(f->second);
        }
        if (hasAudio) attrs += QStringLiteral(" hasAudio=\"1\" audioSources=\"1\" audioChannels=\"2\" audioRate=\"48000\"");
        xml += QStringLiteral("        <asset %1>\n").arg(attrs);
        xml += QStringLiteral("            <media-rep kind=\"original-media\" src=\"%1\"/>\n").arg(src);
        xml += QStringLiteral("        </asset>\n");
    }
    // Final Cut's own effects for transitions, titles and solids.
    if (dissolveID) xml += QStringLiteral("        <effect id=\"%1\" name=\"Cross Dissolve\" uid=\"FxPlug:4731E73A-8DAC-4113-9A30-AE85B1761265\"/>\n").arg(*dissolveID);
    if (titleID) xml += QStringLiteral("        <effect id=\"%1\" name=\"Basic Title\" uid=\".../Titles.localized/Bumper:Opener.localized/Basic Title.localized/Basic Title.moti\"/>\n").arg(*titleID);
    if (solidID) xml += QStringLiteral("        <effect id=\"%1\" name=\"Custom\" uid=\".../Generators.localized/Solids.localized/Custom.localized/Custom.motn\"/>\n").arg(*solidID);
    xml += QStringLiteral("    </resources>\n");
    xml += QStringLiteral("    <library>\n");
    xml += QStringLiteral("        <event name=\"%1\">\n").arg(xmlEscape(seqName));
    xml += QStringLiteral("            <project name=\"%1\">\n").arg(xmlEscape(seqName));
    xml += QStringLiteral("                <sequence format=\"r1\" duration=\"%1\" tcStart=\"0s\" tcFormat=\"NDF\" audioLayout=\"stereo\" audioRate=\"48k\">\n").arg(seqDuration.fcpxml());
    xml += QStringLiteral("                    <spine>\n");

    for (const auto& seg : segments) {
        // A transition before this clip.
        if (seg.transitionIn && dissolveID) {
            const Rational tDur = rmax(seqFD, snap(seg.transitionIn->duration));
            const Rational half(tDur.num / 2, tDur.den);
            const Rational tOff = rmax(Rational(0, seqFD.den), seg.offset - half);
            xml += QStringLiteral("                        <transition name=\"Cross Dissolve\" offset=\"%1\" duration=\"%2\">\n").arg(tOff.fcpxml(), tDur.fcpxml());
            xml += QStringLiteral("                            <filter-video ref=\"%1\" name=\"Cross Dissolve\"/>\n").arg(*dissolveID);
            xml += QStringLiteral("                        </transition>\n");
        }
        // Connected clips and markers, anchored to this segment's local start.
        const Rational segLocalStart = seg.clip && seg.clip->kind == ClipKind::video && !seg.clip->isFreeze() ? snap(seg.clip->sourceStart) : Rational(0, seqFD.den);
        QString nested;
        for (const auto& child : seg.children) {
            const Rational relOffset = segLocalStart + (snap(child.clip.start) - seg.offset);
            const Rational childDur = rmax(seqFD, snap(child.clip.duration));
            nested += emitClip(child.clip, relOffset, childDur, child.lane, QString(), QStringLiteral("                            "));
        }
        for (const auto& marker : seg.markers) {
            const Rational mStart = segLocalStart + (snap(marker.time) - seg.offset);
            const QString label = marker.name.isEmpty() ? QStringLiteral("Marker") : marker.name;
            nested += QStringLiteral("                            <marker start=\"%1\" duration=\"%2\" value=\"%3\"/>\n").arg(mStart.fcpxml(), seqFD.fcpxml(), xmlEscape(label));
        }
        if (seg.clip) {
            xml += emitClip(*seg.clip, seg.offset, seg.duration, std::nullopt, nested, QStringLiteral("                        "));
        } else if (nested.isEmpty()) {
            xml += QStringLiteral("                        <gap name=\"Gap\" offset=\"%1\" duration=\"%2\" start=\"0s\"/>\n").arg(seg.offset.fcpxml(), seg.duration.fcpxml());
        } else {
            xml += QStringLiteral("                        <gap name=\"Gap\" offset=\"%1\" duration=\"%2\" start=\"0s\">\n").arg(seg.offset.fcpxml(), seg.duration.fcpxml());
            xml += nested;
            xml += QStringLiteral("                        </gap>\n");
        }
    }
    xml += QStringLiteral("                    </spine>\n");
    xml += QStringLiteral("                </sequence>\n");
    xml += QStringLiteral("            </project>\n");
    xml += QStringLiteral("        </event>\n");
    xml += QStringLiteral("    </library>\n");
    xml += QStringLiteral("</fcpxml>\n");
    return xml;
}

bool exportTo(const Project& project, const QString& title, const QString& path, QString* error) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) { if (error) *error = f.errorString(); return false; }
    f.write(generate(project, title).toUtf8());
    if (!f.commit()) { if (error) *error = f.errorString(); return false; }
    return true;
}

} // namespace er::FCPXMLExporter
