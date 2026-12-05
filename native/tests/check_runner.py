#!/usr/bin/env python3
"""Verify native CPU test evidence cannot silently turn exclusions into passes."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import subprocess
import tempfile


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    args = parser.parse_args()
    binary = args.binary.resolve()

    def require(condition: bool, detail: object = "Runner evidence contract failed") -> None:
        if not condition:
            raise AssertionError(detail)

    def run(suite: str, expected_exit: int, *extra: str) -> dict:
        result = subprocess.run([str(binary), "--suite=" + suite, *extra],
                                text=True, capture_output=True, timeout=30)
        require(result.returncode == expected_exit, result.stdout + result.stderr)
        records = [json.loads(line[len("[SUITE_JSON] "):])
                   for line in result.stdout.splitlines() if line.startswith("[SUITE_JSON] ")]
        require(len(records) == 1 and records[0]["name"] == suite, records)
        require(records[0]["availableScope"] == "native-cpu-core", records)
        return records[0]

    with tempfile.TemporaryDirectory(prefix="frame-missing-fixtures-") as empty:
        record = run("RealWebCoreHashFixtures", 77, "--repo-root=" + empty)
        require(record["status"] == "BLOCKED" and record["assertions"] == 0)
        require(len(record["blockedFixtures"]) == 6 and record["emptySuite"])
        require(not record["skippedHardware"] and not record["blockedHardware"])

    record = run("Stage39HtmlUiParity", 0)
    require(record["status"] == "PASS" and record["assertions"] > 0)
    require(record["requestedScope"] == "mixed" and record["skippedHardware"])
    require(not record["blockedFixtures"] and not record["blockedHardware"])

    record = run("Dx12Hardware500k", 77)
    require(record["status"] == "BLOCKED" and record["assertions"] == 0)
    require(record["requestedScope"] == "hardware" and record["blockedHardware"])
    require(not record["skippedHardware"] and not record["blockedFixtures"])

    result = subprocess.run([str(binary), "--suite=NoSuchSuite"], text=True,
                            capture_output=True, timeout=30)
    require(result.returncode == 2 and "Unknown suite" in result.stderr)
    print("[RUNNER_CONTRACT] PASS: missing fixtures, mixed scope, hardware request, and unknown suite")


if __name__ == "__main__":
    main()
