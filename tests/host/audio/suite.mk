KERNEL_SUITES += audio
audio_SRC := $(addprefix kernel/drivers/audio/,audio.c mixer.c audio_test.c) tests/host/audio/glue.c
audio_CFLAGS := -I$(ROOT)
audio_M32 := 1

HOST_SUITES += audio_codec audio_dsp

AUDIO_CODECS := lib/audio/codec_mp3.c lib/audio/codec_flac.c lib/audio/codec_vorbis.c \
  lib/audio/decoder.cpp lib/audio/wav.cpp lib/audio/tags.cpp lib/audio/dsp.cpp

audio_codec_SRC := tests/host/audio/codec_test.cpp $(AUDIO_CODECS)
audio_codec_CFLAGS := -I$(ROOT)/lib/audio/include

audio_dsp_SRC := tests/host/audio/dsp_test.cpp lib/audio/dsp.cpp
audio_dsp_CFLAGS := -I$(ROOT)/lib/audio/include

# $(ROOT)/include appears a second time as a system directory, which cancels the
# earlier -I: the platform replacements of <minios/...> must be found first.
AUDIO_PLATFORM := -isystem $(ROOT)/tests/host/platform/include -isystem $(ROOT)/include \
  -I$(ROOT)/lib/audio/include -I$(ROOT)/lib/base/include -I$(ROOT)
AUDIO_BASE := $(patsubst $(ROOT)/%,%,$(wildcard $(ROOT)/lib/base/*.cpp)) tests/host/platform/platform.c

HOST_SUITES += audio_mixer audio_service

audio_mixer_SRC := tests/host/audio/mixer_test.cpp services/audiod/mixer.cpp services/audiod/ring.cpp \
  lib/audio/dsp.cpp tests/host/platform/platform.c
audio_mixer_CFLAGS := $(AUDIO_PLATFORM)

audio_service_SRC := tests/host/audio/service_test.cpp $(AUDIO_CODECS) lib/audio/client.cpp \
  lib/audio/output.cpp lib/audio/player.cpp lib/audio/control.cpp services/audiod/mixer.cpp \
  services/audiod/ring.cpp services/audiod/engine.cpp services/audiod/output.cpp \
  services/audiod/server.cpp $(AUDIO_BASE)
audio_service_CFLAGS := $(AUDIO_PLATFORM)
