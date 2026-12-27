#include "Workspace.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QUuid>
#include <algorithm>
#include <filesystem>

namespace er {

std::function<bool()>& Workspace::lockedCheck() {
    static std::function<bool()> f;
    return f;
}

Workspace::Workspace(bool persists, QObject* parent) : QObject(parent), persists_(persists) {
    QStringList saved;
    if (persists_) saved = QSettings().value(QLatin1String(tabsKey)).toStringList();
    if (saved.isEmpty()) saved = {QString()};
    for (const QString& s : saved) tabs_.push_back(Tab{s, true, nullptr});
    const QString front = persists_ ? QSettings().value(QLatin1String(activeKey)).toString() : QString();
    active_ = std::max(0, int(saved.indexOf(front)));
}

Workspace::~Workspace() {
    // Editors go in reverse, the one in front last (its views went with the window).
    while (!tabs_.empty()) tabs_.pop_back();
}

Controller& Workspace::ensure(int i) {
    Tab& t = tabs_[size_t(i)];
    if (t.c) return *t.c;
    t.c = std::make_unique<Controller>();
    Controller& c = *t.c;
    c.model().setSlot(t.slot);
    c.model().testLaunch = !persists_;
    if (setUp) setUp(c);
    watch(c);
    // What it had open last time is reopened when it's first shown.
    if (t.atLaunch && persists_) c.model().restoreLastSession();
    if (persists_) c.model().startAutosaveTimer();
    if (i != active_) c.suspend();
    return c;
}

void Workspace::watch(Controller& c) {
    // Its name and dot are on its tab.
    connect(&c.model(), &EditorModel::changed, this, &Workspace::tabsChanged);
}

Controller& Workspace::active() { return ensure(active_); }

QString Workspace::title(int i) const {
    if (Controller* c = loaded(i)) return c->model().title();
    const auto last = EditorModel::savedSession(slot(i));
    if (last && *last != QLatin1String("untitled")) return QFileInfo(*last).completeBaseName();
    return QStringLiteral("Untitled");
}

bool Workspace::showsUnsaved(int i) const {
    if (Controller* c = loaded(i)) return c->model().isDirty();
    const auto last = EditorModel::savedSession(slot(i));
    if (!last) return false;
    return *last == QLatin1String("untitled") || EditorModel::savedRecoveryFor(slot(i)) == *last;
}

QString Workspace::openPath(int i) const {
    if (Controller* c = loaded(i)) return c->model().openPath();
    const auto last = EditorModel::savedSession(slot(i));
    if (last && *last != QLatin1String("untitled")) return QFileInfo(*last).absoluteFilePath();
    return {};
}

bool Workspace::isBlank(int i) const {
    if (Controller* c = loaded(i)) return c->model().isBlank();
    return !EditorModel::savedSession(slot(i));
}

void Workspace::remember() const {
    if (!persists_) return;
    QStringList saved;
    for (const auto& t : tabs_) saved << t.slot;
    QSettings s;
    s.setValue(QLatin1String(tabsKey), saved);
    s.setValue(QLatin1String(activeKey), tabs_[size_t(active_)].slot);
}

void Workspace::select(int i) {
    if (i < 0 || i >= count() || i == active_ || locked()) return;
    emit aboutToSwitch();
    Controller* last = loaded(active_);
    if (last) last->suspend();
    active_ = i;
    Controller& c = ensure(i);
    c.resume();
    if (last) c.model().takeTimelineSize(last->model());
    remember();
    emit activeChanged(&c);
    emit tabsChanged();
}

void Workspace::step(int by) {
    if (count() < 2) return;
    select((active_ + by + count()) % count());
}

void Workspace::moveTab(int from, int to) {
    if (!canReorderTabs() || from < 0 || to < 0 || from >= count() || to >= count() || from == to) return;
    const QString front = slot(active_);
    const auto b = tabs_.begin();
    if (from < to) std::rotate(b + from, b + from + 1, b + to + 1);
    else std::rotate(b + to, b + from, b + from + 1);
    for (int i = 0; i < count(); ++i) if (slot(i) == front) active_ = i;
    remember();
    emit tabsChanged();
}

void Workspace::newTab() {
    if (locked()) return;
    const QString s = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8).toUpper();
    const int at = active_ + 1;
    tabs_.insert(tabs_.begin() + at, Tab{s, false, nullptr});
    // The tab in front moved along if the new one went before it (it never does: it goes just after it).
    select(at);
}

void Workspace::open(const QString& path) {
    const QString abs = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    for (int i = 0; i < count(); ++i) if (openPath(i) == abs) { select(i); return; }
    if (!QFileInfo::exists(abs)) {
        active().showError(QStringLiteral("“%1” can't be found. It may have been moved or deleted.").arg(QFileInfo(path).fileName()));
        return;
    }
    if (locked()) return;
    if (!isBlank(active_)) newTab();
    active().model().open(abs);
}

QString Workspace::busy() {
    if (locked()) return QStringLiteral("EditroomLX is in the middle of an edit. Try again once it's done.");
    if (QApplication::activeModalWidget()) return QStringLiteral("A dialog is open in EditroomLX. Ask the person to close it, then try again.");
    return {};
}

Controller* Workspace::emptyTab() {
    if (!isBlank(active_) || active().importCount() > 0) newTab();
    return isBlank(active_) ? &active() : nullptr;
}

int Workspace::tabHolding(const QString& path) const {
    for (int i = 0; i < count(); ++i) {
        const QString open = openPath(i);
        if (!open.isEmpty() && sameFile(open, path)) return i;
    }
    return -1;
}

bool Workspace::sameFile(const QString& a, const QString& b) {
    if (QDir::cleanPath(QFileInfo(a).absoluteFilePath()) == QDir::cleanPath(QFileInfo(b).absoluteFilePath())) return true;
    // The same file by another path (a link to it, say).
    std::error_code e;
    return std::filesystem::equivalent(QFile::encodeName(a).toStdString(), QFile::encodeName(b).toStdString(), e) && !e;
}

void Workspace::openFromOutside(const QStringList& files, bool atLaunch) {
    QStringList media;
    for (const QString& f : files) {
        if (EditorModel::isProjectFile(f)) open(f);
        else media << f;
    }
    if (media.isEmpty()) return;
    if (atLaunch && !isBlank(active_)) newTab();
    active().importFiles(media);
}

void Workspace::close(int i) {
    if (i < 0 || i >= count()) return;
    if (count() == 1) {
        if (locked()) return;
        active().model().closeProject();
        emit tabsChanged();
        return;
    }
    if (locked() && i == active_) return;
    // Unsaved work in it is put in front before asking about it.
    Controller& c = ensure(i);
    if (c.model().isDirty()) select(i);
    if (!c.model().confirmDiscard()) return;
    const bool wasActive = i == active_;
    if (wasActive) emit aboutToSwitch();
    c.suspend();
    c.model().forgetSlot();
    // Kept until the next tab has taken its timeline's size.
    std::unique_ptr<Controller> gone = std::move(tabs_[size_t(i)].c);
    tabs_.erase(tabs_.begin() + i);
    if (wasActive) {
        active_ = std::min(i, count() - 1);
        Controller& next = ensure(active_);
        next.resume();
        next.model().takeTimelineSize(gone->model());
        remember();
        emit activeChanged(&next);
    } else {
        if (i < active_) --active_;
        remember();
    }
    Controller::letGo(std::move(gone));
    emit tabsChanged();
}

void Workspace::closeOthers(int keep) {
    if (keep < 0 || keep >= count()) return;
    const QString kept = slot(keep);
    for (int i = count() - 1; i >= 0; --i) if (slot(i) != kept) close(i);
}

bool Workspace::canClose() { return count() > 1 || !isBlank(active_); }

bool Workspace::confirmQuit() {
    std::vector<int> order{active_};
    for (int i = 0; i < count(); ++i) if (i != active_) order.push_back(i);
    for (int i : order) {
        Controller* c = loaded(i);
        if (!c) continue;
        if (!EditorModel::autosaves() && c->model().isDirty()) select(i);
        if (!c->model().confirmDiscard(true)) return false;
    }
    return true;
}

void Workspace::autosaveAll() {
    for (auto& t : tabs_) if (t.c) t.c->model().autosaveNow();
}

} // namespace er
