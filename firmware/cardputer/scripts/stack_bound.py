#!/usr/bin/env python3
"""Static worst-case stack bound for the Cardputer firmware (Xtensa, windowed ABI).

    python3 -I firmware/cardputer/scripts/stack_bound.py \\
        firmware/cardputer/.pio/build/cardputer/firmware.elf \\
        --toolchain .cache/platformio/packages/toolchain-xtensa-esp-elf/bin \\
        [ROOT ...]      (default roots: loopTask(, tandem::Game::Game()

Prints, for each root, the bound in bytes and the path that reaches it.
Measurement only; not part of the build. Results and limits are recorded
in docs/research/embedded-platform.md ("Stack").

Method:
- A function's frame is the operand of its `entry a1, N`, which in the
  windowed ABI includes the register-spill areas. Direct calls are
  call0/4/8/12 to a function's first address.
- Indirect calls (callx) are resolved only by the EDGES table below: the
  engine's Storage calls (including refresh, which remounts the card through
  SdCard), SdStorage's FileIo pointers, newlib syscalls to the FAT VFS, and
  FatFs disk I/O to Arduino's SD driver.
- objdump leaves some precompiled ESP-IDF functions undecoded (shown as data
  words). OVERRIDES gives those on the load path their frame (from objdump of
  the library objects) and their callees.
- Exception paths are left out: the firmware never catches, so a throw ends
  in abort.
- Each recursive strongly connected component counts as its heaviest simple
  path plus (depth - 1) times its heaviest simple cycle, with depth from
  DEPTH; the longest path over the component DAG is the bound. A recursive
  component without a DEPTH entry is reported as UNBOUNDED and counted once.

Limits: the bound is only as complete as EDGES for indirect calls; data words
that objdump decodes as calls can add spurious (pessimistic) edges, and
literal data inside a function can also desynchronise the decoder so that a
real call is lost (optimistic). The calls that matter for the load paths are
therefore also stated in EDGES.

A reached function objdump shows only as data words, with no OVERRIDES
entry, is listed as UNDECODED and counts as 0 B (optimistic); one whose
instructions decode but whose `entry` doesn't (its head shown as data, or a
call0 function with no window) is listed as NO ENTRY and counts as 0 B too.
A root shown either way, or a root that names no function, is an error,
never a bound of 0: the linked property table (.xt.prop) can mark a span
of code as data (seen for loopTask in a diagnostics build), and decoding a
copy without it
(`xtensa-esp32s3-elf-objcopy --remove-section=.xt.prop`) shows the code.
"""

import argparse
import os
import re
import subprocess
import sys
from collections import defaultdict

# (caller, callee) for indirect calls. "ENGINE" means any tandem:: function
# outside the adapter. A name ending in "(" or "::" is a demangled prefix.
EDGES = [
    # The content seam: Game and the rules read the role's content through
    # RoleSource's virtual functions (engine/src/role_source.hpp). In the
    # firmware ModelSource (a role's TOML) and ImageSource (its compiled
    # package) implement them, beside RoleSource's default release() and its
    # destructor; every image links both. acquire() and dropped() aren't
    # virtual: naming them here would make a false loop through
    # SceneLease::reset. unique_ptr<RoleSource> deletes through the vtable
    # from a std:: function.
    ("ENGINE", "tandem::detail::ModelSource::"),
    ("ENGINE", "tandem::detail::ImageSource::"),
    ("ENGINE", "tandem::detail::RoleSource::release("),
    ("ENGINE", "tandem::detail::RoleSource::~RoleSource("),
    ("std::__uniq_ptr_impl<tandem::detail::RoleSource, std::default_delete<tandem::detail::RoleSource> >::",
     "tandem::detail::ModelSource::~ModelSource("),
    ("std::__uniq_ptr_impl<tandem::detail::RoleSource, std::default_delete<tandem::detail::RoleSource> >::",
     "tandem::detail::ImageSource::~ImageSource("),
    ("std::__uniq_ptr_impl<tandem::detail::RoleSource, std::default_delete<tandem::detail::RoleSource> >::",
     "tandem::detail::RoleSource::~RoleSource("),
    # The keyboard delivers events through a function pointer to main.cpp's
    # handle(), which can start the game (or the diagnostics).
    ("tandem::cardputer::Keyboard::poll(", "(anonymous namespace)::handle("),
    ("ENGINE", "tandem::cardputer::SdStorage::read("),
    ("ENGINE", "tandem::cardputer::SdStorage::write("),
    # Storage::refresh (Enter on the engine's error screen, the next save
    # after a failed one) remounts the card through the shared SdCard.
    ("ENGINE", "tandem::cardputer::SdStorage::refresh("),
    ("tandem::cardputer::SdStorage::refresh(", "(anonymous namespace)::ArduinoSdCard::remount("),
    # Storage::listDirectories (the adventure library) through FileIo.
    ("ENGINE", "tandem::cardputer::SdStorage::listDirectories("),
    ("tandem::cardputer::SdStorage::listDirectories(", "opendir"),
    ("tandem::cardputer::SdStorage::listDirectories(", "readdir"),
    ("tandem::cardputer::SdStorage::listDirectories(", "closedir"),
    ("tandem::cardputer::SdStorage::listDirectories(", "tandem::cardputer::(anonymous namespace)::statPath("),
    ("tandem::cardputer::SdStorage::read(", "tandem::cardputer::(anonymous namespace)::openRead("),
    ("tandem::cardputer::SdStorage::read(", "read"),
    ("tandem::cardputer::SdStorage::read(", "fstat"),
    ("tandem::cardputer::SdStorage::read(", "close"),
    ("tandem::cardputer::SdStorage::read(", "_open_r"),
    ("tandem::cardputer::SdStorage::read(", "_read_r"),
    ("tandem::cardputer::SdStorage::read(", "_fstat_r"),
    ("tandem::cardputer::SdStorage::read(", "_close_r"),
    ("tandem::cardputer::SdStorage::write(", "tandem::cardputer::(anonymous namespace)::openWrite("),
    ("tandem::cardputer::SdStorage::write(", "write"),
    ("tandem::cardputer::SdStorage::write(", "close"),
    ("tandem::cardputer::SdStorage::write(", "esp_vfs_fsync"),
    ("tandem::cardputer::SdStorage::write(", "esp_vfs_mkdir"),
    ("tandem::cardputer::SdStorage::write(", "_open_r"),
    ("tandem::cardputer::SdStorage::write(", "_write_r"),
    ("tandem::cardputer::SdStorage::write(", "_close_r"),
    ("open", "_open_r"),
    ("read", "_read_r"),
    ("write", "_write_r"),
    ("close", "_close_r"),
    ("fstat", "_fstat_r"),
    ("stat", "_stat_r"),
    ("ff_disk_read", "ff_sd_read("),
    ("ff_disk_write", "ff_sd_write("),
    ("ff_disk_ioctl", "ff_sd_ioctl("),
]

# (caller, callee) for direct calls the disassembly can lose, added whatever
# objdump decoded. handle() hands a game key to the engine (playKey,
# inlined): at fix/5-review-3 objdump decoded literal data inside handle()
# as instructions and showed that call as "call12 _etext+0x19b4", which
# dropped the engine's retry path from the bound.
KNOWN_CALLS = [
    # Game's constructor starts the game (game.cpp). objdump lost this call in
    # the content seam's build: two bytes of alignment padding, decoded with
    # the next byte as an ESP32-S3 instruction, desynchronised the decoder,
    # and the Game::Game bound fell from 12,640 to 2,272 B without a reason
    # in the code. Decoding again past the padding shows the call.
    ("tandem::Game::Game(", "tandem::Game::Impl::start("),
    ("(anonymous namespace)::handle(", "tandem::Game::handleKey("),
    ("(anonymous namespace)::handle(", "(anonymous namespace)::startGame("),
]

# Undecoded functions: frame (from `objdump -d libvfs.a` / `libfatfs.a`:
# `entry a1, 32`) and callees. VFS_LOOKUP stands for get_vfs_for_path (48)
# and translate_path (32), called and returned from before the dispatch.
OVERRIDES = {
    "_open_r": (32, ["vfs_fat_open", "VFS_LOOKUP"]),
    "_read_r": (32, ["vfs_fat_read", "VFS_LOOKUP"]),
    "_write_r": (32, ["vfs_fat_write", "VFS_LOOKUP"]),
    "_close_r": (32, ["vfs_fat_close", "VFS_LOOKUP"]),
    "_fstat_r": (32, ["vfs_fat_fstat", "VFS_LOOKUP"]),
    "esp_vfs_fsync": (32, ["vfs_fat_fsync", "VFS_LOOKUP"]),
    "esp_vfs_mkdir": (32, ["vfs_fat_mkdir", "VFS_LOOKUP"]),
    # Directory listing for the adventure library (SdStorage::listDirectories);
    # each is `entry a1, 32` in libvfs.a, under either of its two names.
    "opendir": (32, ["vfs_fat_opendir", "VFS_LOOKUP"]),
    "esp_vfs_opendir": (32, ["vfs_fat_opendir", "VFS_LOOKUP"]),
    "readdir": (32, ["vfs_fat_readdir"]),
    "esp_vfs_readdir": (32, ["vfs_fat_readdir"]),
    "closedir": (32, ["vfs_fat_closedir"]),
    "esp_vfs_closedir": (32, ["vfs_fat_closedir"]),
    "_stat_r": (32, ["vfs_fat_stat", "VFS_LOOKUP"]),
    "esp_vfs_stat": (32, ["vfs_fat_stat", "VFS_LOOKUP"]),
    "ff_disk_read": (32, ["ff_sd_read("]),
    "ff_disk_write": (32, ["ff_sd_write("]),
    "ff_disk_ioctl": (32, ["ff_sd_ioctl("]),
}

# Recursion bounds: frames of a component's heaviest cycle on the stack at once.
# - toml++'s parser: parse_value raises the nesting count on entry and fails
#   once it exceeds TOML_MAX_NESTED_VALUES (6), so at most 7 frames.
# - toml++'s update_region_ends follows tree depth: at most 7.
# - std sorting of at most 3,072 names (a compiled package's scenes, items or
#   flags, engine/src/package.cpp kMaxNames; the role-file budget's 1,536
#   values sort shallower): introsort and stable-sort recursion at most
#   2 * ceil(log2(3072)) = 24.
# - sdCommand re-enters once (CMD55 + ACMDn); _vfprintf_r once through
#   __sbprintf; the ostream sentry/flush pair once.
DEPTH = {
    "toml::": 7,
    "void std::__merge": 24,
    "void std::__inplace_stable_sort": 24,
    "void std::__stable_sort": 24,
    "_ZSt16__introsort_loop": 24,
    "std::basic_ostream": 2,
    "sdCommand(": 2,
    "__sbprintf": 2,
    "_vfprintf_r": 2,
    # Not a recursion: each source's deleting and complete destructors share
    # a name, and the seam's EDGES let any engine function with an indirect
    # call reach both. A destructor never destroys its own type again.
    "tandem::detail::ModelSource::~ModelSource(": 1,
    "tandem::detail::ImageSource::~ImageSource(": 1,
}

EXCLUDE_PREFIXES = (
    "std::__throw_", "__cxa_throw", "__cxa_allocate_exception", "_Unwind_", "__cxa_begin_catch",
    "std::terminate", "__cxxabiv1::__terminate", "abort",
)

FN_RE = re.compile(r"^([0-9a-f]+) <([^>]+)>:$")
ENTRY_RE = re.compile(r"\sentry\s+a1, (0x[0-9a-f]+|\d+)")
CALL_RE = re.compile(r"\scall(?:0|4|8|12)\s+([0-9a-f]+) <")
CALLX_RE = re.compile(r"\scallx(?:0|4|8|12)\s")


def parse(disassembly):
    frame, raw, start_of, indirect, decoded, entered = {}, defaultdict(set), {}, set(), set(), set()
    cur, seen_entry = None, False
    for line in disassembly.splitlines():
        m = FN_RE.match(line)
        if m:
            cur = m.group(2)
            frame.setdefault(cur, 0)
            start_of[int(m.group(1), 16)] = cur
            seen_entry = False
            continue
        if cur is None:
            continue
        # "addr:\tbytes \tmnemonic operands" for an instruction; a data word
        # ends after its bytes.
        parts = line.split("\t")
        if len(parts) >= 3 and parts[2].strip():
            decoded.add(cur)
        if not seen_entry:
            e = ENTRY_RE.search(line)
            if e:
                frame[cur] = int(e.group(1), 0)
                entered.add(cur)
                seen_entry = True
        c = CALL_RE.search(line)
        if c:
            raw[cur].add(int(c.group(1), 16))
        if CALLX_RE.search(line):
            indirect.add(cur)
    calls = defaultdict(set)
    for f, addrs in raw.items():
        for a in addrs:
            if a in start_of:  # otherwise a data word decoded as a call
                calls[f].add(start_of[a])
    return frame, calls, indirect, decoded, entered


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("elf")
    ap.add_argument("--toolchain", required=True, help="directory with xtensa-esp32s3-elf-objdump and -c++filt")
    ap.add_argument("roots", nargs="*", default=["loopTask(", "tandem::Game::Game("])
    args = ap.parse_args(argv)
    objdump = os.path.join(args.toolchain, "xtensa-esp32s3-elf-objdump")
    cxxfilt = os.path.join(args.toolchain, "xtensa-esp32s3-elf-c++filt")
    dis = subprocess.run([objdump, "-d", args.elf], check=True, capture_output=True, text=True).stdout
    frame, calls, indirect, decoded, entered = parse(dis)
    names = list(frame)
    demangled = subprocess.run([cxxfilt], input="\n".join(names), check=True, capture_output=True, text=True)
    dem = dict(zip(names, demangled.stdout.splitlines()))

    def matches(n, p):
        d = dem[n]
        if p == "ENGINE":
            return d.startswith("tandem::") and not d.startswith("tandem::cardputer::")
        if p.endswith("(") or p.endswith("::"):
            return d.startswith(p)
        return d == p or n == p

    frame["VFS_LOOKUP"], dem["VFS_LOOKUP"] = 48, "VFS_LOOKUP"
    names.append("VFS_LOOKUP")
    for fname, (size, targets) in OVERRIDES.items():
        if fname in frame:
            frame[fname] = size
            for t in targets:
                calls[fname].update(n for n in names if matches(n, t))
    for caller, callee in EDGES:
        targets = [n for n in names if matches(n, callee)]
        for n in indirect:
            if matches(n, caller):
                calls[n].update(targets)
    for caller, callee in KNOWN_CALLS:
        targets = [n for n in names if matches(n, callee)]
        if not targets:
            sys.exit(f"stack_bound: KNOWN_CALLS names no function {callee!r}: update the table")
        for n in names:
            if matches(n, caller):
                calls[n].update(targets)
    excluded = {n for n in names if dem[n].startswith(EXCLUDE_PREFIXES)}
    for f in list(calls):
        calls[f] -= excluded

    roots = []
    for r in args.roots:
        found = [n for n in names if matches(n, r)]
        if not found:
            sys.exit(f"stack_bound: the root {r!r} names no function")
        roots += found
    reach, todo = set(), list(roots)
    while todo:
        n = todo.pop()
        if n not in reach:
            reach.add(n)
            todo.extend(t for t in calls.get(n, ()) if t in frame)

    # Tarjan's strongly connected components (emitted in reverse topological order).
    sys.setrecursionlimit(100000)
    index, low, on_stack, stack, comps = {}, {}, set(), [], []

    def strong(v):
        index[v] = low[v] = len(index)
        stack.append(v)
        on_stack.add(v)
        for w in calls.get(v, ()):
            if w not in reach:
                continue
            if w not in index:
                strong(w)
                low[v] = min(low[v], low[w])
            elif w in on_stack:
                low[v] = min(low[v], index[w])
        if low[v] == index[v]:
            comp = []
            while True:
                w = stack.pop()
                on_stack.discard(w)
                comp.append(w)
                if w == v:
                    break
            comps.append(comp)

    for r in roots:
        if r not in index:
            strong(r)
    comp_of = {v: i for i, c in enumerate(comps) for v in c}

    def heaviest(comp, cycle):
        members, best = set(comp), 0

        def dfs(v, start, total, seen):
            nonlocal best
            if not cycle:
                best = max(best, total)
            for w in calls.get(v, ()):
                if w not in members:
                    continue
                if cycle and w == start:
                    best = max(best, total)
                elif w not in seen:
                    seen.add(w)
                    dfs(w, start, total + frame[w], seen)
                    seen.discard(w)

        for s in comp:
            dfs(s, s, frame[s], {s})
        return best

    weight, notes = {}, []
    # A function's frame is its `entry`'s operand: one without a decoded
    # entry counts as 0 B, whether objdump decoded none of it or only its
    # head is shown as data (the entry among the data words).
    unknown = sorted(n for n in reach if n not in entered and n not in OVERRIDES and n != "VFS_LOOKUP")
    for r in roots:
        if r in unknown:
            what = "no instruction" if r not in decoded else "no entry"
            sys.exit(f"stack_bound: objdump decoded {what} of the root {dem[r]!r}, so it has no bound. "
                     "The property table (.xt.prop) can mark code as data after linking: decode a copy without it "
                     "(xtensa-esp32s3-elf-objcopy --remove-section=.xt.prop ELF COPY)")
    notes += [f"UNDECODED, counted as 0 B: {dem[n][:80]}" for n in unknown if n not in decoded]
    notes += [f"NO ENTRY decoded, counted as 0 B: {dem[n][:80]}" for n in unknown if n in decoded]
    for i, c in enumerate(comps):
        if len(c) > 1 or c[0] in calls.get(c[0], ()):
            depth = next((d for p, d in DEPTH.items() if any(dem[v].startswith(p) or v.startswith(p) for v in c)), None)
            path, cyc = heaviest(c, False), heaviest(c, True)
            if depth is None:
                notes.append(f"UNBOUNDED recursion counted once: {dem[c[0]][:80]} (+{len(c) - 1})")
                depth = 1
            weight[i] = path + (depth - 1) * cyc
            notes.append(f"recursion {dem[c[0]][:60]} (+{len(c) - 1}): path {path}, cycle {cyc}, depth {depth} -> {weight[i]}")
        else:
            weight[i] = frame[c[0]]

    best, succ = {}, {}
    for i, c in enumerate(comps):
        b, bs = 0, None
        for v in c:
            for w in calls.get(v, ()):
                if w in reach and comp_of[w] != i and best[comp_of[w]] > b:
                    b, bs = best[comp_of[w]], comp_of[w]
        best[i], succ[i] = weight[i] + b, bs

    for r in roots:
        i = comp_of[r]
        print(f"{dem[r][:100]}: {best[i]} bytes")
        while i is not None:
            print(f"  {weight[i]:6d}  {dem[comps[i][0]][:100]}")
            i = succ[i]
    for n in notes:
        print(n)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
