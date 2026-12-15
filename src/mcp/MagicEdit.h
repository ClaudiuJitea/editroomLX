// MagicEdit (MagicPlan.swift): one edit an agent or Local Magic makes, applied to a project exactly as
// the Mac applies it at the end of its cursor animation (`apply(_, 1)`).
#pragma once
#include "model/Project.h"
#include <cmath>
#include <functional>
#include <variant>

namespace er {

enum class MagicGradeKey { exposure, contrast, saturation };

struct MagicEdit {
    enum class Kind { place, trimHead, trimTail, move, blade, remove, change, type, gain, fadeIn, fadeOut, look, grade, transition };
    Kind kind = Kind::change;
    std::vector<Clip> clips;               // place
    std::optional<Uuid> asset;             // place
    std::vector<Uuid> ids;                 // trim/move/blade/remove
    double from = 0, to = 0;               // trim/move/gain
    std::map<Uuid, Uuid> tracks;           // move
    double at = 0;                         // blade
    std::map<Uuid, Uuid> pieces;           // blade
    std::optional<Uuid> link;              // blade
    bool ripple = false;                   // remove
    std::optional<Uuid> clip;              // change/type/gain/fade/look/grade/transition
    QString label;                         // change
    std::function<void(Project&)> body;    // change
    QString text;                          // type, look name
    MagicGradeKey key = MagicGradeKey::exposure;
    Transition transition;

    static MagicEdit place(std::vector<Clip> clips, std::optional<Uuid> asset);
    static MagicEdit change(std::optional<Uuid> clip, QString label, std::function<void(Project&)> body);
    void apply(Project& p) const { apply(p, 1); }
    /// Applies the edit `progress` of the way through (MagicEdit.apply(_, p)): a trim's edge, a move, a level or a
    /// fade follows the drag, a title is typed a letter at a time, and the rest happens at the end (a transition at
    /// 85%, as its menu item is clicked).
    void apply(Project& p, double progress) const;
    /// What the cursor's tag says while it does this, `progress` of the way through ("Trim", "−6 dB", "Hel|").
    QString tagLabel(double progress = 1) const;
    /// How long the drag or click itself takes, in seconds.
    double performTime() const;
    /// Every clip it works on (MagicEdit.clipIDs).
    std::vector<Uuid> clipIDs() const;
    /// MagicEase.inOut: slow out, slow in.
    static double easeInOut(double x) { return x < 0.5 ? 4 * x * x * x : 1 - std::pow(-2 * x + 2, 3) / 2; }
    /// A grade's value for a key (MagicGradeKey.value): none is 0.
    static double gradeValue(const std::optional<ColorGrade>& g, MagicGradeKey key) {
        if (!g) return 0;
        return key == MagicGradeKey::exposure ? g->exposure : key == MagicGradeKey::contrast ? g->contrast : g->saturation;
    }
};

} // namespace er
