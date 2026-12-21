// Metadata formats: ID3, Vorbis comments, FLAC pictures, RIFF INFO.
#pragma once

#include <audio/audio.h>

#include <cstdint>
#include <string_view>

#include "source.h"

namespace audio {

constexpr size_t kMaxCover = 16 << 20;

// Text of unknown encoding as UTF-8 (UTF-8, else Windows-1251 or Latin-1).
std::string legacyText(std::string_view bytes);
// A tag starting at `at`; returns its total length, 0 = there is none.
uint64_t readId3v2(Source& source, uint64_t at, Tags* tags);
void readId3v1(Source& source, Tags* tags);             // fills only empty fields
void addVorbisComment(std::string_view comment, Tags* tags);    // "KEY=value"
void addFlacPicture(std::string_view block, Tags* tags);
void addPicture(int type, std::string_view mime, std::string_view data, Tags* tags);

}  // namespace audio
