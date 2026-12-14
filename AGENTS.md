# xemu agent notes

xemu is a QEMU fork (original Xbox emulator). Most of the tree is upstream
QEMU; Xbox-specific work lives in `hw/xbox/`, the GUI in `ui/xui/` (`*.cc`),
and `xemu-*.c/h` at the root. Generic entrypoint is QEMU's: `system/main.c`
(`main` -> `qemu_main`); Xbox machine type `"xbox"` is registered in
`hw/xbox/xbox.c` (`TYPE_XBOX_MACHINE` in `hw/xbox/xbox.h`).

## Scope rules (from CONTRIBUTING.md — read it)

- Faithful hardware emulation over per-title fixes: **no per-game hacks**
  (no hardcoded title checks). Accuracy beats performance if provable.
  QoL enhancements must be optional/configurable and off by default.
- Keep Xbox logic isolated in `hw/xbox/`; avoid diverging QEMU core.
  General QEMU fixes should go upstream to QEMU instead.
- One fix/feature per PR; minimal diff — no unrelated refactor, rename,
  or reformatting. Reformat-only changes go in a separate PR.
- Before starting: check open PRs/issues for duplicate work; branch from
  latest upstream `master` and rebase before submitting.
- Never invent register/bitfield behaviour: cross-check `hw/xbox/`
  (NV2A: `hw/xbox/nv2a/`, pgraph backends under `nv2a/pgraph/{gl,vk,null}`,
  MCPX/APU: `hw/xbox/mcpx/apu/`, nvnet: `hw/xbox/mcpx/nvnet/`) or hardware docs.

## Build & test (exact commands)

```sh
git clone --recurse-submodules https://github.com/xemu-project/xemu.git
./build.sh                  # canonical wrapper; --debug adds --enable-debug
                            #   --enable-trace-backends=log, -DXEMU_DEBUG_BUILD=1
./build.sh -j8              # -jN job count; extra args pass through to ./configure
```

- `build.sh` runs `./configure --target-list=i386-softmmu
  --extra-cflags="-DXBOX=1 ..."` then builds only `qemu-system-i386`
  (`qemu-system-i386w.exe` on Windows) and copies it to `dist/xemu[.exe]`.
  Prefer it over hand-rolled `configure` so `-DXBOX=1` isn't missed.
  Manual/CI equivalent: `./configure --target-list=i386-softmmu --disable-werror`
  then `make -j$(nproc) qemu-system-i386`.
- Windows: build in an MSYS2/MinGW bash (`Makefile` forces `SHELL=bash`),
  not PowerShell. CI cross-builds from Linux via
  `./build.sh -p win64-cross` with `CROSSPREFIX`/`CROSSAR` set
  (`.github/workflows/build-windows.yml`).
- Native MSYS2/MINGW64 recipe (verified on this fork): start from
  `docs/devel/build-environment.rst` deps, plus
  `mingw-w64-x86_64-{cmake,libsamplerate,python-yaml,vulkan-headers,curl}`.
  `libnfs` does not exist in the mingw64 repo (configure disables it;
  optional). SDL2 is provided by `mingw-w64-x86_64-sdl2-compat`.
  Gotchas: (1) `configs/meson/windows.txt` sets `prefix='/qemu'`, which
  meson rejects on Windows — pass a Windows-style prefix:
  `./build.sh --prefix=C:/some/path`. (2) MSYS `tar` (`/usr/bin/tar`)
  treats `C:/...` as a remote `host:path`; make `tar` resolve to bsdtar
  first (`cp /mingw64/bin/bsdtar.exe /mingw64/bin/tar.exe`).
  `warning: skipping symbolic link ... (source not built yet)` at
  configure time is expected without Developer Mode on this fork.
- Meson >= 1.5.0 required (`meson.build`); `configure` sets up `pyvenv/`.
- Build tree path must contain no spaces or colons (`Makefile:4` errors out).
- Windows clone gotcha: `--recurse-submodules` into a deep path (e.g. under
  `Documents\...`) fails on `roms/edk2/.../openssl/pyca-cryptography` files
  >260 chars. Fix: `git config --global core.longpaths true`, then re-run
  `git submodule update --init --recursive` (or checkout that submodule).

Tests (CI order in `.github/workflows/build-tests.yml`; build first or
test failures are misleading — `docs/devel/testing/main.rst`):

```sh
make check-unit     # unit tests (tests/unit/)
make check-xbox     # xbox suite (tests/xbox/: test-nv2a-{swizzle,ptimer,point-size,vsh-carryover})
make check-help     # list all check-* targets
# single test, from build dir:
meson test test-nv2a-swizzle          # or: meson test --suite qemu:xbox
```

- New source files are inert until added to the nearest `meson.build`
  (`specific_ss.add(files(...))`, `xemu_ss.add(...)` for `ui/xui/`).
- Hardware-behaviour changes: provide/suggest a test XBE runnable on real
  hardware and xemu. For NV2A graphics, verify with
  [nxdk_pgraph_tests](https://github.com/abaire/nxdk_pgraph_tests) against
  [golden results](https://github.com/abaire/nxdk_pgraph_tests_golden_results);
  compare via [xemu-nxdk_pgraph_tests_results](https://github.com/xemu-project/xemu-nxdk_pgraph_tests_results)
  / [xemu-dev_pgraph_test_results](https://github.com/abaire/xemu-dev_pgraph_test_results).
  Contribute a new pgraph test if the suite lacks coverage for the fix.

## Style & commits

- QEMU style (`docs/devel/style.rst`, `.clang-format`: 80 cols, 4-space
  indent, no tabs except Makefiles, `SortIncludes: Never`) with xemu
  exceptions: declarations at point of use are fine, `//` comments allowed.
- `clang-format` is **required for newly added files only**; in existing
  files match local style. Run `scripts/checkpatch.pl <patchfile>` before
  submitting (it warns at 100 cols; the target is 80).
- Comment only non-obvious code; stale comments are a maintenance hazard.
- Commits: `<subsystem>: <imperative summary>` (~50–72 chars), blank line,
  body explaining why/hardware quirk/trade-offs. Unsure of prefix?
  `git log -n 5 -- <file>`.

## AI-assisted PRs

- You (the human submitter) must understand and be able to defend every
  line; no unreviewed AI output. Don't blindly use an LLM on issues
  labelled `good first issue` (kept for newcomers).
- PR description must declare the agent/model, e.g.:

  > **Agent Declaration**: This pull request was created with assistance from [Agent Name / Model Name].
