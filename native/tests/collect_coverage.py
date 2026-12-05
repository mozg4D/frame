#!/usr/bin/env python3
"""Collect actual GCC/gcov function and executable-line coverage for Frame core.

Build with FRAME_CPU_TESTS_ONLY=ON and FRAME_TEST_COVERAGE=ON, then run CTest
and the shared native scenarios against that build. This command does not run
tests or invent results for missing hardware. Headers are merged across their
translation units by line number and mangled function identity. Template/lambda
instantiations are distinct compiler-emitted functions, not independent features.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone


ROOT = Path(__file__).resolve().parents[2]
CORE_DIRECTORIES = ("core", "editor", "geometry", "io", "scene")


def fraction(covered: int, total: int) -> dict:
    return {
        "covered": covered,
        "total": total,
        "percent": round(100 * covered / total, 2) if total else None,
    }


def verify_build_receipt(build: Path) -> dict:
    receipt_path = build / "build-receipt.json"
    receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
    if receipt.get("status") != "PASS" or not receipt.get("configuration", {}).get("coverage"):
        raise RuntimeError("Coverage requires a successful instrumented native/tests/build_cpu.py build receipt")
    def matches(path: Path, expected: str) -> bool:
        return path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == expected
    stale = [name for name, digest in receipt.get("sources", {}).items()
             if not matches(ROOT / name, digest)]
    stale += [name for name, value in receipt.get("binaries", {}).items()
              if not matches(Path(value["path"]), value["sha256"])]
    stale += [name for name, digest in receipt.get("coverageNotes", {}).items()
              if not matches(build / name, digest)]
    if stale or not receipt.get("sources") or not receipt.get("coverageNotes"):
        raise RuntimeError("Build receipt is stale or incomplete: " + ", ".join(stale[:10]))
    return {"path": str(receipt_path), "sha256": hashlib.sha256(receipt_path.read_bytes()).hexdigest(),
            "status": receipt["status"], "finishedAt": receipt["finishedAt"],
            "sourceCount": len(receipt["sources"]), "binaries": receipt["binaries"]}


def collect(build: Path, gcov: str) -> dict:
    receipt = verify_build_receipt(build)
    notes = sorted(path for path in build.rglob("*.gcno")
                   if "frame_test_core.dir" in path.parts)
    if not notes:
        raise RuntimeError("No frame_test_core .gcno files; build with FRAME_TEST_COVERAGE=ON")
    data_count = sum(path.with_suffix(".gcda").exists() for path in notes)
    if data_count == 0:
        raise RuntimeError("No .gcda execution data; run the instrumented binaries before collecting coverage")

    def read_note(note: Path) -> tuple[dict, str]:
        result = subprocess.run([gcov, "--json-format", "--stdout", str(note)],
                                text=True, capture_output=True, check=False)
        if result.returncode:
            raise RuntimeError(f"gcov failed for {note}: {result.stderr.strip()}")
        return json.loads(result.stdout), result.stderr.strip()

    roots = [(ROOT / "native" / "src" / directory).resolve() for directory in CORE_DIRECTORIES]
    merged: dict[Path, dict] = {}
    warnings = []
    versions = set()
    with ThreadPoolExecutor(max_workers=min(4, len(notes))) as pool:
        for document, warning in pool.map(read_note, notes):
            versions.add(document["gcc_version"])
            if warning:
                warnings.append(warning)
            working_dir = Path(document["current_working_directory"])
            for entry in document.get("files", []):
                source = Path(entry["file"])
                source = (source if source.is_absolute() else working_dir / source).resolve()
                if not any(source.is_relative_to(root) for root in roots):
                    continue
                target = merged.setdefault(source, {"lines": {}, "functions": {}})
                for line in entry.get("lines", []):
                    number = line["line_number"]
                    target["lines"][number] = target["lines"].get(number, 0) + line["count"]
                for function in entry.get("functions", []):
                    # The same inline function can be emitted in many objects.
                    # Sum its execution counts once, rather than counting it as
                    # many separate functions or accepting one unexecuted copy.
                    key = (function["name"], function["start_line"], function.get("start_column", 0))
                    value = target["functions"].setdefault(key, {
                        "symbol": function["name"],
                        "name": function.get("demangled_name", function["name"]),
                        "line": function["start_line"],
                        "endLine": function["end_line"],
                        "executions": 0,
                    })
                    value["executions"] += function["execution_count"]

    files = []
    for path, values in sorted(merged.items()):
        functions = sorted(values["functions"].values(), key=lambda value: (value["line"], value["name"]))
        uncovered_lines = sorted(number for number, count in values["lines"].items() if count == 0)
        files.append({
            "path": path.relative_to(ROOT).as_posix(),
            "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
            "lines": fraction(len(values["lines"]) - len(uncovered_lines), len(values["lines"])),
            "functions": fraction(sum(value["executions"] > 0 for value in functions), len(functions)),
            "uncoveredLines": uncovered_lines,
            "functionDetails": functions,
        })
    if not files:
        raise RuntimeError("gcov returned no production Frame core sources")
    source_files = {file["path"] for file in files}
    uninstrumented = sorted(path.relative_to(ROOT).as_posix()
                            for root in roots for path in root.rglob("*.cpp")
                            if path.relative_to(ROOT).as_posix() not in source_files)
    return {
        "schemaVersion": 1,
        "generatedAt": datetime.now(timezone.utc).isoformat(),
        "scope": "native C++ CPU core; excludes tests, third_party, standard library, Windows UI and GPU renderer",
        "interpretation": "Execution coverage of compiler-emitted functions and executable lines; does not prove all behavior or input combinations are correct",
        "buildDirectory": str(build),
        "buildReceipt": receipt,
        "gccVersions": sorted(versions),
        "instrumentedTranslationUnits": len(notes),
        "translationUnitsWithExecutionData": data_count,
        "uninstrumentedSources": uninstrumented,
        "lines": fraction(sum(file["lines"]["covered"] for file in files),
                          sum(file["lines"]["total"] for file in files)),
        "functions": fraction(sum(file["functions"]["covered"] for file in files),
                              sum(file["functions"]["total"] for file in files)),
        "warnings": warnings,
        "files": files,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "native/build/coverage")
    parser.add_argument("--output", type=Path, default=ROOT / "tests/results/native-coverage.json")
    parser.add_argument("--gcov", default=os.environ.get("GCOV", "gcov"))
    args = parser.parse_args()
    try:
        report = collect(args.build_dir.resolve(), args.gcov)
    except (OSError, RuntimeError, ValueError, KeyError) as error:
        print(f"Coverage collection failed: {error}", file=sys.stderr)
        return 1
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({key: report[key] for key in (
        "scope", "lines", "functions", "instrumentedTranslationUnits",
        "translationUnitsWithExecutionData", "uninstrumentedSources")}, indent=2))
    print(f"Report: {args.output}")
    return 1 if report["uninstrumentedSources"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
