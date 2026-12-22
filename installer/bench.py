"""Compare the PrePoMax 3.0.0 reference solver and installed CalculiX 2.22 extensions."""

import argparse
import hashlib
import json
import math
import sys
from datetime import datetime
from html import escape
from pathlib import Path


MODELS = ("Flexure", "Plate", "Flange", "Beam", "Contact")
NAMES = {"stock": "Stock PARDISO", "cpu": "Optimized CPU", "v100": "Tesla V100"}
THREADS = 16


def log(message):
    print(message, flush=True)


def explain(exc, args):
    if isinstance(exc, ModuleNotFoundError) and exc.name == "numpy":
        return "NumPy is missing. Install NumPy in the Python environment used by this benchmark."
    if isinstance(exc, OSError):
        reason = {2: "Missing file", 13: "Access denied", 28: "Disk full"}.get(
            exc.errno, f"File or process error {getattr(exc, 'winerror', None) or exc.errno}")
        return f"{reason} ({Path(exc.filename).name})" if exc.filename else reason
    message = str(exc) or type(exc).__name__
    for path, label in ((args.out, "."), (args.app, "<app>"), (args.kit, "<kit>")):
        message = message.replace(str(path), label)
    return message


def load_kit(kit, model):
    if sys.version_info < (3, 11) or sys.maxsize <= 2**32:
        raise RuntimeError("Use 64-bit Python 3.11 or later with NumPy.")
    # Validate the files this command uses against the original release manifest.
    tools = kit / "tools"
    manifest = (kit / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines()
    hashes = {name: digest for digest, name in (line.split("  ", 1) for line in manifest)}
    for name in ("tools/benchmark.py", "tools/verify.py", "tools/install.py",
                 "tools/base.json", "models/inputs.json", f"models/{model}.inp"):
        with (kit / name).open("rb") as source:
            if hashlib.file_digest(source, "sha256").hexdigest() != hashes.get(name):
                raise ValueError(f"Kit checksum mismatch for {name}")
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(tools))
    import benchmark
    import install
    import verify
    for module in (benchmark, install, verify):
        if Path(module.__file__).resolve() != tools / (module.__name__ + ".py"):
            raise ImportError(f"Unexpected module location for {module.__name__}")
    return benchmark, install, verify


def check_files(app, expected, names, digest):
    for name in names:
        if name not in expected or digest(app / name) != expected[name]:
            raise ValueError(f"Missing or changed installation file {name}")


def compare(args, mode, result, verify):
    log(f"Comparing {NAMES[mode]} with stock results...")
    data = verify.verify(args.out, args.model, mode)
    folder = args.out / args.model / mode
    (folder / "comparison.json").write_text(
        json.dumps(data, indent=2, allow_nan=False), encoding="utf-8")
    groups = {f"{kind.upper()} {key}": record for kind in ("frd", "dat")
              for key, record in data[kind].items()}
    failed = [key for key, item in groups.items() if not item["passed"]]
    details = result["details"]
    details.append(f"Compared {sum(v['count'] for v in groups.values()):,} values "
                   f"across {len(data['frd']) + len(data['dat'])} groups "
                   f"(FRD {len(data['frd'])}, DAT {len(data['dat'])}). "
                   f"Matched step records ({len(data['sta'])}) and convergence rows ({len(data['cvg'])}).")
    for field, label in (("DISP", "Displacement"), ("STRESS", "Stress")):
        relevant = [v for k, v in data["frd"].items() if k.endswith("." + field)]
        details.append(f"The maximum absolute difference in {label.lower()} "
                       f"was {max(v['max_abs'] for v in relevant):.6g}.")

    def fraction_used(key):
        item = groups[key]
        return item["max_abs"] / max(1e-5 * item["peak"], item["floor"])

    worst = max(groups, key=fraction_used)
    details.append(f"Largest fraction of tolerance used was {fraction_used(worst):.4%} "
                   f"for {worst}.")
    if data["passed"] is not True or failed:
        raise ValueError("Output differences exceeded tolerance. " + ", ".join(failed))


def execute(args, results):
    log("Checking the source kit, model and installed solver files...")
    benchmark, install, verify = load_kit(args.kit, args.model)
    base = json.loads((args.kit / "tools/base.json").read_text(encoding="utf-8"))
    added = json.loads((args.app / "solver-copy.json").read_text(encoding="utf-8"))
    check_files(args.app, base, base, benchmark.digest)
    for index, (mode, result) in enumerate(results.items(), 1):
        if mode != "stock" and results["stock"]["status"] != "Reference":
            result["details"].append("A valid reference run is required.")
            continue
        log(f"[{index}/{len(results)}] {NAMES[mode]} on {args.model}")
        try:
            if mode != "stock":
                folder, names = (("SolverCPU", install.CPU) if mode == "cpu"
                                 else ("SolverV100", install.GPU))
                check_files(args.app, added, (folder + "/" + n for n in names), benchmark.digest)
            run = benchmark.run(args.app, args.out, args.model, mode, THREADS)
            seconds = run["seconds"]
            if not run["finished"] or run["exit_code"] or not math.isfinite(seconds) or seconds <= 0:
                raise ValueError("Invalid solver completion or elapsed time.")
            result["seconds"] = seconds
            if mode == "stock":
                result["details"].append("Reference completed with the stock PARDISO solver.")
                result["status"] = "Reference"
            else:
                result["details"].append(f"The maximum logged backward error "
                                         f"was {run['max_backward_error']:.6g} "
                                         f"(verified solves {run['verified_solves']}).")
                compare(args, mode, result, verify)
                result["status"] = "PASS"
                log(f"{NAMES[mode]} passed the output comparison.")
        except Exception as exc:
            result["status"] = "FAIL"
            reason = explain(exc, args)
            result["details"].append(reason)
            log(f"{NAMES[mode]} failed. {reason}")


def report(args, results, error):
    passed = not error and all(r["status"] == ("Reference" if m == "stock" else "PASS")
                               for m, r in results.items())
    status = "PASS" if passed else "FAIL"
    title = f"CalculiX 2.22 benchmark / {args.model}"
    date = datetime.now().astimezone().isoformat(timespec="seconds")
    rows, details = [], []
    if error:
        details.append(("Benchmark stopped", [error], []))
    for mode, result in results.items():
        seconds = result.get("seconds")
        ratio = change = "-"
        if result["status"] == "PASS":
            stock = results["stock"]["seconds"]
            ratio = f"{stock / seconds:.4f}x"
            change = f"{(seconds / stock - 1):+.2%}"
        rows.append((NAMES[mode], result["status"], f"{seconds:.4f}" if seconds else "-", ratio, change))
        links = [f"{args.model}/{mode}/{file}" for file in ("solver.log", "run.json", "comparison.json")
                 if (args.out / args.model / mode / file).is_file()]
        details.append((NAMES[mode], result["details"], links))
    notes = [
        "A ratio above 1 means faster. A negative time change means less time. "
        "Ratios use the stock time divided by the time of each verified run.",
        "Each solver ran at most once, in the order shown. Timings cover the solver process "
        "including launch, input, internal retries and result writing. They exclude meshing, "
        "the GUI, file setup and independent verification. Background load and cache state can affect times.",
        f"The kit requests {THREADS} OpenMP and MKL threads and one OpenBLAS thread. "
        "Individual solvers can adjust thread usage.",
        "The CPU and V100 require logged backward errors at or below 1e-9. "
        "A V100 run also requires GPU routing and paired verification events.",
        "The kit checks input and output hashes, mesh, step history, convergence records and printed results. "
        "Each field or table group allows a maximum absolute difference of 1e-5 times the stock peak "
        "or the absolute floor, whichever is larger. The floor is 1e-10, except 1e-8 for FRD FORC and ERROR.",
        "Passing establishes agreement for this example at printed precision. Validate your own models separately."
    ]
    header = ("Solver", "Result", "Seconds", "Stock / run", "Time change")
    text = [title, f"Overall result  {status}", date, ""]
    machine = Path(__file__).resolve().parent / "hardware.txt"
    system = machine.read_text(encoding="utf-8") if machine.is_file() else ""
    html = [f"""<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{escape(title)}</title><style>
body{{margin:3em auto;padding:0 1em;max-width:56em;font:16px/1.5 "Segoe UI",sans-serif;color:#193044}}
h1{{font-size:1.6em;margin-bottom:.2em}}h2{{font-size:1.12em;margin:1.4em 0 .2em}}
strong{{color:{'#146649' if passed else '#a12525'}}}p{{margin:.25em 0;overflow-wrap:anywhere}}
div{{overflow-x:auto}}table{{margin:1em 0;border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}}
td,th{{text-align:right;padding:.6em;border-bottom:1px solid #cedde2;white-space:nowrap}}
td:first-child,th:first-child{{text-align:left}}th{{background:#eaf2f6}}
a{{color:#005e83;margin-right:1em}}footer{{font-size:.9em;border-top:1px solid #cedde2;margin-top:2em}}
</style><body><h1>{escape(title)}</h1><strong>Overall result &nbsp; {status}</strong>
&nbsp; {date}<p>{escape(system)}</p><div><table>"""]
    for row in [header, *rows]:
        text.append("{:<17} {:<10} {:>11} {:>13} {:>13}".format(*row))
        tag = "th" if row is header else "td"
        html.append("<tr>" + "".join(f"<{tag}>{escape(c)}</{tag}>" for c in row) + "</tr>")
    html.append("</table></div>")
    if system: text.extend(["",system])
    for name, lines, links in details:
        text.extend(["", name, *lines, *links])
        html.append(f"<h2>{escape(name)}</h2>")
        html.extend(f"<p>{escape(line)}</p>" for line in lines)
        html.extend(f'<a href="{link}">{Path(link).name}</a>' for link in links)
    text.extend(["", "How to read these results", *notes])
    html.extend(["<footer><h2>How to read these results</h2>",
                 *(f"<p>{escape(n)}</p>" for n in notes), "</footer></body></html>"])
    (args.out / "summary.txt").write_text("\n".join(text) + "\n", encoding="utf-8")
    (args.out / "report.html").write_text("\n".join(html), encoding="utf-8")
    log(f"{status}  {args.out / 'report.html'}")
    return 0 if passed else 1


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="backslashreplace")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kit", type=Path, required=True, help="Original v1.1.0 kit directory")
    parser.add_argument("--app", type=Path, required=True, help="Installed PrePoMax copy")
    parser.add_argument("--out", type=Path, required=True, help="New results directory")
    parser.add_argument("--model", choices=MODELS, required=True)
    parser.add_argument("--gpu", action="store_true", help="Also test the Tesla V100")
    args = parser.parse_args()
    args.kit, args.app, args.out = args.kit.resolve(), args.app.resolve(), args.out.resolve()
    try:
        args.out.mkdir(parents=True, exist_ok=False)
    except FileExistsError:
        parser.error("The results directory already exists. Choose a new directory.")
    except OSError as exc:
        parser.error(f"Choose a new writable results directory. {explain(exc, args)}")
    modes = ("stock", "cpu", "v100") if args.gpu else ("stock", "cpu")
    results = {m: {"status": "Skipped", "details": []} for m in modes}
    error = None
    try:
        execute(args, results)
    except KeyboardInterrupt:
        error = "Benchmark interrupted."
    except Exception as exc:
        error = explain(exc, args)
    if error:
        log(error)
    return report(args, results, error)


if __name__ == "__main__":
    sys.exit(main())
