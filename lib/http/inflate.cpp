// Streaming decompression: gzip, zlib, raw deflate.
#include "internal.h"

#include <cstring>

namespace http::detail {
namespace {

constexpr int kFast = 9;                // bits of the lookup table

// Canonical Huffman code.  Codes up to kFast bits are found in one step, the
// others by walking the lengths.
struct Huffman {
    uint16_t count[16], symbol[288];
    uint16_t fast[1 << kFast];          // length << 12 | symbol, 0 = longer code

    // False: more codes than fit.  *complete: every bit pattern has a meaning.
    bool build(const uint8_t* lengths, int n, bool* complete) {
        uint16_t offset[16], next[16];
        memset(count, 0, sizeof(count));
        memset(fast, 0, sizeof(fast));
        for (int i = 0; i < n; i++) count[lengths[i]]++;
        int used = n - count[0];
        count[0] = 0;
        int left = 1;
        for (int len = 1; len < 16; len++) {
            left = left * 2 - count[len];
            if (left < 0) return false;
        }
        *complete = left == 0 && used > 0;
        offset[1] = next[1] = 0;
        for (int len = 1; len < 15; len++) {
            offset[len + 1] = uint16_t(offset[len] + count[len]);
            next[len + 1] = uint16_t((next[len] + count[len]) << 1);
        }
        for (int i = 0; i < n; i++) {
            int len = lengths[i];
            if (!len) continue;
            symbol[offset[len]++] = (uint16_t)i;
            unsigned code = next[len]++;
            if (len > kFast) continue;
            unsigned reversed = 0;
            for (int b = 0; b < len; b++) reversed |= (code >> b & 1) << (len - 1 - b);
            for (unsigned k = reversed; k < 1u << kFast; k += 1u << len)
                fast[k] = uint16_t(len << 12 | i);
        }
        return true;
    }
};

struct Tables {                         // too large for a small stack
    Huffman literals, distances;
    uint8_t in[8192], window[32768];
};

struct CrcTable {
    uint32_t entry[256] = {};
    constexpr CrcTable() {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ c >> 1 : c >> 1;
            entry[i] = c;
        }
    }
};
constexpr CrcTable crc;

class Inflater {
public:
    Inflater(const Source& source, const Sink& sink)
        : source_(source), sink_(sink), t_(new Tables) {}

    Inflated run() {
        int a = byte(), b = byte();
        if (a < 0) return result_ == Inflated::Ok ? Inflated::Ok : result_;     // empty body
        if (b < 0) return damaged();
        if (a == 0x1f && b == 0x8b) return gzip();
        if ((a & 15) == 8 && (a * 256 + b) % 31 == 0 && !(b & 32)) return zlib();
        bits_ = (uint32_t)a | (uint32_t)b << 8;         // raw deflate
        count_ = 16;
        if (deflate()) flush();
        return result_;
    }
private:
    Inflated damaged() {
        if (result_ == Inflated::Ok) result_ = Inflated::Damaged;
        return result_;
    }
    // -1 = end of input or failure (then result_ says so)
    int byte() {
        if (pos_ == end_) {
            if (result_ != Inflated::Ok || ended_) return -1;
            ssize_t n = source_(t_->in, sizeof(t_->in));
            if (n < 0) result_ = Inflated::SourceFailed;
            if (n <= 0) {
                ended_ = true;
                return -1;
            }
            pos_ = 0;
            end_ = (size_t)n;
        }
        return t_->in[pos_++];
    }
    bool need(int n) {
        while (count_ < n) {
            int b = byte();
            if (b < 0) return damaged(), false;
            bits_ |= (uint32_t)b << count_;
            count_ += 8;
        }
        return true;
    }
    int take(int n) {                   // up to 16 bits, -1 = failed
        if (!need(n)) return -1;
        int value = int(bits_ & ((1u << n) - 1));
        bits_ >>= n;
        count_ -= n;
        return value;
    }
    int decode(const Huffman& h) {
        while (count_ < 15) {           // the last code may have fewer bits
            int b = byte();
            if (b < 0) break;
            bits_ |= (uint32_t)b << count_;
            count_ += 8;
        }
        if (result_ != Inflated::Ok) return -1;
        uint16_t entry = h.fast[bits_ & ((1u << kFast) - 1)];
        int length = entry >> 12;
        if (entry) {
            if (length > count_) return damaged(), -1;
            bits_ >>= length;
            count_ -= length;
            return entry & 0xfff;
        }
        int code = 0, first = 0, index = 0;
        for (length = 1; length <= 15 && length <= count_; length++) {
            code |= int(bits_ >> (length - 1) & 1);
            int n = h.count[length];
            if (code - n < first) {
                bits_ >>= length;
                count_ -= length;
                return h.symbol[index + code - first];
            }
            index += n;
            first = (first + n) << 1;
            code <<= 1;
        }
        return damaged(), -1;
    }

    bool put(uint8_t c) {
        t_->window[out_++] = c;
        if (out_ < sizeof(t_->window)) return true;
        filled_ = true;
        return flush();
    }
    // Hands over the window from the last flush to here.
    bool flush() {
        size_t n = out_ - flushed_;
        const uint8_t* p = t_->window + flushed_;
        if (n) {
            total_ += n;
            if (gzip_) {
                for (size_t i = 0; i < n; i++) sum_ = crc.entry[(sum_ ^ p[i]) & 255] ^ sum_ >> 8;
            } else if (zlib_) {
                uint32_t s1 = sum_ & 0xffff, s2 = sum_ >> 16;
                for (size_t i = 0; i < n; i++) {
                    s1 += p[i];
                    s2 += s1;
                    if (i % 2048 == 2047) s1 %= 65521, s2 %= 65521;
                }
                sum_ = s2 % 65521 << 16 | s1 % 65521;
            }
            if (!sink_(p, n)) {
                result_ = Inflated::Stopped;
                return false;
            }
        }
        if (out_ == sizeof(t_->window)) out_ = 0;
        flushed_ = out_;
        return true;
    }

    bool stored() {
        bits_ >>= count_ & 7;
        count_ -= count_ & 7;
        int length = take(16), check = take(16);
        if (length < 0 || check < 0) return false;
        if (length != (check ^ 0xffff)) return damaged(), false;
        while (length--) {
            int c = count_ >= 8 ? take(8) : byte();
            if (c < 0) return damaged(), false;
            if (!put((uint8_t)c)) return false;
        }
        return true;
    }
    bool dynamicTables() {
        static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        uint8_t lengths[320] = {};
        int nlen = take(5), ndist = take(5), ncode = take(4);
        bool complete;
        if (nlen < 0 || ndist < 0 || ncode < 0) return false;
        nlen += 257, ndist += 1, ncode += 4;
        if (nlen > 286 || ndist > 30) return damaged(), false;
        for (int i = 0; i < ncode; i++) {
            int n = take(3);
            if (n < 0) return false;
            lengths[order[i]] = (uint8_t)n;
        }
        if (!t_->literals.build(lengths, 19, &complete) || !complete) return damaged(), false;
        memset(lengths, 0, sizeof(lengths));
        for (int i = 0; i < nlen + ndist;) {
            int symbol = decode(t_->literals), repeat = 1, value = symbol;
            if (symbol < 0) return false;
            if (symbol >= 16) {
                int extra = take(symbol == 16 ? 2 : symbol == 17 ? 3 : 7);
                if (extra < 0) return false;
                if (symbol == 16 && i == 0) return damaged(), false;
                value = symbol == 16 ? lengths[i - 1] : 0;
                repeat = extra + (symbol == 18 ? 11 : 3);
            }
            if (i + repeat > nlen + ndist) return damaged(), false;
            while (repeat--) lengths[i++] = (uint8_t)value;
        }
        if (lengths[256] == 0) return damaged(), false;
        // Incomplete codes are only legal when there is a single one.
        if (!t_->literals.build(lengths, nlen, &complete) || (!complete && !single(t_->literals)))
            return damaged(), false;
        if (!t_->distances.build(lengths + nlen, ndist, &complete) || (!complete && !single(t_->distances)))
            return damaged(), false;
        return true;
    }
    static bool single(const Huffman& h) {
        int used = 0;
        for (int i = 1; i < 16; i++) used += h.count[i];
        return used == 0 || (used == 1 && h.count[1] == 1);
    }
    void fixedTables() {
        uint8_t lengths[288];
        bool complete;
        for (int i = 0; i < 288; i++) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        t_->literals.build(lengths, 288, &complete);
        memset(lengths, 5, 30);
        t_->distances.build(lengths, 30, &complete);
    }
    bool codes() {
        static const uint16_t lengthBase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35,
                                              43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const uint8_t lengthExtra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3,
                                              3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const uint16_t distanceBase[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                                193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                                6145, 8193, 12289, 16385, 24577};
        for (;;) {
            int symbol = decode(t_->literals);
            if (symbol < 0) return false;
            if (symbol < 256) {
                if (!put((uint8_t)symbol)) return false;
                continue;
            }
            if (symbol == 256) return true;
            symbol -= 257;
            if (symbol >= 29) return damaged(), false;
            int extra = take(lengthExtra[symbol]);
            int code = extra < 0 ? -1 : decode(t_->distances);
            if (code < 0) return false;
            if (code >= 30) return damaged(), false;
            int more = take(code < 2 ? 0 : code / 2 - 1);
            if (more < 0) return false;
            size_t length = size_t(lengthBase[symbol] + extra), distance = size_t(distanceBase[code] + more);
            if (!filled_ && distance > out_) return damaged(), false;
            while (length--)
                if (!put(t_->window[(out_ - distance) & 32767])) return false;
        }
    }
    bool deflate() {
        filled_ = false;
        out_ = flushed_ = 0;
        total_ = 0;
        for (;;) {
            int last = take(1), type = take(2);
            if (last < 0 || type < 0) return false;
            bool ok = false;
            if (type == 0) ok = stored();
            else if (type == 1) fixedTables(), ok = codes();
            else if (type == 2) ok = dynamicTables() && codes();
            else damaged();
            if (!ok) return false;
            if (last) break;
        }
        bits_ >>= count_ & 7;
        count_ -= count_ & 7;
        return true;
    }

    // Header fields and checksums are read through the bit buffer, because it
    // may already hold bytes behind the compressed data.
    int64_t number(int bytes, bool big) {
        uint32_t value = 0;
        for (int i = 0; i < bytes; i++) {
            int b = take(8);
            if (b < 0) return -1;
            value = big ? value << 8 | (uint32_t)b : value | (uint32_t)b << (8 * i);
        }
        return value;
    }
    Inflated zlib() {
        zlib_ = true;
        sum_ = 1;
        if (!deflate() || !flush()) return result_;
        return number(4, true) == (int64_t)sum_ ? result_ : damaged();
    }
    Inflated gzip() {
        gzip_ = true;
        for (;;) {                      // members can follow each other
            int method = take(8), flags = take(8);
            if (method != 8 || flags < 0 || (flags & 0xe0) || number(4, false) < 0 || number(2, false) < 0)
                return damaged();
            if (flags & 4) {
                int64_t extra = number(2, false);
                if (extra < 0) return result_;
                while (extra--)
                    if (take(8) < 0) return result_;
            }
            for (int bit = 8; bit <= 16; bit <<= 1) {   // file name, comment
                int c = flags & bit ? take(8) : 0;
                while (c > 0) c = take(8);
                if (c < 0) return result_;
            }
            if (flags & 2 && number(2, false) < 0) return result_;
            sum_ = 0xffffffffu;
            if (!deflate() || !flush()) return result_;
            if (number(4, false) != (int64_t)(sum_ ^ 0xffffffffu) ||
                number(4, false) != (int64_t)(uint32_t)total_)
                return damaged();
            // Another member, or padding that everybody ignores.
            int a = count_ ? take(8) : byte();
            if (a != 0x1f) return result_;
            int b = count_ ? take(8) : byte();
            if (b != 0x8b) return result_;
        }
    }

    const Source& source_;
    const Sink& sink_;
    std::unique_ptr<Tables> t_;
    size_t pos_ = 0, end_ = 0, out_ = 0, flushed_ = 0;
    uint32_t bits_ = 0;
    int count_ = 0;
    uint32_t sum_ = 0;
    uint64_t total_ = 0;
    bool ended_ = false, filled_ = false, gzip_ = false, zlib_ = false;
    Inflated result_ = Inflated::Ok;
};

}  // namespace

Inflated inflateStream(const Source& source, const Sink& sink) { return Inflater(source, sink).run(); }

}  // namespace http::detail
