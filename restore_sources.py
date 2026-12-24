"""Apply the two review patches to a local CalculiX 2.24 archive, offline.
SPDX-License-Identifier: GPL-2.0-only
"""
from pathlib import Path
import argparse, hashlib, io, json, re, shutil, tarfile, tempfile

HERE = Path(__file__).resolve().parent
BASE = 'aacf7a861a3612f742171dfbe6e3dbecf4b1b59ddd1188f3a45fd51b25639005'
VARIANTS = {'cpu': 'source/cpu/native/source', 'v100': 'source/gpu/core/source'}
HUNK = re.compile(rb'^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@')
def sha(data):
    return hashlib.sha256(data).hexdigest()
def require(ok, message):
    if not ok:
        raise ValueError(message)
def load_original(archive):
    require(archive.stat().st_size == 1555763, 'Unexpected source archive size')
    raw = archive.read_bytes()
    require(sha(raw) == BASE, 'Expected the original ccx_2.24.src.tar.bz2')
    files = {}
    with tarfile.open(fileobj=io.BytesIO(raw), mode='r:bz2') as tar:
        for m in tar:
            if not m.isfile() or '/src/' not in m.name:
                continue
            name = m.name.split('/src/')[-1]
            if '/' not in name:
                require(name not in files, 'Duplicate upstream filename')
                files[name] = tar.extractfile(m).read()
    return files

def apply_diff(original, patch):
    """Strict single-directory unified diff. No fuzzy offsets or shell calls."""
    changed = {}
    for group in re.split(rb'(?m)^--- a/src/', patch.read_bytes())[1:]:
        rows = group.splitlines(keepends=True)
        name = rows[0].rstrip(b'\n').decode('ascii')
        require(name in original and name not in changed, 'Unexpected target '+name)
        require(rows[1] == b'+++ b/src/'+rows[0], 'Unexpected new path')
        src = original[name].replace(b'\r\n', b'\n').splitlines(keepends=True)
        dst = []
        pos = 0
        i = 2
        while i < len(rows):
            h = HUNK.match(rows[i])
            require(h, 'Malformed hunk in '+name)
            left, old_count, right, new_count = [int(x or b'1') for x in h.groups()]
            i += 1
            start = left - int(old_count != 0)
            require(pos <= start <= len(src), 'Bad offset for '+name)
            dst.extend(src[pos:start])
            pos = start
            before = len(dst)
            require(before == right - int(new_count != 0), 'Bad result offset')
            while i < len(rows) and not rows[i].startswith(b'@@ '):
                marker, data = rows[i][0:1], rows[i][1:]
                require(marker in (b'+', b'-', b' '), 'Unexpected operation')
                i += 1
                if i < len(rows) and rows[i].startswith(b'\\ No newline'):
                    data = data.removesuffix(b'\n')
                    i += 1
                if marker != b'+':
                    require(pos < len(src) and src[pos] == data, 'Context mismatch in '+name)
                    pos += 1
                if marker != b'-':
                    dst.append(data)
            require(pos-start == old_count and len(dst)-before == new_count, 'Hunk length mismatch')
        changed[name] = b''.join(dst+src[pos:])
    return changed

def restore(archive, dest):
    require(not dest.exists() and not dest.is_relative_to(HERE), 'Choose a fresh directory outside this kit')
    original = load_original(archive)
    wanted = json.loads((HERE/'changes/restore.json').read_text(encoding='utf8'))
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='ccx-', dir=dest.parent) as tmp:
        work = Path(tmp)/'prepared'
        shutil.copytree(HERE, work, ignore=shutil.ignore_patterns('__pycache__', '.git', '*.pyc'))
        (work/'reference').mkdir()
        for name, data in original.items():
            require(Path(name).name == name and name not in ('.','..'), 'Bad path')
            (work/'reference'/name).write_bytes(data)
        for mode, subdir in VARIANTS.items():
            delta = apply_diff(original, HERE/'changes'/('ccx-2.24-'+mode+'.patch'))
            specs = wanted[mode]
            require(set(delta) == {k for k,v in specs.items() if v[1]}, 'Incomplete or unexpected change set')
            for name, (expected, fmt) in specs.items():
                require(name in original and re.fullmatch(r'[-+.A-Za-z_0-9]+',name) and name not in ('.','..'), 'Bad filename')
                data = delta[name] if fmt else original[name]
                if fmt == 'crlf':
                    data = data.replace(b'\n', b'\r\n')
                elif fmt == 'first-lf':
                    first, sep, tail = data.partition(b'\n')
                    data = first+sep+tail.replace(b'\n', b'\r\n')
                require(sha(data) == expected, 'Reconstruction error for '+name)
                path = work/subdir/name
                with path.open('xb') as out:
                    out.write(data)
                require(sha(path.read_bytes()) == expected, 'Readback failed for '+name)
            print(mode, len(specs), 'upstream files verified, including', len(delta), 'patched files')
        require(not dest.exists(), 'Destination changed')
        work.rename(dest)
    print('Ready for local use. Keep this reconstructed tree private.')
    print('Change directory to', dest)

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, required=True, help='Your separately obtained ccx_2.24.src.tar.bz2')
    parser.add_argument('--out', type=Path, required=True, help='New directory outside the kit')
    args = parser.parse_args()
    restore(args.archive.resolve(strict=True), args.out.resolve())
