# Sound

    programs ── lib/audio ──(socket + shared ring)── audiod ── /dev/audio0
                 decoders, Output, Player,            mixing, rate conversion,
                 playSound, volumes                   volumes, meters

| Part | Where |
|---|---|
| Protocol (contract) | `include/luma/audio.h` |
| Library: `<audio/audio.h>`, `<audio/dsp.h>` | `lib/audio` |
| Service `/System/Services/audiod` | `services/audiod` |
| Commands `play`, `volume` | `userspace/bin` |
| Tests | `tests/host/audio` |

## Using the library

```cpp
audio::setApplication("music");                 // name in the volume control

audio::Player player([&](auto f) { app.post(std::move(f)); });
player.onChange = [&] { updateButtons(); };     // called through post()
player.onEnd = [&] { playNext(); };
player.load(path);                              // returns at once, plays when loaded
player.seek(30);  player.position();            // seconds

audio::playSound("notification");               // /System/Library/Sounds/*.wav

audio::Output out;                              // own samples
audio::Output::Options o;
o.rate = 44100;
o.bufferMs = 40;                                // games; 100 is the default
o.callback = [&](float* frames, size_t n) { return synthesise(frames, n); };
out.open(o);
```

* `Decoder` recognises files by content. `read()` gives one or two channels; more
  are mixed down (centre and surround at −3 dB, no low frequency channel).
* `Output::write()` waits; from a thread with a user interface use the callback or
  `Player`. All other functions return without waiting for the service.
* `Output::position()` counts frames that have been *heard*; it advances
  smoothly between the reports of the service.
* `setMasterVolume(v, false)` while a slider is dragged, `setMasterVolume(v)` when
  it is released: only the second one writes the preferences file.
* `Control` lists the caller's applications with their volumes and peak levels.
  Poll `status()` for meters; `watchFd()` tells about all other changes.
* Without the service `open()` fails with a readable reason. Without a sound
  device everything runs at normal speed, and `Status::device` is false.
* When the service is restarted, streams reconnect by themselves. What was in
  the ring (at most `bufferMs`) is lost.

## The service

`audiod` needs no configuration. One thread serves the socket, the other one
mixes. The device is opened for the first stream and closed after five seconds
without sound.

    audiod [--device /dev/audio0] [--wav FILE [--rate HZ]] [--latency MS] [--idle MS] [--socket PATH]

`--wav` writes what would be heard to a file, at the speed of a real device.

**Mixing.** 32-bit float, in blocks of whole hardware periods of at least 10 ms.
For each stream: ring → conversion of format and rate → fade × stream volume ×
application volume → sum → master volume → soft clipping → 16 bits.
A single stream at full volume with the rate of the device passes bit by bit.
The clipping curve is the identity up to 0.8 and bends towards 1.0 (`tanh`)
above; its knee moves in only while more than one stream sounds.

**No clicks.** Volume changes take at most 25 ms from 0 to 100. Pause, flush, the
end of a program fade out in 8 ms. When a stream runs dry its last value dies
away (3 ms), and new data fades in.

**Latency.** The kernel driver copies four periods of 512 frames (42.7 ms) into the
memory of the hardware in advance, so at least that must be queued. audiod
keeps two more periods, 53 to 64 ms together. If it was woken too late it adds
a period (at most four) until the device is closed. For outputs without that
property the target is 40 ms (`--latency`). The program's own buffer
(`Output::Options::bufferMs`) comes on top, except for a newly started stream.

**Volumes.** 0…100, amplitude (v/100)². The master volume and mute come from the
preferences domain `sound` (`volume`, `muted`) of the session's user, whom audiod
asks `loginwindow` for (`LUMA_SESSION_SOCKET`). Without a graphical session it
follows the user who connected last. Application volumes are remembered per user
and application until audiod ends.

**Access.** Every local user may play. `INFO` shows, and `APP_VOLUME` controls, only
the caller's own streams (root: all). `MASTER` is for the session's user and
root. Limits: 128 connections and streams, 32 of them per user (not root), rings
of 2^18 frames.

**Untrusted programs.** Samples and counters come from memory the program can
change at any time. The service copies the write counter once, checks it, keeps
its own read counter, replaces NaN and absurd values, and never waits for a
program: events are sent without blocking. Shrinking the shared memory makes
an access of the service fail (SIGBUS/SIGSEGV); its handler puts empty pages in
place, and only that stream ends.

## Formats

| Format | Variants | Decoder |
|---|---|---|
| WAV | PCM 8/16/24/32, float 32/64, extensible, IMA ADPCM, A-law, µ-law | own |
| AIFF, AIFF-C | PCM, `sowt`, float, A-law, µ-law | own |
| MP3 | MPEG-1/2/2.5, layers I to III, gapless with LAME/Xing header | minimp3 |
| FLAC | native, Ogg; up to 24 bits exact | dr_flac |
| Ogg Vorbis | up to 8 channels; not floor 0, not chained streams (first one only) | stb_vorbis |

Metadata: ID3v1, ID3v2.2 to 2.4, Vorbis comments, FLAC pictures, RIFF INFO, AIFF NAME.
Text that is not valid UTF-8 is taken for Windows-1251 if its high bytes come in
runs (Cyrillic words), otherwise for Windows-1252.

Vorbis decoding works in one block of memory of limited size, so that a hostile
file can use up neither the memory nor the stack of a thread.

## Measured

Native tests (`make -C tests/host SUITE=audio_dsp`), signal to noise ratio of a
tone with amplitude 0.9 after conversion with 48 or more filter taps:

| Conversion | 440 Hz | 3 kHz | high tone |
|---|---|---|---|
| 44100 → 48000 | 99.5 dB | 95.5 dB | 85.2 dB (18 kHz) |
| 48000 → 44100 | 98.9 dB | 98.5 dB | 91.6 dB (18 kHz) |
| 22050 → 48000 | 93.3 dB | 95.6 dB | 85.2 dB (9 kHz) |
| 8000 → 48000 | 95.1 dB | 89.0 dB | 96.8 dB (3.3 kHz) |
| 96000 → 48000 | 108.8 dB | 101.6 dB | 87.4 dB (20 kHz) |
| 44100 → 44099 | 100.7 dB | 111.0 dB | 90.8 dB (18 kHz) |

30 kHz at 96000 → 48000 is suppressed by 105 dB.

Decoded test files against the original tones (`SUITE=audio_codec`): FLAC, Ogg
FLAC, 16-bit AIFF exact; IMA ADPCM 36.0 dB, identical to sox; A-law and µ-law
37.2 dB; MP3 128 kbit/s 26.0 dB, V2 53.6 dB; Vorbis q5 39.7 dB. Seeking to 60
places per file gives the same samples as reading from the start: exact for the
formats without loss, more than 100 dB for MP3 and Vorbis.

Speed on the build machine (one core, `-O2`): conversion 44100 → 48000 stereo about
1000 times real time, MP3 1400, Vorbis 1000, FLAC 2600.

## Tests

| Suite | Contents |
|---|---|
| `audio_codec` | samples, seeking, metadata, refusals; damaged files (`AUDIO_FUZZ=5000 AUDIO_FUZZ_SEED=7` for longer runs) |
| `audio_dsp` | rate conversion, sample formats |
| `audio_mixer` | mixing, clipping, clicks, underruns, draining, hostile rings, ring race |
| `audio_service` | library against a real audiod in another process: exact output, killed, stalled and malicious programs, volumes and rights, an imitated `/dev/audio0` with 44100 Hz that hangs, restart, `Player` |

The files in `tests/host/audio/data` contain only computed tones; `make.py`
creates them.
