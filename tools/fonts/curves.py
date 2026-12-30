"""Exact reduction of cyclic cubic Bezier contours on an integer grid."""

from math import gcd, isqrt


def line(a, b):
    return a, a, b, b


def is_line(c):
    return c[0] == c[1] and c[2] == c[3]


def signed_area20(path):
    """Integrate 10 * (x dy - y dx) on the cubics, without flattening."""
    def cross(a, b):
        return a[0]*b[1] - a[1]*b[0]

    return sum(6*(cross(a,b) + cross(c,d)) + cross(a,d)
               + 3*(cross(a,c) + cross(b,c) + cross(b,d)) for a,b,c,d in path)


def flat(c):
    """A straight locus is replaceable only if its parameter never turns back."""
    a, b, d, e = c
    x, y = e[0] - a[0], e[1] - a[1]
    if not (x or y):
        return False
    if x * (b[1] - a[1]) != y * (b[0] - a[0]) or x * (d[1] - a[1]) != y * (d[0] - a[0]):
        return False
    k = 0 if x else 1
    sign = 1 if e[k] > a[k] else -1
    u, v, w = (sign * (c[j + 1][k] - c[j][k]) for j in range(3))
    # Derivative / 3 = u(1-t)^2 + 2vt(1-t) + wt^2.
    return u >= 0 and w >= 0 and (v >= 0 or v * v <= u * w)


def combine(left, right):
    """Invert subdivision. Matching tangents alone never certify a join."""
    a, b, c, p = left
    _, d, e, f = right
    if a == f:
        return None
    if is_line(left) or is_line(right):
        if is_line(left) and is_line(right):
            x, y = p[0] - a[0], p[1] - a[1]
            u, v = f[0] - p[0], f[1] - p[1]
            if x * v == y * u and x * u + y * v > 0:
                return line(a, f)
        return None

    # The two derivatives at the knot have ratio t : (1-t). At a
    # stationary knot use the second derivatives and their squared ratio.
    x, y = p[0] - c[0], p[1] - c[1]
    u, v = d[0] - p[0], d[1] - p[1]
    stationary = not (x or y or u or v)
    if stationary:
        x, y = b[0] - p[0], b[1] - p[1]
        u, v = e[0] - p[0], e[1] - p[1]
    if x * v != y * u or x * u + y * v <= 0:
        return None
    l, r = (abs(x), abs(u)) if x else (abs(y), abs(v))
    if stationary:
        k = gcd(l, r)
        l, r = l // k, r // k
        if isqrt(l)**2 != l or isqrt(r)**2 != r:
            return None
        l, r = isqrt(l), isqrt(r)

    # Verify every intermediate de Casteljau control using integer products.
    n = l + r
    handles = []
    for i in (0, 1):
        ab = b[i] * n - a[i] * r
        ef = e[i] * n - f[i] * l
        middle = c[i] * n - b[i] * r
        if (ab * r * r + ef * l * l != middle * r * n or
                middle * r != (d[i] * n - e[i] * l) * l or
                c[i] * r + d[i] * l != n * p[i]):
            return None
        if ab % l or ef % r:
            raise ValueError("An exact join needs a finer grid")
        handles.append((ab // l, ef // r))
    return a, (handles[0][0], handles[1][0]), (handles[0][1], handles[1][1]), f


def reduce_contour(curves, stats):
    """Keep the native start unless the node at the seam itself is redundant."""
    out = []
    for edge in curves:
        if edge[0] == edge[1] == edge[2] == edge[3]:
            stats["constant"] += 1
            continue
        if not is_line(edge) and flat(edge):
            stats["straightened"] += 1
            edge = line(edge[0], edge[3])
        out.append(edge)
    if not out:
        raise ValueError("Empty contour")
    if any(c[3] != out[(i + 1) % len(out)][0] for i, c in enumerate(out)):
        raise ValueError("Open contour")
    # Revisit both neighbours of each merge, including across the seam.
    i, unchanged = 0, 0
    while unchanged < len(out):
        j = (i + 1) % len(out)
        merged = combine(out[i], out[j])
        if merged is None:
            i, unchanged = j, unchanged + 1
            continue
        stats["linear" if is_line(merged) else "curved"] += 1
        if not j:
            stats["seam"] += 1
        out[i] = merged
        del out[j]
        i, unchanged = ((i - 1 if j else -2) % len(out)), 0
    return out
