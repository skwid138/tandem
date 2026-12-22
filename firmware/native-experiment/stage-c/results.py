"""The shared results format (version 1) and the Markdown summary.

{"version":1,"suite":"<name>","level":"NATIVE","revision":{"tandem":"<sha>","dirty":false,
 "harness":"<sha or null>"[,"native_sources":"match|differ|not checked","native_sources_differ":
 ["<path>"]]},"toolchain":{...},"started":"<ISO UTC>","duration_s":0.0,
 "cases":[{"id":"<stable id>","result":"pass|fail|xfail|xpass|skip|info|error",
 "metrics":{"<name>":0},"observations":{"<name>":"<str or num>"},
 "artifacts":["<relative path>"],"detail":"<short>"}]}

observations are compared exactly across runs (hashes, digests, state fields); metrics are
numbers compared with a tolerance (times, allocation counts).
"""

import hashlib
import json
import os
import platform
import subprocess
import sys

RESULTS = ("pass", "fail", "xfail", "xpass", "skip", "info", "error")
FAILING = ("fail", "xpass", "error")


class Case:
    def __init__(self, cid):
        self.id = cid
        self.result = None
        self.metrics = {}
        self.observations = {}
        self.artifacts = []
        self.detail = ""
        self.failures = []  # the checks that failed, for the detail

    def check(self, ok, what):
        if not ok:
            self.failures.append(what)
        return ok

    def observe(self, name, value):
        if not isinstance(value, (str, int, float)) or isinstance(value, bool):
            value = json.dumps(value, sort_keys=True) if not isinstance(value, bool) else str(value).lower()
        self.observations[name] = value

    def metric(self, name, value):
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            raise TypeError(f"metric {name} must be a number")
        self.metrics[name] = round(value, 4) if isinstance(value, float) else value

    def finish(self, result=None, detail=None):
        if result is None:
            result = "fail" if self.failures else "pass"
        if result not in RESULTS:
            raise ValueError(result)
        self.result = result
        if detail is not None:
            self.detail = detail
        elif self.failures and not self.detail:
            self.detail = "; ".join(self.failures)[:500]
        return self

    def as_json(self):
        if self.result is None:
            raise ValueError(f"case {self.id} was never finished")
        return {"id": self.id, "result": self.result, "metrics": self.metrics, "observations": self.observations,
                "artifacts": self.artifacts, "detail": self.detail}


def git_revision(root):
    def git(*args):
        try:
            r = subprocess.run(["git", "-C", root, *args], capture_output=True, text=True, timeout=30)
        except (OSError, subprocess.TimeoutExpired) as e:
            # No Git, or a hung one: the results record the revision as unknown (null).
            stderr(f"stagec: git {args[0]} in {root} failed ({e.__class__.__name__}: {e}); revision unknown")
            return None
        return r.stdout.strip() if r.returncode == 0 else None
    sha = git("rev-parse", "HEAD")
    status = git("status", "--porcelain", "--untracked-files=no")
    return sha, (bool(status) if status is not None else None)


def toolchain(native, headless, oracle):
    def describe(path):
        if not path:
            return None
        try:
            st = os.stat(path)
        except OSError:
            return None
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for block in iter(lambda: f.read(1 << 20), b""):
                h.update(block)
        # The binaries' own identity: `revision` names only the checkout the run was told
        # about. Here, not in an observation, so a rebuild never reads as a change of result.
        return {"name": os.path.basename(path), "bytes": st.st_size, "sha256": h.hexdigest()}
    return {"python": platform.python_version(), "platform": f"{platform.system()} {platform.machine()}",
            "native": describe(native), "headless": describe(headless), "oracle": describe(oracle)}


def document(suite, revision, harness, tools, started, duration, cases):
    sha, dirty = revision
    doc = {"version": 1, "suite": suite, "level": "NATIVE",
           "revision": {"tandem": sha, "dirty": dirty, "harness": harness},
           "toolchain": tools, "started": started, "duration_s": round(duration, 3),
           "cases": [c.as_json() for c in cases]}
    validate(doc)
    return doc


def validate(doc):
    """Raises ValueError if doc is not a well-formed version 1 results document."""
    if doc.get("version") != 1 or doc.get("level") != "NATIVE" or not isinstance(doc.get("cases"), list):
        raise ValueError("not a version 1 NATIVE results document")
    for key in ("suite", "revision", "toolchain", "started", "duration_s"):
        if key not in doc:
            raise ValueError(f"missing {key}")
    seen = set()
    for c in doc["cases"]:
        if c.get("id") in seen:
            raise ValueError(f"case id {c.get('id')} twice")
        seen.add(c.get("id"))
        if c.get("result") not in RESULTS:
            raise ValueError(f"case {c.get('id')}: result {c.get('result')!r}")
        for k, v in c.get("metrics", {}).items():
            if isinstance(v, bool) or not isinstance(v, (int, float)):
                raise ValueError(f"case {c['id']}: metric {k} is not a number")
        for k, v in c.get("observations", {}).items():
            if isinstance(v, bool) or not isinstance(v, (str, int, float)):
                raise ValueError(f"case {c['id']}: observation {k} is not a string or number")
        if not all(isinstance(a, str) and not os.path.isabs(a) for a in c.get("artifacts", [])):
            raise ValueError(f"case {c['id']}: artifacts must be relative paths")


def exit_code(doc):
    return 1 if any(c["result"] in FAILING for c in doc["cases"]) else 0


def markdown(doc, attention=None):
    counts = {}
    for c in doc["cases"]:
        counts[c["result"]] = counts.get(c["result"], 0) + 1
    rev = doc["revision"]
    lines = [f"# {doc['suite']}: {'FAILED' if exit_code(doc) else 'passed'}", "",
             f"NATIVE evidence: the firmware's logic on a model of the board, never the device. Tandem "
             f"`{(rev['tandem'] or '?')[:12]}`{' (dirty)' if rev['dirty'] else ''}, started {doc['started']}, "
             f"{doc['duration_s']:.1f} s.", "",
             "Results: " + ", ".join(f"{n} {k}" for k, n in sorted(counts.items())), ""]
    # Whether every binary (tandem-headless included) was checked against its build record.
    checked = doc["toolchain"].get("build_record")
    if checked == "matched":
        lines += ["Build records: matched (every binary was built from the sources the tree holds).", ""]
    elif checked is not None:
        lines += ["Build records: NOT CHECKED (--no-build-record): the binaries may be stale, built from other "
                  "sources than the tree holds.", ""]
    # Whether the checkout the results name holds the native binary's recorded sources.
    differ = rev.get("native_sources_differ") or []
    if rev.get("native_sources") == "match":
        lines += ["Revision: the named checkout holds every source the native binary was built from.", ""]
    elif rev.get("native_sources") == "differ":
        lines += [f"Revision: NOT the native binary's: {len(differ)} of the sources it was built from differ in the "
                  f"named checkout ({', '.join(differ[:5])}{', ...' if len(differ) > 5 else ''}).", ""]
    lines += ["| Case | Result | Wall s | Detail |", "|---|---|---|---|"]
    for c in doc["cases"]:
        wall = c["metrics"].get("wall_s")
        detail = (c["detail"] or "").replace("|", "\\|").replace("\n", " ")
        lines.append(f"| `{c['id']}` | {c['result']} | {'' if wall is None else f'{wall:.2f}'} | {detail[:220]} |")
    pngs = [a for c in doc["cases"] for a in c["artifacts"] if a.endswith(".png")]
    if pngs:
        lines += ["", f"{len(pngs)} PNGs under the run directory; differences, when any, as "
                  "`*-native.png`, `*-reference.png`, `*-diff.png` (magenta: differing pixels) and `*-side.png`."]
    if attention:
        lines += ["", "## Owner attention [I]", "", attention]
    return "\n".join(lines) + "\n"


def write_atomic(path, text):
    """The whole file under its name, or nothing new: a crash or a full disk leaves no
    partial file (a temporary in the same folder, flushed, then renamed over)."""
    tmp = os.path.join(os.path.dirname(path), f".{os.path.basename(path)}.{os.getpid()}.tmp")
    try:
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(text)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)


def write(out_dir, doc, attention=None):
    # Both texts first, so a document that can't be written changes neither file; then
    # results.json last: whoever finds it finds its summary too.
    text = json.dumps(doc, indent=1) + "\n"
    summary = markdown(doc, attention)
    write_atomic(os.path.join(out_dir, "summary.md"), summary)
    write_atomic(os.path.join(out_dir, "results.json"), text)


def stderr(msg):
    print(msg, file=sys.stderr, flush=True)
