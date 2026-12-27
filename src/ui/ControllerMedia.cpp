// The Media panel's file work (EditorModel.swift: importFiles, linkFolder, syncFolders, reloadMedia, locate,
// relink, relinkFolder). LX can't resolve macOS bookmarks, so folders and files renamed or moved on their
// drive aren't followed on their own: Locate… finds them (see docs/PARITY.md).
#include "Controller.h"
#include "model/MediaFolders.h"
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

namespace er {

/// Starts following a folder brought in whole. Returns the new linked folder, or none when it's already inside
/// one (`nested`). Linked folders inside it become part of it.
std::pair<std::optional<MediaFolder>, bool> Controller::linkFolder(const QString& path) {
    EditorModel& m = *model_;
    std::optional<MediaFolder> made;
    bool nested = false;
    m.changeLibrary([&](Project& p) {
        // Everything left out of it comes back: it was brought in again on purpose.
        if (p.hiddenMedia) {
            std::erase_if(*p.hiddenMedia, [&](const QString& h) { return MediaFolders::contains(path, h) || MediaFolders::contains(h, path); });
            if (p.hiddenMedia->empty()) p.hiddenMedia.reset();
        }
        if (p.linkedFolder(path)) { nested = true; return; }
        MediaFolder f;
        f.path = path;
        std::vector<MediaFolder> list;
        for (const auto& o : p.folders.value_or(std::vector<MediaFolder>{})) if (!MediaFolders::contains(path, o.path)) list.push_back(o);
        list.push_back(f);
        p.folders = list;
        made = f;
    });
    return {made, nested};
}

void Controller::importFiles(const QStringList& paths, bool offer, std::function<void(std::vector<MediaAsset>)> then) {
    if (paths.isEmpty()) return;
    ++importCount_;
    emit importChanged();
    std::vector<MediaFolder> linked;
    std::optional<QString> opened;
    QStringList folders, files;
    for (const QString& raw : paths) {
        const QString path = QFileInfo(raw).absoluteFilePath();
        if (MediaFolders::isFolder(path)) {
            auto [folder, nested] = linkFolder(path);
            if (folder) { linked.push_back(*folder); importingFolders_.insert(folder->id); }
            if (nested) opened = path;
            folders << path;
        } else {
            // Brought in by hand: no longer left out of its folder.
            model_->changeLibrary([&](Project& p) {
                if (!p.hiddenMedia) return;
                std::erase_if(*p.hiddenMedia, [&](const QString& h) { return MediaFolders::contains(h, path); });
                if (p.hiddenMedia->empty()) p.hiddenMedia.reset();
            });
            files << path;
        }
    }
    (void)QtConcurrent::run([this, folders, files, linked, opened, offer, then] {
        QStringList all = files;
        for (const QString& f : folders) all += MediaFolders::mediaFiles(f);
        QMetaObject::invokeMethod(this, [this, all, linked, opened, offer, then] {
            // Files left out of a linked folder stay out when it's looked at again.
            QStringList todo;
            for (const QString& p : all) if (!model_->project().isHidden(p)) todo << p;
            importCount_ += int(todo.size()) - 1;
            emit importChanged();
            struct Run {
                std::vector<std::optional<MediaAsset>> made;
                QStringList failed;
                int left = 0;
            };
            auto run = std::make_shared<Run>();
            run->made.resize(size_t(todo.size()));
            run->left = int(todo.size());
            auto finish = [this, run, linked, opened, offer, then] {
                for (const auto& f : linked) importingFolders_.erase(f.id);
                model_->changeLibrary([this](Project& p) { p.pruneFolders(importingFolders_); });
                for (const auto& f : linked) {
                    bool kept = false;
                    for (const auto& o : model_->project().folders.value_or(std::vector<MediaFolder>{})) if (o.id == f.id) kept = true;
                    if (!kept) importError_ = QStringLiteral("There's no media in “%1”.").arg(f.name());
                }
                if (!run->failed.isEmpty()) {
                    QStringList shown = run->failed.mid(0, 8);
                    importError_ = QStringLiteral("Couldn't import ") + shown.join(QStringLiteral(", "))
                        + (run->failed.size() > 8 ? QStringLiteral(" and %1 more").arg(run->failed.size() - 8) : QString()) + u'.';
                }
                std::vector<MediaAsset> imported;
                for (const auto& a : run->made) if (a) imported.push_back(*a);
                // Brought in by hand (not by an agent, or found in a linked folder): shown where it sits in Media,
                // picked and scrolled to, so it's clear what came in.
                if (offer) showImported(imported, linked, opened);
                emit importChanged();
                if (then) then(imported);
            };
            if (todo.isEmpty()) { finish(); return; }
            // Already in the library: if it went missing (or its file was replaced) and the file is there now, it's
            // opened again.
            IdSet returned;
            for (const QString& path : todo)
                for (const auto& a : model_->project().assets) if (a.path == path) returned.insert(a.id);
            if (!returned.empty()) reopenReturned(returned);
            for (int i = 0; i < todo.size(); ++i) {
                const QString path = todo[i];
                bool known = false;
                for (const auto& a : model_->project().assets) {
                    if (a.path != path) continue;
                    run->made[size_t(i)] = a;
                    known = true;
                }
                if (known || pendingImports_.count(path)) {
                    --importCount_;
                    if (--run->left == 0) finish();
                    continue;
                }
                pendingImports_.insert(path);
                (void)QtConcurrent::run([this, path, i, run, offer, finish] {
                    auto asset = media_.importFile(path);
                    QMetaObject::invokeMethod(this, [this, asset, path, i, run, offer, finish] {
                        pendingImports_.erase(path);
                        --importCount_;
                        if (asset) {
                            model_->changeLibrary([&](Project& p) { p.assets.push_back(*asset); });
                            run->made[size_t(i)] = *asset;
                            if (offer) offerMatch(*asset);
                        } else {
                            // Not tried again when its folder is next looked at.
                            unreadable_.insert(path);
                            run->failed << QFileInfo(path).fileName();
                        }
                        emit importChanged();
                        if (--run->left == 0) finish();
                    }, Qt::QueuedConnection);
                });
            }
        }, Qt::QueuedConnection);
    });
}

void Controller::adoptReplacements(std::function<void()> then) {
    const Project& p = model_->project();
    std::set<QString> used, taken;
    for (const auto& a : p.assets) used.insert(QFileInfo(a.path).absoluteFilePath());
    std::vector<std::pair<MediaAsset, QString>> todo;
    for (const auto& old : p.assets) {
        if (QFileInfo::exists(old.path)) continue;
        const QFileInfo gone(old.path);
        const QDir dir = gone.absoluteDir();
        if (!dir.exists()) continue;
        const QString stem = gone.completeBaseName().toLower(), ext = gone.suffix().toLower();
        QStringList matches;
        for (const QFileInfo& f : dir.entryInfoList(QDir::Files)) {
            const QString path = f.absoluteFilePath();
            if (f.completeBaseName().toLower() == stem && f.suffix().toLower() != ext && MediaFolders::isMedia(path) && !used.count(path) && !taken.count(path))
                matches << path;
        }
        if (matches.size() != 1) continue;
        taken.insert(matches.first());
        todo.emplace_back(old, matches.first());
    }
    if (todo.empty()) { if (then) then(); return; }
    (void)QtConcurrent::run([this, todo, then] {
        std::vector<MediaAsset> fresh;
        for (const auto& [old, path] : todo)
            if (auto f = media_.importFile(path, &old)) { f->relativePath.reset(); fresh.push_back(*f); }
        QMetaObject::invokeMethod(this, [this, fresh, then] {
            IdSet ids;
            for (const auto& f : fresh) {
                bool found = false;
                model_->changeLibrary([&](Project& p) {
                    for (auto& a : p.assets) if (a.id == f.id) { a = f; found = true; }
                });
                if (!found) continue;
                ids.insert(f.id);
                thumbs_->forget(f.id);
                scrubCache_.forget(f.id);
            }
            if (!ids.empty()) {
                model_->mutate([&](Project& p) { p.fitClips(ids); });
                model_->setNeedsRebuild();
            }
            if (then) then();
        }, Qt::QueuedConnection);
    });
}

void Controller::syncFolders(std::function<void()> then) {
    if (syncingFolders_ || adoptingReplacements_) { if (then) then(); return; }
    // Replaced with the same name in another format (beach.mp4 deleted, beach.mov saved beside it): the item takes
    // the new file, keeping its clips, as Locate would. Only when that one file is the obvious match.
    adoptingReplacements_ = true;
    adoptReplacements([this, then] {
        adoptingReplacements_ = false;
        syncLinkedFolders(then);
    });
}

void Controller::syncLinkedFolders(std::function<void()> then) {
    if (syncingFolders_) { if (then) then(); return; }
    std::vector<MediaFolder> folders = model_->project().folders.value_or(std::vector<MediaFolder>{});
    if (folders.empty()) { if (then) then(); return; }
    syncingFolders_ = true;
    (void)QtConcurrent::run([this, folders, then] {
        std::vector<QString> found;
        for (const auto& f : folders) if (MediaFolders::isFolder(f.path)) for (const QString& p : MediaFolders::mediaFiles(f.path)) found.push_back(p);
        QMetaObject::invokeMethod(this, [this, found, then] {
            syncingFolders_ = false;
            std::set<QString> have;
            for (const auto& a : model_->project().assets) have.insert(a.path);
            QStringList added;
            for (const QString& p : found)
                if (!have.count(p) && !model_->project().isHidden(p) && !pendingImports_.count(p) && !unreadable_.count(p)) added << p;
            if (auto open = model_->mediaFolder; open && !MediaTree(model_->project()).exists(*open)) model_->openMediaFolder(std::nullopt);
            // Deleted from a linked folder on disk (or put in the Trash) and not used on the timeline: gone from Media
            // too, as from the folder. Used ones stay, shown missing, so the edit doesn't lose a clip without a word.
            // (The folder itself has to be there: a whole linked folder gone is found again with Locate.)
            {
                const Project& p = model_->project();
                std::set<Uuid> used;
                for (const auto& c : p.clips) if (c.assetID) used.insert(*c.assetID);
                IdSet gone;
                for (const auto& a : p.assets) {
                    if (used.count(a.id) || QFileInfo::exists(a.path)) continue;
                    const MediaFolder* f = p.linkedFolder(a.path);
                    if (f && MediaFolders::isFolder(f->path)) gone.insert(a.id);
                }
                model_->dropDeletedFromDisk(gone);
            }
            if (!added.isEmpty()) importFiles(added, false, [then](std::vector<MediaAsset>) { if (then) then(); });
            else if (then) then();
        }, Qt::QueuedConnection);
    });
}

void Controller::reloadMedia(const IdSet& ids) {
    std::vector<MediaAsset> olds;
    for (const auto& a : model_->project().assets) if (ids.count(a.id) && QFileInfo::exists(a.path)) olds.push_back(a);
    if (olds.empty()) return;
    // What was made from its sound, every recording of it, goes with the old file.
    QHash<Uuid, QStringList> heard;
    for (const auto& a : olds) {
        const auto was = media_.probe(a.id);
        for (int n = 0; n < std::max(1, was ? int(was->recordings.size()) : 0); ++n) heard[a.id] << SoundPath::of(media_.readPath(a), n);
    }
    (void)QtConcurrent::run([this, olds, heard] {
        std::vector<MediaAsset> fresh;
        for (const auto& old : olds) if (auto f = media_.importFile(old.path, &old)) fresh.push_back(*f);
        QMetaObject::invokeMethod(this, [this, fresh, heard] {
            IdSet reloaded;
            bool described = false;
            for (const auto& f : fresh) {
                reloaded.insert(f.id);
                thumbs_->forget(f.id);
                scrubCache_.forget(f.id);
                for (const QString& sound : heard.value(f.id)) transcripts_.forget(sound);
                sound_->forget(f.id);
                scenes_.forget(media_.readPath(f));
                if (studyAgain) studyAgain(media_.readPath(f));
                model_->changeLibrary([&](Project& p) {
                    for (auto& a : p.assets) {
                        if (a.id != f.id) continue;
                        MediaAsset was = a;
                        a.playablePath = f.playablePath;
                        a.duration = f.duration;
                        a.width = f.width;
                        a.height = f.height;
                        a.fps = f.fps;
                        a.hasAudio = f.hasAudio;
                        if (!(was == a)) described = true;
                    }
                });
            }
            if (reloaded.empty()) return;
            sourcePreview_->clear();
            if (described) model_->mutate([&](Project& p) { p.fitClips(reloaded); });
            model_->setNeedsRebuild();
        }, Qt::QueuedConnection);
    });
}

void Controller::reopenReturned(const std::optional<IdSet>& ids) {
    IdSet back;
    for (const auto& a : model_->project().assets) {
        if (ids && !ids->count(a.id)) continue;
        const auto stamp = FileStamp::of(a.path);
        if (!stamp) continue;
        if (!media_.isOffline(a) && !(ids && !media_.changedOnDisk({a}).empty())) continue;
        // Looked for on its own (coming back to Editroom): a file that couldn't be opened isn't tried again until
        // it changes.
        if (!ids) {
            auto it = reopenTried_.find(a.id);
            if (it != reopenTried_.end() && it->second == *stamp) continue;
        }
        reopenTried_[a.id] = *stamp;
        back.insert(a.id);
    }
    if (!back.empty()) reloadMedia(back);
}

void Controller::reloadChangedMedia() {
    reopenReturned();
    if (checkingDisk_) return;
    std::vector<MediaAsset> open;
    for (const auto& a : model_->project().assets) if (!media_.looksOffline(a)) open.push_back(a);
    const auto changed = media_.changedOnDisk(open);
    if (changed.empty()) return;
    checkingDisk_ = true;
    // A file still being written (its size or date still moving) is waited on, and looked at again a little later.
    QPointer<Controller> self(this);
    QTimer::singleShot(1200, this, [self, changed] {
        if (!self) return;
        self->checkingDisk_ = false;
        IdSet settled;
        bool moving = false;
        for (const auto& a : self->model_->project().assets) {
            auto it = changed.find(a.id);
            if (it == changed.end()) continue;
            const auto now = FileStamp::of(a.path);
            if (!now) continue;
            if (*now == it->second) settled.insert(a.id); else moving = true;
        }
        if (!settled.empty()) self->reloadMedia(settled);
        if (moving) QTimer::singleShot(2000, self, [self] { if (self) self->reloadChangedMedia(); });
    });
}

void Controller::reloadFolder(const QString& folder) {
    syncFolders([this, folder] {
        IdSet ids;
        for (const auto& a : MediaTree(model_->project()).assetsUnder(folder, model_->project().assets)) ids.insert(a.id);
        reloadMedia(ids);
    });
}

bool Controller::relink(const Uuid& id, const QString& path) {
    const MediaAsset* oldp = model_->project().asset(id);
    if (!oldp) return false;
    const MediaAsset old = *oldp;
    auto fresh = media_.importFile(path, &old);
    if (!fresh) return false;
    model_->changeLibrary([&](Project& p) { for (auto& a : p.assets) if (a.id == id) a = *fresh; });
    thumbs_->forget(id);
    scrubCache_.forget(id);
    // In a linked folder that's gone: the folder is where this file is now, if it's the same place in it.
    if (const MediaFolder* root = model_->project().linkedFolder(old.path); root && !MediaFolders::isFolder(root->path)) {
        const QString inside = old.path.mid(root->path.size());
        const QString now = QFileInfo(path).absoluteFilePath();
        if (now.endsWith(inside)) {
            const QString moved = now.left(now.size() - inside.size());
            if (MediaFolders::isFolder(moved)) relinkFolder(root->path, moved);
        }
    }
    const QDir dir = QFileInfo(path).dir();
    for (const auto& other : model_->missingAssets()) {
        if (other.id == id) continue;
        const QString candidate = dir.filePath(QFileInfo(other.path).fileName());
        if (!QFileInfo::exists(candidate)) continue;
        if (auto found = media_.importFile(candidate, &other)) {
            model_->changeLibrary([&](Project& p) { for (auto& a : p.assets) if (a.id == other.id) a = *found; });
            thumbs_->forget(other.id);
            scrubCache_.forget(other.id);
        }
    }
    // Undo snapshots still hold the old paths, so they can't be kept.
    model_->changeLibrary([](Project&) {}, true);
    model_->setNeedsRebuild();
    return true;
}

void Controller::showImported(const std::vector<MediaAsset>& assets, const std::vector<MediaFolder>& folders, const std::optional<QString>& opened) {
    // Opens the folder an import landed in, picks what came in and asks the Media panel to scroll to it: a new
    // linked folder's tile, or the files (those in the same folder as the first, when they're spread out).
    // Not while the mouse is down (a file that came in first, grabbed and being dragged while the rest were still
    // coming): opening its folder or scrolling would move it out from under the pointer, and the drag would be lost.
    if (QGuiApplication::mouseButtons() != Qt::NoButton) return;
    EditorModel& m = *model_;
    const Project& p = m.project();
    const MediaTree tree(p);
    if (opened && tree.exists(*opened)) {
        m.openMediaFolder(*opened);
        m.mediaSelection.clear();
        m.folderSelection.clear();
        emit m.mediaSelectionChanged();
        return;
    }
    std::vector<MediaFolder> roots;
    for (const auto& f : folders)
        for (const auto& o : p.folders.value_or(std::vector<MediaFolder>{})) if (o.id == f.id) { roots.push_back(f); break; }
    if (!roots.empty()) {
        m.openMediaFolder(std::nullopt);
        m.mediaSelection.clear();
        for (const auto& a : assets) if (!tree.folderOf(a)) m.mediaSelection.insert(a.id);
        m.folderSelection.clear();
        for (const auto& f : roots) m.folderSelection.insert(f.path);
        m.mediaAnchor = MediaPick::ofFolder(roots.front().path);
        emit m.mediaSelectionChanged();
        emit m.mediaRevealRequested(MediaPick::ofFolder(roots.front().path));
        return;
    }
    const MediaAsset* first = nullptr;
    for (const auto& a : assets) if (p.asset(a.id)) { first = &a; break; }
    if (!first) return;
    const auto place = tree.folderOf(*first);
    m.openMediaFolder(place);
    m.mediaSelection.clear();
    for (const auto& a : assets) if (tree.folderOf(a) == place) m.mediaSelection.insert(a.id);
    m.folderSelection.clear();
    m.mediaAnchor = MediaPick::ofAsset(first->id);
    emit m.mediaSelectionChanged();
    emit m.mediaRevealRequested(MediaPick::ofAsset(first->id));
}

void Controller::relinkFolder(const QString& from, const QString& to) {
    IdSet ids;
    for (const auto& a : model_->project().assets) if (MediaFolders::contains(from, a.path)) ids.insert(a.id);
    model_->changeLibrary([&](Project& p) { p.movePaths(from, to); }, true);
    if (auto open = model_->mediaFolder; open && MediaFolders::contains(from, *open)) model_->openMediaFolder(to + open->mid(from.size()));
    for (const auto& id : ids) { thumbs_->forget(id); scrubCache_.forget(id); }
    // Open everything in it again at its new place, then bring in anything new.
    for (const auto& id : ids) {
        const MediaAsset* a = model_->project().asset(id);
        if (!a || !QFileInfo::exists(a->path)) continue;
        const MediaAsset old = *a;
        if (auto fresh = media_.importFile(old.path, &old)) {
            MediaAsset f = *fresh;
            f.relativePath = old.relativePath;
            model_->changeLibrary([&](Project& p) { for (auto& x : p.assets) if (x.id == id) x = f; });
        }
    }
    sourcePreview_->clear();
    model_->setNeedsRebuild();
    syncFolders();
}

void Controller::locate(const Uuid& id, bool thenOthers) {
    const MediaAsset* a = model_->project().asset(id);
    if (!a) return;
    const QString original = QFileInfo(a->path).fileName();
    QFileDialog d(window_, QStringLiteral("Locate “%1”").arg(original));
    d.setFileMode(QFileDialog::ExistingFile);
    d.setLabelText(QFileDialog::Accept, QStringLiteral("Locate"));
    d.selectFile(original);
    if (d.exec() != QDialog::Accepted || d.selectedFiles().isEmpty()) return;
    const QString path = d.selectedFiles().front();
    if (relink(id, path)) {
        if (thenOthers) { auto missing = model_->missingAssets(); if (!missing.empty()) locate(missing.front().id, true); }
    } else {
        setImportError(QStringLiteral("“%1” can't be used in place of “%2”.").arg(QFileInfo(path).fileName(), original));
    }
}

void Controller::locateFolder(const Uuid& id) {
    std::optional<MediaFolder> f;
    for (const auto& x : model_->project().folders.value_or(std::vector<MediaFolder>{})) if (x.id == id) f = x;
    if (!f) return;
    const QString dir = QFileDialog::getExistingDirectory(window_, QStringLiteral("Locate the folder “%1”").arg(f->name()));
    if (dir.isEmpty()) return;
    relinkFolder(f->path, QDir(dir).absolutePath());
    if (!model_->missingAssets().empty()) model_->offerLocateMissing();
}

void Controller::showInFileManager(const QString& path) {
    // The freedesktop file manager interface selects the file; without it, its folder opens.
    QProcess dbus;
    dbus.start(QStringLiteral("dbus-send"), {QStringLiteral("--session"), QStringLiteral("--print-reply"), QStringLiteral("--dest=org.freedesktop.FileManager1"),
                                            QStringLiteral("/org/freedesktop/FileManager1"), QStringLiteral("org.freedesktop.FileManager1.ShowItems"),
                                            QStringLiteral("array:string:") + QUrl::fromLocalFile(path).toString(), QStringLiteral("string:")});
    if (dbus.waitForFinished(2000) && dbus.exitCode() == 0) return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).isDir() ? path : QFileInfo(path).absolutePath()));
}

} // namespace er
