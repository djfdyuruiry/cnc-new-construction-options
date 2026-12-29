#!/usr/bin/env python3
"""Analyse a Ninja .ninja_log file.

Stdlib-only, so it can run on any CI runner. Reports wall time vs summed
edge time, the slowest edges, compile time by directory, and rebuilds of
the same output (incremental churn).

Usage:
    scripts/analyze-ninja-log.py build/release/.ninja_log [--top 20]
        [--build-dir build/release] [--json report.json]
"""

import argparse
import json
import math
import statistics
import sys
from collections import Counter, defaultdict
from pathlib import Path


def kind_of(output: str) -> str:
    if output.endswith((".o", ".obj")):
        return "compile"
    if output.endswith((".a", ".lib")):
        return "archive"
    return "link/other"


def relative_output(output: str, build_dir: Path | None) -> str:
    """Strip the build-directory prefix so reports are portable."""
    if build_dir and output.startswith(str(build_dir) + "/"):
        return output[len(str(build_dir)) + 1:]
    if Path(output).is_absolute():
        parts = Path(output).parts
        if "build" in parts:
            idx = parts.index("build")
            # build/<preset>/<rest> -> keep <rest>
            return "/".join(parts[idx + 2:]) if len(parts) > idx + 2 else parts[idx + 1]
    return output


def dir_of(output: str) -> str:
    head, sep, _ = output.partition("/")
    return head if sep else "(root)"


def parse(log_path: Path) -> list[dict]:
    rows = []
    for line in log_path.read_text(errors="ignore").splitlines():
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) < 4:
            continue
        try:
            start, end = int(fields[0]), int(fields[1])
        except ValueError:
            continue
        rows.append({"start": start, "end": end, "output": fields[3],
                     "elapsed_ms": end - start})
    return rows


def percentile(sorted_values: list[float], pct: float) -> float:
    if not sorted_values:
        return 0.0
    return sorted_values[min(len(sorted_values) - 1, math.ceil(pct * (len(sorted_values) - 1)))]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path, help=".ninja_log file to analyse")
    parser.add_argument("--top", type=int, default=20, help="slowest edges to list")
    parser.add_argument("--build-dir", type=Path, default=None,
                        help="strip this prefix from output paths")
    parser.add_argument("--json", type=Path, default=None,
                        help="also write a machine-readable report here")
    args = parser.parse_args()

    if not args.log.is_file():
        print(f"ERROR: ninja log not found: {args.log}", file=sys.stderr)
        return 1
    rows = parse(args.log)
    if not rows:
        print(f"ERROR: no parseable entries in {args.log}", file=sys.stderr)
        return 1

    for row in rows:
        row["output"] = relative_output(row["output"], args.build_dir)
        row["kind"] = kind_of(row["output"])

    wall_ms = max(r["end"] for r in rows) - min(r["start"] for r in rows)
    summed_ms = sum(r["elapsed_ms"] for r in rows)
    compiles = [r for r in rows if r["kind"] == "compile"]
    compile_times = sorted(r["elapsed_ms"] for r in compiles)

    by_kind: dict[str, dict] = {}
    for kind in ("compile", "archive", "link/other"):
        subset = [r for r in rows if r["kind"] == kind]
        by_kind[kind] = {"count": len(subset),
                         "summed_s": round(sum(r["elapsed_ms"] for r in subset) / 1000, 1)}

    by_dir: dict[str, dict] = defaultdict(lambda: {"count": 0, "summed_s": 0.0})
    for row in compiles:
        entry = by_dir[dir_of(row["output"])]
        entry["count"] += 1
        entry["summed_s"] += row["elapsed_ms"] / 1000
    by_dir = dict(sorted(by_dir.items(), key=lambda kv: -kv[1]["summed_s"]))

    counts = Counter(r["output"] for r in rows)
    duplicates = sorted(((n, o) for o, n in counts.items() if n > 1), reverse=True)

    report = {
        "log": str(args.log),
        "entries": len(rows),
        "unique_outputs": len(counts),
        "wall_span_s": round(wall_ms / 1000, 1),
        "summed_s": round(summed_ms / 1000, 1),
        "compile": {
            "count": len(compiles),
            "summed_s": round(sum(compile_times) / 1000, 1),
            "mean_s": round(statistics.mean(compile_times) / 1000, 2) if compile_times else 0,
            "median_s": round(statistics.median(compile_times) / 1000, 2) if compile_times else 0,
            "p90_s": round(percentile(compile_times, 0.9) / 1000, 2),
            "max_s": round(compile_times[-1] / 1000, 2) if compile_times else 0,
        },
        "by_kind": by_kind,
        "by_dir": by_dir,
        "top_edges": [
            {"elapsed_s": round(r["elapsed_ms"] / 1000, 2), "kind": r["kind"],
             "output": r["output"]}
            for r in sorted(rows, key=lambda r: -r["elapsed_ms"])[: args.top]
        ],
        "duplicates": [{"count": n, "output": o} for n, o in duplicates[: args.top]],
    }

    print(f"Ninja log: {args.log}")
    print(f"Entries: {report['entries']}  Unique outputs: {report['unique_outputs']}")
    print(f"Wall span: {report['wall_span_s']:.0f}s  Summed edge time: {report['summed_s']:.0f}s "
          f"({report['summed_s'] / 60:.1f} min)")
    print(f"Compile: {report['compile']['count']} objects, {report['compile']['summed_s']:.0f}s "
          f"total, mean {report['compile']['mean_s']:.1f}s, median {report['compile']['median_s']:.1f}s, "
          f"p90 {report['compile']['p90_s']:.1f}s, max {report['compile']['max_s']:.1f}s")
    for kind, stats in by_kind.items():
        if stats["count"]:
            print(f"  {kind}: {stats['count']} edges, {stats['summed_s']:.0f}s")
    print("Compile time by directory:")
    for directory, stats in by_dir.items():
        print(f"  {directory}: {stats['count']} objects, {stats['summed_s']:.0f}s "
              f"(avg {stats['summed_s'] / stats['count']:.1f}s)")
    print(f"Top {args.top} slowest edges:")
    for edge in report["top_edges"]:
        print(f"  {edge['elapsed_s']:7.1f}s  [{edge['kind']}] {edge['output']}")
    if duplicates:
        print(f"Rebuilt outputs ({len(duplicates)}):")
        for dup in report["duplicates"]:
            print(f"  x{dup['count']}  {dup['output']}")

    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
