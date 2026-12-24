"""Acquire the optional official Intel header wheel for the reference build only."""
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import sys, urllib.request, zipfile,hashlib
url='https://files.pythonhosted.org/packages/f5/97/6ab9983c7e468d0a4f58189c8d63719a25c08c9579cde170095f00d05480/mkl_include-2022.2.1-py2.py3-none-win_amd64.whl'
sha='460874c6e4b7ce5e569fe0ec846ec4de282fc1a9556215201d57ee10c7cfbdd6'
if __name__=='__main__':
    dest=Path(sys.argv[1]).resolve()
    dest.mkdir(parents=True, exist_ok=True)
    f=dest/url.split('/')[-1]
    if not f.exists(): urllib.request.urlretrieve(url,f)
    if hashlib.sha256(f.read_bytes()).hexdigest()!=sha: raise ValueError('Unexpected Intel package')
    with zipfile.ZipFile(f) as z:
        for name in z.namelist():
            if '/include/' in name and name.endswith('.h') and '/' not in name.split('/include/')[-1]:
                (dest/Path(name).name).write_bytes(z.read(name))
    if not (dest/'mkl_service.h').is_file():raise ValueError('Missing header')

