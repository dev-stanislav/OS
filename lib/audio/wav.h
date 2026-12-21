// Uncompressed files: WAV (RIFF) and AIFF/AIFF-C.
#pragma once

#include <audio/audio.h>

#include "source.h"

namespace audio {

std::unique_ptr<Decoder> openWav(std::unique_ptr<Source> source, std::string* error);
std::unique_ptr<Decoder> openAiff(std::unique_ptr<Source> source, std::string* error);

}  // namespace audio
