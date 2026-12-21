// Reading answers: status line, headers, body framing (RFC 9112).  Everything
// here comes from the network and may be hostile.
#include "internal.h"

#include <cerrno>

namespace http::detail {

namespace {
constexpr size_t kMaxLine = 64 * 1024, kMaxHead = 256 * 1024, kMaxHeaders = 256;

// Control characters could forge other headers further down the line.
bool hasControl(std::string_view text) {
    for (char c : text)
        if (((unsigned char)c < 0x20 && c != '\t') || c == 0x7f) return true;
    return false;
}
bool lineFailure(int result, Failure* failure, const std::string& host, const char* what) {
    if (result == 0)
        return failure->set(ErrorKind::Network, host + " closed the connection in the middle of the answer");
    if (errno == EMSGSIZE) return failure->set(ErrorKind::Protocol, host + " sent too long " + what);
    return failure->fromErrno(host, "receiving");
}
}  // namespace

bool readHead(Reader* in, Head* head, Failure* failure, const std::string& host, const Trace& trace) {
    std::string line;
    int empty = 0;
    int result = in->line(&line, kMaxLine);
    // An old server may send a surplus line end after the previous body.
    while (result == 1 && line.empty() && ++empty < 4) result = in->line(&line, kMaxLine);
    if (result != 1) {
        if (result == 0 && in->received() == 0)
            return failure->set(ErrorKind::Network, host + " closed the connection without an answer");
        return lineFailure(result, failure, host, "headers");
    }
    if (trace) trace('<', line);
    // "HTTP/1.1 200 OK"
    std::string_view text = line;
    if (!text.starts_with("HTTP/1.") || text.size() < 12 || !isDigit(text[7]) || text[8] != ' ' ||
        !isDigit(text[9]) || !isDigit(text[10]) || !isDigit(text[11]) ||
        (text.size() > 12 && text[12] != ' ') || hasControl(text))
        return failure->set(ErrorKind::Protocol, host + " does not answer with HTTP");
    head->minor = text[7] - '0';
    head->status = (text[9] - '0') * 100 + (text[10] - '0') * 10 + (text[11] - '0');
    head->reason = std::string(text.size() > 13 ? trim(text.substr(13)) : std::string_view());
    head->headers.clear();
    if (head->status < 100) return failure->set(ErrorKind::Protocol, host + " sent an invalid status");

    size_t total = 0;
    for (;;) {
        result = in->line(&line, kMaxLine);
        if (result != 1) return lineFailure(result, failure, host, "headers");
        if (trace) trace('<', line);
        if (line.empty()) return true;
        total += line.size();
        if (total > kMaxHead || head->headers.size() >= kMaxHeaders)
            return failure->set(ErrorKind::Protocol, host + " sent too many headers");
        if (hasControl(line)) return failure->set(ErrorKind::Protocol, host + " sent invalid headers");
        if (line[0] == ' ' || line[0] == '\t') {        // continuation, obsolete but legal
            if (head->headers.empty())
                return failure->set(ErrorKind::Protocol, host + " sent invalid headers");
            head->headers.back().second += " " + std::string(trim(line));
            continue;
        }
        size_t colon = line.find(':');
        if (colon == std::string::npos || !isToken(std::string_view(line).substr(0, colon)))
            return failure->set(ErrorKind::Protocol, host + " sent invalid headers");
        head->headers.emplace_back(line.substr(0, colon),
                                   std::string(trim(std::string_view(line).substr(colon + 1))));
    }
}

bool BodyReader::begin(Reader* in, const Head& head, bool noBody, Failure* failure) {
    in_ = in;
    failure_ = failure;
    left_ = total_ = 0;
    bool chunked = false, encoded = false, sized = false;
    for (const auto& [name, value] : head.headers) {
        if (equalNoCase(name, "Transfer-Encoding")) {
            // Only one coding, "chunked", is in use on the web.
            if (encoded || !equalNoCase(value, "chunked")) {
                state_ = Failed;
                return failure->set(ErrorKind::Protocol, host + " uses an unknown transfer encoding");
            }
            encoded = chunked = true;
        } else if (equalNoCase(name, "Content-Length")) {
            // Repeated values are tolerated when they agree (RFC 9110, 8.6).
            std::string_view rest = value;
            do {
                uint64_t number;
                if (!parseNumber(trim(cut(&rest, ',')), &number) || (sized && number != total_)) {
                    state_ = Failed;
                    return failure->set(ErrorKind::Protocol, host + " sent an invalid content length");
                }
                total_ = number;
                sized = true;
            } while (rest.data());
        }
    }
    if (noBody) {
        kind_ = None;
        state_ = Done;
    } else if (chunked) {
        kind_ = Chunked;
        state_ = ChunkStart;
    } else if (sized) {
        kind_ = Length;
        left_ = total_;
        state_ = left_ ? Data : Done;
    } else {
        kind_ = UntilClose;
        state_ = Data;
    }
    return true;
}

// The size line of the next chunk; after the last one also the trailers.
bool BodyReader::chunkHeader() {
    std::string line;
    int result;
    if (state_ == ChunkEnd) {
        result = in_->line(&line, 16);
        if (result == 1 && !line.empty()) return failure_->set(ErrorKind::Protocol, host + " sent a damaged chunk");
        if (result != 1) return lineFailure(result, failure_, host, "chunk");
    }
    result = in_->line(&line, 4096);
    if (result != 1) return lineFailure(result, failure_, host, "chunk headers");
    uint64_t size = 0;
    size_t digits = 0;
    for (; digits < line.size(); digits++) {
        char c = lower(line[digits]);
        if (!isDigit(c) && !(c >= 'a' && c <= 'f')) break;
        if (size >> 60) return failure_->set(ErrorKind::Protocol, host + " sent an invalid chunk size");
        size = size << 4 | (uint64_t)(isDigit(c) ? c - '0' : c - 'a' + 10);
    }
    std::string_view rest = trim(std::string_view(line).substr(digits));
    if (digits == 0 || (!rest.empty() && rest[0] != ';'))
        return failure_->set(ErrorKind::Protocol, host + " sent an invalid chunk size");
    left_ = size;
    state_ = Data;
    if (size) return true;
    for (size_t total = 0; total < kMaxHead; total += line.size() + 1) {
        result = in_->line(&line, kMaxLine);
        if (result != 1) return lineFailure(result, failure_, host, "trailers");
        if (line.empty()) {
            state_ = Done;
            return true;
        }
    }
    return failure_->set(ErrorKind::Protocol, host + " sent too many trailers");
}

ssize_t BodyReader::read(void* buf, size_t size) {
    if (state_ == ChunkStart || state_ == ChunkEnd) {
        if (!chunkHeader()) {
            // Everything so far was fine, only the rest is missing.
            if (failure_->kind == ErrorKind::Network) failure_->kind = ErrorKind::Truncated;
            state_ = Failed;
        }
    }
    if (state_ == Done) return 0;
    if (state_ == Failed) return -1;
    if (kind_ != UntilClose && size > left_) size = (size_t)left_;
    ssize_t n = in_->read(buf, size);
    if (n < 0) {
        state_ = Failed;
        failure_->fromErrno(host, "receiving");
        if (failure_->kind == ErrorKind::Network) failure_->kind = ErrorKind::Truncated;
        return -1;
    }
    if (n == 0) {
        if (kind_ == UntilClose) {
            state_ = Done;
            return 0;
        }
        state_ = Failed;
        failure_->set(ErrorKind::Truncated, host + " closed the connection before the end of the data");
        return -1;
    }
    if (kind_ != UntilClose) {
        left_ -= (uint64_t)n;
        if (left_ == 0) state_ = kind_ == Chunked ? ChunkEnd : Done;
    }
    return n;
}

}  // namespace http::detail
