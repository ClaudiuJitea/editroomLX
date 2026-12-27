#include "MagicEdit.h"
#include <cmath>

namespace er {

MagicEdit MagicEdit::place(std::vector<Clip> clips, std::optional<Uuid> asset) {
    MagicEdit e;
    e.kind = Kind::place;
    e.clips = std::move(clips);
    e.asset = asset;
    return e;
}

MagicEdit MagicEdit::change(std::optional<Uuid> clip, QString label, std::function<void(Project&)> body) {
    MagicEdit e;
    e.kind = Kind::change;
    e.clip = clip;
    e.label = std::move(label);
    e.body = std::move(body);
    return e;
}

std::vector<Uuid> MagicEdit::clipIDs() const {
    switch (kind) {
    case Kind::place: { std::vector<Uuid> out; for (const auto& c : clips) out.push_back(c.id); return out; }
    case Kind::trimHead: case Kind::trimTail: case Kind::move: case Kind::blade: case Kind::remove: return ids;
    default: return clip ? std::vector<Uuid>{*clip} : std::vector<Uuid>{};
    }
}

QString MagicEdit::tagLabel(double p) const {
    switch (kind) {
    case Kind::place:
        if (!clips.empty() && clips.front().kind == ClipKind::audio) return QStringLiteral("Music");
        if (!clips.empty() && clips.front().kind == ClipKind::text) return QStringLiteral("Title");
        return QStringLiteral("Place");
    case Kind::trimHead: case Kind::trimTail: return QStringLiteral("Trim");
    case Kind::move: return QStringLiteral("Move");
    case Kind::blade: return QStringLiteral("✂ Cut");
    case Kind::remove: return QStringLiteral("Delete");
    case Kind::change: return label;
    case Kind::type: {
        const int n = int(std::floor(text.size() * std::clamp(p, 0.0, 1.0)));
        return text.left(n) + (n < text.size() ? QStringLiteral("|") : QString());
    }
    case Kind::gain: return QString::asprintf("%.0f dB", to).replace(u'-', QChar(0x2212));
    case Kind::fadeIn: return QStringLiteral("Fade in");
    case Kind::fadeOut: return QStringLiteral("Fade out");
    case Kind::look: return text;
    case Kind::grade: return key == MagicGradeKey::exposure ? QStringLiteral("Exposure") : key == MagicGradeKey::contrast ? QStringLiteral("Contrast") : QStringLiteral("Saturation");
    case Kind::transition: return transitionKindLabel(transition.kind);
    }
    return {};
}

double MagicEdit::performTime() const {
    switch (kind) {
    case Kind::place: return 0.5;
    case Kind::trimHead: case Kind::trimTail: return 0.28;
    case Kind::move: return 0.42;
    case Kind::blade: return 0.16;
    case Kind::remove: return 0.14;
    case Kind::change: return 0.16;
    case Kind::type: return 0.12 + text.size() * 0.045;
    case Kind::gain: return 0.24;
    case Kind::fadeIn: case Kind::fadeOut: return 0.22;
    case Kind::look: return 0.1;
    case Kind::grade: return 0.2;
    case Kind::transition: return 0.46;
    }
    return 0.16;
}

void MagicEdit::apply(Project& project, double progress) const {
    const double e = easeInOut(std::clamp(progress, 0.0, 1.0));
    const bool end = progress >= 1;
    auto each = [&](const std::vector<Uuid>& list, const std::function<void(Clip&)>& f) {
        for (const auto& id : list) if (auto i = project.index(id)) f(project.clips[*i]);
    };
    auto idSet = [](const std::vector<Uuid>& v) { return IdSet(v.begin(), v.end()); };
    switch (kind) {
    case Kind::place: {
        if (!end) return;
        project.clips.insert(project.clips.end(), clips.begin(), clips.end());
        // Dropped on something: it overwrites it, as on the timeline.
        IdSet placed;
        for (const auto& c : clips) placed.insert(c.id);
        project.resolveOverlaps(placed);
        break;
    }
    case Kind::trimHead: {
        const double t = project.snapFrame(from + (to - from) * e);
        each(ids, [&](Clip& c) { c.trimHead(t); });
        if (end) project.resolveOverlaps(idSet(ids));
        break;
    }
    case Kind::trimTail: {
        const double t = project.snapFrame(from + (to - from) * e);
        each(ids, [&](Clip& c) { c.trimTail(t); });
        if (end) project.resolveOverlaps(idSet(ids));
        break;
    }
    case Kind::move: {
        const double delta = project.snapFrame(from + (to - from) * e) - from;
        each(ids, [&](Clip& c) {
            c.start += delta;
            if (e >= 0.5) if (auto it = tracks.find(c.id); it != tracks.end()) c.trackID = it->second;
        });
        if (end) project.resolveOverlaps(idSet(ids));
        break;
    }
    case Kind::blade:
        if (!end) return;
        for (const auto& id : ids) {
            auto i = project.index(id);
            auto piece = pieces.find(id);
            if (!i || piece == pieces.end()) continue;
            Clip right = project.clips[*i];
            if (!(at > right.start && at < right.end())) continue;
            right.id = piece->second;
            right.linkID = project.clips[*i].linkID ? link : std::nullopt;
            right.fadeIn = 0;
            right.transitionIn.reset();
            right.trimHead(at);
            project.clips[*i].fadeOut = 0;
            project.clips[*i].trimTail(at);
            project.clips.push_back(right);
        }
        break;
    case Kind::remove: if (end) project.remove(idSet(ids), ripple); break;
    case Kind::change: if (end && body) body(project); break;
    case Kind::type:
        if (clip) {
            const int n = int(std::floor(text.size() * std::clamp(progress, 0.0, 1.0)));
            each({*clip}, [&](Clip& c) { c.text.string = text.left(n); });
        }
        break;
    case Kind::gain: if (clip) each({*clip}, [&](Clip& c) { c.gainDB = std::round((from + (to - from) * e) * 10) / 10; }); break;
    case Kind::fadeIn: if (clip) each({*clip}, [&](Clip& c) { c.fadeIn = to * e; c.clampFades(); }); break;
    case Kind::fadeOut: if (clip) each({*clip}, [&](Clip& c) { c.fadeOut = to * e; c.clampFades(); }); break;
    case Kind::look:
        // Grades change at the end of a drag: each new value grades the clip's pictures again. As in the Inspector,
        // a .cube is taken to be made for Log footage.
        if (end && clip) each({*clip}, [&](Clip& c) {
            ColorGrade g = c.grade.value_or(ColorGrade());
            g.look = text;
            g.lookIsLog = g.hasCubeLook() ? std::optional<bool>(true) : std::nullopt;
            c.grade = g;
        });
        break;
    case Kind::grade:
        if (end && clip) each({*clip}, [&](Clip& c) {
            ColorGrade g = c.grade.value_or(ColorGrade());
            if (key == MagicGradeKey::exposure) g.exposure = to;
            else if (key == MagicGradeKey::contrast) g.contrast = to;
            else g.saturation = to;
            c.grade = g;
        });
        break;
    case Kind::transition: if (progress >= 0.85 && clip) each({*clip}, [&](Clip& c) { c.transitionIn = transition; }); break;
    }
}

} // namespace er
