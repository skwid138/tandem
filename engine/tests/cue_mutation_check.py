#!/usr/bin/env python3
"""Targeted mutation check of the cue rules (docs/research/audio.md).

The same procedure as mutation_check.py, whose runner this reuses: export
git HEAD into a scratch directory, break one predicate at a time, rebuild,
run the engine tests, and require each mutant to be killed. The mutants
cover the cue ring, the typewriter's pacing, the rule that turns a key's
visible change into cues (cuesForKey), what the Game feeds it, and
CueVoice's priority, fades and Off. The repository is never modified.

Usage (standard library only; needs git, cmake and a C++17 compiler):

    python3 -I engine/tests/cue_mutation_check.py <scratch-dir>

Exit status: 0 when every mutant is killed or listed as equivalent, 1 when
one survives, 2 on usage or setup errors.

Every mutant must compile; the runner exits 2 when one doesn't. Mutants that
remove the only use of a parameter keep it with (void).
"""

from __future__ import annotations

import importlib.util
import sys
from pathlib import Path

CUES = "engine/src/cues.cpp"
CUES_H = "engine/src/cues.hpp"
GAME = "engine/src/game.cpp"
SOUND = "engine/src/sound.cpp"

# (id, file, original, mutant, what it breaks)
MUTANTS = [
    # The ring.
    ("Q1", CUES, "  if (count_ == kCapacity) {", "  if (false) {", "a full ring overwrites past its end"),
    ("Q2", CUES, "    ++dropped_;\n", "", "drops not counted"),
    ("Q3", CUES, "  ++offered_;\n", "", "cues a key queued itself go unnoticed"),
    ("Q4", CUES, "  while (n < capacity && count_ > 0) {", "  while ((void)capacity, count_ > 0) {",
     "take ignores the caller's capacity"),
    ("Q5", CUES, "    out[n++] = ring_[head_];", "    out[n++] = ring_[(head_ + count_ - 1) % kCapacity];",
     "newest first"),
    ("Q6", CUES, "    head_ = (head_ + 1) % kCapacity;", "    head_ = (head_ + 1) % (kCapacity - 1);",
     "wraps at the wrong place"),
    # The typewriter's pacing.
    ("R1", CUES, "  if (revealMs < next_) {", "  if (revealMs <= next_) {", "a cue due exactly on time is late"),
    ("R2", CUES, "  next_ = revealMs + kRevealCueIntervalMs;", "  next_ = next_ + kRevealCueIntervalMs;",
     "a late cue doesn't push the next one back"),
    ("R3", CUES_H, "  void restart() { next_ = 0; }", "  void restart() {}", "restart() does nothing"),
    ("R4", GAME, "    revealPacer.restart();\n", "", "a new reveal keeps the old pacing"),
    ("R5", GAME, "      if (revealPacer.due(revealMs)) {", "      if (true) {", "a Reveal on every tick"),
    # One key's cues.
    ("K1", CUES, "after.errorsShown != before.errorsShown || ", "", "no Problem when an error is shown"),
    ("K2", CUES, "(after.saveFailed && !before.saveFailed)", "(after.saveFailed)",
     "Problem on every key after a failed save"),
    ("K3", CUES, "before.scene >= 0 && after.scene != before.scene", "after.scene != before.scene",
     "a role chosen on its ending cues Ending"),
    ("K4", CUES, "before.scene >= 0 && after.scene != before.scene", "before.scene >= 0",
     "returning to an ending from the menu cues Ending"),
    ("K5", CUES, "after.ending && !before.ending && ", "after.ending && ", "Ending without leaving an ending"),
    ("K6", CUES, "(sceneChanged || before.messageMoves)", "(sceneChanged)", "no Ending after an action's message"),
    ("K7", CUES, "  if (n > 0 || queuedByKey) {", "  if (queuedByKey) {", "navigation cue after Problem or Ending"),
    ("K8", CUES, "  if (n > 0 || queuedByKey) {", "  if (n > 0 || (queuedByKey && false)) {",
     "navigation cue after Accepted or Rejected"),
    ("K9", CUES, " || after.confirming != before.confirming", "", "the menu's confirmation is silent"),
    ("K10", CUES, "backKey ? Cue::Back : Cue::Select", "((void)backKey, Cue::Select)", "Back never cued"),
    ("K11", CUES, "  } else if (after.inputLength != before.inputLength) {", "  } else if (false) {",
     "typing is silent"),
    ("K12", CUES, "after.selected != before.selected || ", "", "moving the selection is silent"),
    ("K13", CUES, " || after.scroll != before.scroll", "", "scrolling is silent"),
    # What the Game feeds the rule.
    ("G1", GAME, "afterMessage == ScreenId::Scene && afterMessageReveal", "afterMessage == ScreenId::Scene",
     "any message back to the scene counts as moving"),
    ("G2", GAME, "const bool backKey = !revealing && commandFor(", "const bool backKey = commandFor(",
     "Back read while the typewriter runs"),
    ("G3", GAME, "    m.scene = roleLoaded ? static_cast<int>(state.scene) : -1;",
     "    m.scene = static_cast<int>(state.scene);", "a scene before any role is loaded"),
    ("G4", GAME, "      cues.push(Cue::Accepted);\n", "", "Accepted never cued"),
    ("G5", GAME, "      cues.push(Cue::Rejected);\n", "", "Rejected never cued"),
    ("G6", GAME, "    ++errorsShown;", "    (void)errorsShown;",
     "errors are never counted, so none is cued"),
    # The voice.
    ("V1", SOUND, "  if (playing_ && cuePriority(cue) < cuePriority(cue_)) {",
     "  if (playing_ && cuePriority(cue) <= cuePriority(cue_)) {", "an equal cue can't restart"),
    ("V2", SOUND, "  if (playing_ && cuePriority(cue) < cuePriority(cue_)) {",
     "  if (cuePriority(cue) < cuePriority(cue_)) {", "a finished cue still blocks lesser ones"),
    ("V3", SOUND, "  if (level_ == SoundLevel::Off) {\n    return false;", "  if (false) {\n    return false;",
     "Off still plays new cues"),
    ("V4", SOUND, "    fadeLeft_ = fadeLength_;", "    fadeLeft_ = 0;", "a replaced cue stops dead (a click)"),
    ("V5", SOUND, "  if (position_ < attack_) {", "  if (false) {", "no fade-in"),
    ("V6", SOUND, "  if (remaining < release_) {", "  if (false) {", "no fade-out"),
    ("V7", SOUND, "clampTo(shaped * gain_ / kUnity, peak_)", "(shaped * gain_ / kUnity)",
     "no hard cap at the level's peak"),
    ("V8", SOUND, "  if (level == SoundLevel::Off) {\n    stop();", "  if (false) {\n    stop();",
     "Off doesn't silence the cue playing"),
    ("V9", SOUND, "  noise_ = kNoiseSeed;\n", "  (void)kNoiseSeed;\n", "noise depends on what played before"),
]

EQUIVALENT: dict[str, str] = {
    "K5": "An ending screen has no actions, so its scene can't change, and the "
          "only way off it is the menu or the inventory, whose screens are not "
          "endings; `!before.ending` is defence in depth.",
    "G2": "A key that finishes a reveal does nothing else, so nothing visible "
          "changes and cuesForKey returns before it looks at Back.",
    "V7": "The recipes' gains are at most unity, so a sample never exceeds the "
          "level's peak before the clamp; the clamp is the hearing-safety cap "
          "for a future recipe.",
}


def main() -> int:
    runner_path = Path(__file__).with_name("mutation_check.py")
    spec = importlib.util.spec_from_file_location("mutation_check", runner_path)
    if spec is None or spec.loader is None:
        print(f"error: cannot load {runner_path}", file=sys.stderr)
        return 2
    runner = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(runner)
    runner.MUTANTS = MUTANTS
    runner.EQUIVALENT = EQUIVALENT
    runner.__doc__ = __doc__
    return runner.main()


if __name__ == "__main__":
    sys.exit(main())
