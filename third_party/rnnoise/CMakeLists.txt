# RNNoise 0.2 (BSD-3-Clause, Xiph.Org and Amazon; COPYING), its model built in (src/rnnoise_data.c). Editroom LX's
# stand-in for Apple's AUSoundIsolation in Voice Isolation (src/audio/AudioEnhancer.cpp). Only the library's sources,
# from the release tarball; no runtime CPU dispatch: built for x86-64-v3 (AVX2, FMA) as whisper.cpp is, so it uses
# the AVX paths, optimised in every build type.
enable_language(C)
add_library(rnnoise STATIC
  src/denoise.c src/rnn.c src/pitch.c src/kiss_fft.c src/celt_lpc.c src/nnet.c src/nnet_default.c
  src/parse_lpcnet_weights.c src/rnnoise_data.c src/rnnoise_tables.c)
target_include_directories(rnnoise PUBLIC include PRIVATE src)
target_compile_definitions(rnnoise PRIVATE HAVE_CONFIG_H)
target_compile_options(rnnoise PRIVATE -O3 -w -mavx -mavx2 -mfma -mf16c)
set_target_properties(rnnoise PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
target_link_libraries(rnnoise PRIVATE m)
