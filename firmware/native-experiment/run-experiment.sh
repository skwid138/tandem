#!/usr/bin/env bash
# Runs the native-firmware experiment's scenarios and checks each against an
# oracle: the headless runner (same engine, no firmware layer) on the same
# synthetic card, or the firmware's own serial lines. See README.md.
#
# Every run is NATIVE evidence about the firmware's logic, never about the
# device. Nothing here opens a serial port or touches a disk other than the
# output directory.
set -uo pipefail

usage() {
  cat <<'EOF'
usage: run-experiment.sh --native <tandem-fw-native> --headless <tandem-headless> --out <dir>
                         [--instances <n>] [--prefix-native <tandem-fw-native>] [--expect-rotation 0|2]
  --native         the experiment's binary (cmake build of firmware/native-experiment)
  --headless       tandem-headless from the same checkout (the oracle)
  --out            a new or empty directory for cards, logs, snapshots and summary.json
  --instances      parallel device instances in the multi-instance scenario (at least 1;
                   default 24)
  --prefix-native  optional: a build of an older firmware/cardputer/src expected to fail
                   the display check (the pre-#28 rotation), run as a negative control
  --expect-rotation  the firmware rotation taken as upright landscape (default 0, #28's
                   choice; 0 against 2 is for the device to confirm)
Prints one JSON object on stdout ("version": 1). Results: pass, fail, error
(nothing was judged: the oracle couldn't make a reference image the scenario is
judged against); info (reported, not judged), xfail (a known finding still
there) and xpass (a known finding gone: update the scenario) are kept for
reports and findings, none at present.
Exit: 0 no fail, xpass or error, 1 otherwise, 2 usage, 3 a binary is
missing, or doesn't match its build record (the sources it was built from changed
since: stage-c/build_record.py).
EOF
}

die_usage() {
  echo "run-experiment: $1" >&2
  usage >&2
  exit 2
}

here=$(cd "$(dirname "$0")" && pwd)
content="$here/../../content"
keys="$here/scenarios"
native=""
headless=""
out=""
instances=24
prefix_native=""
expect_rotation=0

while [ $# -gt 0 ]; do
  case "$1" in
    -h | --help)
      usage
      exit 0
      ;;
    --native) native=${2:-} && shift ;;
    --headless) headless=${2:-} && shift ;;
    --out) out=${2:-} && shift ;;
    --instances) instances=${2:-} && shift ;;
    --prefix-native) prefix_native=${2:-} && shift ;;
    --expect-rotation) expect_rotation=${2:-} && shift ;;
    *) die_usage "unknown option $1" ;;
  esac
  shift
done

[ -n "$native" ] && [ -n "$headless" ] && [ -n "$out" ] || die_usage "--native, --headless and --out are required"
case "$instances" in '' | *[!0-9]*) die_usage "--instances needs a number" ;; esac
# 0 would make the multi scenario pass having run nothing.
[ "$instances" -ge 1 ] || die_usage "--instances needs at least 1"
case "$expect_rotation" in 0 | 2) ;; *) die_usage "--expect-rotation is 0 or 2" ;; esac
for bin in "$native" "$headless" ${prefix_native:+"$prefix_native"}; do
  if [ ! -x "$bin" ]; then
    echo "run-experiment: not executable: $bin" >&2
    exit 3
  fi
done
command -v python3 >/dev/null || {
  echo "run-experiment: python3 is needed to read the JSON reports" >&2
  exit 3
}
if [ -e "$out" ] && [ -n "$(ls -A "$out" 2>/dev/null)" ]; then
  die_usage "$out is not empty"
fi
# A binary built from other sources than its tree now holds is refused: a source put
# back with an older time doesn't make the build rebuild (stage-c/build_record.py).
# tandem-headless too: the references are only the tree's if it is built from the tree.
python3 -I -B "$here/stage-c/build_record.py" "$native" "$headless" ${prefix_native:+"$prefix_native"} || exit 3
mkdir -p "$out" || exit 1
out=$(cd "$out" && pwd)

results="$out/results.txt"
: >"$results"

# A fresh synthetic card: the reference adventures in /tandem/adventures.
stage_card() {
  mkdir -p "$1/tandem/adventures" && cp -R "$content/example" "$content/lighthouse" "$1/tandem/adventures/"
}

# The references the next record() was judged against (refs_ok sets it): the summary
# gives each one's SHA-256, so a reference that changes (a wrong but valid oracle image
# under an xfail, say) shows even where the result can't.
judged=""

record() {
  printf '%s\t%s\t%s\t%s\n' "$1" "$2" "$3" "$judged" >>"$results"
  judged=""
  echo "run-experiment: $1: $2 ($3)" >&2
}

# Reference images the oracle couldn't make: one "<path in out>\t<why>" line each.
broken_refs=""
ref_why=""
tab=$'\t'
nl=$'\n'

# ref_made <png> <exit status> <stderr file>: after each oracle run. A reference
# that wasn't made is the oracle's failure, not the firmware's.
ref_made() {
  local rel=${1#"$out"/} why
  [ "$2" = 0 ] && [ -s "$1" ] && return 0
  why="tandem-headless exit $2: $(head -n 1 "$3" 2>/dev/null | cut -c1-160)"
  broken_refs="$broken_refs$rel$tab$why$nl"
  echo "run-experiment: reference $rel not made ($why)" >&2
}

# refs_ok <png>...: every reference a scenario is judged against was made. If
# not, $ref_why says which and why, and the scenario is an error: comparing
# with a missing image would fail it (or, negated, pass it) for nothing.
refs_ok() {
  local png rel line
  judged=""
  for png in "$@"; do
    rel=${png#"$out"/}
    judged="$judged${judged:+|}$rel"
    line=$(printf '%s' "$broken_refs" | grep -F "$rel$tab" | head -n 1)
    if [ -n "$line" ] || [ ! -s "$png" ]; then
      ref_why="nothing judged: the reference $rel was not made (${line#*"$tab"})"
      [ -n "$line" ] || ref_why="nothing judged: the reference $rel is missing"
      return 1
    fi
  done
}

# A negated comparison (`! cmp -s a b`: a screen was not some image) is true when a is
# missing, so each one first requires its native snapshot: [ -s a ] && ! cmp -s a b.

# A field of a native report, by a Python expression over `d`.
field() {
  python3 -I -c 'import json, sys; d = json.load(open(sys.argv[1])); print(eval(sys.argv[2]))' "$1" "$2"
}

# The oracle: the headless runner, same keys (board actions removed), same card.
headless_ref() {
  local dir=$1 keyfile=$2
  mkdir -p "$dir"
  stage_card "$dir/card"
  # Board actions and "# native-only" steps are left out; "#headless " lines
  # are steps for this reference only.
  grep -v '^[[:space:]]*@' "$keyfile" | grep -v '# native-only' | sed 's/^#headless //' >"$dir/keys"
  "$headless" play --library --content "$dir/card/tandem/adventures" --saves "$dir/saves" \
    --keys-file "$dir/keys" --screenshot "$dir/final.png" >"$dir/report.json" 2>"$dir/stderr"
  ref_made "$dir/final.png" $? "$dir/stderr"
}

# Runs one native boot: native_run <dir> <keyfile> [options...]; sets $rc.
native_run() {
  local dir=$1 keyfile=$2
  shift 2
  mkdir -p "$dir"
  [ -d "$dir/card" ] || stage_card "$dir/card"
  "$native" --sd "$dir/card" --keys-file "$keyfile" --serial-log "$dir/serial.log" \
    --snap-dir "$dir/snaps" --expect-rotation "$expect_rotation" "$@" >"$dir/report.json" 2>"$dir/stderr"
  rc=$?
}

same_saves() {
  diff -r "$1" "$2" >/dev/null 2>&1
}

# The firmware's own status-line checker (hardware-session tooling) on a
# native serial log: no problems expected.
summary_clean() {
  python3 -I "$here/../cardputer/scripts/status_summary.py" "$1" >"$1.summary.json" 2>/dev/null &&
    [ "$(field "$1.summary.json" 'len(d["problems"])')" = 0 ]
}

# Status lines arrive once per 10 s period while playing, plus boot, start
# and one per host request: more means the period logic misfired (a wrap
# bug would print a line on every pass).
status_bounded() {
  local report=$1 asks=${2:-0}
  python3 -I -c '
import json, sys
d = json.load(open(sys.argv[1]))
limit = d["virtualMs"] // 10000 + 3 + int(sys.argv[2])
sys.exit(0 if d["serial"]["statusLines"] <= limit else 1)' "$report" "$asks"
}

# 1-3. Walkthroughs: final frame and final slot files byte-identical to the
# oracle; status_summary.py finds nothing wrong; status lines bounded.
for role in archivist gardener pilot; do
  d="$out/walk-$role"
  headless_ref "$d/ref" "$keys/$role.keys"
  native_run "$d" "$keys/$role.keys"
  if ! refs_ok "$d/ref/final.png"; then
    record "walk-$role" error "$ref_why"
  elif [ "$rc" = 0 ] && cmp -s "$d/snaps/final.png" "$d/ref/final.png" && same_saves "$d/card/tandem/saves" "$d/ref/saves" &&
    summary_clean "$d/serial.log" && status_bounded "$d/report.json"; then
    record "walk-$role" pass "final frame and slot files identical to headless; $(field "$d/report.json" '"%d virtual ms in %d wall ms" % (d["virtualMs"], d["wallMs"])')"
  else
    record "walk-$role" fail "exit $rc, or frame/slots differ from headless, or the status lines are wrong"
  fi
done

# 4. The same walkthrough across the 32-bit millis() wrap (7.3 s before it).
d="$out/wrap-archivist"
native_run "$d" "$keys/archivist.keys" --start-ms 4294960000
if ! refs_ok "$out/walk-archivist/ref/final.png"; then
  record wrap-archivist error "$ref_why"
elif [ "$rc" = 0 ] && cmp -s "$d/snaps/final.png" "$out/walk-archivist/ref/final.png" &&
  same_saves "$d/card/tandem/saves" "$out/walk-archivist/ref/saves" &&
  summary_clean "$d/serial.log" && status_bounded "$d/report.json"; then
  record wrap-archivist pass "identical to headless across the wrap; $(field "$d/report.json" 'd["serial"]["statusLines"]') status lines"
else
  record wrap-archivist fail "exit $rc, or differs from headless, or $(field "$d/report.json" 'd["serial"]["statusLines"]') status lines"
fi

# 5. Auto-repeat: a held Backspace deletes exactly what the repeat timing says.
d="$out/hold-backspace"
headless_ref "$d/ref" "$keys/hold-backspace.keys"
native_run "$d" "$keys/hold-backspace.keys"
if ! refs_ok "$d/ref/final.png"; then
  record hold-backspace error "$ref_why"
elif [ "$rc" = 0 ] && cmp -s "$d/snaps/final.png" "$d/ref/final.png" && same_saves "$d/card/tandem/saves" "$d/ref/saves"; then
  record hold-backspace pass "held 560 ms: 3 deletions, as 3 presses on the headless runner"
else
  record hold-backspace fail "exit $rc, or the held key repeated the wrong number of times"
fi

# 5b. Another key ends a held key's repeat: 1 typed while Backspace is held stops the
# deletions, as headless's 3 Backspaces then 1.
d="$out/repeat-ended-by-key"
headless_ref "$d/ref" "$keys/repeat-ended-by-key.keys"
native_run "$d" "$keys/repeat-ended-by-key.keys"
if ! refs_ok "$d/ref/final.png"; then
  record repeat-ended-by-key error "$ref_why"
elif [ "$rc" = 0 ] && cmp -s "$d/snaps/final.png" "$d/ref/final.png" && same_saves "$d/card/tandem/saves" "$d/ref/saves"; then
  record repeat-ended-by-key pass "1 typed 555 ms into a held Backspace ended its repeat: play identical to headless"
else
  record repeat-ended-by-key fail "exit $rc, or the held key went on repeating after another key"
fi

# The library screen, for the boot scenarios' oracle.
mkdir -p "$out/ref-library"
stage_card "$out/ref-library/card"
"$headless" play --library --content "$out/ref-library/card/tandem/adventures" --keys 'wait:2000' \
  --screenshot "$out/ref-library/final.png" >"$out/ref-library/report.json" 2>"$out/ref-library/stderr"
ref_made "$out/ref-library/final.png" $? "$out/ref-library/stderr"

# 6. Card pulled mid-game, put back: the save fails visibly, the card is
# remounted, and play recovers.
d="$out/card-pull"
native_run "$d" "$keys/archivist-card-pull.keys"
if ! refs_ok "$out/walk-archivist/ref/final.png"; then
  record card-pull error "$ref_why"
elif [ "$rc" = 0 ] && [ "$(field "$d/report.json" 'd["sd"]["mounts"]')" = 2 ] &&
  [ "$(field "$d/report.json" '[s["footerWarning"] for s in d["snaps"]]')" = "[True, False]" ] &&
  cmp -s "$d/snaps/final.png" "$out/walk-archivist/ref/final.png" &&
  grep -q '^scene drawer$' "$d"/card/tandem/saves/example/slot*/archivist.sav; then
  record card-pull pass "warning footer while pulled, none at the end; remounted once; final frame as headless; newest save at the ending"
else
  record card-pull fail "exit $rc, or no warning footer, or no remount, or play did not recover"
fi

# 7. A save that can't be read (the rest of the card can): an error that
# leaves it untouched, then a retry that resumes.
d="$out/save-read-error"
headless_ref "$d/ref" "$keys/save-read-error.keys"
native_run "$d" "$keys/save-read-error.keys"
if ! refs_ok "$d/ref/final.png"; then
  record save-read-error error "$ref_why"
elif [ "$rc" = 0 ] && cmp -s "$d/snaps/final.png" "$d/ref/final.png" && same_saves "$d/card/tandem/saves" "$d/ref/saves" &&
  [ -s "$d/snaps/read-error.png" ] && ! cmp -s "$d/snaps/read-error.png" "$d/snaps/final.png"; then
  record save-read-error pass "error screen, slots untouched, retry resumes as headless does"
else
  record save-read-error fail "exit $rc, or the role restarted, or the slots changed"
fi

# 8. No card at boot: the adapter's screen, then Enter after inserting.
d="$out/no-card"
native_run "$d" "$keys/no-card-then-insert.keys" --no-card
if ! refs_ok "$out/ref-library/final.png"; then
  record no-card error "$ref_why"
elif [ "$rc" = 0 ] && [ "$(field "$d/report.json" 'd["serial"]["sdMountFailed"]')" = 1 ] &&
  [ -s "$d/snaps/no-card.png" ] && ! cmp -s "$d/snaps/no-card.png" "$out/ref-library/final.png" &&
  cmp -s "$d/snaps/after-insert.png" "$out/ref-library/final.png"; then
  record no-card pass "\"No SD card\" screen, then the library after insert + Enter"
else
  record no-card fail "exit $rc, or unexpected screens"
fi

# 9. Crash-type reset: the notice waits for a key, then the game starts.
d="$out/panic-notice"
native_run "$d" "$keys/any-key.keys" --reset-reason panic
if ! refs_ok "$out/ref-library/final.png"; then
  record panic-notice error "$ref_why"
elif [ "$rc" = 0 ] && grep -q 'last reset: a crash; waiting for a key' "$d/serial.log" &&
  [ -s "$d/snaps/restarted-notice.png" ] && ! cmp -s "$d/snaps/restarted-notice.png" "$out/ref-library/final.png" &&
  cmp -s "$d/snaps/after-key.png" "$out/ref-library/final.png"; then
  record panic-notice pass "notice shown, a key starts the game"
else
  record panic-notice fail "exit $rc, or the notice/library missing"
fi

# 10. Keyboard controller faults: overflow and stuck INT recovered, keys still right.
d="$out/keyboard-faults"
headless_ref "$d/ref" "$keys/keyboard-faults.keys"
native_run "$d" "$keys/keyboard-faults.keys"
if ! refs_ok "$d/ref/final.png"; then
  record keyboard-faults error "$ref_why"
elif [ "$rc" = 0 ] && [ "$(field "$d/report.json" 'd["serial"]["keyboardOverflows"]')" = 1 ] &&
  [ "$(field "$d/report.json" 'd["serial"]["keyboardResets"]')" = 1 ] &&
  cmp -s "$d/snaps/final.png" "$d/ref/final.png"; then
  record keyboard-faults pass "1 overflow, 1 controller reset, play identical to headless"
else
  record keyboard-faults fail "exit $rc, or recovery/frames differ"
fi

# 11. An overflow loses the release of a modifier held from before it.
d="$out/overflow-after-modifier"
headless_ref "$d/ref" "$keys/overflow-after-modifier.keys"
native_run "$d" "$keys/overflow-after-modifier.keys"
if ! refs_ok "$d/ref/final.png"; then
  record overflow-after-modifier error "$ref_why"
elif [ "$rc" = 0 ] && [ "$(field "$d/report.json" 'd["serial"]["keyboardOverflows"]')" = 1 ] &&
  cmp -s "$d/snaps/final.png" "$d/ref/final.png"; then
  record overflow-after-modifier pass "held Shift forgotten on overflow; play identical to headless"
else
  record overflow-after-modifier fail "exit $rc, or keys after the overflow misread"
fi

# 12-13 were findings N2 and N3 until the overflow change (#36) removed them. They are
# plain checks of the binary, required passes that guard that change: an older
# keyboard reader brought back fails them.
# judge_overflow <name> <dir> <reference png> <finding>: a pass needs exit 0, events
# the board lost (the scenario really overflowed the FIFO, so it can't pass for
# nothing) and play identical to headless.
judge_overflow() {
  local lost
  lost=$(field "$2/report.json" 'd["keyboard"]["lost"]' 2>/dev/null)
  if ! refs_ok "$3"; then
    record "$1" error "$ref_why"
  elif [ "$rc" = 0 ] && [ "${lost:-0}" -gt 0 ] 2>/dev/null && cmp -s "$2/snaps/final.png" "$3"; then
    record "$1" pass "$lost events lost, no key left held: play identical to headless"
  elif [ "$rc" = 0 ] && [ "${lost:-0}" -gt 0 ] 2>/dev/null; then
    record "$1" fail "$lost events lost and play differs from headless: a key stayed held ($4)"
  else
    record "$1" fail "exit $rc, ${lost:-unreadable} events lost (a pass needs exit 0 and an overflowed FIFO)"
  fi
}

# 12. An overflow while a modifier is pressed within the overflowing batch: its
# release is lost, so the firmware must not keep it held (N2).
d="$out/overflow-held-modifier"
headless_ref "$d/ref" "$keys/overflow-held-modifier.keys"
native_run "$d" "$keys/overflow-held-modifier.keys"
judge_overflow overflow-held-modifier "$d" "$d/ref/final.png" N2

# 13. The same as 11 under the reading of the datasheet's erratum where CFG = 0
# never flags an overflow: the firmware must see it without the flag (N3).
d="$out/overflow-errata-model"
native_run "$d" "$keys/overflow-after-modifier.keys" --tca-overflow-needs-cfg
judge_overflow overflow-errata-model "$d" "$out/overflow-after-modifier/ref/final.png" N3

# matrix_why <run dir> <its scenario's dir>: nothing when the run plays as its scenario's
# own judged run (exit 0, the final frame identical to headless, and the same controller
# resets, overflows and lost events); otherwise why not.
matrix_why() {
  if [ "$rc" != 0 ]; then
    echo "exit $rc"
  elif ! cmp -s "$1/snaps/final.png" "$2/ref/final.png"; then
    echo "final frame differs from headless"
  else
    python3 -I -c '
import json, sys
def counts(folder):
    with open(folder + "/report.json") as f:
        r = json.load(f)
    return {"resets": r["serial"]["keyboardResets"], "overflows": r["serial"]["keyboardOverflows"],
            "lost": r["keyboard"]["lost"]}
try:
    run, own = counts(sys.argv[1]), counts(sys.argv[2])
except (OSError, ValueError, KeyError, TypeError) as e:
    print(f"report unreadable ({type(e).__name__})")
else:
    print(", ".join(f"{k} {run[k]}, its scenario {own[k]}" for k in run if run[k] != own[k]))' "$1" "$2"
  fi
}

# 14. The overflow key scripts across both datasheet readings and both boot values of
# CFG (0x00: power-on; 0x03: left by a driver like M5Cardputer's after a warm reset,
# which doesn't reset the chip). Required: each of the 12 runs must play as its
# scenario's own judged run (10, 11 or 12), counters included. The frame alone isn't
# enough: a reader that leaves INT_STAT partly set ends on the right frame under
# CFG=0x03 while the stuck-INT watch resets the controller after every burst.
same=0
not_same=""
for sc in keyboard-faults overflow-after-modifier overflow-held-modifier; do
  for reading in datasheet erratum; do
    for cfg in 00 03; do
      d="$out/matrix/$sc-$reading-$cfg"
      if [ "$reading" = erratum ]; then
        native_run "$d" "$keys/$sc.keys" --tca-cfg "$cfg" --tca-overflow-needs-cfg
      else
        native_run "$d" "$keys/$sc.keys" --tca-cfg "$cfg"
      fi
      why=$(matrix_why "$d" "$out/$sc")
      if [ -z "$why" ]; then
        same=$((same + 1))
      else
        not_same="$not_same${not_same:+; }$sc-$reading-$cfg: $why"
      fi
    done
  done
done
if ! refs_ok "$out/keyboard-faults/ref/final.png" "$out/overflow-after-modifier/ref/final.png" \
  "$out/overflow-held-modifier/ref/final.png"; then
  record overflow-matrix error "$ref_why"
elif [ "$same" = 12 ]; then
  record overflow-matrix pass "12/12 overflow runs play as their scenarios (frame, controller resets, overflows, lost events)"
else
  record overflow-matrix fail "$same/12 overflow runs play as their scenarios; not: $not_same"
fi

# 15-16. The serial port with no host (not connected) and with a host that
# stops reading: status lines are dropped whole and counted, and every line
# the host gets is whole. True against the fake's model of HWCDC.cpp.
for host in absent stalled; do
  d="$out/host-$host"
  native_run "$d" "$keys/serial-host-$host.keys" "--host-$host"
  if [ "$rc" = 0 ] && grep -Eq 'ev=ask .*dropped=[1-9]' "$d/serial.log" &&
    [ "$(field "$d/report.json" 'd["serial"]["malformedLines"]')" = 0 ]; then
    record "host-$host" pass "lines dropped whole and counted (dropped= in the ask line); none arrived cut"
  else
    record "host-$host" fail "exit $rc, or no dropped count, or a cut line"
  fi
done

# 17. Power cut while a save truncates its slot; the next boot resumes from
# the older, intact slot.
d="$out/power-cut"
native_run "$d" "$keys/power-cut-boot1.keys"
boot1=$rc
cp -R "$d/card/tandem/saves" "$d/saves-after-cut"
mkdir -p "$d/boot2"
"$native" --sd "$d/card" --keys-file "$keys/power-cut-boot2.keys" --serial-log "$d/boot2/serial.log" \
  --snap-dir "$d/boot2/snaps" --reset-reason poweron --boot-id 5eed0002 --expect-rotation "$expect_rotation" \
  >"$d/boot2/report.json" 2>"$d/boot2/stderr"
boot2=$?
cp -R "$d/saves-after-cut" "$d/ref-saves"
"$headless" play --library --content "$d/card/tandem/adventures" --saves "$d/ref-saves" \
  --keys-file "$keys/power-cut-boot2.keys" --screenshot "$d/ref-final.png" >"$d/ref-report.json" 2>"$d/ref-stderr"
ref_made "$d/ref-final.png" $? "$d/ref-stderr"
cut="$d/saves-after-cut/example"
if ! refs_ok "$d/ref-final.png"; then
  record power-cut error "$ref_why"
elif [ "$boot1" = 77 ] && [ "$boot2" = 0 ] && [ ! -s "$cut/slot1/archivist.sav" ] &&
  grep -q '^seq 1$' "$cut/slot0/archivist.sav" && grep -q '^scene stacks$' "$cut/slot0/archivist.sav" &&
  [ "$(field "$d/ref-report.json" 'd["snapshot"]["sceneId"]')" = stacks ] &&
  cmp -s "$d/boot2/snaps/final.png" "$d/ref-final.png"; then
  record power-cut pass "slot 1 torn (0 bytes); boot 2 resumed from slot 0 (seq 1, scene stacks), as headless does"
else
  record power-cut fail "boot1 exit $boot1 (77 expected), boot2 exit $boot2, or the slots or the resume differ"
fi

# 18. Many devices at once, each its own process and card.
d="$out/multi"
mkdir -p "$d"
roles="archivist gardener pilot"
t0=$(python3 -I -c 'import time; print(time.time())')
i=1
while [ "$i" -le "$instances" ]; do
  role=$(echo "$roles" | cut -d' ' -f$(((i - 1) % 3 + 1)))
  mkdir -p "$d/dev$i"
  stage_card "$d/dev$i/card"
  (
    "$native" --sd "$d/dev$i/card" --keys-file "$keys/$role.keys" --snap-dir "$d/dev$i/snaps" \
      --boot-id "$(printf '%08x' "$i")" --expect-rotation "$expect_rotation" >"$d/dev$i/report.json" 2>/dev/null
    echo $? >"$d/dev$i/exit"
  ) &
  i=$((i + 1))
done
wait
t1=$(python3 -I -c 'import time; print(time.time())')
bad=0
i=1
while [ "$i" -le "$instances" ]; do
  role=$(echo "$roles" | cut -d' ' -f$(((i - 1) % 3 + 1)))
  if [ "$(cat "$d/dev$i/exit")" != 0 ] || ! cmp -s "$d/dev$i/snaps/final.png" "$out/walk-$role/ref/final.png" ||
    ! same_saves "$d/dev$i/card/tandem/saves" "$out/walk-$role/ref/saves"; then
    bad=$((bad + 1))
  fi
  i=$((i + 1))
done
wall=$(python3 -I -c 'import sys; print("%.2f" % (float(sys.argv[2]) - float(sys.argv[1])))' "$t0" "$t1")
if ! refs_ok "$out/walk-archivist/ref/final.png" "$out/walk-gardener/ref/final.png" "$out/walk-pilot/ref/final.png"; then
  record multi error "$ref_why"
elif [ "$bad" = 0 ]; then
  record multi pass "$instances instances in parallel, all identical to headless, ${wall} s wall"
else
  record multi fail "$bad of $instances instances differ"
fi

# 19. Negative control: an older firmware that turned the frame (optional).
if [ -n "$prefix_native" ]; then
  d="$out/prefix-rotation"
  saved_native=$native
  native=$prefix_native
  native_run "$d" "$keys/archivist.keys"
  native=$saved_native
  if [ "$rc" = 1 ] && grep -q "not the engine's 240x135" "$d/report.json"; then
    record prefix-rotation pass "the older firmware fails the display check: $(field "$d/report.json" 'd["display"]')"
  else
    record prefix-rotation fail "exit $rc: the turned frame was not detected"
  fi
fi

python3 -I - "$results" "$out" >"$out/summary.json" <<'PY'
import hashlib, json, os, sys
rows = [line.rstrip("\n").split("\t") for line in open(sys.argv[1]) if line.strip()]


def references(field):
    """{reference image (path in out): its SHA-256, or null if it wasn't made}."""
    out = {}
    for rel in filter(None, field.split("|")):
        path = os.path.join(sys.argv[2], rel)
        out[rel] = hashlib.sha256(open(path, "rb").read()).hexdigest() if os.path.isfile(path) else None
    return out


summary = {
    "version": 1,
    "evidence": "NATIVE: firmware logic on a virtual board; not about the device",
    "out": sys.argv[2],
    "ok": all(r[1] in ("pass", "xfail", "info") for r in rows),
    "scenarios": [{"name": r[0], "result": r[1], "detail": r[2], "references": references(r[3] if len(r) > 3 else "")}
                  for r in rows],
}
print(json.dumps(summary, indent=2))
PY
cat "$out/summary.json"
if grep -Eq "	(fail|xpass|error)	" "$results"; then
  exit 1
fi
exit 0
