// Character encodings: detection (HTTP, BOM, <meta> prescan, heuristics) and
// streaming conversion to UTF-8.
#pragma once

#include "util.h"

namespace web {

struct Encoding {
    enum Kind : uint8_t { Utf8, Utf16LE, Utf16BE, SingleByte } kind = Utf8;
    uint8_t table = 0;                      // for SingleByte
    const char* name() const;
    bool operator==(const Encoding& o) const { return kind == o.kind && table == o.table; }
};

// Label lookup of the Encoding standard (case-insensitive, trimmed).  Multi-byte
// East Asian encodings are not supported and are reported as unknown.
bool findEncoding(sv label, Encoding* out);
// "text/html; charset=koi8-u" -> koi8-u
bool encodingFromContentType(sv contentType, Encoding* out);
// Byte order mark; returns its length (0 = none).
size_t sniffBom(sv bytes, Encoding* out);
// The HTML standard's "prescan a byte stream to determine its encoding".
bool prescanMeta(sv bytes, Encoding* out);
// The algorithm for extracting a character encoding from a meta element's
// content attribute.
bool encodingFromMetaContent(sv content, Encoding* out);
// For pages that declare nothing: UTF-8 when the bytes are valid UTF-8,
// otherwise windows-1251 / KOI8-U for text that looks Cyrillic, else
// windows-1252.
Encoding guessEncoding(sv bytes);

class Decoder {
public:
    explicit Decoder(Encoding e = Encoding()) : enc_(e) {}
    Encoding encoding() const { return enc_; }
    // Appends UTF-8 to `out`.  Incomplete sequences at the end are kept until
    // the next call unless `last` is set.
    void decode(const char* data, size_t size, bool last, std::string& out);
private:
    Encoding enc_;
    char pending_[4] = {};
    int npending_ = 0;
    uint32_t highSurrogate_ = 0;
};

std::string decodeAll(sv bytes, Encoding e);
// UTF-8 to the given encoding; characters it cannot represent become numeric
// character references, as browsers do when submitting forms.
std::string encodeText(sv utf8, Encoding e);

}  // namespace web
