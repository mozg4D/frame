"""Resolve adjacent knots on the subgrid before optional cubic fitting."""

from collections import Counter
from math import dist, hypot


def translate(p, a, b):
    return p[0] - a[0] + b[0], p[1] - a[1] + b[1]


def spaced(paths, height, collapse=True, bias=(0, 0)):
    """Map each input edge to a translated-handle edge or a constant point.

    The maximum control displacement bounds the whole change. A removed
    span must fit wholly in the error ball around its replacement knot.
    Only adjacent knots can merge. Shared contacts must stay in lockstep.
    """
    limit = height * .005
    gap = 2 * limit
    nodes = Counter(e[0] for path in paths for e in path)
    groups = {p: ((p,), ()) for p in nodes}
    pos = {p: p for p in nodes}
    removed = set()
    if collapse:
        for path in paths:
            remaining = len(path)
            for edge in sorted(path, key=lambda s: dist(s[0], s[3])):
                a, b = edge[0], edge[3]
                if dist(a, b) >= gap or remaining <= 3:
                    break
                if nodes[a] > 1 or nodes[b] > 1:
                    continue
                members = groups[a][0] + groups[b][0]
                controls = groups[a][1] + edge[1:3] + groups[b][1]
                group = members + controls
                u, v = max(((p, q) for p in group for q in group), key=lambda t: dist(*t))
                midpoint = ((u[0]+v[0])//2, (u[1]+v[1])//2)
                room = limit - max(dist(p, midpoint) for p in group)
                if room < 0:
                    continue
                if room >= 2 and bias != (0, 0):
                    step = (room - 1) / hypot(*bias)
                    midpoint = (midpoint[0] + round(bias[0]*step),
                                midpoint[1] + round(bias[1]*step))
                removed.add(edge)
                for p in members:
                    pos[p] = midpoint
                    groups[p] = members, controls
                remaining -= 1

    # A corner, contact or tiny triangle may need both knots. Separate
    # them within their respective displacement budgets, checking closure.
    links = [(e[0], e[3]) for path in paths for e in path if e not in removed]
    for _ in range(20):
        changed = False
        for a, b in links:
            if dist(pos[a], pos[b]) >= gap:
                continue
            for origin, other, part in ((a, b, .5), (b, a, 1), (a, b, 1)):
                u, v = pos[origin], pos[other]
                size = dist(u, v)
                if size >= gap or not size:
                    continue
                step = (gap+1-size)*part/size
                x, y = u[0]+(u[0]-v[0])*step, u[1]+(u[1]-v[1])*step
                members, controls = groups[origin]
                group = members + controls
                for p in group:
                    d = hypot(x-p[0], y-p[1])
                    if d > limit-1:
                        x = p[0]+(x-p[0])*(limit-1)/d
                        y = p[1]+(y-p[1])*(limit-1)/d
                new = round(x), round(y)
                if new != u and all(dist(new, p) <= limit for p in group):
                    for p in members:
                        pos[p] = new
                    changed = True
        if not changed:
            break
    result = []
    error = 0.
    for path in paths:
        new = []
        for edge in path:
            a, b, c, d = edge
            if edge in removed:
                error = max(error, max(dist(p, pos[a]) for p in edge))
                continue
            p, q = pos[a], pos[d]
            new.append((p, translate(b,a,p), translate(c,d,q), q))
            error = max(error, dist(a,p), dist(d,q))
        result.append(new)
    if error > limit:
        raise ValueError("Spacing exceeds the displacement budget")
    return result, error


def too_close(paths, height):
    return any(dist(edge[0], edge[3])*100 < height for path in paths for edge in path)


def prepare_spacing(paths, height, library, stats):
    if not too_close(paths, height):
        return paths, 0.
    import ctypes as ct
    from curves import reduce_contour, signed_area20

    clear = library.checkSpacing
    clear.argtypes = (ct.POINTER(ct.c_double), ct.c_int, ct.POINTER(ct.c_ubyte))
    clear.restype = ct.c_int
    old = {e for path in paths for e in path}
    starts = {e[:2] for e in old}
    ends = {e[2:] for e in old}
    # Try the midpoint first. Use remaining error to clear nearby strokes
    # only if the midpoint fails, then try spacing without a collapse.
    for bias in ((0, 0), (0, 1), (0, -1), (1, 0), (-1, 0), (1, 1), (-1, -1), (-1, 1), (1, -1), None):
        new, error = spaced(paths, height, bias is not None, bias)
        if too_close(new, height):
            continue
        new = [reduce_contour(path, Counter()) for path in new]
        if any(signed_area20(a) * signed_area20(b) <= 0 for a, b in zip(paths, new)):
            continue
        spans = [e for path in new for e in path]
        n = len(spans)
        flags = (ct.c_ubyte * n)(*(0 if e in old else
                                   1 | (int(e[:2] in starts) << 1) | (int(e[2:] in ends) << 2)
                                   for e in spans))
        coords = (ct.c_double * (8*n))(*(v for e in spans for p in e for v in p))
        if clear(coords, n, flags):
            stats["spacingRemoved"] += sum(map(len, paths)) - n
            stats["spacingGlyphs"] += 1
            if bias != (0, 0):
                stats["alternate"] += 1
            return new, error
    raise ValueError("Cannot clear the minimum knot spacing safely")
