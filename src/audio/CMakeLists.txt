# Audio: the mix plan (CompositionBuilder's audio side), the mixer with Signalsmith Stretch for speed
# changes, loudness (BS.1770), waveforms, meters, reversed sound, Voice Isolation's stems (RNNoise), and the player's output (miniaudio).
add_library(editroom_audio STATIC AudioPlan.h AudioPlan.cpp Mixer.h Mixer.cpp Equalizer.h Equalizer.cpp Loudness.h Loudness.cpp
  Waveform.h Waveform.cpp ReverseAudio.h ReverseAudio.cpp AudioEnhancer.h AudioEnhancer.cpp Meters.h Meters.cpp AudioStream.h AudioStream.cpp AudioScrubber.h AudioScrubber.cpp)
target_include_directories(editroom_audio SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/third_party/signalsmith ${CMAKE_SOURCE_DIR}/third_party/miniaudio)
target_link_libraries(editroom_audio PRIVATE rnnoise PUBLIC editroom_media OpenMP::OpenMP_CXX ${CMAKE_DL_LIBS} pthread m)
target_compile_options(editroom_audio PRIVATE -Wall -Wextra -Wno-unknown-pragmas)
set_source_files_properties(AudioStream.cpp AudioScrubber.cpp PROPERTIES COMPILE_OPTIONS "-w")
# Optimised in every build: unoptimised, making a file's Voice Isolation stems takes minutes.
set_source_files_properties(AudioEnhancer.cpp PROPERTIES COMPILE_OPTIONS "-O2")
# The player's sound is made in real time: unoptimised, changing its speed takes nearly half a core, and runs dry when
# something else is busy.
set_source_files_properties(AudioStream.cpp PROPERTIES COMPILE_OPTIONS "-w;-O2")
# The true-peak filters and the equalizer, for x86-64-v3 (AVX2, FMA) as whisper.cpp already makes the package need:
# eight lanes, not four, in the meter's export passes.
set_source_files_properties(Equalizer.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
