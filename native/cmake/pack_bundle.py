#!/usr/bin/env python3
"""
Packs Frame Native standalone assets:
  1. --mode=base (default):
       Packs compiled DXIL shaders, Agility SDK 621 DLLs, stock .hash models,
       and built-in textures into FRMB RCDATA (frame_bundle.bin) + frame.ico + frame_bundle.rc.
  2. --mode=build-modules:
       Pre-packs detachable editor PE overlay blocks (web-exporter + plugin:atomic)
       into a cacheable intermediate archive (frame_modules.bin) for fast builds.
  3. --mode=attach-modules:
       Idempotently strips any prior FRMP0001 overlay from --exe and appends the
       FRMP0001 PE overlay with exact basePeSize, FRMD directory, and FNV-1a checksums.
"""
import argparse
import gzip
import os
import struct
import zlib

FRMP_FOOTER_MAGIC = b"FRMP0001"
FRMD_DIR_MAGIC = b"FRMD"
FRMP_FOOTER_SIZE = 64
FRMP_VERSION = 1

OVERLAY_FLAG_PLAYER_MODE = 1 << 0
OVERLAY_FLAG_HAS_WEB_EXPORTER = 1 << 1
OVERLAY_FLAG_HAS_PLUGIN_ATOMIC = 1 << 2

BLOCK_FLAG_DETACHABLE_EDITOR = 1 << 0
BLOCK_FLAG_PLUGIN = 1 << 1
BLOCK_FLAG_PLAYER_PAYLOAD = 1 << 2

ENTRY_FLAG_GZIP = 1 << 0


def fnv1a64(data: bytes, seed: int = 14695981039346656037) -> int:
    h = seed
    for b in data:
        h ^= b
        h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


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
    for y in range(size):
        for x in range(size):
            ar = ag = ab = aa = 0.0
            for sy in (0.25, 0.75):
                for sx in (0.25, 0.75):
                    u = (x + sx) / size * 512.0
                    v = (y + sy) / size * 512.0
                    dx = max(abs(u - 256.0) - (256.0 - 72.0), 0.0)
                    dy = max(abs(v - 256.0) - (256.0 - 72.0), 0.0)
                    inside_bg = (dx * dx + dy * dy) <= (72.0 * 72.0)
                    if not inside_bg:
                        continue
                    fu = u if u <= 256.0 else 512.0 - u
                    fv = v if v <= 256.0 else 512.0 - v
                    in_h = (76.0 <= fu <= 178.0) and (76.0 <= fv <= 100.0)
                    in_v = (76.0 <= fu <= 100.0) and (76.0 <= fv <= 178.0)
                    if in_h or in_v:
                        ar += 0xA8
                        ag += 0xBB
                        ab += 0xD4
                        aa += 255.0
                    else:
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


def build_base_bundle(args: argparse.Namespace) -> None:
    os.makedirs(args.out_dir, exist_ok=True)
    items: list[tuple[str, bytes]] = []

    # The four Slang parity entry points are only dispatched by frame_tests.
    probes = {"shared_curv_eval.dxil", "shared_patch_eval.dxil",
              "shared_pbr_eval.dxil", "shared_viewport_eval.dxil"}
    if os.path.isdir(args.shaders):
        for fn in sorted(os.listdir(args.shaders)):
            if fn.lower().endswith(".dxil") and fn.lower() not in probes:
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

    # 5. Embedded standalone MCP Hub binary (unpacked to %LOCALAPPDATA%\Frame\frame-hub.exe)
    if args.hub_exe and os.path.isfile(args.hub_exe):
        items.append(("bin/frame-hub.exe", open(args.hub_exe, "rb").read()))

    packed: list[tuple[bytes, int, bytes]] = []
    for key, raw in items:
        gz = gzip.compress(raw, compresslevel=9, mtime=0)
        packed.append((key.encode("utf-8"), len(raw), gz))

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
    # Raw pages in a separate, demand-paged PE resource. Opening the editor
    # never inflates or copies the CJK pack as part of the base bundle.
    cjk = os.path.abspath(os.path.join(args.repo_root, "fonts", "cjk.fgp")).replace("\\", "/")
    rc_text += f'102 RCDATA "{cjk}"\n'
    if bundle_changed or ico_changed or not os.path.exists(rc_path) or open(rc_path, "r", encoding="utf-8").read() != rc_text:
        with open(rc_path, "w", encoding="utf-8") as f:
            f.write(rc_text)

    total_raw = sum(r for _, r, _ in packed)
    total_gz = os.path.getsize(bundle_path)
    print(f"[FrameBundle] Packed {len(packed)} base files: {total_raw/1e6:.2f} MB -> {total_gz/1e6:.2f} MB ({bundle_path})")


def build_modules_blob(repo_root: str) -> tuple[bytes, int, int, int, int]:
    """Builds the FRMP payload + FRMD directory (everything before the 64-byte footer)."""
    overlay_flags = 0
    block_specs: list[tuple[str, int, list[tuple[str, bytes]]]] = []

    # Detachable Block 1: web-exporter (index.html with embedded core)
    idx_path = os.path.join(repo_root, "index.html")
    if os.path.isfile(idx_path):
        block_specs.append((
            "web-exporter",
            BLOCK_FLAG_DETACHABLE_EDITOR,
            [
                ("index.html", open(idx_path, "rb").read()),
            ],
        ))
        overlay_flags |= OVERLAY_FLAG_HAS_WEB_EXPORTER

    # Detachable Block 2: plugin:atomic (autonomous catalog + Atomic plugin files)
    atomic_dir = os.path.join(repo_root, "plugins", "atomic")
    atomic_files = ["plugin.json", "icon.svg", "plugin.js"]
    if all(os.path.isfile(os.path.join(atomic_dir, fn)) for fn in atomic_files):
        atomic_entries: list[tuple[str, bytes]] = [
            ("plugins/index.json", b'["atomic/plugin.json"]\n'),
            ("plugins/icons.json", b'[{"id":"atomic","name":"Atomic","icon":"atomic/icon.svg"}]\n'),
        ]
        for fn in atomic_files:
            atomic_entries.append((f"plugins/atomic/{fn}", open(os.path.join(atomic_dir, fn), "rb").read()))
        block_specs.append(("plugin:atomic", BLOCK_FLAG_PLUGIN, atomic_entries))
        overlay_flags |= OVERLAY_FLAG_HAS_PLUGIN_ATOMIC

    payload = bytearray()
    block_descs: list[tuple[bytes, int, int, int, int, int]] = []
    entry_descs: list[tuple[bytes, int, int, int, int, int]] = []

    for bname, bflags, items in block_specs:
        b_off = len(payload)
        first_entry = len(entry_descs)
        blk_rel = 0
        for rel_path, raw in items:
            raw_hash = fnv1a64(raw)
            gz = gzip.compress(raw, compresslevel=9, mtime=0)
            if len(gz) < len(raw):
                eflags = ENTRY_FLAG_GZIP
                stored = gz
            else:
                eflags = 0
                stored = raw
            payload.extend(stored)
            entry_descs.append((rel_path.encode("utf-8"), eflags, blk_rel, len(stored), len(raw), raw_hash))
            blk_rel += len(stored)
        block_descs.append((bname.encode("utf-8"), bflags, b_off, blk_rel, first_entry, len(items)))

    dir_offset = len(payload)
    dir_buf = bytearray()
    dir_buf.extend(FRMD_DIR_MAGIC)
    dir_buf.extend(struct.pack("<IIIII", FRMP_VERSION, overlay_flags, len(block_descs), len(entry_descs), 0))
    for bname_b, bflags, boff, bsz, first_e, cnt_e in block_descs:
        dir_buf.extend(struct.pack("<IIQQII", len(bname_b), bflags, boff, bsz, first_e, cnt_e))
        dir_buf.extend(bname_b)
    for path_b, eflags, eoff, esz, rsz, ehash in entry_descs:
        dir_buf.extend(struct.pack("<IIQQQQ", len(path_b), eflags, eoff, esz, rsz, ehash))
        dir_buf.extend(path_b)

    dir_checksum = fnv1a64(bytes(dir_buf))
    body = bytes(payload) + bytes(dir_buf)
    return body, dir_offset, len(dir_buf), overlay_flags, dir_checksum


def make_frmp_overlay(body: bytes, base_pe_size: int, dir_offset: int, dir_size: int, overlay_flags: int, dir_checksum: int) -> bytes:
    overlay_size = len(body) + FRMP_FOOTER_SIZE
    footer_prefix = struct.pack(
        "<8sQQQQII",
        FRMP_FOOTER_MAGIC,
        base_pe_size,
        overlay_size,
        dir_offset,
        dir_size,
        overlay_flags,
        FRMP_VERSION,
    )
    payload_hash = fnv1a64(footer_prefix, fnv1a64(body))
    footer = footer_prefix + struct.pack("<QQ", payload_hash, dir_checksum)
    assert len(footer) == FRMP_FOOTER_SIZE
    return body + footer


def build_modules_cache(args: argparse.Namespace) -> None:
    os.makedirs(args.out_dir, exist_ok=True)
    body, dir_offset, dir_size, overlay_flags, dir_checksum = build_modules_blob(args.repo_root)
    # Save as a standalone FRMP container with basePeSize = 0 so attach-modules can re-stamp basePeSize cleanly!
    framed = make_frmp_overlay(body, 0, dir_offset, dir_size, overlay_flags, dir_checksum)
    out_path = os.path.join(args.out_dir, "frame_modules.bin")
    tmp_path = out_path + ".tmp"
    with open(tmp_path, "wb") as f:
        f.write(framed)
    changed = (not os.path.exists(out_path) or open(out_path, "rb").read() != framed)
    if changed:
        os.replace(tmp_path, out_path)
    else:
        os.remove(tmp_path)
    print(f"[FrameModules] Packed detachable editor overlay: {len(framed)/1e6:.2f} MB (flags=0x{overlay_flags:x}, {out_path})")


def detect_clean_base_pe_size(exe_path: str) -> int:
    sz = os.path.getsize(exe_path)
    if sz < FRMP_FOOTER_SIZE:
        return sz
    with open(exe_path, "rb") as f:
        f.seek(sz - FRMP_FOOTER_SIZE)
        footer = f.read(FRMP_FOOTER_SIZE)
    if footer[:8] != FRMP_FOOTER_MAGIC:
        return sz
    base_pe_size, overlay_size, dir_off, dir_sz, _flags, ver, _pchk, dchk = struct.unpack("<QQQQIIQQ", footer[8:])
    if ver != FRMP_VERSION or base_pe_size + overlay_size != sz or dir_off + dir_sz + FRMP_FOOTER_SIZE != overlay_size:
        return sz
    with open(exe_path, "rb") as f:
        f.seek(base_pe_size + dir_off)
        dir_bytes = f.read(dir_sz)
    if fnv1a64(dir_bytes) != dchk:
        return sz
    return base_pe_size


def attach_modules_to_exe(args: argparse.Namespace) -> None:
    if not os.path.isfile(args.exe):
        raise SystemExit(f"Target executable not found: {args.exe}")

    if args.modules_bin and os.path.isfile(args.modules_bin):
        raw = open(args.modules_bin, "rb").read()
        if len(raw) < FRMP_FOOTER_SIZE or raw[-FRMP_FOOTER_SIZE:-FRMP_FOOTER_SIZE + 8] != FRMP_FOOTER_MAGIC:
            raise SystemExit(f"Invalid modules cache file: {args.modules_bin}")
        footer = raw[-FRMP_FOOTER_SIZE:]
        _b, _osz, dir_offset, dir_size, overlay_flags, ver, _pchk, dir_checksum = struct.unpack("<QQQQIIQQ", footer[8:])
        if ver != FRMP_VERSION:
            raise SystemExit(f"Unsupported modules cache version: {ver}")
        body = raw[:-FRMP_FOOTER_SIZE]
    else:
        body, dir_offset, dir_size, overlay_flags, dir_checksum = build_modules_blob(args.repo_root)

    base_pe_size = detect_clean_base_pe_size(args.exe)
    overlay = make_frmp_overlay(body, base_pe_size, dir_offset, dir_size, overlay_flags, dir_checksum)

    # Check if exe already carries the exact identical overlay bytes
    cur_size = os.path.getsize(args.exe)
    if cur_size == base_pe_size + len(overlay):
        with open(args.exe, "rb") as f:
            f.seek(base_pe_size)
            if f.read(len(overlay)) == overlay:
                print(f"[FrameModules] Up to date: {args.exe} (base={base_pe_size/1e6:.2f} MB + modules={len(overlay)/1e6:.2f} MB)")
                return

    with open(args.exe, "r+b") as f:
        f.truncate(base_pe_size)
        f.seek(base_pe_size)
        f.write(overlay)
    print(f"[FrameModules] Attached modular overlay to {args.exe}: base={base_pe_size/1e6:.2f} MB + modules={len(overlay)/1e6:.2f} MB = {(base_pe_size+len(overlay))/1e6:.2f} MB")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=["base", "build-modules", "attach-modules"], default="base")
    ap.add_argument("--shaders", default="")
    ap.add_argument("--agility", default="")
    ap.add_argument("--repo-root", default="")
    ap.add_argument("--out-dir", default="")
    ap.add_argument("--exe", default="")
    ap.add_argument("--modules-bin", default="")
    ap.add_argument("--hub-exe", default="")
    args = ap.parse_args()

    if args.mode == "base":
        build_base_bundle(args)
    elif args.mode == "build-modules":
        build_modules_cache(args)
    elif args.mode == "attach-modules":
        attach_modules_to_exe(args)


if __name__ == "__main__":
    main()
