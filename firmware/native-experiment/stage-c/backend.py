"""Which role reader ran, and the compiled-only cards the compiled-content build needs.

The compiled-content firmware (env:cardputer-d2, TANDEM_COMPILED_ROLES) reads every role from
its package "<stem>.tpk" and never a role's TOML; the default firmware reads "<stem>.toml". Both
read adventure.toml. A results file claims a backend only on evidence from the run itself:

  - the content log (`--content-log`, board/native_vfs.cpp): every content file each boot
    opened, kept across boots and written at once, so a boot ended by SIGKILL leaves it too;
  - the firmware's version (`hello`'s fw=): "-d2" names the compiled build.

A session's backend is "d2" only if it opened role packages and no role TOML, and every boot
said "-d2"; "toml" only if it opened role TOML and no package, and no boot said "-d2"; "none"
if it opened no role file at all; anything else is "mixed". Compiled cards are staged by the
tree's own `tandem-headless compile`, whose report gives each package's SHA-256.
"""

import hashlib
import json
import os
import shutil
import subprocess

BACKENDS = ("toml", "d2")
ROLE_KINDS = ("pkg", "toml")


def read_content_log(path):
    """[(boot, kind, card path)] from a content log ([] if there is none)."""
    if not os.path.exists(path):
        return []
    out = []
    with open(path, encoding="latin-1") as f:
        for line in f:
            parts = line.rstrip("\n").split(" ", 2)
            if len(parts) == 3:
                out.append(tuple(parts))
            elif line.strip():
                out.append(("?", "unreadable", line.strip()[:80]))
    return out


def classify_counts(pkg, toml):
    """A role reader from counts of role packages and role TOML files opened."""
    if pkg and not toml:
        return "d2"
    if toml and not pkg:
        return "toml"
    return "mixed" if pkg and toml else "none"


def session_backend(opens, versions):
    """(backend, detail) from a session's content log and the fw= of every hello it saw."""
    pkg = sum(1 for _, kind, _ in opens if kind == "pkg")
    toml = sum(1 for _, kind, _ in opens if kind == "toml")
    bad = [p for _, kind, p in opens if kind not in ROLE_KINDS + ("adv",)]
    by_files = classify_counts(pkg, toml)
    d2_versions = [v for v in versions if "-d2" in v]
    # Kinds, not counts: how many boots a session has can depend on kill timing, and this is
    # an observation, compared exactly across runs.
    kinds = [k for k, n in (("packages", pkg), ("role TOML", toml)) if n] or ["none"]
    detail = f"role files opened: {' and '.join(kinds)}; versions {sorted(set(versions))}"
    if bad:
        return "mixed", detail + f"; unreadable content-log lines {bad[:2]}"
    if by_files == "d2" and versions and len(d2_versions) == len(versions):
        return "d2", detail
    if by_files == "toml" and not d2_versions:
        return "toml", detail
    if by_files == "none":
        return "none", detail
    return "mixed", detail


def tree_digest(root):
    """A short digest of a folder's files (relative paths and bytes): the fixture's identity."""
    h = hashlib.sha256()
    for base, dirs, files in os.walk(root):
        dirs.sort()
        for name in sorted(files):
            path = os.path.join(base, name)
            with open(path, "rb") as f:
                data = f.read()
            h.update(os.path.relpath(path, root).replace(os.sep, "/").encode() + b"\0")
            h.update(hashlib.sha256(data).digest())
    return h.hexdigest()[:16]


def compile_root(headless, toml_root, out_root):
    """Compiles every adventure under toml_root into out_root with `tandem-headless compile`.
    Returns {adventure: compile report}. Raises RuntimeError if one doesn't compile, or if the
    staged folder holds anything but adventure.toml and packages (no role TOML may reach a
    compiled card: that is what makes a fallback to TOML fail loudly)."""
    os.makedirs(out_root, exist_ok=True)
    reports = {}
    for name in sorted(os.listdir(toml_root)):
        if not os.path.isdir(os.path.join(toml_root, name)):
            continue
        r = subprocess.run([headless, "compile", "--content", toml_root, "--adventure", name, "--out", out_root],
                           capture_output=True, text=True, timeout=300)
        try:
            rep = json.loads(r.stdout)
        except ValueError:
            rep = {}
        if r.returncode != 0 or not rep.get("ok"):
            raise RuntimeError(f"compile {name}: exit {r.returncode}: {r.stderr.strip()[:300]}")
        staged = sorted(os.listdir(os.path.join(out_root, name)))
        expected = sorted(["adventure.toml"] + [role["package"] for role in rep["roles"]])
        if staged != expected:
            raise RuntimeError(f"compile {name}: staged {staged}, expected {expected}")
        for role in rep["roles"]:
            with open(os.path.join(out_root, name, role["package"]), "rb") as f:
                if hashlib.sha256(f.read()).hexdigest() != role["packageSha256"]:
                    raise RuntimeError(f"compile {name}: {role['package']} doesn't match its reported SHA-256")
        reports[name] = rep
    return reports


def mixed_root(toml_root, compiled_root, out_root):
    """A card holding both forms of the same content: every adventure's TOML with its packages
    beside it (what an author might copy by hand). The compiled build must still read only
    the packages, and the TOML build only the TOML."""
    shutil.copytree(toml_root, out_root)
    for name in sorted(os.listdir(compiled_root)):
        for f in sorted(os.listdir(os.path.join(compiled_root, name))):
            if f.endswith(".tpk"):
                shutil.copy2(os.path.join(compiled_root, name, f), os.path.join(out_root, name, f))
    return out_root
