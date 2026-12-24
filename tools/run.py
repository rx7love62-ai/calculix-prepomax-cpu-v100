"""Sequential matched runs of the five CalculiX 2.24 decks. Requires Python 3.11+, NumPy and pywin32."""

import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import shutil
from statistics import median
import traceback

from telemetry import V100, execute
from verify import MODELS, ROOT, audit, collect, compare, diagnostic, digest, read, require


MODES = ("stock", "cpu", "v100")


def save(path, obj, compact=False):
    content = json.dumps(obj, indent=None if compact else 2, allow_nan=False)
    pending = path.with_suffix(".tmp")
    pending.write_text(content + "\n", encoding="utf8")
    pending.replace(path)


def environment(mode, threads):
    clear = ("CCX_", "OMP_", "MKL_", "PASTIX_", "OPENBLAS_", "KMP_", "CUDA_VISIBLE_DEVICES")
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(clear)}
    env.update(OMP_NUM_THREADS=str(threads), MKL_NUM_THREADS=str(threads), OPENBLAS_NUM_THREADS="1")
    if mode != "v100":
        env.update(CUDA_VISIBLE_DEVICES="-1", PASTIX_GPU="0")
    if mode == "cpu":
        env.update(
            CCX_CPU_GLOBAL="on",
            CCX_CPU_ADAPTIVE="auto",
            CCX_CPU_CONTACT_TRIAL="off",
            CCX_CPU_BLOCK_FP64="off",
        )
    return env


def one(root, ident, exe, gpu, timeout):
    folder = root / ident["model"] / ident["mode"]
    folder.mkdir(parents=True, exist_ok=False)
    row = dict(ident, finished=False, errors=[])
    print("Starting", ident["round"], ident["model"], ident["mode"], flush=True)
    try:
        deck = ROOT / "models" / (row["model"] + ".inp")
        shutil.copyfile(deck, folder / "model.inp")
        require(digest(folder / "model.inp") == row["input_sha256"], "changed deck")
        require(digest(exe) == row["entry_sha256"], "changed entry")
        env = environment(row["mode"], row["threads_requested"])
        row["start_utc"] = datetime.now(timezone.utc).isoformat(timespec="milliseconds")
        metrics, trace = execute([str(exe), "-i", "model"], folder, env, gpu, timeout=timeout)
        row.update(metrics)
        save(folder / "trace.json", trace, compact=True)
        row["trace_sha256"] = digest(folder / "trace.json")
        collect(folder, row)
    except Exception as exc:
        row.update(finished=False, errors=[diagnostic(exc)])
        (folder / "private-error.log").write_text(traceback.format_exc(), encoding="utf8")
    save(folder / "run.json", row)
    print("Finished" if row["finished"] else "FAILED", row.get("seconds"), row["errors"], flush=True)
    return row


def verdict(root, model, mode, group):
    if not group[mode]["finished"]:
        return dict(status="failed", passed=False)
    if mode == "stock":
        return dict(status="reference", passed=True)
    if "stock" not in group:
        return dict(status="pending", passed=None)
    if not group["stock"]["finished"]:
        return dict(status="no_reference", passed=None)
    folder = root / model / mode
    try:
        result = compare(root, model, mode)
        save(folder / "comparison.json", result)
    except Exception as exc:
        (folder / "private-comparison.log").write_text(traceback.format_exc(), encoding="utf8")
        result = dict(passed=False, reason=diagnostic(exc))
        save(folder / "comparison.json", result)
    result["status"] = "pass" if result["passed"] else "mismatch"
    if result["passed"]:
        result["stock_over_time"] = group["stock"]["seconds"] / group[mode]["seconds"]
    print("Compare", model, mode, result["status"], result.get("reason", ""), flush=True)
    return result


def report(out, rows):
    results = list(rows.values())
    # Each speed ratio uses the successful reference from the same round and model.
    groups = {}
    for row in results:
        if row.get("comparison", {}).get("status") == "pass":
            groups.setdefault((row["model"], row["mode"]), []).append(row)
    summary = []
    for (model, mode), tested in groups.items():
        refs = [rows[(r["round"], model, "stock")] for r in tested]
        summary.append(
            dict(
                model=model,
                mode=mode,
                paired_rounds=[r["round"] for r in tested],
                median_seconds=median(r["seconds"] for r in tested),
                paired_stock_median_seconds=median(r["seconds"] for r in refs),
                median_paired_speedup=median(r["comparison"]["stock_over_time"] for r in tested),
            )
        )
    save(out / "results.json", dict(schema=1, runs=results, summary=summary))


def batch(args, paths, gpu):
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if not args.resume and any(out.iterdir()):
        raise SystemExit("Use a fresh output folder or --resume")
    hashes = {k: digest(p) for k, p in paths.items()}
    manifest = read(ROOT / "models/inputs.json")
    rows = {}
    # Include earlier subsets when resuming. Never delete or replace a completed run.
    if args.resume:
        for file in sorted(out.glob("r[0-9][0-9]/*/*/run.json")):
            row = read(file)
            n, model, mode = row["round"], row["model"], row["mode"]
            require(
                model in MODELS and mode in MODES and file.parent == out / f"r{n:02}" / model / mode,
                "unexpected run location",
            )
            require(row["threads_requested"] == args.threads, "changed thread request")
            require(row["input_sha256"] == manifest[model]["sha256"], "changed input manifest")
            require(hashes.setdefault(mode, row["entry_sha256"]) == row["entry_sha256"], "changed executable")
            if row["finished"]:
                audit(file.parent, model, mode)
            rows[(n, model, mode)] = row
    for n in range(1, args.rounds + 1):
        root = out / f"r{n:02}"
        order = MODES if n % 2 else MODES[::-1]
        for model in args.models:
            sha = manifest[model]["sha256"]
            require(digest(ROOT / "models" / (model + ".inp")) == sha, "changed case")
            group = {m: rows[(n, model, m)] for m in MODES if (n, model, m) in rows}
            for mode in order:
                if mode not in paths or mode in group:
                    continue
                ident = dict(
                    model=model,
                    mode=mode,
                    round=n,
                    threads_requested=args.threads,
                    input_sha256=sha,
                    entry_sha256=hashes[mode],
                )
                folder = root / model / mode
                if folder.exists():
                    require(args.resume and not (folder / "run.json").exists(), "incomplete output folder")
                    # Preserve files left by an interruption before trying this condition again.
                    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%f")
                    folder.rename(folder.with_name(mode + "-interrupted-" + stamp))
                row = one(root, ident, paths[mode], gpu, args.timeout)
                rows[(n, model, mode)] = group[mode] = row
                report(out, rows)
                for key in group:
                    if key == mode or mode == "stock":
                        group[key]["comparison"] = verdict(root, model, key, group)
                report(out, rows)
            for key in group:
                if "comparison" not in group[key]:
                    group[key]["comparison"] = verdict(root, model, key, group)
            report(out, rows)
    # Preserve comparisons for other model/round subsets as well.
    for (n, model, mode), row in rows.items():
        if "comparison" not in row:
            group = {m: rows[(n, model, m)] for m in MODES if (n, model, m) in rows}
            row["comparison"] = verdict(out / f"r{n:02}", model, mode, group)
    report(out, rows)
    return int(any(r["comparison"].get("passed") is not True for r in rows.values()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for mode in MODES:
        parser.add_argument("--" + mode, type=Path, help=mode + " executable")
    parser.add_argument(
        "--out", type=Path, required=True, help="Private work directory, publish only results.json and traces"
    )
    parser.add_argument("--models", choices=MODELS, nargs="+", default=MODELS)
    parser.add_argument(
        "--rounds", type=int, choices=range(1, 16), default=2, help="Total rounds including resumed runs"
    )
    parser.add_argument("--threads", type=int, default=16)
    parser.add_argument("--timeout", type=int, default=3600, help="Seconds per job")
    parser.add_argument("--resume", action="store_true")
    args = parser.parse_args()
    paths = {mode: getattr(args, mode).resolve() for mode in MODES if getattr(args, mode)}
    if not paths or any(not exe.is_file() for exe in paths.values()):
        parser.error("Supply one or more existing solver executable paths")
    if not 1 <= args.threads <= 256 or args.timeout <= 0:
        parser.error("Invalid threads or timeout")
    if len(set(args.models)) != len(args.models):
        parser.error("Duplicate models")
    gpu = V100()
    try:
        return batch(args, paths, gpu)
    finally:
        gpu.close()


if __name__ == "__main__":
    raise SystemExit(main())
