"""Restore the GPU core under a private build directory. No download or in-place patch.
SPDX-License-Identifier: GPL-2.0-only
"""
from pathlib import Path
import hashlib, json, re, shutil

HERE = Path(__file__).resolve().parent
HUNK = re.compile(rb'^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@')
def sha(data):
    return hashlib.sha256(data).hexdigest()
def require(ok, message):
    if not ok:
        raise ValueError(message)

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

def restore(upstream, dest):
    specs = json.loads((HERE/'changes/restore.json').read_bytes())
    original = {}
    for name, (before, after) in specs.items():
        require(re.fullmatch(r'[-+.A-Za-z_0-9]+', name) and name not in ('.','..'), 'Bad filename')
        data = (upstream/name).read_bytes()
        require(sha(data) == before, 'Expected original CalculiX 2.24 file: '+name)
        original[name] = data
    patch = apply_diff(original, HERE/'changes/ccx-2.24-gpu.patch')
    require(set(patch) == {k for k,v in specs.items() if v[1]}, 'Unexpected change set')
    shutil.copytree(HERE/'core', dest, ignore=shutil.ignore_patterns('__pycache__','*.pyc'))
    for name, (before, after) in specs.items():
        data = patch.get(name, original[name])
        require(sha(data) == (after or before), 'Reconstruction error for '+name)
        path = dest/'source'/name
        with path.open('xb') as out:
            out.write(data)
        require(sha(path.read_bytes()) == (after or before), 'Readback failed for '+name)
    print(f'GPU core: {len(specs)} upstream files verified, {len(patch)} changed.', flush=True)
