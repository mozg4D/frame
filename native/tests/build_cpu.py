#!/usr/bin/env python3
"""Clean-build the real native CPU executables and bind them to source hashes.

A receipt certifies the build inputs and executable bytes, not passing tests.
Run the CTest/shared suites after this command. GCC execution data in the selected
build directory is cleared for a fresh coverage run; test reports are retained.
"""
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def source_identity() -> dict[str, str]:
    files = [ROOT / "index.html", ROOT / "native/cmake/pack_cage.py", ROOT / "native/cmake/PwaCage.cmake",
             ROOT / "native/src/geometry/pwa_cage.js", ROOT / "native/CMakeLists.txt", ROOT / "native/tests/CMakeLists.txt", Path(__file__).resolve()]
    for folder in (ROOT / "native/src", ROOT / "native/tests", ROOT / "native/third_party/meshoptimizer"):
        files += [path for path in folder.rglob("*") if path.is_file() and
                  (path.suffix in (".cpp", ".hpp", ".h", ".c", ".cmake", ".py") or path.name == "CMakeLists.txt")]
    return {path.relative_to(ROOT).as_posix(): sha(path) for path in sorted(set(files))}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "native/build/cpu")
    parser.add_argument("--cmake", default=os.environ.get("CMAKE", "cmake"))
    parser.add_argument("--coverage", action="store_true")
    parser.add_argument("--jobs", type=int, default=3)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if build == ROOT or build in ROOT.parents or args.jobs < 1:
        parser.error("Choose an isolated build directory and a positive job count")
    build.mkdir(parents=True, exist_ok=True)
    receipt_path = build / "build-receipt.json"
    now = lambda: datetime.now(timezone.utc).isoformat()
    receipt = {"schemaVersion": 1, "kind": "native-cpu-build", "status": "BUILDING",
               "qualification": "Build provenance only; no test or hardware acceptance claim",
               "startedAt": now(), "buildDirectory": str(build), "commands": []}
    before = source_identity()
    receipt["sources"] = before
    # Invalidate any earlier success before touching its executables.
    receipt_path.write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    try:
        config = "Debug" if args.coverage else "Release"
        receipt["configuration"] = {"buildType": config, "coverage": args.coverage,
                                    "cpuOnly": True, "cleanBuild": True}
        commands = [
            [args.cmake, "-S", str(ROOT / "native"), "-B", str(build),
             "-DFRAME_CPU_TESTS_ONLY=ON", "-DCMAKE_BUILD_TYPE=" + config,
             "-DFRAME_MESHOPT_DIR=" + str(ROOT / "native/third_party/meshoptimizer"),
             "-DFRAME_TEST_COVERAGE=" + ("ON" if args.coverage else "OFF")],
            [args.cmake, "--build", str(build), "--config", config, "--clean-first",
             "--target", "frame_core_tests", "frame_core_bridge", "-j", str(args.jobs)],
        ]
        # Restrict counter cleanup to a configured Frame test directory.
        cache = build / "CMakeCache.txt"
        if cache.exists():
            text = cache.read_text(encoding="utf-8")
            if "FrameNative" not in text or "FRAME_CPU_TESTS_ONLY:BOOL=ON" not in text:
                raise RuntimeError("Refusing to clean execution data from an unrelated build directory")
            for path in build.rglob("*.gcda"):
                path.unlink()
        for command in commands:
            receipt["commands"].append(command)
            print("Running:", " ".join(command), flush=True)
            subprocess.run(command, cwd=ROOT, check=True)
        after = source_identity()
        if before != after:
            receipt["sourceDrift"] = sorted(key for key in before.keys() | after.keys()
                                           if before.get(key) != after.get(key))
            raise RuntimeError("Source/dependency files changed during the clean build; rebuild a stable tree")
        suffix = ".exe" if os.name == "nt" else ""
        binaries = {}
        for name in ("frame_core_tests", "frame_core_bridge"):
            candidates = (build / (name + suffix), build / config / (name + suffix))
            binary = next((path for path in candidates if path.is_file()), None)
            if binary is None:
                raise RuntimeError(f"Expected build output missing: {name}")
            binaries[name] = {"path": str(binary), "sha256": sha(binary)}
        receipt["binaries"] = binaries
        if args.coverage:
            receipt["coverageNotes"] = {path.relative_to(build).as_posix(): sha(path)
                                        for path in sorted(build.rglob("*.gcno"))
                                        if "frame_test_core.dir" in path.parts}
            if not receipt["coverageNotes"]:
                raise RuntimeError("Instrumented build emitted no core gcov notes")
        receipt["cmakeVersion"] = subprocess.check_output([args.cmake, "--version"], text=True).splitlines()[0]
        receipt["compiler"] = {}
        for line in (build / "CMakeCache.txt").read_text(encoding="utf-8").splitlines():
            if line.startswith(("CMAKE_CXX_COMPILER:", "CMAKE_C_COMPILER:", "CMAKE_GENERATOR:",
                                "CMAKE_CXX_FLAGS:", "CMAKE_CXX_FLAGS_DEBUG:", "CMAKE_CXX_FLAGS_RELEASE:")):
                key, value = line.split("=", 1)
                receipt["compiler"][key.split(":")[0]] = value
        receipt["status"] = "PASS"
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        receipt["status"] = "FAIL"
        receipt["error"] = str(error)
        print("Build receipt failed:", error, file=sys.stderr)
    receipt["finishedAt"] = now()
    receipt_path.write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"status": receipt["status"], "receipt": str(receipt_path)}, indent=2))
    return 0 if receipt["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
