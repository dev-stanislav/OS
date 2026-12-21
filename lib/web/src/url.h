// URL parsing and resolution (RFC 3986 with the browser tolerances that pages
// rely on), data: URLs and form encoding.
#pragma once

#include "util.h"

namespace web {

struct Url {
    std::string scheme, userinfo, host, port, path, query, fragment;
    bool hasAuthority = false, hasQuery = false, hasFragment = false;
    bool valid = false;
    std::string str(bool withFragment = true) const;
};
Url parseUrl(sv text);
// Absolute URL of `reference` relative to `base`; "" when impossible.
std::string resolveUrl(sv base, sv reference);
std::string urlWithoutFragment(sv url);
std::string urlFragment(sv url);            // decoded, without '#'
std::string percentDecode(sv text);
// application/x-www-form-urlencoded byte serialisation.
std::string formUrlEncode(sv bytes);
// Decodes a data: URL; false when malformed.
bool decodeDataUrl(sv url, std::string* contentType, std::string* data);
std::string base64Decode(sv text, bool* ok);

}  // namespace web
