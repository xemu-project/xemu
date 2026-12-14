#!/usr/bin/env python3

from pathlib import PurePath
import errno
import json
import os
import shlex
import shutil
import subprocess
import sys

def destdir_join(d1: str, d2: str) -> str:
    if not d1:
        return d2
    # c:\destdir + c:\prefix must produce c:\destdir\prefix
    return str(PurePath(d1, *PurePath(d2).parts[1:]))

introspect = os.environ.get('MESONINTROSPECT')
out = subprocess.run([*shlex.split(introspect), '--installed'],
                     stdout=subprocess.PIPE, check=True).stdout
for source, dest in json.loads(out).items():
    bundle_dest = destdir_join('qemu-bundle', dest)
    path = os.path.dirname(bundle_dest)
    try:
        os.makedirs(path, exist_ok=True)
    except BaseException as e:
        print(f'error making directory {path}', file=sys.stderr)
        raise e
    try:
        os.symlink(source, bundle_dest)
    except BaseException as e:
        if isinstance(e, OSError) and e.errno == errno.EEXIST:
            continue
        # Windows without Developer Mode / SeCreateSymbolicLinkPrivilege
        # (WinError 1314): fall back to a hardlink, then a plain copy.
        # At configure time the source usually does not exist yet (it is a
        # build output), so neither is possible; skip it with a warning
        # instead of aborting the whole configure.
        if os.name == 'nt' and isinstance(e, OSError) and \
                (getattr(e, 'winerror', None) == 1314 or e.errno == 1314):
            try:
                os.link(source, bundle_dest)
                continue
            except OSError:
                pass
            try:
                shutil.copy2(source, bundle_dest)
                continue
            except OSError:
                pass
            if not os.path.exists(source):
                print(f'warning: skipping symbolic link {dest} '
                      '(source not built yet)', file=sys.stderr)
                continue
        if os.name == 'nt':
            print('Please enable Developer Mode to support soft link '
                  'without Administrator permission')
        print(f'error making symbolic link {dest}', file=sys.stderr)
        raise e
