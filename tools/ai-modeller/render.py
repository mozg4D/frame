#!/usr/bin/env python3
"""CPU-only orthographic previews of evaluated Frame geometry and cubic cages.

This is an offline authoring helper. It does not replace Frame's renderer or
surface evaluator. Geometry is supplied by the native-kernel adapter as JSON.
Only NumPy and Pillow are required; no display, browser, GPU, or graphics driver
is used. World coordinates are X right, Y up, Z forward. The helper's front view
looks from +Z, unlike the editor's historical named-view convention.

Camera JSON accepts {"views": {"front": {"direction": [0, 0, 1],
"up": [0, 1, 0], "target": [0, 0, 0], "span": 100,
"reference": {"path": "front.png", "opacity": 0.35}}}}.
Direction points from the target toward the viewer; span is the vertical extent
in world units. Reference images occupy the full image rectangle. An explicit
camera is required for measured comparisons: automatic framing is only a preview.
Diagnostic lighting is the default. Optional studio lighting uses the same
surface normals with approximate GGX material response and broad light sources;
it is a material preview, not a match for Frame's native PBR renderer.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image, ImageDraw, ImageFont


VIEW_DIRECTIONS = {
    "front": ([0, 0, 1], [0, 1, 0]),
    "back": ([0, 0, -1], [0, 1, 0]),
    "right": ([1, 0, 0], [0, 1, 0]),
    "left": ([-1, 0, 0], [0, 1, 0]),
    "top": ([0, 1, 0], [0, 0, -1]),
    "bottom": ([0, -1, 0], [0, 0, 1]),
    "three-quarter": ([1, 0.65, 1], [0, 1, 0]),
}
BACKGROUND = np.array([246, 247, 249], dtype=np.uint8)
CAGE_COLOR = np.array([20, 91, 135], dtype=np.uint8)
CONTROL_COLOR = np.array([217, 82, 43], dtype=np.uint8)
HANDLE_COLOR = np.array([103, 69, 150], dtype=np.uint8)


def finite_vec(value: Any, length: int, name: str) -> np.ndarray:
    result = np.asarray(value, dtype=np.float64)
    if result.shape != (length,) or not np.isfinite(result).all():
        raise ValueError(f"{name} must contain {length} finite numbers")
    return result


def normalized(value: np.ndarray, name: str) -> np.ndarray:
    norm = float(np.linalg.norm(value))
    if norm <= 1e-14:
        raise ValueError(f"{name} must be nonzero")
    return value / norm


def color_to_linear(rgb: np.ndarray) -> np.ndarray:
    return np.where(rgb <= 0.04045, rgb / 12.92, ((rgb + 0.055) / 1.055) ** 2.4)


def color_to_srgb(rgb: np.ndarray) -> np.ndarray:
    rgb = np.clip(rgb, 0.0, 1.0)
    return np.where(rgb <= 0.0031308, rgb * 12.92, 1.055 * rgb ** (1 / 2.4) - 0.055)


@dataclass
class Camera:
    direction: np.ndarray
    right: np.ndarray
    up: np.ndarray
    target: np.ndarray
    span: float
    width: int
    height: int
    explicit: bool

    @property
    def pixels_per_unit(self) -> float:
        return self.height / self.span

    def project(self, points: np.ndarray) -> np.ndarray:
        relative = np.asarray(points, dtype=np.float64) - self.target
        return np.column_stack((
            relative @ self.right * self.pixels_per_unit + self.width / 2,
            self.height / 2 - relative @ self.up * self.pixels_per_unit,
            relative @ self.direction,
        ))

    def describe(self) -> dict[str, Any]:
        return {
            "projection": "orthographic",
            "direction": self.direction.tolist(),
            "up": self.up.tolist(),
            "target": self.target.tolist(),
            "span": self.span,
            "width": self.width,
            "height": self.height,
            "pixelsPerUnit": self.pixels_per_unit,
            "explicit": self.explicit,
        }


def make_camera(name: str, points: np.ndarray, width: int, height: int,
                settings: dict[str, Any] | None = None) -> Camera:
    settings = settings or {}
    if name not in VIEW_DIRECTIONS and "direction" not in settings:
        raise ValueError(f"Unknown view {name!r}; supply its direction in --camera-json")
    direction, up = VIEW_DIRECTIONS.get(name, VIEW_DIRECTIONS["front"])
    direction = normalized(finite_vec(settings.get("direction", direction), 3,
                                      f"{name}.direction"), f"{name}.direction")
    up = normalized(finite_vec(settings.get("up", up), 3, f"{name}.up"), f"{name}.up")
    right = normalized(np.cross(up, direction), f"{name}.right (up must not parallel direction)")
    up = normalized(np.cross(direction, right), f"{name}.up")
    # Projection-space centering avoids excess margins for long diagonal models.
    basis = np.column_stack((right, up, direction))
    projected = points @ basis
    low, high = projected.min(axis=0), projected.max(axis=0)
    center = ((low + high) / 2) @ basis.T
    target = finite_vec(settings.get("target", center), 3, f"{name}.target")
    extent = np.max(np.abs((points - target) @ basis), axis=0) * 2
    automatic_span = max(float(extent[1]), float(extent[0]) * height / width, 1e-3) * 1.18
    span = float(settings.get("span", automatic_span))
    if not math.isfinite(span) or span <= 0:
        raise ValueError(f"{name}.span must be a positive finite number")
    return Camera(direction, right, up, target, span, width, height,
                  "span" in settings and "target" in settings)


def part_arrays(part: dict[str, Any]) -> tuple[np.ndarray, np.ndarray]:
    vertices = np.asarray(part.get("vertices", []), dtype=np.float64)
    if vertices.size == 0:
        vertices = np.empty((0, 3), dtype=np.float64)
    if vertices.ndim != 2 or vertices.shape[1] != 3 or not np.isfinite(vertices).all():
        raise ValueError(f"Part {part.get('id', '?')}: vertices must be finite Nx3 coordinates")
    raw_faces = np.asarray(part.get("faces", []))
    if raw_faces.size == 0:
        faces = np.empty((0, 3), dtype=np.int64)
    else:
        if raw_faces.ndim != 2 or raw_faces.shape[1] != 3:
            raise ValueError(f"Part {part.get('id', '?')}: faces must be triangular")
        faces = raw_faces.astype(np.int64)
        if not np.array_equal(faces, raw_faces):
            raise ValueError(f"Part {part.get('id', '?')}: face indices must be integers")
        if faces.min() < 0 or faces.max() >= len(vertices):
            raise ValueError(f"Part {part.get('id', '?')}: face index out of bounds")
    return vertices, faces


def curve_geometry(part: dict[str, Any], curve: dict[str, Any],
                   pixels_per_unit: float = 1.0) -> np.ndarray:
    controls = part.get("controls", {})
    a, b = str(curve.get("a", "")), str(curve.get("b", ""))
    if a in controls and b in controls and "ha" in curve and "hb" in curve:
        p0 = finite_vec(controls[a], 3, f"Control {a}")
        p3 = finite_vec(controls[b], 3, f"Control {b}")
        p1 = p0 + finite_vec(curve["ha"], 3, "Curve ha")
        p2 = p3 + finite_vec(curve["hb"], 3, "Curve hb")
        polygon_length = (np.linalg.norm(p1 - p0) + np.linalg.norm(p2 - p1)
                          + np.linalg.norm(p3 - p2))
        count = max(12, int(math.ceil(polygon_length * pixels_per_unit / 1.25)))
        t = np.linspace(0, 1, count + 1)[:, None]
        return (1 - t) ** 3 * p0 + 3 * (1 - t) ** 2 * t * p1 + 3 * (1 - t) * t ** 2 * p2 + t ** 3 * p3
    points = np.asarray(curve.get("points", []), dtype=np.float64)
    if points.size == 0:
        return np.empty((0, 3), dtype=np.float64)
    if points.ndim != 2 or points.shape[1] != 3 or not np.isfinite(points).all():
        raise ValueError("Curve points must be finite Nx3 coordinates")
    return points


def active_free_handles(part: dict[str, Any]):
    """Frame exposes a free in/out handle only when no segment owns that side."""
    controls = part.get("controls", {})
    incoming = {str(curve.get("b", "")) for curve in part.get("curves", [])}
    outgoing = {str(curve.get("a", "")) for curve in part.get("curves", [])}
    for key, handles in part.get("freeHandles", {}).items():
        if key not in controls:
            raise ValueError(f"Free handles reference missing control {key}")
        start = finite_vec(controls[key], 3, f"Control {key}")
        for side, occupied in (("in", incoming), ("out", outgoing)):
            if side in handles and key not in occupied:
                yield start, start + finite_vec(handles[side], 3, f"Free handle {key}.{side}")


def scene_points(scene: dict[str, Any], handles: bool = False) -> np.ndarray:
    groups = []
    for part in scene.get("parts", []):
        vertices, _ = part_arrays(part)
        if len(vertices):
            groups.append(vertices)
        controls = part.get("controls", {})
        if controls:
            groups.append(np.array([finite_vec(p, 3, f"Control {key}")
                                    for key, p in controls.items()]))
        for curve in part.get("curves", []):
            samples = curve_geometry(part, curve)
            if len(samples):
                groups.append(samples)
            if handles:
                for endpoint, handle in (("a", "ha"), ("b", "hb")):
                    key = str(curve.get(endpoint, ""))
                    if key in controls and handle in curve:
                        groups.append(np.array([finite_vec(controls[key], 3, "Control") +
                                                finite_vec(curve[handle], 3, "Handle")]))
        if handles:
            groups.extend(np.array([end]) for _, end in active_free_handles(part))
    if not groups:
        raise ValueError("The scene has no geometry or control points")
    return np.concatenate(groups)


def material_entry(scene: dict[str, Any], part: dict[str, Any]) -> dict[str, Any]:
    material = part.get("material", 0)
    materials = scene.get("materials", [])
    if isinstance(material, str):
        candidates = [m for m in materials if m.get("name") == material]
        entry = candidates[0] if candidates else {}
    elif isinstance(material, int) and 0 <= material < len(materials):
        entry = materials[material]
    else:
        entry = {}
    return entry


def material_color(scene: dict[str, Any], part: dict[str, Any]) -> np.ndarray:
    entry = material_entry(scene, part)
    color = finite_vec(entry.get("color", part.get("color", [0.63, 0.7, 0.75])), 3,
                       "Material color")
    if np.any(color < 0) or np.any(color > 1):
        raise ValueError("Material color components must be in [0, 1]")
    return color_to_linear(color)


@dataclass
class StudioLighting:
    directions: np.ndarray
    halves: np.ndarray
    radiance: np.ndarray
    source_widths: np.ndarray
    view_dot_half: np.ndarray
    view: np.ndarray


def make_studio_lighting(camera: Camera) -> StudioLighting:
    # A distant key, broad fill, and overhead source move with the inspection
    # camera. Their angular widths broaden the GGX lobe without painting image
    # space highlights or changing any mesh position, normal, or depth value.
    directions = np.array([
        normalized(camera.direction * 0.72 - camera.right * 0.55 + camera.up * 0.68, "Studio key"),
        normalized(camera.direction * 0.48 + camera.right * 0.80 + camera.up * 0.16, "Studio fill"),
        normalized(camera.direction * 0.10 + camera.right * 0.16 + camera.up, "Studio overhead"),
    ])
    halves = directions + camera.direction
    halves /= np.linalg.norm(halves, axis=1)[:, None]
    return StudioLighting(
        directions=directions, halves=halves,
        radiance=np.array([[2.6, 2.6, 2.6], [1.05, 1.05, 1.05], [1.35, 1.35, 1.35]]),
        source_widths=np.array([0.11, 0.20, 0.15]),
        view_dot_half=np.clip(halves @ camera.direction, 0, 1), view=camera.direction,
    )


def studio_material(scene: dict[str, Any], part: dict[str, Any]) -> tuple[float, float]:
    entry = material_entry(scene, part)
    values = []
    for name, default in (("roughness", 0.6), ("metallic", 0.0)):
        value = float(entry.get(name, default))
        if not math.isfinite(value) or not 0 <= value <= 1:
            raise ValueError(f"Material {name} must be a finite number in [0, 1]")
        values.append(value)
    return values[0], values[1]


def studio_color(normals: np.ndarray, base: np.ndarray, lights: StudioLighting,
                 roughness: float, metallic: float) -> np.ndarray:
    """Approximate energy-conserving diffuse + GGX/Smith/Schlick response.

    Source widths are folded into microfacet roughness for smooth, inexpensive
    broad-light highlights. This omits shadowing between objects, environment
    maps, and multiple scattering; it only exposes the actual surface shape.
    """
    nl = np.clip(normals @ lights.directions.T, 0, 1)
    nv = np.clip(normals @ lights.view, 1e-6, 1)[:, None]
    nh = np.clip(normals @ lights.halves.T, 0, 1)
    alpha2 = np.minimum(1.0, max(roughness, 0.02) ** 4 + lights.source_widths ** 2)
    distribution = alpha2 / (math.pi * (1 + nh ** 2 * (alpha2 - 1)) ** 2)
    geometry_view = 2 * nv / (nv + np.sqrt(alpha2 + (1 - alpha2) * nv ** 2))
    geometry_light = 2 * nl / (nl + np.sqrt(alpha2 + (1 - alpha2) * nl ** 2))
    f0 = 0.04 * (1 - metallic) + base * metallic
    fresnel = f0[None, :] + (1 - f0[None, :]) * (1 - lights.view_dot_half[:, None]) ** 5
    diffuse = base[None, :] * (1 - fresnel) * (1 - metallic) / math.pi
    # NoL cancels the BRDF denominator here; Smith's light term tends to zero
    # at grazing incidence. This avoids unstable divisions at either horizon.
    specular = distribution * geometry_view * geometry_light / (4 * nv)
    linear = (nl @ (diffuse * lights.radiance)
              + specular @ (fresnel * lights.radiance))
    # A neutral studio environment remains visible in polished metal between
    # the brighter sources; metals have no diffuse base-color contribution.
    linear += 0.16 * base * (1 - metallic) + 0.30 * f0
    # Fixed exposure and a simple shoulder keep HDR highlights finite in SDR.
    linear = np.maximum(linear * 1.25, 0)
    return color_to_srgb(linear / (1 + linear))


def shading_normals(part: dict[str, Any], vertices: np.ndarray, faces: np.ndarray,
                    mode: str) -> np.ndarray:
    raw = np.cross(vertices[faces[:, 1]] - vertices[faces[:, 0]],
                   vertices[faces[:, 2]] - vertices[faces[:, 0]])
    if mode != "flat" and part.get("cornerNormals") is not None:
        normals = np.asarray(part["cornerNormals"], dtype=np.float64)
        if normals.shape != (len(faces), 3, 3) or not np.isfinite(normals).all():
            raise ValueError("cornerNormals must contain three finite normals per face")
        return normals
    if mode in ("auto", "smooth"):
        # This is preview shading only. Native per-corner normals should be
        # supplied to reproduce authored crease/seam shading exactly; averaging
        # does not infer those edges and never changes the evaluated positions.
        normals = np.zeros_like(vertices)
        for corner in range(3):
            np.add.at(normals, faces[:, corner], raw)
        lengths = np.linalg.norm(normals, axis=1)
        normals /= np.maximum(lengths[:, None], 1e-15)
        return normals[faces]
    raw /= np.maximum(np.linalg.norm(raw, axis=1)[:, None], 1e-15)
    return np.repeat(raw[:, None, :], 3, axis=1)


def raster_triangle(projected: np.ndarray, normals: np.ndarray,
                    base: np.ndarray, camera: Camera, image: np.ndarray,
                    depth: np.ndarray, mask: np.ndarray, silhouette: bool = False,
                    studio: StudioLighting | None = None,
                    surface_material: tuple[float, float] = (0.6, 0.0)) -> None:
    x0 = max(0, int(math.ceil(float(projected[:, 0].min()) - 0.5)))
    x1 = min(camera.width - 1, int(math.floor(float(projected[:, 0].max()) - 0.5)))
    y0 = max(0, int(math.ceil(float(projected[:, 1].min()) - 0.5)))
    y1 = min(camera.height - 1, int(math.floor(float(projected[:, 1].max()) - 0.5)))
    if x0 > x1 or y0 > y1:
        return
    a, b, c = projected
    denominator = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1])
    if abs(denominator) < 1e-12:
        return
    xx = np.arange(x0, x1 + 1, dtype=np.float64)[None, :] + 0.5
    yy = np.arange(y0, y1 + 1, dtype=np.float64)[:, None] + 0.5
    wa = ((b[1] - c[1]) * (xx - c[0]) + (c[0] - b[0]) * (yy - c[1])) / denominator
    wb = ((c[1] - a[1]) * (xx - c[0]) + (a[0] - c[0]) * (yy - c[1])) / denominator
    wc = 1 - wa - wb
    zz = wa * a[2] + wb * b[2] + wc * c[2]
    depth_region = depth[y0:y1 + 1, x0:x1 + 1]
    visible = ((wa >= -1e-9) & (wb >= -1e-9) & (wc >= -1e-9) & (zz > depth_region))
    if not visible.any():
        return
    depth_region[visible] = zz[visible]
    mask[y0:y1 + 1, x0:x1 + 1][visible] = True
    if silhouette:
        image[y0:y1 + 1, x0:x1 + 1][visible] = 20
        return
    n = (wa[visible, None] * normals[0] + wb[visible, None] * normals[1]
         + wc[visible, None] * normals[2])
    n /= np.maximum(np.linalg.norm(n, axis=1)[:, None], 1e-15)
    n *= np.where(n @ camera.direction < 0, -1.0, 1.0)[:, None]
    if studio is None:
        key = normalized(camera.direction * 0.8 - camera.right * 0.45 + camera.up * 0.75, "Light")
        fill = normalized(camera.direction * 0.45 + camera.right * 0.8 + camera.up * 0.15, "Light")
        intensity = 0.23 + 0.62 * np.maximum(n @ key, 0) + 0.15 * np.maximum(n @ fill, 0)
        rgb = color_to_srgb(base[None, :] * intensity[:, None])
    else:
        rgb = studio_color(n, base, studio, *surface_material)
    image[y0:y1 + 1, x0:x1 + 1][visible] = np.rint(rgb * 255).astype(np.uint8)


def draw_samples(samples: np.ndarray, camera: Camera, image: np.ndarray,
                 depth: np.ndarray, color: np.ndarray, radius: float,
                 depth_bias: float, xray: bool = False) -> int:
    """Stamp subpixel samples, depth-testing every covered pixel independently."""
    if not len(samples):
        return 0
    projected = camera.project(samples)
    center_x = np.floor(projected[:, 0]).astype(np.int64)
    center_y = np.floor(projected[:, 1]).astype(np.int64)
    extent = math.ceil(radius)
    written = 0
    for dy in range(-extent, extent + 1):
        for dx in range(-extent, extent + 1):
            px, py = center_x + dx, center_y + dy
            distance = np.hypot(px + 0.5 - projected[:, 0], py + 0.5 - projected[:, 1])
            keep = ((px >= 0) & (px < camera.width) & (py >= 0) &
                    (py < camera.height) & (distance <= radius))
            if not keep.any():
                continue
            px, py, zz = px[keep], py[keep], projected[keep, 2]
            visible = np.ones(len(px), dtype=bool) if xray else zz >= depth[py, px] - depth_bias
            image[py[visible], px[visible]] = color
            written += int(visible.sum())
    return written


def draw_polyline(points: np.ndarray, camera: Camera, image: np.ndarray,
                  depth: np.ndarray, color: np.ndarray, radius: float,
                  depth_bias: float, xray: bool = False) -> None:
    if len(points) < 2:
        return
    projected = camera.project(points)
    for i in range(len(points) - 1):
        screen_length = np.linalg.norm(projected[i + 1, :2] - projected[i, :2])
        count = max(1, int(math.ceil(screen_length * 2)))
        # Clipping the parameter range avoids allocating huge off-screen lines.
        p, q = projected[i, :2], projected[i + 1, :2]
        lower, upper = 0.0, 1.0
        for axis, limit in ((0, camera.width), (1, camera.height)):
            delta = q[axis] - p[axis]
            if abs(delta) < 1e-12:
                if p[axis] < -radius or p[axis] > limit + radius:
                    lower, upper = 1.0, 0.0
                    break
            else:
                t0, t1 = (-radius - p[axis]) / delta, (limit + radius - p[axis]) / delta
                lower, upper = max(lower, min(t0, t1)), min(upper, max(t0, t1))
        if lower > upper:
            continue
        count = max(1, int(math.ceil(count * (upper - lower))))
        t = np.linspace(lower, upper, count + 1)[:, None]
        samples = points[i] * (1 - t) + points[i + 1] * t
        draw_samples(samples, camera, image, depth, color, radius, depth_bias, xray)


def render_scene(scene: dict[str, Any], camera: Camera, mode: str = "shaded",
                 shading: str = "auto", labels: bool = False, handles: bool = False,
                 xray: bool = False, line_width: float = 1.6,
                 depth_bias: float | None = None,
                 lighting: str = "diagnostic") -> tuple[Image.Image, np.ndarray, np.ndarray]:
    if lighting not in ("diagnostic", "studio"):
        raise ValueError("Lighting must be diagnostic or studio")
    studio = make_studio_lighting(camera) if lighting == "studio" else None
    image = np.empty((camera.height, camera.width, 3), dtype=np.uint8)
    image[:] = 255 if mode == "silhouette" else BACKGROUND
    depth = np.full((camera.height, camera.width), -np.inf, dtype=np.float64)
    mask = np.zeros((camera.height, camera.width), dtype=bool)
    for part in scene.get("parts", []):
        vertices, faces = part_arrays(part)
        if not len(faces):
            continue
        projected = camera.project(vertices)
        normals = shading_normals(part, vertices, faces, shading)
        base = material_color(scene, part)
        surface_material = studio_material(scene, part) if studio is not None else (0.6, 0.0)
        for face, face_normals in zip(faces, normals):
            raster_triangle(projected[face], face_normals, base, camera, image, depth,
                            mask, silhouette=mode == "silhouette", studio=studio,
                            surface_material=surface_material)
    label_locations = []
    if mode != "silhouette":
        # A subpixel world-space tolerance handles raster/sample disagreement.
        # It is deliberately explicit/configurable for thin nearby surfaces.
        bias = (0.65 / camera.pixels_per_unit) if depth_bias is None else depth_bias
        for part in scene.get("parts", []):
            if (mode not in ("cage", "controls") and part.get("surface") is not False
                    and not part.get("surfaceError")):
                continue
            controls = part.get("controls", {})
            for curve in part.get("curves", []):
                points = curve_geometry(part, curve, camera.pixels_per_unit)
                draw_polyline(points, camera, image, depth, CAGE_COLOR,
                              line_width / 2, bias, xray)
                if mode == "controls" and handles:
                    for endpoint, handle in (("a", "ha"), ("b", "hb")):
                        key = str(curve.get(endpoint, ""))
                        if key not in controls or handle not in curve:
                            continue
                        start = finite_vec(controls[key], 3, "Control")
                        end = start + finite_vec(curve[handle], 3, "Handle")
                        draw_polyline(np.array([start, end]), camera, image, depth,
                                      HANDLE_COLOR, 0.65, bias, xray)
                        draw_samples(np.array([end]), camera, image, depth,
                                     HANDLE_COLOR, 2.0, bias, xray)
            if mode == "controls":
                if handles:
                    for start, end in active_free_handles(part):
                        draw_polyline(np.array([start, end]), camera, image, depth,
                                      HANDLE_COLOR, 0.65, bias, xray)
                        draw_samples(np.array([end]), camera, image, depth,
                                     HANDLE_COLOR, 2.0, bias, xray)
                for key, position in controls.items():
                    point = finite_vec(position, 3, f"Control {key}")
                    count = draw_samples(np.array([point]), camera, image, depth,
                                         CONTROL_COLOR, 3.2, bias, xray)
                    if labels and count:
                        pixel = camera.project(np.array([point]))[0]
                        label_locations.append((pixel[0] + 5, pixel[1] - 11, str(key)))
    result = Image.fromarray(image)
    if label_locations:
        draw = ImageDraw.Draw(result)
        for x, y, text in label_locations:
            draw.text((x, y), text, fill=(96, 42, 27), stroke_width=2,
                      stroke_fill=(255, 255, 255))
    return result, depth, mask


def reference_settings(scene: dict[str, Any], view: str, config: dict[str, Any],
                       base_dir: Path, camera_base: Path,
                       override_path: str | None, opacity: float) -> tuple[Path, float] | None:
    entry = next((r for r in scene.get("references", []) if r.get("view") == view), None)
    reference_base = base_dir
    if "reference" in config:
        entry = config["reference"]
        reference_base = camera_base
    if override_path:
        entry = {"path": override_path, "opacity": opacity}
        reference_base = Path.cwd()
    if not entry:
        return None
    if isinstance(entry, str):
        entry = {"path": entry}
    if not isinstance(entry, dict) or not entry.get("path"):
        raise ValueError(f"Reference for {view} must provide a path")
    reference_opacity = float(entry.get("opacity", opacity))
    if not 0 <= reference_opacity <= 1 or not math.isfinite(reference_opacity):
        raise ValueError("Reference opacity must be in [0, 1]")
    return (reference_base / str(entry["path"])).resolve(), reference_opacity


def load_reference(path: Path, size: tuple[int, int]) -> Image.Image:
    with Image.open(path) as source:
        source = source.convert("RGBA")
        image = Image.new("RGBA", source.size, (255, 255, 255, 255))
        image.alpha_composite(source)
        image = image.convert("RGB")
        if image.size != size:
            source_ratio = image.width / image.height
            target_ratio = size[0] / size[1]
            if abs(source_ratio - target_ratio) / target_ratio > 1e-3:
                raise ValueError(f"Reference {path.name} aspect ratio differs from output; "
                                 "crop it deliberately or match --width/--height")
            image = image.resize(size, Image.Resampling.LANCZOS)
        return image


def montage(images: list[tuple[str, Image.Image]], title: str,
            columns: int = 3) -> Image.Image:
    if not images:
        raise ValueError("Cannot make an empty montage")
    columns = min(columns, len(images))
    width, height = images[0][1].size
    gutter, heading, caption = 14, 52, 30
    rows = math.ceil(len(images) / columns)
    output = Image.new("RGB", (columns * width + (columns + 1) * gutter,
                               heading + rows * (height + caption + gutter)), (233, 236, 240))
    draw = ImageDraw.Draw(output)
    try:
        font = ImageFont.truetype("DejaVuSans.ttf", 20)
        caption_font = ImageFont.truetype("DejaVuSans.ttf", 15)
    except OSError:
        font = caption_font = ImageFont.load_default()
    draw.text((gutter, 15), title, font=font, fill=(28, 38, 48))
    for i, (name, image) in enumerate(images):
        x = gutter + (i % columns) * (width + gutter)
        y = heading + (i // columns) * (height + caption + gutter)
        output.paste(image, (x, y))
        draw.text((x + 8, y + height + 6), name, font=caption_font, fill=(39, 51, 65))
    return output


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--input", required=True, type=Path, help="Evaluated render JSON")
    parser.add_argument("--output", required=True, type=Path, help="Output directory")
    parser.add_argument("--views", default="front,right,back,top,three-quarter")
    parser.add_argument("--width", type=int, default=700)
    parser.add_argument("--height", type=int, default=700)
    parser.add_argument("--mode", choices=("shaded", "cage", "controls", "silhouette"), default="shaded")
    parser.add_argument("--shading", choices=("auto", "flat", "smooth"), default="auto",
                        help="Auto uses supplied corner normals, otherwise area-weighted preview normals")
    parser.add_argument("--lighting", choices=("diagnostic", "studio"), default="diagnostic",
                        help="Studio adds approximate material-aware broad-light specular; geometry is unchanged")
    parser.add_argument("--labels", action="store_true", help="Label visible controls with their IDs")
    parser.add_argument("--handles", action="store_true", help="Show tangent handles in controls mode")
    parser.add_argument("--xray", action="store_true", help="Explicitly reveal hidden cage/controls")
    parser.add_argument("--line-width", type=float, default=1.6)
    parser.add_argument("--depth-bias", type=float, help="Cage visibility tolerance in world units")
    parser.add_argument("--camera-json", type=Path, help="Per-view orthographic camera settings")
    parser.add_argument("--reference", help="Reference image for a single selected view")
    parser.add_argument("--reference-opacity", type=float, default=0.35)
    parser.add_argument("--save-depth", action="store_true", help="Write camera-relative depth as .npy")
    args = parser.parse_args(argv)
    try:
        if args.width < 16 or args.height < 16:
            raise ValueError("Image dimensions must be at least 16")
        if not math.isfinite(args.line_width) or args.line_width <= 0:
            raise ValueError("Line width must be positive")
        if args.depth_bias is not None and (not math.isfinite(args.depth_bias) or args.depth_bias < 0):
            raise ValueError("Depth bias must be a nonnegative finite number")
        if not math.isfinite(args.reference_opacity) or not 0 <= args.reference_opacity <= 1:
            raise ValueError("Reference opacity must be in [0, 1]")
        views = [name.strip() for name in args.views.split(",") if name.strip()]
        if not views or len(set(views)) != len(views):
            raise ValueError("Provide one or more distinct views")
        if any(not name.replace("-", "").replace("_", "").isalnum() for name in views):
            raise ValueError("View names may contain letters, numbers, dashes, and underscores")
        if args.reference and len(views) != 1:
            raise ValueError("--reference requires one view; use per-view camera JSON for multiple references")
        with args.input.open(encoding="utf-8") as source:
            scene = json.load(source)
        if not isinstance(scene, dict) or not isinstance(scene.get("parts"), list):
            raise ValueError("Render JSON must contain a parts array")
        camera_data = {}
        if args.camera_json:
            with args.camera_json.open(encoding="utf-8") as source:
                camera_data = json.load(source)
        if not isinstance(camera_data, dict):
            raise ValueError("Camera JSON must be an object")
        camera_views = camera_data.get("views", camera_data)
        if not isinstance(camera_views, dict):
            raise ValueError("Camera JSON must contain per-view objects")
        points = scene_points(scene, handles=args.handles and args.mode == "controls")
        args.output.mkdir(parents=True, exist_ok=True)
        started = time.perf_counter()
        report: dict[str, Any] = {
            "name": scene.get("name", args.input.stem), "renderer": "numpy-pillow-cpu",
            "mode": args.mode, "shading": args.shading, "lighting": args.lighting,
            "projectSHA256": scene.get("projectSHA256"), "sourceSHA256": scene.get("sourceSHA256"),
            "units": scene.get("units", "mm"),
            "convention": "X right, Y up, Z forward; front from +Z; direction target-to-camera",
            "doubleSided": True, "views": {},
            "wireParts": [part.get("id", index) for index, part in enumerate(scene["parts"])
                          if part.get("surface") is False],
            "surfaceIssues": [{"id": part.get("id", index), "error": part["surfaceError"]}
                              for index, part in enumerate(scene["parts"]) if part.get("surfaceError")],
            "normalSources": {str(part.get("id", index)): (
                "flat" if args.shading == "flat" else (part.get("normalReport") or {}).get("method", "provided-corner")
                if part.get("cornerNormals") is not None else "area-weighted-preview")
                for index, part in enumerate(scene["parts"])},
        }
        images = []
        for view in views:
            view_started = time.perf_counter()
            config = dict(camera_views.get(view, {}))
            # A reference may carry its camera together with the image path.
            scene_reference = next((r for r in scene.get("references", []) if r.get("view") == view), {})
            if isinstance(scene_reference.get("camera"), dict):
                config = {**scene_reference["camera"], **config}
            camera = make_camera(view, points, args.width, args.height, config)
            result, depth, mask = render_scene(scene, camera, args.mode, args.shading,
                                               args.labels, args.handles, args.xray,
                                               args.line_width, args.depth_bias, args.lighting)
            result.save(args.output / f"{view}.png")
            Image.fromarray(mask.astype(np.uint8) * 255).save(args.output / f"{view}-mask.png")
            if args.save_depth:
                np.save(args.output / f"{view}-depth.npy", depth)
            entry: dict[str, Any] = {"camera": camera.describe(), "image": f"{view}.png",
                                     "mask": f"{view}-mask.png", "coveredPixels": int(mask.sum())}
            reference = reference_settings(scene, view, config, args.input.resolve().parent,
                                           args.camera_json.resolve().parent if args.camera_json else Path.cwd(),
                                           args.reference, args.reference_opacity)
            if reference:
                reference_path, opacity = reference
                reference_image = load_reference(reference_path, result.size)
                overlay = Image.blend(result, reference_image, opacity)
                overlay.save(args.output / f"{view}-overlay.png")
                comparison = montage([("Reference", reference_image), ("Rendered", result),
                                      (f"Reference overlay ({opacity:.0%})", overlay)],
                                     f"{report['name']} / {view}")
                comparison.save(args.output / f"{view}-comparison.png")
                entry.update({"reference": str(reference_path), "referenceOpacity": opacity,
                              "comparison": f"{view}-comparison.png", "overlay": f"{view}-overlay.png"})
                if not camera.explicit:
                    entry["warning"] = "Automatic framing: supply target and span for a calibrated comparison"
                    print(f"Warning: {view} reference uses automatic framing; set target and span", file=sys.stderr)
            entry["seconds"] = round(time.perf_counter() - view_started, 4)
            report["views"][view] = entry
            images.append((view.replace("-", " ").title(), result))
            print(f"{view}: {entry['coveredPixels']} surface pixels, {entry['seconds']:.3f}s", flush=True)
        montage(images, f"{report['name']} / {args.mode}").save(args.output / "montage.png")
        report["seconds"] = round(time.perf_counter() - started, 4)
        with (args.output / "render-report.json").open("w", encoding="utf-8") as output:
            json.dump(report, output, ensure_ascii=False, indent=2, allow_nan=False)
            output.write("\n")
        print(f"Wrote {len(views)} views and montage to {args.output}", flush=True)
        return 0
    except (ValueError, TypeError, KeyError, OSError, json.JSONDecodeError) as error:
        print(f"Render failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
