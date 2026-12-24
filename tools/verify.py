"""Recheck the five included CalculiX 2.24 ASCII decks against matched stock runs."""

import argparse
from collections import Counter
import hashlib
import json
import math
import re
from itertools import islice
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
MODELS = ["Flexure", "Plate", "Flange", "Beam", "Contact"]


class CheckError(ValueError):
    pass


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def require(ok, why):
    if not ok:
        raise CheckError(why)


# The ASCII FRD/DAT reader and tolerances are based on the 2.22 benchmark.
def measure(a, b, floor=1e-10):
    require(
        a.shape == b.shape and a.size and np.isfinite(a).all() and np.isfinite(b).all(),
        "numeric layout or NaN",
    )
    return dict(count=int(a.size), max_abs=float(abs(a - b).max()), peak=float(abs(a).max()), floor=floor)


def finish(r):
    r["relative_to_peak"] = r["max_abs"] / r["peak"] if r["peak"] else None
    r["passed"] = r["max_abs"] <= max(1e-5 * r["peak"], r["floor"])
    return r


def header(fp):
    # Hash every mesh record. Ignore only process metadata before the mesh.

    h = hashlib.sha256()
    for line in fp:
        if line.lstrip().startswith(b"2C "):
            break
    else:
        raise ValueError("Missing nodes")
    h.update(line.rstrip() + b"\n")
    for line in fp:
        if line.lstrip().startswith(b"1PSTEP"):
            return h.digest(), line.split()
        h.update(line.rstrip() + b"\n")
    raise ValueError("Missing fields")


def block(fp, n, w):
    rows = [v.rstrip(b"\r\n") for v in islice(fp, n)]
    require(
        len(rows) == n and all(len(v) == 13 + 12 * w and v.startswith(b" -1") for v in rows), "FRD row width"
    )
    return b"".join(v[3:13] for v in rows), np.frombuffer(b"".join(v[13:] for v in rows), dtype="S12").astype(
        float
    ).reshape(n, w)


def fields(a, b):
    out = {}

    def pair():
        u = a.readline().rstrip()
        v = b.readline().rstrip()
        require(u == v and u, "FRD headers or layout differ")
        return u.split()

    x, y = header(a), header(b)
    require(x == y, "Mesh or first frame differs")
    step = x[1]
    while step != [b"9999"]:
        require(len(step) == 4 and step[0] == b"1PSTEP", "Expected step")
        u = a.readline().rstrip()
        require(u == b.readline().rstrip() and u.startswith(b"  100C"), "FRD time, frame or count")
        n = int(u[24:36])
        tag = pair()
        require(tag[0] == b"-4" and n > 0, "FRD description")
        name = tag[1].decode("ascii")
        require(re.fullmatch(r"[a-zA-Z0-9_]+", name), "field name")
        comps = [pair()[1] for _ in range(int(tag[2]))]
        w = len([v for v in comps if v != b"ALL"])
        key = ".".join([step[3].decode(), step[2].decode(), name])
        require(key not in out, "Duplicate frame")
        # Contact displacements and tractions have different units. Compare separately.
        groups = [(key, slice(None))]
        if name == "CONTACT":
            require(w == 6, "contact width")
            groups = [(key + "_motion", slice(0, 3)), (key + "_traction", slice(3, 6))]
        for start in range(0, n, 32768):
            m = min(n - start, 32768)
            ids, av = block(a, m, w)
            id2, bv = block(b, m, w)
            require(ids == id2, "node IDs")
            for k, cols in groups:
                r = measure(av[:, cols], bv[:, cols], 1e-8 if name in ("ERROR", "FORC") else 1e-10)
                if k in out:
                    q = out[k]
                    r.update(
                        count=q["count"] + r["count"],
                        peak=max(q["peak"], r["peak"]),
                        max_abs=max(q["max_abs"], r["max_abs"]),
                    )
                out[k] = r
        require(pair() == [b"-3"], "FRD end of block")
        step = pair()
    require(not a.read().strip() and not b.read().strip(), "Unexpected FRD tail")
    return {k: finish(v) for k, v in out.items()}


def dat(path):
    tables = []
    label = ""
    rows = []
    for line in path.read_text(encoding="ascii").splitlines() + ["end"]:
        cols = line.split()
        if not cols:
            continue
        if re.match(r"^[-+.0-9]", cols[0]):
            rows.append([float(x) for x in cols])
        else:
            if rows:
                tables.append((label, np.array(rows)))
            if rows:
                label = ""
            rows = []
            label += " " + " ".join(cols)
    return tables


def tables(p, q):
    a, b = dat(p), dat(q)
    require(len(a) == len(b), "DAT table count")
    out = {}
    for j, ((tag, av), (other, bv)) in enumerate(zip(a, b)):
        require(tag == other and av.shape == bv.shape, "DAT headers or dimensions differ")
        require(not any(c in tag for c in [chr(92), "/", ":"]), "invalid table name")
        title = tag.lower()
        ids = 2 if "integ.pnt." in title or "element+face" in title else int("displacements (" in title)
        require(np.array_equal(av[:, :ids], bv[:, :ids]), "DAT indexing")
        if "number of contact elements" in title:
            require(np.array_equal(av, bv), "contact count")
        v = av[:, ids:]
        groups = [(0, v.shape[1])]
        if "moment about the origin" in title or "and mean normal" in title:
            groups = [(0, 3), (3, 6)]
        if "shear force (size)" in title:
            groups = [(0, 1), (1, 2), (2, 3)]
        for l, h in groups:
            out[str(j + 1) + "[" + str(l) + "] " + tag.strip()] = finish(
                measure(v[:, l:h], bv[:, ids + l : ids + h], 1e-10)
            )
    return out


def history(folder, model):
    def rows(ext):
        content = (folder / ("model." + ext)).read_text(encoding="ascii")
        if not content.startswith("SUMMARY OF"):
            raise CheckError("missing " + ext + " header")
        return [r.split() for r in content.splitlines() if r.strip() and r.split()[0].isdigit()]

    sta, cvg = rows("sta"), rows("cvg")
    require(sta and all(len(row) == 7 for row in sta), "STA layout")
    require(all(len(row) == 9 for row in cvg), "CVG layout")
    for row in sta + cvg:
        require(all(math.isfinite(float(value)) for value in row), "non-finite history")
    iterations = sum(int(row[3]) for row in sta)
    require(0 < iterations <= 15 and len(cvg) <= 15, "outer iteration limit")
    require(float(sta[-1][4]) == 1.0, "incomplete step")
    if model in ("Flexure", "Contact"):
        require(len(cvg) == iterations, "incomplete nonlinear history")
    return dict(sta=sta, cvg=cvg, iterations=iterations)


def evidence(folder, mode):
    """Only return numeric data and known tokens, never raw log lines."""
    log = (folder / "solver.log").read_text(encoding="utf8", errors="replace")
    versions = re.findall(r"CalculiX Version ([0-9.]+)\b", log)
    issues = []
    if not versions or set(versions) != {"2.24"}:
        issues.append("version")
    if "Job finished" not in log or "*ERROR" in log.upper():
        issues.append("completion")
    result = dict(versions=versions, gpu_events={}, backward_errors=[], componentwise_errors=[])
    events = folder / "model.gpu.jsonl"
    if mode != "v100" and events.exists():
        issues.append("unexpected GPU events")
    if mode == "stock":
        count = len(re.findall(r"using the (?:un)?symmetric pardiso solver", log, re.I))
        if not count or "CPU_PARDISO VERIFIED" in log or "backend=GPU" in log:
            issues.append("reference PARDISO route")
        result.update(route="PARDISO", pardiso_markers=count)
    elif mode == "cpu":
        values = re.findall(r"CPU_PARDISO VERIFIED[^\n]*?\bbackward_error=(\S+)", log)
        expected = re.findall(r"Verified result published\. Solves=(\d+)", log)
        if (
            not values
            or len(values) != log.count("CPU_PARDISO VERIFIED")
            or not expected
            or int(expected[-1]) > len(values)
            or int(expected[-1]) == 0
        ):
            issues.append("CPU checks or publication")
        fallback = len(re.findall(r"WALL_FALLBACK|MIXED_FALLBACK", log))
        result.update(
            route=(
                "CPU fallback"
                if fallback
                else (
                    "CPU mixed"
                    if "WALL_ACTIVE" in log
                    else "CPU repeated" if "REPEAT_PHASE" in log else "CPU checked"
                )
            ),
            fallback_markers=fallback,
            pattern_reuses=len(re.findall(r"REPEAT_PATTERN .*?reused=1", log)),
            backward_errors=[float(v) for v in values],
        )
    elif mode == "v100":
        if "backend=GPU" not in log or "selected=Tesla V100" not in log:
            issues.append("V100 routing")
        records = [
            json.loads(line) for line in events.read_text(encoding="utf8").splitlines() if line.strip()
        ]
        names = [v["event"] for v in records]
        require(all(re.fullmatch(r"[a-zA-Z0-9_.-]+", n) for n in names), "invalid event")
        solves = [v for v in records if v["event"] == "solve_verified"]
        components = [v for v in records if v["event"] == "componentwise_verified"]
        if (
            not solves
            or len(solves) != len(components)
            or any(
                (a.get("n"), a.get("nnz")) != (b.get("n"), b.get("nnz")) for a, b in zip(solves, components)
            )
        ):
            issues.append("GPU verification pairs")
        result.update(
            route="Tesla V100",
            gpu_events=dict(Counter(names)),
            pattern_reuses=names.count("analysis_reused_exact_pattern"),
            event_seconds={
                n: sum(float(r["seconds"]) for r in records if r["event"] == n)
                for n in ("analysis", "factor", "solve_verified")
            },
            backward_errors=[float(v["backward_error"]) for v in solves],
            componentwise_errors=[float(v["backward_error"]) for v in components],
        )
        require(
            all(math.isfinite(t) and t >= 0 for t in result["event_seconds"].values()), "invalid event time"
        )
    values = result["backward_errors"] + result["componentwise_errors"]
    require(all(math.isfinite(v) for v in values), "non-finite backward error")
    if any(not 0 <= v <= 1e-9 for v in values):
        issues.append("backward error")
    result.update(
        verified_solves=len(result["backward_errors"]), max_backward_error=max(values, default=None)
    )
    return result, issues


def diagnostic(exc):
    return str(exc) if isinstance(exc, CheckError) else type(exc).__name__


def collect(folder, row):
    """Inspect a completed execution without hiding failed attempts or missing evidence."""
    issues = []
    if row["exit_code"] != 0 or row["timed_out"]:
        issues.append("process")
    if digest(folder / "model.inp") != row["input_sha256"]:
        issues.append("changed input")
    files = {}
    for ext in ("frd", "sta", "dat", "cvg", "gpu.jsonl"):
        path = folder / ("model." + ext)
        if path.is_file():
            files[ext] = digest(path)
        if ext != "gpu.jsonl" and (ext not in files or not path.stat().st_size):
            issues.append("missing or empty " + ext)
    row.update(output_sha256=files, log_sha256=digest(folder / "solver.log"))
    try:
        row.update(history(folder, row["model"]))
    except Exception as exc:
        issues.append("history " + diagnostic(exc))
    try:
        info, errors = evidence(folder, row["mode"])
        row.update(info)
        issues.extend(errors)
    except Exception as exc:
        issues.append("evidence " + diagnostic(exc))
    row.update(finished=not issues, errors=issues)


def audit(folder, model, mode):
    row = read(folder / "run.json")
    require(row["mode"] == mode and row["model"] == model and row["finished"], "execution")
    case = read(ROOT / "models/inputs.json")[model]
    require(digest(ROOT / "models" / (model + ".inp")) == case["sha256"] == row["input_sha256"], "input")
    require(digest(folder / "trace.json") == row["trace_sha256"], "trace")
    repeat = dict(row)
    collect(folder, repeat)
    require(repeat == row, "output or evidence changed")
    return row


def compare(root, model, mode):
    a, b = root / model / "stock", root / model / mode
    ref = audit(a, model, "stock")
    test = audit(b, model, mode)
    require(
        ref["round"] == test["round"] and ref["threads_requested"] == test["threads_requested"],
        "round or thread request",
    )
    sta_equal = ref["sta"] == test["sta"]
    ra, rb = ref["cvg"], test["cvg"]
    cvg_equal = [r[:5] for r in ra] == [r[:5] for r in rb]
    # Print-precision nonlinear monitors are diagnostics separate from linear backward errors.
    monitors = {}
    if cvg_equal and ra:
        for col, label in enumerate(
            (
                "force_residual_pct",
                "displacement_correction_pct",
                "flux_residual_pct",
                "temperature_correction_pct",
            ),
            start=5,
        ):
            x = np.array([float(r[col]) for r in ra])
            y = np.array([float(r[col]) for r in rb])
            monitors[label] = dict(
                max_abs_delta=float(abs(x - y).max()),
                reference_last=float(x[-1]),
                candidate_last=float(y[-1]),
                identical=bool(np.array_equal(x, y)),
            )
    result = dict(sta_equal=sta_equal, cvg_history_equal=cvg_equal, cvg_monitors=monitors, passed=False)
    try:
        with (a / "model.frd").open("rb") as f, (b / "model.frd").open("rb") as g:
            frd = fields(f, g)
        data = tables(a / "model.dat", b / "model.dat")
        for _, increment, *_ in ref["sta"]:
            requested = ["DISP", "STRESS"]
            if model == "Contact":
                requested.extend(("CONTACT_motion", "CONTACT_traction"))
            require(all("1." + increment + "." + k in frd for k in requested), "missing FRD values")
        require(data and any("total force (" in k for k in data), "missing DAT values")
        values = list(frd.values()) + list(data.values())
        passed = sta_equal and cvg_equal and all(v["passed"] for v in values)
        result.update(frd=frd, dat=data, passed=passed, scalars=sum(v["count"] for v in values))
    except Exception as exc:
        result.update(reason=diagnostic(exc))
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--models", nargs="+", choices=MODELS, default=MODELS)
    p.add_argument("--modes", nargs="+", choices=("cpu", "v100"), default=("cpu", "v100"))
    p.add_argument("--rounds", type=int, choices=range(1, 16), default=2)
    args = p.parse_args()
    ok = True
    for n in range(1, args.rounds + 1):
        root = args.out / f"r{n:02}"
        for model in args.models:
            for mode in args.modes:
                try:
                    result = compare(root, model, mode)
                    saved = read(root / model / mode / "comparison.json")
                    require(result == saved, "saved comparison differs")
                    require(result["passed"], "numeric comparison failed")
                    print(n, model, mode, "PASS")
                except Exception as exc:
                    print(n, model, mode, "FAIL", diagnostic(exc))
                    ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
