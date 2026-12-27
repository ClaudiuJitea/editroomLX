// ReadGuard.swift (PlaybackGate): work done in the background (scrub frames, transcripts, scene tags) waits while any
// tab's edit is playing, so the player has the decoder and the processor to itself.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace er::PlaybackGate {

struct State {
    std::mutex lock;
    std::condition_variable idle;
    int activePlayers = 0;
};
inline State& state() { static State s; return s; }

inline bool isPlaying() {
    State& s = state();
    std::lock_guard g(s.lock);
    return s.activePlayers > 0;
}
inline void beginPlayback() {
    State& s = state();
    std::lock_guard g(s.lock);
    ++s.activePlayers;
}
inline void endPlayback() {
    State& s = state();
    std::lock_guard g(s.lock);
    if (s.activePlayers > 0) --s.activePlayers;
    if (s.activePlayers == 0) s.idle.notify_all();
}
/// Waits (on a background thread) while any timeline is playing, or until `stop`.
inline void waitUntilIdle(const std::atomic<bool>& stop) {
    State& s = state();
    std::unique_lock g(s.lock);
    while (s.activePlayers > 0 && !stop) s.idle.wait_for(g, std::chrono::milliseconds(100));
}

} // namespace er::PlaybackGate
