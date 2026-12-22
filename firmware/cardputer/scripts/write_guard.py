#!/usr/bin/env python3
"""Release-write guard: may this image be written to a device of this role?

Run immediately before a write, chained with && like the other gates, so a
refusal stops the write. Reads files only, never a device:

    python3 -I scripts/write_guard.py --image <the file to be written> \
        --report <its build's image-check.json> --revision <commit> \
        --role player|designated-test \
        [--target <device_gate.py's target.json> --test-devices <MAC list>] \
        [--allow-diagnostics-for-player]

It binds these together, and refuses unless all of them agree:

- The image: the exact file about to be written. Either an app image (what
  Launcher installs from the card) or a merged image with the app at 0x10000
  and a partition table at 0x8000 (what the hardware runbook writes at 0x0).
  Nothing larger than the 8 MiB flash. Its SHA-256 is recorded. A test image
  only as a merged image, written to one device. No test image, app or
  merged, ever goes on a card: a card is tied to no device, and Launcher can
  install either kind from it. This guard refuses the test app image; it
  can't tell a copy to a card from a write to a device.
- The report: the build's image-check.json (post_build.py writes it; or
  image_check.py --json by hand). It must be version 1, list no failures, say
  "test_build": true or false, have no duplicate keys, and describe those
  very bytes: its image SHA-256 and size are the app's. A report of another
  build, another env or an earlier build of the same env has another digest.
  The report's own SHA-256 is recorded. It must name the env that built the
  image, one of ENV_CLASSES.
- The revision: the image holds exactly one version string,
  X.Y.Z...+g<commit>, and its commit is the expected one (the shorter of the
  two a prefix of the longer). A .dirty or +gunknown build names no commit
  and is refused.
- The classification: test if the report says so, or if the file holds any of
  the test build's markers (image_check.py's protocol strings or a -test
  version string) anywhere, bootloader and padding included. A report that
  says release over bytes with a marker, or test over an app without all of
  them, is refused: one of the two is wrong.
- The env against the bytes: a report naming the test build over a release
  image, or another env over a test image, is refused; so is a report
  naming the game over bytes with any of DIAGNOSTICS_STRINGS, or a
  diagnostics build over an app without all of them.
- The role: --role designated-test holds only with the device gate's target
  record naming a MAC on the owner's list of test devices, whatever the
  image; --role player needs no records.
- The role, by the env (the owner's policy): the game (cardputer,
  cardputer-d2) may go to any device. A diagnostics build (cardputer-diag,
  cardputer-d2-diag) to the designated test device, and to a player's
  device only with --allow-diagnostics-for-player, the owner's exceptional
  approval, which the output names. A test image only to the designated
  test device. Never to a player's device (every other device, the owner's
  own included), whatever the file is called and whichever path it took.
  Any other env goes to no device.

Legacy builds: a report without "test_build" comes from an image gate that
predates the test build. It is refused. To write such a build, check its
image, map and nm output with this checkout's image_check.py --json, which
runs every audit the current gate runs, with --env naming the env that built
it, and pass that report instead (docs/research/test-build.md, "Release-write
guard"). The env is then the operator's statement, checked as above.

What it can't tell: a report, list or target record made by hand to agree.
Nothing is signed; the checks catch mistakes, not fabrication. Nor which of
the game's two envs built an image: both go to any device. Nor that --target
is the record device_gate.py check confirmed on the port in the same chain:
pass the same file to both. Nor whether the bytes before 0x10000 of a merged
image are the build's bootloader and tables (the runbook's SHA256SUMS covers
that), nor a file changed after this check and before the write (chain the
digest check after it). Nor where the file goes: a merged test image that
passes for the designated device passes the same way before a copy to a
card, where no test image may go.

JSON on stdout ("version": 1), messages on stderr. Exit codes: 0 eligible,
1 refused (any problem with the files), 2 usage error. Stdlib only. Run with
python3 -I.
"""

import argparse
import hashlib
import json
import os
import re
import stat
import sys
from pathlib import Path

# python3 -I leaves the script's own directory off sys.path. The gates are
# the sibling files in this directory of the repository.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import device_gate  # noqa: E402
import image_check  # noqa: E402

# Every device but the one designated for the test build is a player's
# device here; a lab tool maps its own roles onto these two.
ROLES = ("player", "designated-test")
TEST_ROLE = "designated-test"
# The owner's policy, by the PlatformIO env that built the image: the game
# (TOML or compiled content) for any device; a diagnostics build ("Not for
# play": it writes test files to the card) for the designated test device,
# and for a player's only by exceptional approval; the test build for the
# designated test device only. An env not listed goes to no device: a new
# env needs a decision first.
ENV_CLASSES = {
    "cardputer": "game",
    "cardputer-d2": "game",
    "cardputer-diag": "diagnostics",
    "cardputer-d2-diag": "diagnostics",
    "cardputer-test": "test",
}
# Strings only the diagnostics builds hold (TANDEM_DIAG): the key screen's
# title (src/main.cpp) and the SD self-test's file (src/diag.cpp). Checked
# both ways against the report's env, so a reworded string refuses every
# diagnostics image until this list follows, rather than letting a report
# that names the game pass over one.
DIAGNOSTICS_STRINGS = (b"Diagnostics: press keys", b"/selftest.sav")
EXCEPTION_FLAG = "--allow-diagnostics-for-player"
MAX_BYTES = device_gate.FLASH_BYTES  # nothing larger fits the ADV's 8 MiB flash
# A merged image as the runbook makes it (esptool merge-bin, default_8MB.csv):
# the partition table at 0x8000, the app at 0x10000 and nothing after it.
TABLE_OFFSET = image_check.MERGED_TEST_OFFSET
TABLE_MAGIC = b"\xaa\x50"
APP_OFFSET = 0x10000
IMAGE_MAGIC = bytes([image_check.ESP_IMAGE_MAGIC])
# Matched with fullmatch: "$" alone would also take a trailing newline.
SHA256_RE = re.compile(r"[0-9a-f]{64}")
REVISION_RE = re.compile(r"[0-9a-f]{7,40}")
# version.py's string: custom_firmware_version, "+g", `git rev-parse
# --short=7` (7 or more hex digits) or "unknown", maybe ".dirty"; a C string.
VERSION_IN_IMAGE = re.compile(rb"(\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?)\+g([0-9a-f]{7,40}|unknown)(\.dirty)?\0")


def log(msg):
    print(f"write_guard: {msg}", file=sys.stderr)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def not_regular(path, what):
    """[] unless `path` exists and is no regular file: a FIFO or a device would
    block a read for good. A missing file is left to its reader to report."""
    try:
        mode = os.stat(path).st_mode
    except OSError:
        return []
    return [] if stat.S_ISREG(mode) else [f"the {what} {path} is not a regular file"]


def read_file(path, what, limit):
    """(bytes, problems): a regular file's bytes, at most `limit` of them."""
    problems = not_regular(path, what)
    if problems:
        return None, problems
    try:
        with open(path, "rb") as f:
            data = f.read(limit + 1)
    except OSError as e:
        return None, [f"the {what} {path} can't be read: {e.strerror or e}"]
    if len(data) > limit:
        return None, [f"the {what} {path} is over {limit} bytes"]
    return data, []


def locate_app(data):
    """(app bytes, kind, problems) for the file to be written."""
    if data[TABLE_OFFSET : TABLE_OFFSET + 2] == TABLE_MAGIC:
        if data[:1] != IMAGE_MAGIC or len(data) <= APP_OFFSET:
            return None, "merged", ["a partition table at 0x8000, but no bootloader at 0x0 or no app at 0x10000"]
        app = data[APP_OFFSET:]
        if app[:1] != IMAGE_MAGIC:
            return None, "merged", ["a merged image whose app at 0x10000 is not an ESP image"]
        return app, "merged", []
    if data[:1] != IMAGE_MAGIC:
        return None, None, ["not an app image or a merged image (no 0xE9 at 0x0)"]
    return data, "app", []


def _unique_keys(pairs):
    keys = [k for k, _ in pairs]
    duplicates = sorted({k for k in keys if keys.count(k) > 1})
    if duplicates:
        raise ValueError(f"duplicate key(s): {', '.join(duplicates)}")
    return dict(pairs)


def _is_int(value):
    return type(value) is int  # bool is an int subclass: true must not pass for 1


def parse_report(raw):
    """(report or None, problems): an image-check report that can stand for a build."""
    try:
        report = json.loads(raw.decode("utf-8"), object_pairs_hook=_unique_keys)
    except (UnicodeDecodeError, ValueError, RecursionError) as e:
        return None, [f"the report is not valid JSON: {e}"]
    if not isinstance(report, dict):
        return None, ["the report is not a JSON object"]
    problems = []
    if not _is_int(report.get("version")) or report["version"] != 1:
        problems.append("the report is not version 1")
    failures = report.get("failures")
    if not isinstance(failures, list):
        problems.append("the report has no failures list: the image check didn't finish")
    elif failures:
        problems.append(f"the image check failed ({len(failures)} failure(s)): {failures[0]}")
    if "test_build" not in report:
        problems.append(
            'legacy report: no "test_build" (an image gate older than the test build). '
            "Check the build with this checkout's image_check.py --map --nm-output --env <env> --json "
            "and use that report"
        )
    elif not isinstance(report["test_build"], bool):
        problems.append(f"the report's test_build is {report['test_build']!r}, not true or false")
    image = report.get("image")
    if not (
        isinstance(image, dict)
        and isinstance(image.get("sha256"), str)
        and SHA256_RE.fullmatch(image["sha256"])
        and _is_int(image.get("size"))
        and image["size"] > 0
    ):
        problems.append("the report records no image SHA-256 and size")
    return report, problems


def markers_in(data):
    """The test build's markers anywhere in `data`, by the image gate's own lists."""
    found, _ = image_check.audit_image_hooks(data, test_build=False)
    return found["hook_strings"] + ([found["image_test_version"]] if found["image_test_version"] else [])


def revision_problems(data, expected):
    """(version, problems): the image's one version string against the expected commit."""
    versions = sorted({m.group(0)[:-1].decode("ascii") for m in VERSION_IN_IMAGE.finditer(data)})
    if len(versions) != 1:
        shown = ", ".join(versions) if versions else "none"
        return None, [f"expected one firmware version string in the image, found {len(versions)}: {shown}"]
    version = versions[0]
    commit = re.search(r"\+g([0-9a-z]+)", version).group(1)
    if commit == "unknown":
        return version, [f"the image's version {version} names no commit (built without Git)"]
    if version.endswith(".dirty"):
        return version, [f"the image's version {version} is from a tree with uncommitted changes"]
    shorter = min(len(commit), len(expected))
    if commit[:shorter] != expected[:shorter]:
        return version, [f"the image is commit {commit}, not the expected {expected}"]
    return version, []


def env_problems(report, data, app, classification):
    """(env class or None, refusals): the report's env against the policy's
    list and against the image's bytes."""
    if not isinstance(report, dict):
        return None, []  # the report's own problems refuse it
    if "env" not in report:
        return None, ["the report names no env (post_build.py records it; by hand, image_check.py --env): "
                      "without it the game can't be told from a diagnostics build"]
    env = report["env"]
    env_class = ENV_CLASSES.get(env) if isinstance(env, str) else None
    if env_class is None:
        return None, [f"the report's env {env!r} is none the guard knows ({', '.join(ENV_CLASSES)}), "
                      "so it goes to no device"]
    refusals = []
    if classification != "unknown" and (env_class == "test") != (classification == "test"):
        refusals.append(f"the report names env {env}, but the image is a {classification} image: "
                        "one of the two is wrong")
    found = [s.decode() for s in DIAGNOSTICS_STRINGS if s in data]
    if env_class == "game" and found:
        refusals.append(f"the report names env {env}, but the image holds the diagnostics build's strings: "
                        + ", ".join(found))
    missing = [s.decode() for s in DIAGNOSTICS_STRINGS if app is not None and s not in app]
    if env_class == "diagnostics" and missing:
        refusals.append(f"the report names env {env}, a diagnostics build, but the app lacks the diagnostics "
                        "build's strings: " + ", ".join(missing))
    return env_class, refusals


def evaluate(data, raw_report, role, revision, target_mac=None, test_macs=frozenset(), allow_diagnostics=False):
    """(facts, refusals) for writing `data` to a device of `role`."""
    facts = {"role": role, "write": {"size": len(data), "sha256": sha256(data)}}
    app, kind, refusals = locate_app(data)
    facts["write"]["kind"] = kind
    if app is not None:
        facts["app"] = {"offset": len(data) - len(app), "size": len(app), "sha256": sha256(app)}
    report, problems = parse_report(raw_report)
    facts["report"] = {"sha256": sha256(raw_report)}
    if isinstance(report, dict) and "env" in report:
        facts["env"] = report["env"]
    refusals += problems
    described = report.get("image") if isinstance(report, dict) else None
    if app is not None and isinstance(described, dict) and not problems:
        extra = len(app) - described["size"]
        if extra > 0 and sha256(app[: described["size"]]) == described["sha256"]:
            # The report's app, then more: merge-bin --fill-flash-size pads to the flash size.
            refusals.append(
                f"the image continues {extra} B past the app its report describes (padding, as merge-bin "
                "--fill-flash-size writes, or bytes appended): write the image that ends with its app"
            )
        elif described["sha256"] != facts["app"]["sha256"] or described["size"] != len(app):
            refusals.append(
                f"the report describes another image (sha256 {described['sha256']}, {described['size']} B), "
                f"not this one's app (sha256 {facts['app']['sha256']}, {len(app)} B)"
            )
    said = report.get("test_build") if isinstance(report, dict) else None
    markers = markers_in(data)
    facts["report"]["test_build"] = said
    facts["test_markers"] = markers
    if markers and said is False:
        refusals.append(f"the report says release, but the image holds the test build's markers: {', '.join(markers)}")
    if said is True and app is not None:
        _, missing = image_check.audit_image_hooks(app, test_build=True)
        if missing:
            refusals.append("the report says test build, but the app lacks its markers: " + "; ".join(missing))
    if markers or said is True:
        classification = "test"
    elif said is False and not problems:
        classification = "release"
    else:
        classification = "unknown"
    facts["classification"] = classification
    env_class, problems = env_problems(report, data, app, classification)
    facts["env_class"] = env_class
    facts["allow_diagnostics_for_player"] = allow_diagnostics
    refusals += problems
    facts["firmware_version"], problems = revision_problems(data, revision)
    facts["revision"] = revision
    refusals += problems
    if role == TEST_ROLE:
        # The role is evidence, not a word, whatever the image: otherwise one
        # wrong word on the command line would take a diagnostics build to a
        # player's device without the owner's exceptional approval.
        if target_mac is None:
            refusals.append("the designated-test role needs the target record and the owner's list of test devices")
        elif target_mac not in test_macs:
            refusals.append("the target is not on the owner's list of designated test devices")
    if classification == "test":
        # Without a marker in the bytes, only the report says test: the
        # refusal is that the two disagree (above), not how to write a test image.
        if kind == "app" and markers:
            refusals.append(
                "a test image is never written as an app image: an app image goes on a card, and a card is "
                "tied to no device. Write the merged image at 0x0 to the device the target record names"
            )
        if role != TEST_ROLE:
            refusals.append(f"no test image may go to a {role}'s device")
    elif classification == "unknown":
        # Only a report with problems leaves the class unknown, and those are
        # refusals already; this one says what follows from it.
        refusals.append("the report doesn't say whether the image is a release or a test build, "
                        "so it goes to no device")
    elif env_class == "diagnostics" and role != TEST_ROLE:
        if allow_diagnostics:
            facts["exception"] = (f"a diagnostics build for a {role}'s device, by the owner's exceptional "
                                  f"approval ({EXCEPTION_FLAG})")
        else:
            refusals.append(f"a diagnostics build (env {facts['env']}: hardware validation, not for play) goes to "
                            f"a {role}'s device only by the owner's exceptional approval: {EXCEPTION_FLAG}")
    if target_mac is not None:
        facts["mac"] = target_mac
        facts["target_on_test_list"] = target_mac in test_macs
    return facts, refusals


def load_records(target, devices):
    """(target MAC or None, the listed MACs, refusals) from the two device records."""
    mac, macs, refusals = None, frozenset(), []
    if target is not None:
        refusals += not_regular(target, "target record")
        if not refusals:
            try:
                mac = device_gate.load_target(target)
            except device_gate.UsageError as e:
                refusals.append(str(e))
            if mac is not None and not device_gate.MAC_RE.fullmatch(mac):
                refusals.append(f"the target record {target} names no MAC: {mac!r}")
                mac = None
    if devices is not None:
        problems = not_regular(devices, "list of test devices")
        refusals += problems
        if not problems:
            try:
                macs = frozenset(device_gate.load_mac_list(devices))
            except device_gate.UsageError as e:
                refusals.append(str(e))
            except UnicodeDecodeError:
                refusals.append(f"the list of test devices {devices} is not UTF-8 text")
    return mac, macs, refusals


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Release-write guard: refuses an image that isn't eligible for the device's role. "
        "Run immediately before the write (docs/research/test-build.md, \"Release-write guard\")."
    )
    parser.add_argument("--image", required=True, help="the exact file to be written: an app or a merged image")
    parser.add_argument("--report", required=True, help="the image-check.json of the build that made it")
    parser.add_argument("--revision", required=True, help="the commit the image must be built from (7-40 hex)")
    parser.add_argument("--role", required=True, choices=ROLES, help="the role of the device to be written")
    parser.add_argument("--target", help="device_gate.py's target record (needed for --role designated-test)")
    parser.add_argument("--test-devices", help="the owner's list of designated test devices' MACs, one per line")
    parser.add_argument(EXCEPTION_FLAG, action="store_true",
                        help="exceptional: a diagnostics build (cardputer-diag, cardputer-d2-diag) may go to a "
                        "player's device. Only with the owner's explicit approval of this write; the output says so")
    args = parser.parse_args(argv)
    if not REVISION_RE.fullmatch(args.revision):
        parser.error(f"--revision {args.revision!r} is not 7 to 40 lowercase hex digits")
    if (args.target is None) != (args.test_devices is None):
        parser.error("--target and --test-devices go together")

    target_mac, test_macs, refusals = load_records(args.target, args.test_devices)
    data, problems = read_file(args.image, "image", MAX_BYTES)
    refusals += problems
    raw_report, problems = read_file(args.report, "report", 1 << 20)
    refusals += problems
    result = {"version": 1, "command": "write-guard"}
    if data is not None and raw_report is not None:
        facts, more = evaluate(data, raw_report, args.role, args.revision, target_mac, test_macs,
                               args.allow_diagnostics_for_player)
        result.update(facts)
        refusals += more
    result["ok"] = not refusals
    result["refusals"] = refusals
    json.dump(result, sys.stdout, indent=2)
    sys.stdout.write("\n")
    if result["ok"]:
        summary = (f"{result.get('classification')} image {result.get('write', {}).get('sha256')}, "
                   f"{result.get('firmware_version')}, env {result.get('env')}, for the {args.role} role")
        if "exception" in result:
            log(f"OK BY EXCEPTION: {result['exception']}; {summary}")
        else:
            log(f"OK, {summary}")
        return 0
    for reason in refusals:
        log(f"REFUSED: {reason}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
