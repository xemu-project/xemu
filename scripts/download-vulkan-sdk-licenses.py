#!/usr/bin/env python3
"""
Collects the licenses of the Vulkan SDK components that are bundled with xemu,
to be cached under licenses/. Run this when the version of the SDK changes,
with the VERSIONS.txt found in macos-libs/vulkan-sdk-<version>:

    ./scripts/download-vulkan-sdk-licenses.py VERSIONS.txt licenses

The SDK does not include the licenses of its components, so they are taken
from the source revisions that the SDK was built from, which are recorded in
its VERSIONS.txt. For each component this writes the license files distributed
by the project, followed by the copyright and permission notices of the source
files that are built into the bundled library.
"""

import argparse
import os
import re
import subprocess
import tempfile


class Component:
    """
    A project in the SDK, with the paths of its license files and of the
    sources that are built into the library bundled with xemu.
    """

    def __init__(self, name, repo, license_paths, source_paths):
        self.name = name
        self.repo = repo
        self.license_paths = license_paths
        self.source_paths = source_paths


COMPONENTS = [
    Component(
        "Vulkan-Loader",
        "Vulkan-Loader.git",
        ["LICENSE.txt", "LICENSES/"],
        ["loader/"],
    ),
    # KosmicKrisp
    Component(
        "Mesa",
        "mesa.git",
        ["docs/license.rst", "licenses/"],
        [
            "include/vk_video/",
            "include/vulkan/",
            "src/c11/",
            "src/compiler/",
            "src/kosmickrisp/",
            "src/util/",
            "src/vulkan/",
        ],
    ),
]

COPYRIGHT = re.compile(r"copyright\s+(\(c\)|©|\d{4})", re.IGNORECASE)
LINE_COMMENT = re.compile(r"\s*(//|#|;|--|\.\.)")
DECORATION = re.compile(r"^\s*(/\*+|\*+/|\*+|/+|#+|;+|--+|\.\.)?\s?|\s*\**/?\s*$")
INTERPRETER = re.compile(r"!/|-\*-.*-\*-$|(en)?coding[=:]")


def banner(s):
    return "=" * 79 + "\n" + s + "\n" + "=" * 79 + "\n\n"


def get_source_revision(versions_path, repo):
    with open(versions_path, "r", encoding="utf-8") as f:
        m = re.search(rf"^(\w+) : (\S+/{re.escape(repo)})$", f.read(), re.MULTILINE)
    assert m, "Revision not found for " + repo
    return m.group(1), m.group(2)


def fetch(url, revision, paths, dst_path):
    """
    Fetch only the given paths of a revision. git verifies what it receives
    against the revision hash.
    """

    def git(*args):
        subprocess.run(["git", "-C", dst_path, *args], check=True)

    git("init", "-q")
    git("sparse-checkout", "set", "--no-cone", *["/" + p for p in paths])
    git("fetch", "-q", "--depth=1", "--filter=blob:none", url, revision)
    git("-c", "advice.detachedHead=false", "checkout", "-q", "FETCH_HEAD")


def list_files(root_path, paths):
    for path in paths:
        full_path = os.path.join(root_path, path)
        if os.path.isfile(full_path):
            yield path
        for dir_path, dir_names, file_names in os.walk(full_path):
            dir_names.sort()
            for file_name in sorted(file_names):
                file_path = os.path.join(dir_path, file_name)
                # Links may point outside of the paths that were fetched
                if not os.path.islink(file_path):
                    yield os.path.relpath(file_path, root_path)


def read_notice(path):
    """
    Get the comment at the top of a source file that holds its copyright
    notice, as a list of copyright lines and the remaining text.
    """
    try:
        with open(path, "r", encoding="utf-8") as f:
            lines = f.read().splitlines()[:150]
    except UnicodeDecodeError:
        return None

    first = next((i for i, l in enumerate(lines[:60]) if COPYRIGHT.search(l)), None)
    if first is None:
        return None

    # Find the extent of the comment around the first copyright line
    start = end = first
    block_start = max(
        (i for i in range(first + 1) if "/*" in lines[i]), default=None
    )
    if block_start is not None and not any(
        "*/" in l for l in lines[block_start:first]
    ):
        start = block_start
        while end < len(lines) - 1 and "*/" not in lines[end]:
            end += 1
    else:
        m = LINE_COMMENT.match(lines[first])
        if not m:
            return None
        while start > 0 and lines[start - 1].lstrip().startswith(m.group(1)):
            start -= 1
        while end < len(lines) - 1 and lines[end + 1].lstrip().startswith(m.group(1)):
            end += 1

    copyrights, text = [], []
    for line in lines[start : end + 1]:
        line = DECORATION.sub("", line).rstrip()
        if COPYRIGHT.search(line):
            copyrights.append(line.strip())
        elif INTERPRETER.match(line):
            continue
        elif line or (text and text[-1]):
            text.append(line)
    while text and not text[-1]:
        text.pop()
    return copyrights, text


def collect_notices(root_path, paths):
    """
    Collect the notices of all source files, merging the copyright lines of
    files that otherwise have the same notice.
    """
    notices = {}
    for path in list_files(root_path, paths):
        notice = read_notice(os.path.join(root_path, path))
        if notice is None:
            continue
        copyrights, text = notice
        key = " ".join(" ".join(text).split()).lower()
        entry = notices.setdefault(key, (set(), text))
        entry[0].update(copyrights)
    return [notices[key] for key in sorted(notices)]


def gen_license(component, versions_path):
    revision, url = get_source_revision(versions_path, component.repo)
    out = f"Collected from {url} at revision {revision}\n\n"
    with tempfile.TemporaryDirectory() as src_path:
        fetch(url, revision, component.license_paths + component.source_paths, src_path)

        for path in list_files(src_path, component.license_paths):
            out += banner(path)
            with open(os.path.join(src_path, path), "r", encoding="utf-8") as f:
                out += f.read().rstrip() + "\n\n"

        out += banner("Copyright and permission notices of source files")
        for copyrights, text in collect_notices(src_path, component.source_paths):
            out += "\n".join(sorted(copyrights) + [""] + text).rstrip() + "\n\n"
            out += "-" * 79 + "\n\n"
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("versions_file", help="VERSIONS.txt of the Vulkan SDK")
    ap.add_argument("output_dir")
    args = ap.parse_args()

    os.makedirs(args.output_dir, exist_ok=True)
    for component in COMPONENTS:
        print(f"[*] Collecting licenses of {component.name}")
        license = gen_license(component, args.versions_file)
        path = os.path.join(args.output_dir, component.name + ".license.txt")
        with open(path, "w", encoding="utf-8") as f:
            f.write(license)


if __name__ == "__main__":
    main()
