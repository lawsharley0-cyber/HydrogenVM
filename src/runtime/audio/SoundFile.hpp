// A game's sound files, for the game museum and the mod workshop (docs/PLAYER_FEATURES.md).
#pragma once
#include "runtime/audio/Audio.hpp"

namespace Hydrogen::Runtime::Audio {

// A .wav with 16 bits a sample, for whatever plays or changes the sound next. `rate` and `channels`: 0 for the sound's own.
std::vector<uint8_t> waveFile(const DecodedAudio& sound, int rate = 0, int channels = 0);
// How long it gets out of `frames` samples of each channel, `from` a second: known before anything is made.
size_t waveFileSize(size_t frames, int from, int rate = 0, int channels = 1);

// What to write in the place of `original` so that the game plays `made` instead (any file that `decode` reads): a file of
// the same kind, as some games read theirs with code of their own. A plain one (.wav, .caf, .aif) gets the original's rate
// and channels. A packed one (.mp3, .m4a, .ogg) is taken as it is if `made` is of that kind. Empty: it isn't, or `made`
// holds no sound.
std::vector<uint8_t> soundLike(const uint8_t* original, size_t n, const uint8_t* made, size_t m);

} // namespace Hydrogen::Runtime::Audio
