#!/usr/bin/env python3
"""Creates the sound files for the audio tests (needs ffmpeg, flac, lame, oggenc, sox).

Every file holds the same self-generated tones, see signal(); the tests compute
them again.  Only needed to change the set: the results are checked in.
"""
import base64
import math
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = pathlib.Path(__file__).parent


def signal(channel, i, rate):
    t = i / rate
    if channel % 2 == 0:
        return 0.4 * math.sin(2 * math.pi * 440 * t) + 0.2 * math.sin(2 * math.pi * 3000 * t)
    # A rising tone: no two places are the same, so a wrong position shows.
    return 0.5 * math.sin(2 * math.pi * (300 + 400 * t) * t)


def wav(path, rate, channels, frames, bits=16):
    scale = (1 << (bits - 1)) - 1
    data = bytearray()
    for i in range(frames):
        for c in range(channels):
            v = math.floor(signal(c, i, rate) * scale + 0.5)
            data += (v & ((1 << bits) - 1)).to_bytes(bits // 8, "little")
    align = channels * bits // 8
    form = struct.pack("<HHIIHH", 1, channels, rate, rate * align, align, bits)
    if channels > 2:            # WAVE_FORMAT_EXTENSIBLE
        form = b"\xfe\xff" + form[2:] + struct.pack("<HHI", 22, bits, 0x3f) + \
            bytes.fromhex("0100000000001000800000aa00389b71")
    head = b"RIFF" + struct.pack("<I", 20 + len(form) + len(data)) + b"WAVEfmt " + \
        struct.pack("<I", len(form)) + form + b"data" + struct.pack("<I", len(data))
    pathlib.Path(path).write_bytes(head + data)


def png():
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    rows = b"\0\x28\x50\xa0"
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def run(*argv):
    subprocess.run([str(a) for a in argv], check=True, stdin=subprocess.DEVNULL,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        stereo, mono, surround, deep = (tmp / n for n in ("s.wav", "m.wav", "x.wav", "d.wav"))
        wav(stereo, 44100, 2, 66173)
        wav(mono, 22050, 1, 11111)
        wav(surround, 48000, 6, 9600)
        wav(deep, 96000, 2, 9601, 24)
        cover = tmp / "cover.png"
        cover.write_bytes(png())
        picture = struct.pack(">II", 3, 9) + b"image/png" + struct.pack(">I", 0) + \
            struct.pack(">IIII", 1, 1, 24, 0) + struct.pack(">I", len(png())) + png()
        tags = ["-T", "TITLE=Тони", "-T", "ARTIST=MiniOS", "-T", "ALBUM=Tests", "-T", "TRACKNUMBER=7"]
        run("flac", "-f", "-8", *tags, f"--picture=3|image/png|||{cover}", "-o",
            HERE / "stereo.flac", stereo)
        run("flac", "-f", "-8", "-o", HERE / "deep24.flac", deep)
        run("flac", "-f", "-8", "-o", HERE / "surround.flac", surround)
        run("flac", "-f", "-8", "--ogg", *tags, "-o", HERE / "stereo.oga", stereo)
        run("lame", "-b", "128", "--id3v2-only", "--id3v2-utf16", "--tt", "Тони", "--ta", "MiniOS",
            "--tl", "Tests", "--tn", "7", "--tg", "Ambient", "--ti", cover, stereo, HERE / "cbr.mp3")
        run("lame", "-V", "2", "--id3v1-only", "--tt", "Tones", "--ta", "MiniOS", stereo,
            HERE / "vbr.mp3")
        run("lame", "-t", "-b", "48", mono, HERE / "mono22_notag.mp3")
        run("ffmpeg", "-y", "-i", stereo, "-c:a", "mp2", "-b:a", "192k", "-f", "mp2", HERE / "layer2.mp2")
        run("oggenc", "-q", "5", "-t", "Тони", "-a", "MiniOS", "-l", "Tests", "-N", "7", "-c",
            "METADATA_BLOCK_PICTURE=" + base64.b64encode(picture).decode(), "-o", HERE / "stereo.ogg", stereo)
        run("oggenc", "-q", "4", "-o", HERE / "surround.ogg", surround)
        run("ffmpeg", "-y", "-i", stereo, "-c:a", "adpcm_ima_wav", "-bitexact", HERE / "ima.wav")
        # sox follows the IMA rounding rules (ffmpeg deliberately does not); both
        # ignore the length in the "fact" chunk and append silence.
        run("sox", HERE / "ima.wav", "-t", "raw", "-e", "signed", "-b", "16", tmp / "ima.raw")
        raw = (tmp / "ima.raw").read_bytes()[:66173 * 4]
        print("crc32 of ima.wav decoded by sox: 0x%08x" % zlib.crc32(raw))
        run("ffmpeg", "-y", "-i", mono, "-c:a", "pcm_alaw", "-bitexact", HERE / "alaw.wav")
        run("ffmpeg", "-y", "-i", mono, "-c:a", "pcm_mulaw", "-bitexact", HERE / "mulaw.wav")
        run("ffmpeg", "-y", "-i", mono, "-c:a", "pcm_s16be", "-bitexact", HERE / "mono.aiff")
    for f in sorted(HERE.iterdir()):
        print(f"{f.stat().st_size:8} {f.name}")


if __name__ == "__main__":
    sys.exit(main())
