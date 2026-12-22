#!/usr/bin/env -S python3 -I -B
"""Check a native binary against its build record (harness/build_record.cmake).

The build writes <binary>.sources after every link: the binary's SHA-256 and the SHA-256
of each source file, as built ("installed" for a file a package manager installed, such as
the M5 libraries). A binary is fit to run only if both still hold. make and
ninja rebuild by modification time, so a source put back with an older time (mv of a saved
copy, cp -p) leaves the binary built from the changed file in place. Its record then names
a source hash that the file no longer has, and the binary is refused.

usage: build_record.py <binary>...   exit 0 every binary matches its record; 3 one doesn't
(or has none), with the reasons on stderr; 2 usage. Standard library only.
"""

import hashlib
import os
import sys

HEADER = "tandem-build-record 1"
# A source's hash in a record when what the build compiled from it is not known (put back with an
# older time than the build's, or changed while it ran): no file has it, so it never matches.
UNKNOWN = "0" * 64
REMEDY = ("rebuild from clean (cmake --build <its build folder> --clean-first), or touch the changed "
          "sources and build again")
# What a runner says, on stderr and in its summary, when --no-build-record turned the check off.
UNCHECKED = ("build records not checked (--no-build-record): the binaries, tandem-headless included, may be "
             "stale, built from other sources than the tree holds")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def read(binary):
    """(binary sha256, [(source sha256, path)...], {installed path...}) from `binary`'s record,
    or a str saying why there is none to read. The sources include the installed files."""
    record = binary + ".sources"
    try:
        with open(record, encoding="utf-8") as f:
            lines = f.read().splitlines()
    except OSError:
        return f"no build record ({os.path.basename(record)}): build it with the harness's CMake"
    if not lines or lines[0] != HEADER:
        return f"{os.path.basename(record)} is not a build record"
    built, sources, installed, bad = None, [], set(), []
    for line in lines[1:]:
        kind, _, rest = line.partition(" ")
        digest, _, path = rest.partition(" ")
        if len(digest) != 64 or not path or kind not in ("binary", "source", "installed"):
            bad.append(line)
        elif kind == "binary":
            built = digest if built is None else "twice"
        else:
            sources.append((digest, path))
            if kind == "installed":
                installed.add(path)
    if bad or built in (None, "twice") or not sources:
        return (f"{os.path.basename(record)} is malformed: it needs one binary line and at least one source line"
                + (f" (unreadable: {bad[0]!r})" if bad else ""))
    return built, sources, installed


def problems(binary):
    """Why `binary` isn't the one its recorded sources build now: [] when it is."""
    parsed = read(binary)
    if isinstance(parsed, str):
        return [parsed]
    built, sources, _installed = parsed
    out = []
    try:
        if sha256(binary) != built:
            out.append("the binary is not the one its record was written for")
    except OSError as e:
        out.append(f"the binary can't be read: {e}")
    changed, missing, unknown = [], [], []
    for digest, path in sources:
        if digest == UNKNOWN:
            unknown.append(path)
            continue
        try:
            if sha256(path) != digest:
                changed.append(path)
        except OSError:
            missing.append(path)
    if changed:
        out.append(f"{len(changed)} source(s) changed since it was built: " + ", ".join(changed[:5])
                   + (", ..." if len(changed) > 5 else ""))
    if unknown:
        out.append(f"{len(unknown)} source(s) not known as built (put back with an older time than the build's, "
                   "or changed while it ran): " + ", ".join(unknown[:5]) + (", ..." if len(unknown) > 5 else ""))
    if missing:
        out.append(f"{len(missing)} source(s) gone since it was built: " + ", ".join(missing[:5])
                   + (", ..." if len(missing) > 5 else ""))
    return out


def differs_at(binary, repo):
    """The sources in `binary`'s record that checkout `repo` doesn't hold as built, relative to
    the folder they share (the tree the binary was built in): [] when it holds every one, so
    results naming `repo`'s revision name the binary's sources; None with no record to read.
    Installed files don't set that folder: libraries installed outside the tree
    (-DM5_LIBDEPS_DIR elsewhere) are in no checkout, so each is held where it is if it is
    as built, and named by its own path if not. Inside the tree they count as its other files."""
    parsed = read(binary)
    if isinstance(parsed, str):
        return None
    _built, sources, installed = parsed
    own = [p for _, p in sources if p not in installed] or [p for _, p in sources]
    root = os.path.commonpath([os.path.dirname(p) for p in own])
    out = []
    for digest, path in sources:
        rel = os.path.relpath(path, root)
        outside = rel.split(os.sep)[0] == os.pardir  # only an installed file can be
        try:
            same = sha256(path if outside else os.path.join(repo, rel)) == digest
        except OSError:
            same = False
        if not same:
            out.append(path if outside else rel)
    return out


def sources_status(binary, repo, checked=True):
    """What results naming checkout `repo` say of `binary`'s sources: ("match", []) when `repo`
    holds every one as built, ("differ", [the others]), or ("not checked", []) when the build
    records aren't checked or `binary` has no record to read."""
    differ = differs_at(binary, repo) if checked else None
    if differ is None:
        return "not checked", []
    return ("differ" if differ else "match"), differ


def refusal(binaries):
    """One message for every binary that fails its record, or None when all match."""
    found = [(b, p) for b in binaries for p in [problems(b)] if p]
    if not found:
        return None
    return "; ".join(f"{b}: {', '.join(p)}" for b, p in found) + f". The binary may be stale: {REMEDY}"


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if argv and argv[0] in ("-h", "--help"):
        print(__doc__)
        return 0
    if not argv or any(a.startswith("-") for a in argv):
        print("usage: build_record.py <binary>... (--help)", file=sys.stderr)
        return 2
    why = refusal(argv)
    if why:
        print(f"build_record: {why}", file=sys.stderr)
        return 3
    return 0


if __name__ == "__main__":
    sys.exit(main())
