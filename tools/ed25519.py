"""Ed25519 after RFC 8032 (section 5.1), for checking a channel index and making its test vectors.

It is slow and its run time depends on the key, so never sign with a secret key
here: a real index is signed with OpenSSL in CI. Standard library only.
"""
import hashlib

P = 2**255 - 19
ORDER = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, P - 2, P) % P
ROOT = pow(2, (P - 1) // 4, P)  # a square root of -1

# A point is (X, Y, Z, T) with x = X/Z, y = Y/Z and x*y = T/Z.


def _add(a, b):
    e = (a[1] - a[0]) * (b[1] - b[0]) % P
    f = (a[1] + a[0]) * (b[1] + b[0]) % P
    g = 2 * a[3] * b[3] * D % P
    h = 2 * a[2] * b[2] % P
    i, j, k, m = f - e, h - g, h + g, f + e
    return i * j % P, k * m % P, j * k % P, i * m % P


def _times(number, point):
    total = (0, 1, 1, 0)
    while number:
        if number & 1:
            total = _add(total, point)
        point = _add(point, point)
        number >>= 1
    return total


def _same(a, b):
    return (a[0] * b[2] - b[0] * a[2]) % P == 0 and (a[1] * b[2] - b[1] * a[2]) % P == 0


def _x(y, sign):
    square = (y * y - 1) * pow(D * y * y + 1, P - 2, P) % P
    x = pow(square, (P + 3) // 8, P)
    if (x * x - square) % P:
        x = x * ROOT % P
    if (x * x - square) % P or (not x and sign):
        return None
    return P - x if x & 1 != sign else x


def _decode(data):
    number = int.from_bytes(data, 'little')
    y = number & ((1 << 255) - 1)
    x = _x(y, number >> 255) if y < P else None
    return None if x is None else (x, y, 1, x * y % P)


def _encode(point):
    inverse = pow(point[2], P - 2, P)
    x, y = point[0] * inverse % P, point[1] * inverse % P
    return (y | (x & 1) << 255).to_bytes(32, 'little')


_BASE_Y = 4 * pow(5, P - 2, P) % P
BASE = (_x(_BASE_Y, 0), _BASE_Y, 1, _x(_BASE_Y, 0) * _BASE_Y % P)


def _hash(*parts):
    return int.from_bytes(hashlib.sha512(b''.join(parts)).digest(), 'little') % ORDER


def _expand(secret):
    digest = hashlib.sha512(secret).digest()
    scalar = int.from_bytes(digest[:32], 'little') & ((1 << 254) - 8) | 1 << 254
    return scalar, digest[32:]


def public_key(secret):
    return _encode(_times(_expand(secret)[0], BASE))


def sign(secret, message):
    """Only for test keys: see the module's description."""
    scalar, prefix = _expand(secret)
    public = _encode(_times(scalar, BASE))
    nonce = _hash(prefix, message)
    point = _encode(_times(nonce, BASE))
    return point + ((nonce + _hash(point, public, message) * scalar) % ORDER).to_bytes(32, 'little')


def verify(public, message, signature):
    if len(public) != 32 or len(signature) != 64:
        return False
    key, point = _decode(public), _decode(signature[:32])
    number = int.from_bytes(signature[32:], 'little')
    if key is None or point is None or number >= ORDER:
        return False
    return _same(_times(number, BASE), _add(point, _times(_hash(signature[:32], public, message), key)))
