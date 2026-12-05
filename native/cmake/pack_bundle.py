#!/usr/bin/env python3
"""
Packs all Frame Native runtime assets (compiled DXIL shaders, Agility SDK 621 DLLs,
stock .hash models, and built-in textures) into a single gzip-compressed binary
bundle (FRMB) plus a crisp multi-resolution frame.ico and Win32 .rc script.
"""
import argparse
import gzip
import os
import struct
import zlib


def make_png_rgba(w: int, h: int, rgba: bytes) -> bytes:
    """Minimal dependency-free RGBA PNG encoder for Windows ICO embedding."""
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    raw = bytearray()
    stride = w * 4
    for y in range(h):
        raw.append(0)  # Filter None
        raw.extend(rgba[y * stride:(y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )


def render_frame_icon_png(size: int) -> bytes:
    """Renders Frame's exact four-corner bracket logo (frame-icon.svg) on a dark tile."""
    rgba = bytearray(size * size * 4)
    # 2x2 supersampling for crisp edges at 16/32/48/256 px
    for y in range(size):
        for x in range(size):
            ar = ag = ab = aa = 0.0
            for sy in (0.25, 0.75):
                for sx in (0.25, 0.75):
                    # Map to SVG 512x512 coordinates
                    u = (x + sx) / size * 512.0
                    v = (y + sy) / size * 512.0
                    # Rounded square background (#14161a, radius 72)
                    dx = max(abs(u - 256.0) - (256.0 - 72.0), 0.0)
                    dy = max(abs(v - 256.0) - (256.0 - 72.0), 0.0)
                    inside_bg = (dx * dx + dy * dy) <= (72.0 * 72.0)
                    if not inside_bg:
                        continue
                    # Fold into top-left quadrant via exact 4-way symmetry of frame-icon.svg
                    fu = u if u <= 256.0 else 512.0 - u
                    fv = v if v <= 256.0 else 512.0 - v
                    # Corner bracket: M80 76 H178 V100 H100 V178 H76 V80 Q76 76 80 76 Z
                    in_h = (76.0 <= fu <= 178.0) and (76.0 <= fv <= 100.0)
                    in_v = (76.0 <= fu <= 100.0) and (76.0 <= fv <= 178.0)
                    in_corner = in_h or in_v
                    if in_corner:
                        ar += 0xA8
                        ag += 0xBB
                        ab += 0xD4
                        aa += 255.0
                    else:
                        # Subtle subtle border highlight at edge
                        ar += 0x16
                        ag += 0x18
                        ab += 0x1D
                        aa += 255.0
            off = (y * size + x) * 4
            rgba[off + 0] = int(ar / 4.0 + 0.5)
            rgba[off + 1] = int(ag / 4.0 + 0.5)
            rgba[off + 2] = int(ab / 4.0 + 0.5)
            rgba[off + 3] = int(aa / 4.0 + 0.5)
    return make_png_rgba(size, size, bytes(rgba))


def write_frame_ico(path: str) -> None:
    sizes = [16, 32, 48, 256]
    pngs = [render_frame_icon_png(s) for s in sizes]
    header = struct.pack("<HHH", 0, 1, len(sizes))
    entries = bytearray()
    offset = 6 + 16 * len(sizes)
    for s, data in zip(sizes, pngs):
        w_byte = 0 if s >= 256 else s
        entries.extend(struct.pack("<BBBBHHII", w_byte, w_byte, 0, 0, 1, 32, len(data), offset))
        offset += len(data)
    with open(path, "wb") as f:
        f.write(header)
        f.write(entries)
        for data in pngs:
            f.write(data)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--shaders", required=True)
    ap.add_argument("--agility", required=True)
    ap.add_argument("--repo-root", required=True)
    ap.add_argument("--out-dir", required=True)
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    items: list[tuple[str, bytes]] = []

    # 1. All compiled DXIL shaders
    if os.path.isdir(args.shaders):
        for fn in sorted(os.listdir(args.shaders)):
            if fn.lower().endswith(".dxil"):
                full = os.path.join(args.shaders, fn)
                if os.path.isfile(full):
                    items.append((f"shaders/{fn}", open(full, "rb").read()))

    # 2. Agility SDK 621 core runtime DLLs (no debug layers needed for release standalone)
    for dll in ("D3D12Core.dll", "D3D12StateObjectCompiler.dll"):
        full = os.path.join(args.agility, dll)
        if os.path.isfile(full):
            items.append((f"D3D12/{dll}", open(full, "rb").read()))

    # 3. Stock models (.hash)
    models_dir = os.path.join(args.repo_root, "models")
    if os.path.isdir(models_dir):
        for fn in sorted(os.listdir(models_dir)):
            if fn.lower().endswith(".hash"):
                full = os.path.join(models_dir, fn)
                if os.path.isfile(full):
                    items.append((f"models/{fn}", open(full, "rb").read()))

    # 4. Built-in textures (top-level webp/png/jpg, skipping textures/src/)
    tex_dir = os.path.join(args.repo_root, "textures")
    if os.path.isdir(tex_dir):
        for fn in sorted(os.listdir(tex_dir)):
            full = os.path.join(tex_dir, fn)
            if os.path.isfile(full) and fn.lower().endswith((".webp", ".png", ".jpg", ".jpeg")):
                items.append((f"textures/{fn}", open(full, "rb").read()))

    # Compress all entries with deterministic mtime=0 gzip
    packed: list[tuple[bytes, int, bytes]] = []
    for key, raw in items:
        gz = gzip.compress(raw, compresslevel=9, mtime=0)
        packed.append((key.encode("utf-8"), len(raw), gz))

    # Build FRMB binary archive:
    #   magic[4] = "FRMB"
    #   u32 count
    #   table: [u32 nameLen, u32 rawSize, u32 gzSize, u64 dataOffset, nameBytes[nameLen]] * count
    #   payloads: concatenated gz bytes
    header_size = 8
    for name_b, _, _ in packed:
        header_size += 20 + len(name_b)

    bundle_path = os.path.join(args.out_dir, "frame_bundle.bin")
    tmp_bundle = bundle_path + ".tmp"
    with open(tmp_bundle, "wb") as f:
        f.write(b"FRMB")
        f.write(struct.pack("<I", len(packed)))
        cur_off = header_size
        for name_b, raw_sz, gz_b in packed:
            f.write(struct.pack("<IIIQ", len(name_b), raw_sz, len(gz_b), cur_off))
            f.write(name_b)
            cur_off += len(gz_b)
        for _, _, gz_b in packed:
            f.write(gz_b)

    # Only touch output if bytes changed (keeps incremental builds fast!)
    bundle_changed = (not os.path.exists(bundle_path) or open(bundle_path, "rb").read() != open(tmp_bundle, "rb").read())
    if bundle_changed:
        os.replace(tmp_bundle, bundle_path)
    else:
        os.remove(tmp_bundle)

    ico_path = os.path.join(args.out_dir, "frame.ico")
    ico_changed = not os.path.exists(ico_path)
    if ico_changed:
        write_frame_ico(ico_path)

    rc_path = os.path.join(args.out_dir, "frame_bundle.rc")
    rc_text = '1 ICON "frame.ico"\n101 RCDATA "frame_bundle.bin"\n'
    if bundle_changed or ico_changed or not os.path.exists(rc_path) or open(rc_path, "r", encoding="utf-8").read() != rc_text:
        with open(rc_path, "w", encoding="utf-8") as f:
            f.write(rc_text)

    total_raw = sum(r for _, r, _ in packed)
    total_gz = os.path.getsize(bundle_path)
    print(f"[FrameBundle] Packed {len(packed)} files: {total_raw/1e6:.2f} MB -> {total_gz/1e6:.2f} MB ({bundle_path})")


if __name__ == "__main__":
    main()
