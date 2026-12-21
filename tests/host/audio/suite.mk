HOST_SUITES += audio_codec audio_dsp

AUDIO_CODECS := lib/audio/codec_mp3.c lib/audio/codec_flac.c lib/audio/codec_vorbis.c \
  lib/audio/decoder.cpp lib/audio/wav.cpp lib/audio/tags.cpp lib/audio/dsp.cpp

audio_codec_SRC := tests/host/audio/codec_test.cpp $(AUDIO_CODECS)
audio_codec_CFLAGS := -I$(ROOT)/lib/audio/include

audio_dsp_SRC := tests/host/audio/dsp_test.cpp lib/audio/dsp.cpp
audio_dsp_CFLAGS := -I$(ROOT)/lib/audio/include
