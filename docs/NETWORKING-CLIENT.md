# TLS, HTTP and curl

| Part | Where |
|---|---|
| TLS 1.2 client, hashes, signatures | `lib/tls`, contract `lib/tls/include/tls/tls.h` |
| HTTP/1.1 client, cookies, downloads | `lib/http`, contract `lib/http/include/http/http.h` |
| Certificate authorities | `assets/dist/Certificates/ca.pem` → `/System/Library/Certificates/ca.pem` |
| Command line | `userspace/bin/curl` |

## TLS

`tls_connect()` takes a connected TCP socket and gives an encrypted stream or a
sentence that explains why not. There is no switch that turns verification off,
in the library or in `curl`.

* **Protocol**: TLS 1.2 only. Cipher suites: ECDHE (X25519, P-256, P-384, P-521) with
  ECDSA or RSA and AES-128-GCM, AES-256-GCM or ChaCha20-Poly1305. AES-CBC, RSA key
  exchange, SHA-1, MD5 and RSA keys below 2048 bits are refused. Servers that only
  speak TLS 1.3 can not be reached: BearSSL has no TLS 1.3. No renegotiation, no
  session resumption, no client certificates.
* **Library**: BearSSL 0.6, unmodified, in `lib/tls/bearssl`. All its algorithms are
  constant-time. AES-NI, PCLMUL and SSE2 code is chosen at run time after CPUID;
  without AES-NI ChaCha20 is preferred. `lib/tls/flags.mk` switches off BearSSL's own
  access to time and random numbers: they come from `time()` and `getrandom()`.
* **Certificates**: chain to an authority of the store, signatures, validity dates,
  `basicConstraints`, critical extensions and the host name are checked by BearSSL.
  `lib/tls` adds: extended key usage (`serverAuth`), IP addresses
  (`iPAddress` names), and Mozilla's *distrust after* dates. Not checked: revocation
  (CRL, OCSP) and certificate transparency. Name constraints are not evaluated; when
  they are marked critical the certificate is refused.
* **Clock**: when the date is before 2026 the message asks to set the clock instead of
  blaming the server.
* **End of data**: `tls_read()` returns 0 only after the peer's `close_notify`.
  A connection that breaks is an error, so cut-off data is noticed.
* `errno` after a failed `tls_connect()` tells the class (see `tls.h`); `EACCES` means
  that the server could not prove its identity.

### Trust store

`ca.pem` holds the roots of Mozilla's list that are trusted for TLS servers. Its head
names version, source and checksum. To rebuild or update it:

```sh
python3 tools/assets/update_ca.py            # downloads the pinned Ubuntu source package
python3 tools/assets/update_ca.py --check    # compares only
python3 tools/assets/update_ca.py --source ca-certificates_NEW.tar.xz
```

The tool reads Mozilla's `certdata.txt` and never the certificate store of the
build machine, which may contain local proxy certificates. A line
`# Distrust-After: YYYYMMDDHHMMSSZ` before a certificate limits it to server
certificates issued until then. An administrator can append PEM certificates to
the installed file; programs read it once, when they first need it.

## HTTP

```cpp
http::Response r = http::get("https://example.org/");
if (!r.ok()) show(r.status ? r.reason : r.error);
```

* **Errors**: `status == 0` means that there is no complete answer; `kind` and `error`
  say why. Truncated bodies, damaged compression and contradicting lengths are errors.
* **Redirects**: at most `maxRedirects`; 0 returns the redirect itself. 303 and POST
  with 301/302 become GET, 307/308 repeat the request. `Authorization`, `Cookie` and
  `Host` set by the caller are not sent to another origin. From https to http: error.
* **Compression**: gzip and deflate are requested and decoded unless the caller sets
  `Accept-Encoding` or `Range`. `Content-Encoding` stays in the headers. Decoding
  streams through 32 KiB (`inflate.cpp`); `gfx_inflate()` of libgfx was not used,
  because it needs input and output completely in memory.
* **Kept connections**: up to 6 per server and 24 in total, 30 seconds or what the
  server says. Only GET, HEAD, PUT, DELETE and OPTIONS use them, because a request may
  have to be repeated when the server closes the connection at the same moment.
* **Limits**: 64 KiB per header line, 256 headers, 256 KiB in total; the body
  `maxBody` *after* decoding.
* **Waiting**: `timeoutMs` without progress, `totalMs` for everything. `onProgress` is
  called about five times per second while waiting and can cancel. Name resolution
  can not be interrupted; its limit is that of `getaddrinfo()`.
* **URLs**: normal form (RFC 3986), international names become Punycode. Upper case is
  folded for Latin, Greek, Cyrillic and Armenian; names with separate combining
  accents are refused, because there is no Unicode normalisation. Numeric hosts must
  be written as `a.b.c.d`. IPv6 addresses are parsed, but MiniOS has no IPv6.
* **Cookies**: one jar per process. Domain rules, `Secure`, `__Host-` and `__Secure-`
  are enforced, `SameSite` is not (the library does not know which page asks).
  Instead of the public suffix list there is a rule for common second levels
  (`co.uk`) and hosting domains (`github.io`). `setCookieFile()` keeps cookies with a
  date in a file with mode 0600.
* **Downloads**: `http::download()` writes `NAME.part` and renames it when complete.
  A broken transfer is continued with `Range`/`If-Range` when the server names an
  entity tag or date, else started again, up to 6 attempts. The file is stored as the
  server has it, never decompressed.
* **Left out**: proxies, HTTP/2, authentication dialogs, caching, HSTS.

## curl

`-o -O -L -I -i -s -S -f -v -d -H -X -A -m/--max-time -h -V` and their long names,
with the output and exit codes of the original (6 host not found, 7 no connection,
22 HTTP error with `-f`, 28 timeout, 35 TLS, 47 redirects, 60 certificate, …).
Redirecting from https to http is refused with code 47. Other options, `-k` among them,
are errors.

## Tests

```sh
make -C tests/host SUITE=tls          # against OpenSSL servers from Python
make -C tests/host SUITE=http         # library, cookies, downloads, curl
tests/run.py boot --filter network    # curl inside MiniOS against this machine
```

`tests/host/tls/certs.py` creates the certificates (needs the `openssl` program): valid
ones, and expired, future, foreign, self-signed, forged, weak and misused ones. The
suites change single bytes of real handshakes, damage compressed data and answers,
and run with the address and undefined behaviour sanitizers.
