#!/usr/bin/env python3
"""ECDSA over NIST P-256 with SHA-256 for signing packages on the build machine.

Deterministic nonces (RFC 6979), so equal input gives equal signatures.  This is
plain Python and does not run in constant time: use it on a machine where nobody
measures it, never inside a service.

    p256.py             run the test vectors of RFC 6979
"""
import hashlib
import hmac
import secrets

P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
B = 0x5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B
G = (0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296,
     0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5)


# Points are (X, Y, Z) with x = X / Z^2, y = Y / Z^3; Z = 0 is infinity.
def _double(p):
    x, y, z = p
    if not z:
        return p
    delta, gamma = z * z % P, y * y % P
    beta = x * gamma % P
    alpha = 3 * (x - delta) * (x + delta) % P
    x3 = (alpha * alpha - 8 * beta) % P
    return x3, (alpha * (4 * beta - x3) - 8 * gamma * gamma) % P, 2 * y * z % P


def _add(p, q):
    if not p[2]:
        return q
    if not q[2]:
        return p
    z1, z2 = p[2] * p[2] % P, q[2] * q[2] % P
    u1, u2 = p[0] * z2 % P, q[0] * z1 % P
    s1, s2 = p[1] * z2 * q[2] % P, q[1] * z1 * p[2] % P
    if u1 == u2:
        return _double(p) if s1 == s2 else (1, 1, 0)
    h, r = u2 - u1, s2 - s1
    h2 = h * h % P
    h3, v = h * h2 % P, u1 * h2 % P
    x3 = (r * r - h3 - 2 * v) % P
    return x3, (r * (v - x3) - s1 * h3) % P, h * p[2] * q[2] % P


def _multiply(k, point):
    result, addend = (1, 1, 0), (point[0], point[1], 1)
    for bit in bin(k)[2:]:
        result = _double(result)
        if bit == "1":
            result = _add(result, addend)
    return result


def _affine(p):
    if not p[2]:
        return None
    inverse = pow(p[2], -1, P)
    return p[0] * inverse * inverse % P, p[1] * inverse ** 3 % P


def generate():
    """A new private key (an integer)."""
    return secrets.randbelow(N - 1) + 1


def public_key(d):
    """65 bytes: 04 || x || y."""
    if not 0 < d < N:
        raise ValueError("invalid private key")
    x, y = _affine(_multiply(d, G))
    return b"\x04" + x.to_bytes(32, "big") + y.to_bytes(32, "big")


def _nonces(d, digest):
    """RFC 6979, section 3.2."""
    x = d.to_bytes(32, "big")
    h = (int.from_bytes(digest, "big") % N).to_bytes(32, "big")
    v, k = b"\1" * 32, b"\0" * 32
    for separator in (b"\0", b"\1"):
        k = hmac.new(k, v + separator + x + h, hashlib.sha256).digest()
        v = hmac.new(k, v, hashlib.sha256).digest()
    while True:
        v = hmac.new(k, v, hashlib.sha256).digest()
        candidate = int.from_bytes(v, "big")
        if 0 < candidate < N:
            yield candidate
        k = hmac.new(k, v + b"\0", hashlib.sha256).digest()
        v = hmac.new(k, v, hashlib.sha256).digest()


def sign(d, data):
    """64 bytes r || s over the SHA-256 hash of data."""
    if not 0 < d < N:
        raise ValueError("invalid private key")
    digest = hashlib.sha256(data).digest()
    e = int.from_bytes(digest, "big")
    for k in _nonces(d, digest):
        r = _affine(_multiply(k, G))[0] % N
        s = pow(k, -1, N) * (e + r * d) % N
        if r and s:
            return r.to_bytes(32, "big") + s.to_bytes(32, "big")


def verify(public, data, signature):
    if len(public) != 65 or public[0] != 4 or len(signature) != 64:
        return False
    x, y = int.from_bytes(public[1:33], "big"), int.from_bytes(public[33:], "big")
    r, s = int.from_bytes(signature[:32], "big"), int.from_bytes(signature[32:], "big")
    if x >= P or y >= P or (y * y - (x * x * x - 3 * x + B)) % P or not (0 < r < N and 0 < s < N):
        return False
    e = int.from_bytes(hashlib.sha256(data).digest(), "big")
    w = pow(s, -1, N)
    point = _affine(_add(_multiply(e * w % N, G), _multiply(r * w % N, (x, y))))
    return point is not None and point[0] % N == r


def self_test():
    d = 0xC9AFA9D845BA75166B5C215767B1D6934E50C3DB36E89B127B8A622B120F6721
    public = public_key(d)
    assert public.hex().upper() == (
        "0460FED4BA255A9D31C961EB74C6356D68C049B8923B61FA6CE669622E60F29FB6"
        "7903FE1008B8BC99A41AE9E95628BC64F2F1B20C2D7E9F5177A3C294D4462299")
    for message, k, r, s in (
            (b"sample", "A6E3C57DD01ABE90086538398355DD4C3B17AA873382B0F24D6129493D8AAD60",
             "EFD48B2AACB6A8FD1140DD9CD45E81D69D2C877B56AAF991C34D0EA84EAF3716",
             "F7CB1C942D657C41D436C7A1B6E29F65F3E900DBB9AFF4064DC4AB2F843ACDA8"),
            (b"test", "D16B6AE827F17175E040871A1C7EC3500192C4C92677336EC2537ACAEE0008E0",
             "F1ABB023518351CD71D881567B1EA663ED3EFCF6C5132B354F28D3B0B7D38367",
             "019F4113742A2B14BD25926B49C649155F267E60D3814B4C0CC84250E46F0083")):
        assert "%064X" % next(_nonces(d, hashlib.sha256(message).digest())) == k
        signature = sign(d, message)
        assert signature.hex().upper() == r + s
        assert verify(public, message, signature)
        assert not verify(public, message + b"x", signature)
        for i in (0, 31, 32, 63):
            bad = bytearray(signature)
            bad[i] ^= 1
            assert not verify(public, message, bytes(bad))
    assert not verify(public, b"sample", bytes(64))
    bad = bytearray(public)
    bad[64] ^= 1                                # not on the curve
    assert not verify(bytes(bad), b"sample", sign(d, b"sample"))
    assert _affine(_multiply(N, G)) is None
    for _ in range(5):
        d = generate()
        message = secrets.token_bytes(50)
        assert verify(public_key(d), message, sign(d, message))


if __name__ == "__main__":
    self_test()
    print("p256: all vectors match")
