"""Run reproducible scaling experiments on fixed synthetic semiprimes."""

import argparse
import csv
import random
import statistics
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent
CASES = {
    "small": (1260011, 1529501, 500),
    "medium": (1200255827, 1474870583, 850),
    "large": (576815765173, 581910396913, 900),
}
FIELDS = [
    "n", "mode", "requested_threads", "actual_threads", "bound", "total_ms",
    "sieve_ms", "matrix_ms", "candidates", "smooth_relations", "base_size", "factors",
]
TIMES = ["total_ms", "sieve_ms", "matrix_ms"]


def run(exe, case, threads):
    p, q, bound = CASES[case]
    n = p * q
    result = subprocess.run(
        [str(exe), str(n), "--threads", str(threads), "--bound", str(bound), "--csv"],
        capture_output=True, text=True, check=True, timeout=120,
    )
    fields, = csv.reader(result.stdout.splitlines())
    if len(fields) != len(FIELDS):
        raise ValueError(f"Unexpected program record: {fields}")
    row = dict(zip(FIELDS, fields))
    if row["factors"] != f"{p}*{q}" or int(row["n"]) != n:
        raise ValueError(f"Wrong factors for {case}: {row}")
    if int(row["actual_threads"]) != max(1, threads) or not int(row["candidates"]):
        raise ValueError(f"Unexpected work or team size: {row}")
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "qs.exe")
    parser.add_argument("--out", type=Path, default=ROOT / "results")
    parser.add_argument("--repeats", type=int, default=5)
    args = parser.parse_args()
    if args.repeats < 3:
        parser.error("at least three repeats are required")
    args.out.mkdir(parents=True, exist_ok=True)
    exe = args.exe.resolve()
    rng = random.Random(24)
    for case in CASES:
        run(exe, case, 4)
    rows = []
    work = {}
    for repeat in range(1, args.repeats + 1):
        jobs = [(case, threads) for case in CASES for threads in range(21)]
        rng.shuffle(jobs)
        for case, threads in jobs:
            row = run(exe, case, threads)
            signature = tuple(row[k] for k in ("candidates", "smooth_relations", "base_size"))
            if signature != work.setdefault(case, signature):
                raise ValueError(f"Work differs between configs for {case}: {row}")
            rows.append({"case": case, "trial": repeat, **row})
        print(f"Round {repeat}/{args.repeats} completed", flush=True)
    with (args.out / "measurements.csv").open("w", newline="", encoding="utf-8") as file:
        writer = csv.DictWriter(file, ["case", "trial", *FIELDS])
        writer.writeheader()
        writer.writerows(rows)
    summary = []
    for case in CASES:
        reference = statistics.mean(float(r["total_ms"]) for r in rows
                                    if r["case"] == case and r["mode"] == "serial")
        for threads in range(21):
            group = [r for r in rows if r["case"] == case and int(r["requested_threads"]) == threads]
            means = {f"mean_{k}": statistics.mean(float(r[k]) for r in group) for k in TIMES}
            times = [float(r["total_ms"]) for r in group]
            p = max(1, threads)
            speedup = reference / means["mean_total_ms"]
            summary.append({
                "case": case, "bits": int(group[0]["n"]).bit_length(),
                "mode": group[0]["mode"], "threads": threads, "actual_threads": p,
                **{key: round(value, 6) for key, value in means.items()},
                "sd_total_ms": round(statistics.stdev(times), 6),
                "min_total_ms": round(min(times), 6), "max_total_ms": round(max(times), 6),
                "speedup": round(speedup, 6), "efficiency": round(speedup / p, 6),
                "overhead_ms": round(p * means["mean_total_ms"] - reference, 6),
            })
    with (args.out / "summary.csv").open("w", newline="", encoding="utf-8") as file:
        writer = csv.DictWriter(file, list(summary[0]))
        writer.writeheader()
        writer.writerows(summary)


if __name__ == "__main__":
    main()
