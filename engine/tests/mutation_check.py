#!/usr/bin/env python3
"""Targeted mutation check of the save/load and retry guards, the content seam
and compiled role packages (CLAUDE.md, "Engineering").

Exports the committed tree (git HEAD) into a scratch directory, then breaks
one guarded condition at a time, rebuilds and runs the engine tests. A
mutant must be "killed" (some test fails). The repository itself is never
modified.

Usage (standard library only; needs git, cmake and a C++17 compiler):

    python3 -I engine/tests/mutation_check.py <scratch-dir>

Exit status: 0 when every mutant is killed or listed as equivalent, 1 when
one survives, 2 on usage or setup errors or when a mutant doesn't build (it
tests nothing, so it must be rewritten until it compiles). Each anchor must match exactly
once, so a mutant that no longer applies fails loudly instead of passing.
"""

from __future__ import annotations

import io
import os
import subprocess
import sys
import tarfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]

# (id, file, original, mutant, what it breaks)
MUTANTS = [
    ("M1", "engine/src/save.cpp",
     "  if (crc32(data.substr(0, crcStart)) != stored) {",
     "  if (false) {",
     "CRC check skipped"),
    ("M2", "engine/src/save.cpp",
     "  if (crcLine.size() != kCrcLineLength || crcLine.substr(0, 4) != \"crc \" || !parseHex32(crcLine.substr(4), stored)) {",
     "  if (crcLine.size() < kCrcLineLength - 4 || !parseHex32(crcLine.substr(crcLine.size() - 8), stored)) {",
     "CRC line shape not checked"),
    ("M3", "engine/src/save.cpp",
     "    if (newestSlot_ < 0 || record.sequence > newestSequence_) {",
     "    if (newestSlot_ < 0 || record.sequence < newestSequence_) {",
     "load prefers the lower sequence"),
    ("M4", "engine/src/save.cpp",
     "    if (newestSlot_ < 0 || record.sequence > newestSequence_) {",
     "    if (true) {",
     "load ignores the sequence (last valid slot wins)"),
    ("M5", "engine/src/save.cpp",
     "  const int target = newestSlot_ < 0 ? 0 : 1 - newestSlot_;\n  const std::uint64_t sequence",
     "  const int target = newestSlot_ < 0 ? 0 : newestSlot_;\n  const std::uint64_t sequence",
     "save overwrites the newest slot"),
    ("M6", "engine/src/save.cpp",
     "  const std::uint64_t sequence = newestSlot_ < 0 ? 1 : newestSequence_ + 1;",
     "  const std::uint64_t sequence = newestSlot_ < 0 ? 1 : newestSequence_;",
     "save doesn't advance the sequence"),
    ("M7", "engine/src/save.cpp",
     "  if (data.substr(0, kHeader.size()) != kHeader) {",
     "  if (data.substr(0, 12) != \"tandem-save \" || data.size() < kHeader.size()) {",
     "format version not checked"),
    ("M8", "engine/src/save.cpp",
     "  if (!lines.field(\"adventure\", v) || v != adventureId) {",
     "  (void)adventureId;\n  if (!lines.field(\"adventure\", v)) {",
     "adventure not checked"),
    ("M9", "engine/src/save.cpp",
     "  if (!lines.field(\"role\", v) || v != roleId) {",
     "  (void)roleId;\n  if (!lines.field(\"role\", v)) {",
     "role not checked"),
    ("M10a", "engine/src/save.cpp",
     "  if (!back.ok()) {\n    return false;\n  }",
     "  if (false) {\n    return false;\n  }",
     "read-back status ignored (a failed read trusted)"),
    ("M10b", "engine/src/save.cpp",
     "  if (!decodeSaveRecord(back.data, adventureId_, roleId_, check) || check.sequence != sequence ||",
     "  if ((decodeSaveRecord(back.data, adventureId_, roleId_, check), false) || check.sequence != sequence ||",
     "read-back decode result ignored"),
    ("M10c", "engine/src/save.cpp",
     "check) || check.sequence != sequence ||",
     "check) ||",
     "read-back sequence not compared"),
    ("M10d", "engine/src/save.cpp",
     "      check.state.scene != canonical.scene || check.state.flags != canonical.flags ||",
     "      check.state.flags != canonical.flags ||",
     "read-back scene not compared"),
    ("M10e", "engine/src/save.cpp",
     "      check.state.scene != canonical.scene || check.state.flags != canonical.flags ||",
     "      check.state.scene != canonical.scene ||",
     "read-back flags not compared"),
    ("M10f", "engine/src/save.cpp",
     "      check.state.items != canonical.items) {",
     "      false) {",
     "read-back items not compared"),
    ("M11", "engine/src/save.cpp",
     "  if (!writeOwn(path, record)) {\n    return false;",
     "  if (!writeOwn(path, record)) {\n    newestSlot_ = target;\n    newestSequence_ = sequence;\n    return false;",
     "bookkeeping advances after a failed write"),
    ("M12", "engine/src/save.cpp",
     "  if (data.back() != '\\n') {",
     "  if (false) {",
     "final newline (complete record) not checked"),
    ("M13", "engine/src/save.cpp",
     "!parseNames(v, record.state.items) || !lines.atEnd()) {",
     "!parseNames(v, record.state.items)) {",
     "trailing lines accepted"),
    ("M15", "engine/src/save.cpp",
     "  return anyFile ? Found::Unreadable : Found::Nothing;",
     "  (void)anyFile;\n  return Found::Nothing;",
     "unreadable saves not reported"),
    ("M16", "engine/src/game.cpp",
     "    if (applyAction(action, state)) {\n      persist();\n    }",
     "    applyAction(action, state);\n    persist();",
     "game saves after actions that change nothing"),
    ("M17", "engine/src/game.cpp",
     "    if (applyAction(action, state)) {\n      persist();\n    }",
     "    applyAction(action, state);",
     "game never saves"),
    ("M19", "engine/src/save.cpp",
     "    if (newestSlot_ < 0 || record.sequence > newestSequence_) {",
     "    if (newestSlot_ < 0 || record.sequence >= newestSequence_) {",
     "equal sequences resolve to the later slot"),
    ("M20", "engine/src/save.cpp",
     "  const int target = newestSlot_ < 0 ? 0 : 1 - newestSlot_;\n  const std::uint64_t sequence",
     "  const int target = newestSlot_ < 0 ? 1 : 1 - newestSlot_;\n  const std::uint64_t sequence",
     "the first save goes to slot 1"),
    ("M21", "engine/src/save.cpp",
     "    if (v > (kMaxSequence - digit) / 10) {\n      return false;  // would overflow\n    }\n",
     "",
     "sequence overflow not detected"),
    ("M22", "engine/src/save.cpp",
     "  if (s.empty() || s[0] == '0') {",
     "  if (s.empty()) {",
     "non-canonical sequence (leading zero, zero) accepted"),
    ("M23", "engine/src/save.cpp",
     "    if (!out.empty() && !(out.back() < name)) {",
     "    if (false) {",
     "unsorted or repeated flags and items accepted"),
    ("M24", "engine/src/save.cpp",
     "  if (newestSlot_ >= 0 && newestSequence_ == kMaxSequence) {",
     "  if (false) {",
     "save after the largest sequence writes a record that can't load"),
    ("M25", "engine/src/save.cpp",
     "    std::sort(list->begin(), list->end());\n",
     "",
     "save writes lists in the order given"),
    # The reload acquires its scene before the role is playable (the content
    # seam), so the anchor is the line that takes the kept state.
    ("M26", "engine/src/game.cpp",
     "    // (review round 1, T4), and the next save checks the slots anyway (R2).\n"
     "    RoleState next = fromPortable(*role, *keep);",
     "    // (review round 1, T4), and the next save checks the slots anyway (R2).\n"
     "    PortableState reread;\n    slots.open(adventure.id, info.id, reread);\n"
     "    RoleState next = fromPortable(*role, *keep);",
     "reload re-reads the slots and keeps the progress in memory (takes its bearings from a changed card)"),
    ("M27", "engine/src/game.cpp",
     "      if (!restarted.done) {\n        savesStale = true;",
     "      if (false) {\n        savesStale = true;",
     "a reset that wasn't saved still starts over in memory"),
    ("M28", "engine/src/game.cpp",
     "    if (restarted.done) {\n      carried.reset();\n    }",
     "",
     "a reset after a failed reload keeps the old progress in memory"),
    # Content error recovery (issue #1): the retry and the guards that keep
    # a failed load or a retry from costing saved progress.
    ("R1", "engine/src/game.cpp",
     "        if (command == Command::Confirm) {\n          reloadContent();  // one key press, one attempt",
     "        if (false) {\n          reloadContent();  // one key press, one attempt",
     "Enter on the error screen doesn't retry"),
    ("R2", "engine/src/game.cpp",
     "        if (command == Command::Confirm) {\n          reloadContent();  // one key press, one attempt",
     "        if (command != Command::None) {\n          reloadContent();  // one key press, one attempt",
     "scrolling the error screen retries too"),
    ("R3", "engine/src/game.cpp",
     "    if (!content.refresh()) {\n      error = kContentUnavailable;",
     "    if (false) {\n      error = kContentUnavailable;",
     "the content storage isn't refreshed before a retry"),
    ("R4", "engine/src/game.cpp",
     "    if (!content.refresh()) {\n      error = kContentUnavailable;",
     "    if ((content.refresh(), false)) {\n      error = kContentUnavailable;",
     "a failed content refresh is ignored: the card is read anyway"),
    ("R5", "engine/src/game.cpp",
     "    if (&saves != &content && !saves.refresh()) {",
     "    if (false) {",
     "the saves storage isn't refreshed before a retry"),
    ("R6", "engine/src/game.cpp",
     "    if (&saves != &content && !saves.refresh()) {",
     "    if (!saves.refresh()) {",
     "one storage serving both is refreshed twice per retry"),
    ("R7", "engine/src/game.cpp",
     "    if (&saves != &content && !saves.refresh()) {",
     "    if (&saves != &content && (saves.refresh(), false)) {",
     "a failed saves refresh is ignored"),
    ("R8", "engine/src/game.cpp",
     "    if (!refreshStorage() || !loadCurrentAdventure()) {\n      carried = keep;",
     "    if (!refreshStorage() || !loadCurrentAdventure()) {\n      carried.reset();",
     "a failed retry drops the progress held in memory"),
    ("R9", "engine/src/game.cpp",
     "    failedRetries = retrying ? failedRetries + 1 : 0;",
     "    failedRetries = retrying ? 1 : 0;",
     "the failed-retry count doesn't advance"),
    ("S1", "engine/src/save.cpp",
     "    if (data.status == ReadResult::Status::Failed) {\n      ++failures;",
     "    if (false) {\n      ++failures;",
     "a slot that couldn't be read counts as corrupt: the role starts fresh"),
    ("S2", "engine/src/save.cpp",
     "  if (!usable_) {\n    lastFailure_ = Failure::Closed;\n    return false;\n  }",
     "  if (false) {\n    lastFailure_ = Failure::Closed;\n    return false;\n  }",
     "unavailable slots still save"),
    ("S3", "engine/src/save.cpp",
     "  return usable_ && adventureId_ == adventureId && roleId_ == roleId;",
     "  return adventureId_ == adventureId && roleId_ == roleId;",
     "unavailable slots pass for open, so they aren't opened again"),
    ("S4", "engine/src/save.cpp",
     "  usable_ = false;\n  consent_ = Consent{};\n  replaceable_ = -1;",
     "  consent_ = Consent{};\n  replaceable_ = -1;",
     "an open() that finds the slots unavailable keeps the previous permission to save"),
    ("S5", "engine/src/save.cpp",
     "  usable_ = true;\n  replaceable_ = failed;",
     "  replaceable_ = failed;",
     "slots that open never allow a save (fails closed too far)"),
    # Review round 4, R1: a slot that can't be read beside a valid one holds
    # the role, unless the player chooses to play on from the valid one.
    ("O1", "engine/src/save.cpp",
     "  if (failures > 0 && !asAgreed) {",
     "  if (failures > 0 && !readableBeside) {\n    (void)asAgreed;",
     "a slot that can't be read beside a valid one is ignored: the older record loads"),
    ("O2", "engine/src/save.cpp",
     "agreed != nullptr && readableBeside && failed == agreed->slot",
     "agreed != nullptr && failed == agreed->slot",
     "consent without a readable record starts fresh over the unreadable slot"),
    ("O3", "engine/src/save.cpp",
     "  if (failures > 0 && !asAgreed) {",
     "  if (failures > 0) {\n    (void)asAgreed;",
     "the player's consent doesn't load the readable record (locked out)"),
    ("O4", "engine/src/save.cpp",
     "    if (readableBeside) {\n      consent_.slot = failed;",
     "    if (true) {\n      consent_.slot = failed;",
     "a readable record is offered when there is none"),
    ("O5", "engine/src/save.cpp",
     "    if (readableBeside) {\n      consent_.slot = failed;",
     "    if (false) {\n      consent_.slot = failed;",
     "the readable record is never offered"),
    ("O6", "engine/src/save.cpp",
     "    unreadablePath_ = path;\n    lastFailure_ = Failure::Storage;\n    result.kept = keep >= 0;",
     "    unreadablePath_ = path;\n    lastFailure_ = Failure::Storage;\n    consent_ = Consent{};\n    result.kept = keep >= 0;",
     "after a restart that isn't done, the save that can still be read is no longer offered"),
    # Review round 5, P1 and U4: the consent is bound to what the
    # confirmation named, and covers that slot whatever it reads as.
    ("K1", "engine/src/save.cpp",
     " && failed == agreed->slot && newestBytes == agreed->readable;",
     " && newestBytes == agreed->readable;",
     "the consent applies to whichever slot fails at the later open"),
    ("K2", "engine/src/save.cpp",
     " && failed == agreed->slot && newestBytes == agreed->readable;",
     " && failed == agreed->slot;",
     "the consent applies to a readable record it never named (another card)"),
    ("K3", "engine/src/save.cpp",
     "    if (slot == replaceable_) {\n      continue;\n    }",
     "",
     "the agreed slot reading again blocks every save"),
    ("K4", "engine/src/game.cpp",
     "        consent = slots.consent();",
     "        consent = SaveSlots::Consent{};",
     "the confirmation's consent isn't the one the slots would accept"),
    ("O7", "engine/src/game.cpp",
     "    if (menuReturn == ScreenId::Error && savesError && slots.hasReadableRecord()) {",
     "    if (menuReturn == ScreenId::Error && savesError) {",
     "the menu offers a readable save that isn't there"),
    ("O8", "engine/src/game.cpp",
     "      startRole(adventure.findRole(chosenRole), &consent);",
     "      startRole(adventure.findRole(chosenRole));",
     "Use the save that can still be read, confirmed, loads nothing"),
    ("O9", "engine/src/game.cpp",
     "    if (!refreshStorage() || !loadCurrentAdventure()) {\n      adventureLoaded = false;",
     "    if (!loadCurrentAdventure()) {\n      adventureLoaded = false;",
     "a recovery confirmed on the saves error reads the card without remounting it"),
    ("O13", "engine/src/game.cpp",
     "        if (readableIsStart()) {\n          confirmText += kConfirmReadableIsStart;",
     "        if (false && readableIsStart()) {\n          confirmText += kConfirmReadableIsStart;",
     "the confirmation doesn't say the save that can be read is the role's start"),
    ("O11", "engine/src/game.cpp",
     "    savesStale = false;  // just remounted\n",
     "",
     "Use the save that can still be read remounts the card twice after a failed save"),
    ("O12", "engine/src/game.cpp",
     "    if (menuReturn == ScreenId::Error && savesError && slots.hasReadableRecord()) {",
     "    if (menuReturn == ScreenId::Error && slots.hasReadableRecord()) {",
     "a content error's menu offers the readable save of an earlier saves error"),
    ("O10", "engine/src/game.cpp",
     "      if (command == Command::Confirm && confirmEntry == MenuEntry::PlayReadable) {",
     "      if (false) {",
     "confirming Use the save that can still be read leaves the role instead"),
    ("S6", "engine/src/game.cpp",
     "    if (found == SaveSlots::Found::Unavailable) {",
     "    if (false) {",
     "the game plays a role whose slots couldn't be read"),
    # Review round 4, R4: progress never moves to another adventure id.
    ("I1", "engine/src/game.cpp",
     "    if (!keep || !slots.isFor(adventure.id, info.id)) {",
     "    if (!keep) {",
     "a reload carries the progress in memory into a changed adventure id's saves"),
    ("I2", "engine/src/game.cpp",
     "    if (!keep || !slots.isFor(adventure.id, info.id)) {",
     "    if (!keep || true) {",
     "a reload drops the progress in memory although the id is the same"),
    ("I3", "engine/src/game.cpp",
     "      const bool dropped = keep && saveFailed;\n      carried.reset();\n      saveFailed = false;\n      startRole(index);",
     "      const bool dropped = false;\n      carried.reset();\n      saveFailed = false;\n      startRole(index);",
     "progress that couldn't be saved is dropped silently when the id changes"),
    ("I4", "engine/src/game.cpp",
     "      const bool dropped = keep && saveFailed;\n      carried.reset();\n      saveFailed = false;\n      startRole(index);",
     "      const bool dropped = keep.has_value();\n      carried.reset();\n      saveFailed = false;\n      startRole(index);",
     "an id change says progress was dropped although it was saved"),
    ("I5", "engine/src/game.cpp",
     "      error += ' ';\n      error += kDroppedIdChanged;",
     "      error += ' ';\n      (void)kDroppedIdChanged;",
     "an id change that ends on an error doesn't say progress was dropped"),
    ("I6", "engine/src/game.cpp",
     "    if (screen == ScreenId::Message) {\n      droppedText += ' ';",
     "    if (false) {\n      droppedText += ' ';",
     "the dropped-progress notice hides the unreadable save's notice"),
    # Review round 5, U3 and U9: what a reload drops, it drops for good,
    # and it says where play goes on only where it does.
    ("I7", "engine/src/game.cpp",
     "      carried.reset();\n      saveFailed = false;\n      startRole(index);",
     "      carried.reset();\n      startRole(index);",
     "an id change keeps the failed-save flag: a stale \"Saving failed!\""),
    ("I8", "engine/src/game.cpp",
     "      carried.reset();\n      saveFailed = false;\n      startRole(index);",
     "      saveFailed = false;\n      startRole(index);",
     "an id change keeps the dropped progress, which comes back with the old id"),
    ("I9", "engine/src/game.cpp",
     "        carried.reset();\n        saveFailed = false;\n        chosenRole.clear();",
     "        carried.reset();\n        chosenRole.clear();",
     "a role that is gone leaves a stale \"Saving failed!\" for the next role"),
    ("I10", "engine/src/game.cpp",
     "        if (dropped) {\n          showMessage(kDroppedRoleGone",
     "        if (dropped && false) {\n          showMessage(kDroppedRoleGone",
     "a role that is gone drops what couldn't be saved without a word"),
    ("I11", "engine/src/game.cpp",
     "      droppedText += startedFrom == SaveSlots::Found::Record ? kDroppedGoesOn : kDroppedStartsOver;",
     "      droppedText += kDroppedGoesOn;\n      (void)kDroppedStartsOver;",
     "the notice says play goes on from a save that isn't there"),
    # A card put back mid-game: the save after a failed one refreshes first.
    ("P1", "engine/src/game.cpp",
     "  bool savesReachable() { return !savesStale || saves.refresh(); }",
     "  bool savesReachable() { return true; }",
     "a save after a failed one doesn't refresh the card"),
    ("P2", "engine/src/game.cpp",
     "  bool savesReachable() { return !savesStale || saves.refresh(); }",
     "  bool savesReachable() { return saves.refresh() || !savesStale; }",
     "every save refreshes the card"),
    ("P3", "engine/src/game.cpp",
     "  bool savesReachable() { return !savesStale || saves.refresh(); }",
     "  bool savesReachable() { return !savesStale || (saves.refresh(), true); }",
     "a failed refresh is ignored: the save is written anyway"),
    ("P4", "engine/src/game.cpp",
     "    saveFailed = !(savesReachable() && slots.save(toPortable(*role, state)));",
     "    saveFailed = !slots.save(toPortable(*role, state));",
     "saving after a failed save doesn't refresh"),
    ("P5", "engine/src/game.cpp",
     "      if (!savesReachable()) {\n        savesStale = true;\n        notice = kResetFailed;",
     "      if (false) {\n        savesStale = true;\n        notice = kResetFailed;",
     "starting over after a failed save doesn't refresh"),
    # The deliberate way out of an unreadable-saves error.
    ("U1", "engine/src/game.cpp",
     "        } else if (command == Command::Back && (savesError || options.library)) {",
     "        } else if (command == Command::Back && options.library) {",
     "Escape on the saves error doesn't open the menu"),
    ("U2", "engine/src/game.cpp",
     "        } else if (command == Command::Back && (savesError || options.library)) {",
     "        } else if (command == Command::Back) {",
     "Escape on a content error opens the menu too"),
    ("U7", "engine/src/game.cpp",
     "    if (index >= 0 && !restarted.done && savesError) {",
     "    if (index >= 0 && !restarted.done && savesError && false) {",
     "a failed restart from the saves error doesn't say the card has a problem"),
    ("U8", "engine/src/game.cpp",
     "    if (restarted.done && savesError) {",
     "    if (false) {",
     "a successful restart doesn't start the role"),
    # Review round 5: one restart for every confirmed Restart (P3), the
    # readable newest written last (U1), cleared only after a write that
    # landed (P4), at least one fresh record (U8).
    ("R10", "engine/src/save.cpp",
     "    order[0] = 1 - keep;\n    order[1] = keep;",
     "    order[0] = keep;\n    order[1] = 1 - keep;",
     "the readable newest record is written first, so a failed restart clobbers it"),
    ("R11", "engine/src/save.cpp",
     "    if (slot == keep) {\n      break;",
     "    if (false) {\n      break;",
     "a restart whose last write fails is reported not done, though the fresh state outranks the rest"),
    ("R12", "engine/src/save.cpp",
     "    if (keep < 0 && wrote && back.ok() && !record && !isLaterSaveFormat(back.data)) {",
     "    if (keep < 0 && back.ok() && !record && !isLaterSaveFormat(back.data)) {\n      (void)wrote;",
     "a slot that reads back empty counts as cleared though its write failed (a misread)"),
    ("R13", "engine/src/save.cpp",
     "    if (keep < 0 && wrote && back.ok() && !record && !isLaterSaveFormat(back.data)) {",
     "    if (wrote && back.ok() && !record && !isLaterSaveFormat(back.data)) {",
     "beside a readable newest, the other slot reading empty is enough to overwrite the newest"),
    ("R14", "engine/src/save.cpp",
     "  const std::uint64_t base = keep >= 0 ? there[keep].sequence : 0;",
     "  const std::uint64_t base = 0;",
     "the fresh state isn't numbered above the record it must outrank"),
    ("R15", "engine/src/save.cpp",
     "  if (newest < 0) {\n    // Both cleared",
     "  if (false) {\n    // Both cleared",
     "a restart that left nothing fresh is reported done"),
    ("R16", "engine/src/save.cpp",
     "  } else if (held[1].status == ReadResult::Status::Failed && held[0].status != ReadResult::Status::Failed) {",
     "  } else if (false) {",
     "with nothing readable, the slot that can't be read isn't written first"),
    ("R17", "engine/src/save.cpp",
     "  if (keep >= 0 && there[keep].sequence > kMaxSequence - 2) {",
     "  if (false) {",
     "a crafted largest sequence can't be restarted over"),
    ("R18", "engine/src/save.cpp",
     "    result.unknown = !back.ok() || (record && now.sequence >= base);",
     "    result.unknown = false;",
     "a restart that couldn't read back a slot claims to know what it holds"),
    ("R19", "engine/src/save.cpp",
     "    result.freshLeft = newest >= 0;",
     "    result.freshLeft = false;",
     "a restart that left the fresh state in one slot doesn't say so"),
    ("R20", "engine/src/save.cpp",
     "    if (back.ok() && back.data == records[i]) {\n      newest = i;",
     "    if (back.ok() && wrote && back.data == records[i]) {\n      newest = i;",
     "a restart's write that landed but said it failed doesn't count (the screen and the next start disagree)"),
    ("R21", "engine/src/game.cpp",
     "      return r.unknown ? kRestartKeptUnknown : kept;",
     "      return r.unknown && false ? kRestartKeptUnknown : kept;",
     "a restart that couldn't read a slot back says the progress is as it was"),
    ("R22", "engine/src/game.cpp",
     "        PortableState ignored;\n        slots.open(adventure.id, info.id, ignored);  // reads only; writes nothing",
     "        PortableState ignored;",
     "a restart from the error writes another role's slots"),
    ("R24", "engine/src/save.cpp",
     "    result.freshLeft = newest >= 0;\n    return result;\n  }",
     "    result.freshLeft = newest >= 0;\n    if (i == 0) {\n      continue;\n    }\n    return result;\n  }",
     "a restart goes on to the next slot after one it couldn't clear, and names the last"),
    ("X9", "engine/src/save.cpp",
     "    if (valid[slot] && (keep < 0 || there[slot].sequence > there[keep].sequence)) {",
     "    if (valid[slot] && (keep < 0 || there[slot].sequence >= there[keep].sequence)) {",
     "a restart over a tie keeps slot 1, though open() loads slot 0: a failure clobbers what loads"),
    ("R25", "engine/src/save.cpp",
     "  newestRecord_ = std::move(records[newest]);\n  replaceable_ = -1;",
     "  newestRecord_ = std::move(records[newest]);",
     "a done restart keeps the consent to replace a slot, now the newest"),
    ("R23", "engine/src/save.cpp",
     "  usable_ = true;\n  newestSlot_ = order[newest];",
     "  newestSlot_ = order[newest];",
     "a restart that is done leaves the slots closed"),
    ("U9", "engine/src/game.cpp",
     "    if (menuReturn == ScreenId::Error) {\n      screen = ScreenId::Error;  // the error, its notice and its menu as they were",
     "    if (false) {\n      screen = ScreenId::Error;  // the error, its notice and its menu as they were",
     "the menu's Continue or Escape leaves the error for a scene that isn't loaded"),
    ("U10", "engine/src/game.cpp",
     "    if (options.roleId.empty() && menuReturn != ScreenId::Error) {",
     "    if (options.roleId.empty()) {",
     "the error's menu offers another role (dropping progress held in memory)"),
    ("U11", "engine/src/game.cpp",
     "    savesError = false;\n    errorNotice = {};",
     "    errorNotice = {};",
     "a later content error keeps the saves error's menu"),
    # Review round 4, R2: before every write the slots must still hold what
    # the game loaded or last saved.
    ("C1", "engine/src/save.cpp",
     "      lastFailure_ = Failure::Storage;\n      return false;\n    }\n    if (slot == newestSlot_) {",
     "      continue;\n    }\n    if (slot == newestSlot_) {",
     "a slot that can't be read is written over unread"),
    ("C2", "engine/src/save.cpp",
     "      lastFailure_ = Failure::Storage;\n      return false;\n    }\n    if (slot == newestSlot_) {",
     "      if (slot == newestSlot_ || newestSlot_ < 0) {\n        lastFailure_ = Failure::Storage;\n        return false;\n      }\n      continue;\n    }\n    if (slot == newestSlot_) {",
     "a slot read at open is trusted unread later (another copy may have saved there)"),
    ("C12", "engine/src/save.cpp",
     "  replaceable_ = failed;",
     "  replaceable_ = -1;\n  (void)failed;",
     "the slot the player agreed to replace can't be written while it can't be read"),
    ("C13", "engine/src/save.cpp",
     "  replaceable_ = -1;  // replaced\n",
     "",
     "once replaced, the newest slot is still written unread"),
    ("C3", "engine/src/save.cpp",
     "      if (!data.ok() || data.data != newestRecord_) {",
     "      if (!data.ok()) {",
     "the newest slot isn't compared with the record the game knows"),
    ("C4", "engine/src/save.cpp",
     "    if (record.sequence < newestSequence_ || (record.sequence == newestSequence_ && newestSlot_ == 0)) {",
     "    if (record.sequence <= newestSequence_) {",
     "a record with the newest's sequence in slot 0 counts as behind the newest in slot 1"),
    ("C15", "engine/src/save.cpp",
     "    if (record.sequence < newestSequence_ || (record.sequence == newestSequence_ && newestSlot_ == 0)) {",
     "    if (record.sequence < newestSequence_) {",
     "a record tied with the newest, behind it as open() ranks them, blocks saving"),
    ("C5", "engine/src/save.cpp",
     "    if (slot == target && isOwnWrite(data.data)) {",
     "    if ((void)target, false) {",
     "the game's own save that didn't verify blocks the next save"),
    ("C6", "engine/src/save.cpp",
     "    if (slot == target && isOwnWrite(data.data)) {",
     "    if ((void)target, true) {",
     "a newer record in the other slot is written over"),
    ("C14", "engine/src/save.cpp",
     "    if (slot == target && isOwnWrite(data.data)) {",
     "    if ((void)target, isOwnWrite(data.data)) {",
     "the game's own write is let stand where it outranks the save being made"),
    # Review round 5, P2: every write issued since the last open or verify
    # is remembered, and only writes actually issued.
    ("V1", "engine/src/save.cpp",
     "    written_[writtenCount_ % kRememberedWrites] = crc32(record);\n    ++writtenCount_;",
     "    written_[0] = crc32(record);\n    writtenCount_ = 1;",
     "only the last write is remembered as the game's own"),
    ("V2", "engine/src/save.cpp",
     "  if (!isOwnWrite(record)) {\n    written_[",
     "  if (true) {\n    written_[",
     "retries of the same record fill the ring and push out an earlier write that landed"),

    ("C16", "engine/src/save.cpp",
     "  if (!unchanged()) {\n    return false;  // lastFailure_ says why",
     "  if (!unchanged() || true) {\n    lastFailure_ = Failure::Changed;\n    return false;  // lastFailure_ says why",
     "save never writes: every save refused as a change"),
    ("C17", "engine/src/save.cpp",
     "    if (data.status == ReadResult::Status::Failed) {\n      // Only the slot",
     "    if (data.status == ReadResult::Status::Failed || data.status == ReadResult::Status::TooLarge) {\n      // Only the slot",
     # Since 2026-12-13 an oversized file blocks saving (it is kept); the
     # mutant now reports it as the card's failure, not as a change.
     "an oversized file in a slot is blamed on the card, not reported as a change"),
    # Files a newer version may have written are kept (ADR-0004, amendment
    # of 2026-12-13).
    ("F1", "engine/src/save.cpp",
     "  if (kept > 0) {\n    newestSlot_ = -1;",
     # Never true (two slots at most); `false` would leave `kept` unread, which -Werror refuses.
     "  if (kept > 2) {\n    newestSlot_ = -1;",
     "a newer version's file is ignored at open: the older record beside it loads"),
    ("F2", "engine/src/save.cpp",
     "    } else if (data.status == ReadResult::Status::TooLarge) {\n      // This engine never writes",
     "    } else if (false) {\n      // This engine never writes",
     "an oversized file holds nothing to keep again"),
    ("F3", "engine/src/save.cpp",
     "    } else if (data.ok() && isLaterSaveFormat(data.data)) {\n      ++kept;",
     "    } else if (false) {\n      ++kept;",
     "a later format's record holds nothing to keep again"),
    ("F4", "engine/src/save.cpp",
     "  if (version.empty() || version[0] == '0' || version == \"1\") {",
     "  if (version.empty() || version == \"1\") {",
     "a version with a leading zero counts as a later format"),
    ("F5", "engine/src/save.cpp",
     "    return false;  // torn within its first line: no version's record",
     "    return true;  // torn within its first line: no version's record",
     "a file torn within its first line is kept, locking the role after a torn write"),
    ("F6", "engine/src/save.cpp",
     "    if (c < '0' || c > '9') {\n      return false;\n    }\n  }\n  return true;",
     "    if (c < '0') {\n      return false;\n    }\n  }\n  return true;",
     "any first line after the start counts as a later format"),
    ("F7", "engine/src/save.cpp",
     "    if (data.status == ReadResult::Status::TooLarge || (data.ok() && isLaterSaveFormat(data.data))) {\n      lastFailure_ = Failure::Changed;",
     "    if (false) {\n      lastFailure_ = Failure::Changed;",
     "a newer version's file written since the slots opened is saved over"),
    ("F8", "engine/src/save.cpp",
     "    if (data.status == ReadResult::Status::TooLarge || (data.ok() && isLaterSaveFormat(data.data))) {\n      lastFailure_ = Failure::Changed;",
     "    if (data.status == ReadResult::Status::TooLarge) {\n      lastFailure_ = Failure::Changed;",
     "at save time only oversized files are kept, not a later format's records"),
    ("F9", "engine/src/save.cpp",
     "        (unreadablePath_.empty() || (problem_ == Problem::ReadFailed && here != Problem::ReadFailed))) {",
     "        (unreadablePath_.empty())) {",
     "a kept file isn't named before a failed read, so the restart doesn't warn of it"),
    ("F9b", "engine/src/save.cpp",
     "        (unreadablePath_.empty() || (problem_ == Problem::ReadFailed && here != Problem::ReadFailed))) {",
     "        (true)) {",
     "the error names the last slot's problem, not the first"),
    ("F10", "engine/src/save.cpp",
     "  // fresh open finds (Game checks it again before restarting from an error).\n  problem_ = Problem::None;",
     "  // fresh open finds (Game checks it again before restarting from an error).",
     "a restart keeps reporting the problem it may have replaced"),
    ("F13", "engine/src/save.cpp",
     "    if (keep < 0 && wrote && back.ok() && !record && !isLaterSaveFormat(back.data)) {",
     "    if (keep < 0 && wrote && back.ok() && !record) {",
     "a newer version's file still there after a write that didn't land counts as cleared"),
    ("F16", "engine/src/save.cpp",
     "  unreadablePath_.clear();\n  problem_ = Problem::None;\n  newestRecord_.clear();",
     "  unreadablePath_.clear();\n  newestRecord_.clear();",
     "open() keeps the previous open's problem"),
    ("F11", "engine/src/game.cpp",
     "    switch (slots.problem()) {\n      case SaveSlots::Problem::LaterFormat:",
     "    switch (slots.problem() == SaveSlots::Problem::LaterFormat ? SaveSlots::Problem::TooLarge : slots.problem()) {\n      case SaveSlots::Problem::LaterFormat:",
     "a later format's save is reported as too large"),
    ("F12", "engine/src/game.cpp",
     "            (slots.problem() == SaveSlots::Problem::LaterFormat || slots.problem() == SaveSlots::Problem::TooLarge);",
     "            slots.problem() == SaveSlots::Problem::TooLarge;",
     "the restart's confirmation doesn't say it replaces a newer version's save"),
    ("F14", "engine/src/game.cpp",
     "            (slots.problem() == SaveSlots::Problem::LaterFormat || slots.problem() == SaveSlots::Problem::TooLarge);",
     "            slots.problem() == SaveSlots::Problem::LaterFormat;",
     "the restart's confirmation doesn't say it replaces an oversized file"),
    ("F14b", "engine/src/game.cpp",
     "            (slots.problem() == SaveSlots::Problem::LaterFormat || slots.problem() == SaveSlots::Problem::TooLarge);",
     "            slots.problem() != SaveSlots::Problem::None;",
     "the restart's confirmation warns of a newer version's save after a plain read failure"),
    ("F15", "engine/src/game.cpp",
     "      if (warnedOfKept != nullptr && !*warnedOfKept &&",
     "      if (warnedOfKept != nullptr && *warnedOfKept &&",
     "a restart confirmed without the warning writes over a kept file found after the remount"),
    ("F17", "engine/src/game.cpp",
     "      if (warnedOfKept != nullptr && !*warnedOfKept &&",
     "      if ((warnedOfKept == nullptr || !*warnedOfKept) &&",
     "the platform's own reset (Game::resetProgress) refuses a kept file: its documented consent is lost"),
    ("F18", "engine/src/game.cpp",
     "      if (warnedOfKept != nullptr || !slots.isFor(adventure.id, info.id)) {",
     "      if (!slots.isFor(adventure.id, info.id)) {",
     "a Restart from the error after a failed one acts on what an earlier open read, not the card now"),
    ("F19", "engine/src/game.cpp",
     "          (slots.problem() == SaveSlots::Problem::LaterFormat || slots.problem() == SaveSlots::Problem::TooLarge)) {",
     "          slots.problem() == SaveSlots::Problem::LaterFormat) {",
     "an oversized file a remount revealed is replaced without the warning"),
    ("C7", "engine/src/save.cpp",
     "  if (!unchanged()) {",
     "  if ((unchanged(), false)) {",
     "a save writes whatever the slots hold now"),
    ("C8", "engine/src/save.cpp",
     "    newestRecord_ = std::move(newestBytes);\n",
     "",
     "open() doesn't remember the record it loaded"),
    ("C9", "engine/src/save.cpp",
     "  newestRecord_ = std::move(record);\n",
     "",
     "a verified save isn't remembered as the newest record"),
    ("C10", "engine/src/save.cpp",
     "  newestRecord_ = std::move(records[newest]);\n",
     "",
     "a restart that is done isn't remembered as the newest record"),
    ("C11", "engine/src/game.cpp",
     "      case SaveSlots::Failure::Changed:\n        return kUnsavedChanged;",
     "      case SaveSlots::Failure::Changed:\n        return kUnsavedChanged.empty() ? kUnsavedChanged : kUnsavedStorage;",
     "changed saves are blamed on the card"),
    # The adventure library (issue #2): discovery, selection and keeping
    # saves apart.
    ("L1", "engine/src/library.cpp",
     "  std::sort(listed.names.begin(), listed.names.end());\n",
     "",
     "the library keeps the medium's order"),
    ("L2", "engine/src/library.cpp",
     "[](const std::string& name) { return name.empty() || name[0] == '.'; }",
     "[](const std::string& name) { return name.empty(); }",
     "hidden directories are listed"),
    ("L3", "engine/src/library.cpp",
     "    if (e.playable() && other != nullptr) {",
     "    if (e.playable() && other != nullptr && other < &e) {",
     "the first of the duplicates stays playable"),
    ("L4", "engine/src/library.cpp",
     "    if (e.playable() && other != nullptr) {",
     "    if (e.playable() && other != nullptr && false) {",
     "duplicate ids aren't marked"),
    ("L5", "engine/src/library.cpp",
     "    if (e.dir != dir && !e.id.empty() && e.id == id) {",
     "    if ((dir.empty() || true) && !e.id.empty() && e.id == id) {",
     "an adventure counts as a duplicate of itself"),
    ("L6", "engine/src/library.cpp",
     "    if (e.dir != dir && !e.id.empty() && e.id == id) {",
     "    if (e.dir != dir && e.id == id) {",
     "unloadable entries (no id) count as duplicates of each other"),
    ("G1", "engine/src/game.cpp",
     "      if (const LibraryEntry* other = library.otherWithId(adventure.id, adventureDir)) {",
     "      if (const LibraryEntry* other = (library.otherWithId(adventure.id, adventureDir), nullptr)) {",
     "a duplicated id loads and plays (shared saves)"),
    ("G2", "engine/src/game.cpp",
     "    if (options.library) {\n      // A fresh scan, not the list on screen",
     "    if (!options.library) {\n      // A fresh scan, not the list on screen",
     "the duplicate check runs outside the library only"),
    ("G3", "engine/src/game.cpp",
     "    adventureDir = library.entries[static_cast<std::size_t>(index)].dir;",
     "    adventureDir = library.entries[0].dir;\n    (void)index;",
     "choosing any entry opens the first"),
    ("G4", "engine/src/game.cpp",
     "    if (saveFailed && roleLoaded) {\n      persist();",
     "    if (false) {\n      persist();",
     "leaving after a failed save doesn't try to save again"),
    ("G5", "engine/src/game.cpp",
     "    if (!progressSaved()) {\n      confirming = true;",
     "    if ((progressSaved(), false)) {\n      confirming = true;",
     "leaving drops unsaved progress without asking"),
    ("G6", "engine/src/game.cpp",
     "      const int index = library.find(select);",
     "      const int index = -1;\n      (void)select;",
     "back in the library, the adventure just left isn't selected"),
    ("G7", "engine/src/game.cpp",
     "        if (command == Command::Back && options.library) {\n          returnToLibrary();",
     "        if (false) {\n          returnToLibrary();",
     "Escape on the role selection doesn't go back to the library"),
    ("G8", "engine/src/game.cpp",
     "        } else if (command == Command::Back && (savesError || options.library)) {",
     "        } else if (command == Command::Back && savesError) {",
     "a content error in the library is a dead end"),
    ("G9", "engine/src/game.cpp",
     "    if (menuReturn != ScreenId::Error || savesError) {",
     "    if (true) {",
     "a content error's menu offers Restart"),
    ("G10", "engine/src/game.cpp",
     "    if (options.library) {\n      menu[menuCount++] = MenuEntry::ChooseAdventure;",
     "    if (false) {\n      menu[menuCount++] = MenuEntry::ChooseAdventure;",
     "the menu has no Choose another adventure"),
    ("G11", "engine/src/game.cpp",
     "    if (options.library && adventureDir.empty()) {\n      // No adventure chosen: list them again.",
     "    if (false) {\n      // No adventure chosen: list them again.",
     "a retry on the library's error doesn't list again"),
    ("G12", "engine/src/game.cpp",
     "    if (options.library && adventureDir.empty()) {\n      showLibrary({});",
     "    if (false) {\n      showLibrary({});",
     "the library mode starts without the library"),
    ("G13", "engine/src/save.cpp",
     "  std::string p(adventureId);\n  p += \"/slot\";",
     "  std::string p(\"all\");\n  (void)adventureId;\n  p += \"/slot\";",
     "every adventure's saves in one place"),
    ("G14", "engine/src/save.cpp",
     "  p.append(roleId);\n  p += \".sav\";",
     "  p.append(\"role\");\n  (void)roleId;\n  p += \".sav\";",
     "every role's saves in one file"),
    # Review round 3: leaving a prompt without Escape (P5), the error menu's
    # wording (P10), a failed save shown at once (P11).
    ("E1", "engine/src/game.cpp",
     "    return command == Command::Back || (screen == ScreenId::Prompt && command == Command::Confirm && inputLength == 0);",
     "    return command == Command::Back;",
     "Enter on an empty answer doesn't leave the prompt"),
    ("E2", "engine/src/game.cpp",
     "    return command == Command::Back || (screen == ScreenId::Prompt && command == Command::Confirm && inputLength == 0);",
     "    return command == Command::Back || (screen == ScreenId::Prompt && command == Command::Confirm);",
     "Enter leaves the prompt even with an answer typed"),
    ("E3", "engine/src/game.cpp",
     "    return command == Command::Back || (screen == ScreenId::Prompt && command == Command::Confirm && inputLength == 0);",
     "    return command == Command::Back || (command == Command::Confirm && inputLength == 0);",
     "Enter counts as going back on every screen"),
    ("E4", "engine/src/game.cpp",
     "    const bool backKey = !revealing && goesBack(commandFor(mode, event, number));",
     "    const bool backKey = !revealing && commandFor(mode, event, number) == Command::Back;",
     "leaving a prompt with Enter cues Select, not Back"),
    ("B1", "engine/src/game.cpp",
     "? (menuReturn == ScreenId::Error ? kMenuBack : kMenuContinue)",
     "? (false ? kMenuBack : kMenuContinue)",
     "the error's menu says Continue"),
    ("B2", "engine/src/game.cpp",
     "               : menuReturn == ScreenId::Error                ? hints::kConfirmFromError",
     "               : false                                        ? hints::kConfirmFromError",
     "the error's restart confirmation says keep playing"),
    ("W1", "engine/src/game.cpp",
     " ||\n                       screen == ScreenId::Message)) {",
     ")) {",
     "a failed save isn't shown on the action's message"),
    ("W2", "engine/src/game.cpp",
     "    if (saveFailed && (screen == ScreenId::Scene ||",
     "    if (!revealing && saveFailed && (screen == ScreenId::Scene ||",
     "a failed save waits until the reveal ends"),
    # Review round 3, persistence (T4, T5; T1's mutants were replaced by
    # U4-U17 in round 4) and the library (L1-L9),
    # with the reviewers' surviving mutants X1-X3.
    ("T4", "engine/src/game.cpp",
     "        savesStale = true;  // a write failed: refresh before the next one\n",
     "",
     "a restart refused for a missing card doesn't refresh before the next save"),
    ("T5", "engine/src/game.cpp",
     "    if (adventureLoaded && adventure.findRole(chosenRole) >= 0 && !stillTheSameAdventure()) {",
     "    if (false) {",
     "a restart from the error reads and writes a stale card, unchecked"),
    ("T6", "engine/src/game.cpp",
     "    if (savesStale) {\n      saves.refresh();\n    }",
     "",
     "after a failed write, a role's slots are read without remounting"),
    ("X1", "engine/src/game.cpp",
     "    carried.reset();\n    saveFailed = false;\n    if (entry == MenuEntry::ChooseAdventure) {",
     "    saveFailed = false;\n    if (entry == MenuEntry::ChooseAdventure) {",
     "progress the player left without saving is still held, and comes back"),
    ("X2", "engine/src/game.cpp",
     "    adventureLoaded = false;\n    chosenRole = options.roleId;\n    showLibrary(left);",
     "    chosenRole = options.roleId;\n    showLibrary(left);",
     "a reset on the library screen reaches the adventure just left"),
    ("X3", "engine/src/game.cpp",
     "      // No adventure chosen: list them again.\n      if (refreshStorage()) {",
     "      // No adventure chosen: list them again.\n      if (true) {",
     "the library lists a stale card again without remounting it"),
    ("X4", "engine/src/game.cpp",
     "    } else if (saveFailed && carried) {",
     "    } else if (false) {",
     "leaving from the error screen doesn't save the progress held in memory"),
    ("X5", "engine/src/game.cpp",
     "      } else if (command == Command::Confirm && confirmEntry != MenuEntry::Restart) {",
     "      } else if (false) {",
     "Leave anyway doesn't leave"),
    ("X6", "engine/src/game.cpp",
     "      case SaveSlots::Failure::TooLarge:\n        return kUnsavedTooLarge;",
     "      case SaveSlots::Failure::TooLarge:\n        return kUnsavedTooLarge.empty() ? kUnsavedTooLarge : kUnsavedStorage;",
     "content too large to save is blamed on the card"),
    ("L12", "engine/src/loader.cpp",
     "      out.id = raw;\n",
     "      (void)raw;\n",
     "a twin that fails validation frees its id"),
    ("L7", "engine/src/library.cpp",
     "  ListResult listed = content.listDirectories(\"\", kMaxLibraryEntries + kHiddenHeadroom);",
     "  ListResult listed = content.listDirectories(\"\", kMaxLibraryEntries);",
     "hidden directories count toward the 16"),
    ("L8", "engine/src/game.cpp",
     "      library = scanLibrary(content);\n      if (library.status != Library::Status::Ok) {",
     "      if (library.status != Library::Status::Ok) {",
     "the duplicate check uses the list on screen, not a fresh scan"),
    ("L9", "engine/src/game.cpp",
     "      if (library.status != Library::Status::Ok) {\n        error = libraryProblem();\n        return false;\n      }\n      if (const",
     "      if (const",
     "an adventure plays when the card couldn't be scanned"),
    ("L10", "engine/src/loader.cpp",
     "  if (id.size() > kMaxSaveIdChars) {",
     "  if (false) {",
     "an id too long for a save loads"),
    ("L11", "engine/src/loader.cpp",
     "    if (isIdentifier(raw) && raw.size() <= kMaxSaveIdChars) {",
     "    if (isIdentifier(raw)) {",
     "an id too long to play still reserves itself"),
    ("N1", "engine/src/game.cpp",
     "int numberColumns(std::size_t count) { return count >= 10 ? kWideNumberColumns : kNumberColumns; }",
     "int numberColumns(std::size_t count) { return (void)count, kNumberColumns; }",
     "two-digit numbers run into their entry"),
    ("N2", "engine/src/game.cpp",
     "        color = line.style == Style::Dim ? palette::kSelectedDim : palette::kSelectedText;",
     "        color = palette::kSelectedText;",
     "a selected unplayable entry looks playable"),
    ("M18", "engine/src/save.cpp",
     "  if (!lines.field(\"seq\", v) || !parseSequence(v, record.sequence)) {\n    return false;\n  }",
     "  if (!lines.field(\"seq\", v)) {\n    return false;\n  }\n  if (!parseSequence(v, record.sequence)) {\n    record.sequence = 0;\n  }",
     "an unparsable sequence counts as 0"),
    # Closeout review N1: recovery confirmations and title choices recheck
    # the adventure's identity before touching its saves.
    ("Z1", "engine/src/game.cpp",
     "    if (adventure.id != id || adventure.findRole(chosenRole) < 0) {",
     "    if (adventure.findRole(chosenRole) < 0) {",
     "a recovery confirmed after the id changed uses the old id's saves"),
    ("Z2", "engine/src/game.cpp",
     "    if (adventure.id != id || adventure.findRole(chosenRole) < 0) {",
     "    if (adventure.id != id) {",
     "a recovery confirmed after its role left goes ahead"),
    ("Z3", "engine/src/game.cpp",
     "    if (!refreshStorage() || !loadCurrentAdventure()) {\n      adventureLoaded = false;\n      showError();\n      return false;",
     "    if (!refreshStorage()) {\n      adventureLoaded = false;\n      showError();\n      return false;",
     "a recovery confirmation never loads the adventure again"),
    ("Z4", "engine/src/game.cpp",
     "    if (stillTheSameAdventure()) {\n      startRole(adventure.findRole(chosenRole), &consent);",
     "    if (saves.refresh()) {\n      startRole(adventure.findRole(chosenRole), &consent);",
     "Use the save that can still be read skips the identity check"),
    ("Z5", "engine/src/game.cpp",
     "    if (adventureLoaded && adventure.findRole(chosenRole) >= 0 && !stillTheSameAdventure()) {",
     "    if (adventureLoaded && adventure.findRole(chosenRole) >= 0 && !saves.refresh()) {",
     "a Restart from the saves error skips the identity check"),
    ("Z6", "engine/src/game.cpp",
     "    const std::string roleId = adventure.roles[static_cast<std::size_t>(pick)].id;\n    if (!loadCurrentAdventure()) {",
     "    const std::string roleId = adventure.roles[static_cast<std::size_t>(pick)].id;\n    if (false) {",
     "a role chosen on the title uses the adventure as first loaded"),
    ("Z7", "engine/src/game.cpp",
     "    const int index = adventure.findRole(roleId);\n    if (index < 0) {\n      showTitle();",
     "    const int index = adventure.findRole(roleId) < 0 ? 0 : adventure.findRole(roleId);\n    if (index < 0) {\n      showTitle();",
     "a role chosen on the title after it left starts anyway"),
    # Closeout review N2: a restart that wasn't done reports saving as failed
    # unless the newest save is untouched and nothing can load in its place.
    ("Z8", "engine/src/game.cpp",
     "        if (!restarted.kept || restarted.unknown) {",
     "        if (restarted.unknown) {",
     "a restart that left nothing readable to keep says nothing"),
    ("Z9", "engine/src/game.cpp",
     "        if (!restarted.kept || restarted.unknown) {",
     "        if (!restarted.kept) {",
     "a restart that left a file unknown says nothing"),
    ("Z10", "engine/src/game.cpp",
     "        if (!restarted.kept || restarted.unknown) {",
     "        if (true) {",
     "a restart refused with the progress as it was still says saving failed"),
    # Closeout review P-A: kept means the record this game last saved or loaded.
    ("Z11", "engine/src/save.cpp",
     "  result.keptLatest = keep >= 0 && held[keep].data == newestRecord_;",
     "  result.keptLatest = keep >= 0;",
     "an older record kept after a failed read counts as the progress played"),
    ("Z12", "engine/src/game.cpp",
     "        restarted.unknown = restarted.unknown || (restarted.kept && !restarted.keptLatest);\n",
     "",
     "a restart that kept an older record says the progress is as it was"),
    # The content seam (role_source.hpp): acquire before commit, the
    # progress kept on a failed read, the message's source held, the
    # restart releasing it first (engine/tests/test_content_seam.cpp).
    ("CS1", "engine/src/game.cpp",
     "    SceneLease destination;\n    if (moves && !holdScene(static_cast<std::uint16_t>(target), destination)) {\n"
     "      return;  // nothing applied, nothing saved; the error screen says why\n    }\n"
     "    const std::string_view title = scene().title();\n    const std::string_view text = action.text();\n"
     "    if (applyAction(action, state)) {\n      persist();\n    }",
     "    SceneLease destination;\n    const std::string_view title = scene().title();\n"
     "    const std::string_view text = action.text();\n"
     "    if (applyAction(action, state)) {\n      persist();\n    }\n"
     "    if (moves && !holdScene(static_cast<std::uint16_t>(target), destination)) {\n"
     "      return;\n    }",
     "a move is applied and saved before its destination is acquired"),
    ("CS2", "engine/src/game.cpp",
     "    if (roleLoaded) {\n      carried = toPortable(*role, state);\n    }\n    roleLoaded = false;\n    dropRole();",
     "    roleLoaded = false;\n    dropRole();",
     "a failed acquire in play drops the progress held only in memory"),
    ("CS3", "engine/src/game.cpp",
     "    if (!holdScene(next.scene, first)) {\n      carried = keep;  // nothing changed: the next attempt starts from it again",
     "    if (!holdScene(next.scene, first)) {\n      (void)keep;",
     "a reload whose scene can't be read forgets the progress kept for it"),
    ("CS4", "engine/src/game.cpp",
     "      // before anything draws.\n      messageSource.reset();\n      // Acquire before commit: the start scene",
     "      // before anything draws.\n      // Acquire before commit: the start scene",
     "a restart keeps the message's source held, so two slots no longer suffice"),
    ("CS5", "engine/src/game.cpp",
     "    // message may go now, not before.\n    messageSource.reset();\n  }",
     "    // message may go now, not before.\n  }",
     "a closed message keeps its source held"),
    ("CS6", "engine/src/game.cpp",
     "      messageSource = std::move(current);\n      current = std::move(destination);",
     "      current = std::move(destination);",
     "the message's source is let go while the message still shows it"),
    ("CS7", "engine/src/game.cpp",
     "      SceneLease startScene;\n      if (!holdScene(fresh.scene, startScene)) {\n"
     "        return false;  // nothing written; the error screen says why\n      }\n      if (!savesReachable()) {",
     "      SceneLease startScene;\n      if (!savesReachable()) {",
     "a restart writes the slots without acquiring the start scene"),
    ("CS8", "engine/src/game.cpp",
     "    SceneLease first;\n    if (!holdScene(next.scene, first)) {\n      return;\n    }",
     "    SceneLease first;\n    holdScene(next.scene, first);",
     "a role whose scene can't be read is played anyway"),
    ("CS9", "engine/src/role_source.cpp",
     "  if (scene >= sceneCount()) {",
     "  if (scene > sceneCount()) {",
     "an acquire's index one past the end is trusted"),
    ("CS10", "engine/src/role_source.cpp",
     "  ref_ = SceneRef();\n  scene_ = 0;\n}\n\nRoleSource::~RoleSource() {",
     "}\n\nRoleSource::~RoleSource() {",
     "a reset lease keeps its scene and view"),
    ("CS11", "engine/src/game.cpp",
     "    // `keep` holds the progress by name.\n    dropRole();\n    adventureLoaded = false;",
     "    // `keep` holds the progress by name.\n    adventureLoaded = false;",
     "a reload reads adventure.toml while the old content is still resident"),
    # Compiled role packages: the device's reader (package.cpp), the
    # identity check when a role opens (game.cpp), the host compiler's
    # refusals (package_writer.cpp), the compile-on-read storage and the
    # TOML-against-package comparison (engine/tests/test_packages.cpp).
    ("D1", "engine/src/package.cpp",
     "  if (crcOf(p, 60) != rd32(p + 60) || rd16(p + 14) != kHeaderBytes) {",
     "  if (rd16(p + 14) != kHeaderBytes) {",
     "the header's CRC isn't checked"),
    ("D2", "engine/src/package.cpp",
     "  if (h.minReader > kReaderVersion) {",
     "  if (false) {",
     "a package for a newer reader is read"),
    ("D3", "engine/src/package.cpp",
     "  if (h.containerVersion < kContainerVersion) {",
     "  if (false) {",
     "a package of an older container is read"),
    ("D4", "engine/src/package.cpp",
     "  if (h.fileBytes > limits.maxFileBytes || h.sceneCount > limits.maxScenes) {",
     "  if (h.sceneCount > limits.maxScenes) {",
     "the reader's size limit isn't checked"),
    ("D5", "engine/src/package.cpp",
     "  if (h.fileBytes != size) {",
     "  if (h.fileBytes > size) {",
     "bytes after the stated end are accepted"),
    ("D6", "engine/src/package.cpp",
     "  if (size_ < kGlobalHead || crcOf(bytes_, size_) != header_.globalCrc) {",
     "  if (size_ < kGlobalHead) {",
     "the global section's CRC isn't checked"),
    ("D7", "engine/src/package.cpp",
     "    if (crcOf(data() + c.offset, c.bytes) != c.crc) {",
     "    if (false) {",
     "a scene's CRC isn't checked"),
    ("D8", "engine/src/package.cpp",
     "  if (std::memcmp(p + 12, global.header().digest, 8) != 0) {",
     "  if (false) {",
     "a scene of another compile is read as this package's"),
    ("D9", "engine/src/package.cpp",
     "  if (l.records != 0) {",
     "  if (false) {",
     "a record type this engine doesn't know is ignored"),
    ("D10", "engine/src/package.cpp",
     "  if (largest != header_.maxChunk) {",
     "  if (largest > header_.maxChunk) {",
     "a largest-chunk claim larger than any chunk is accepted"),
    ("D11", "engine/src/package.cpp",
     "    return static_cast<std::uint32_t>(rd16(p + at)) + rd16(p + at + 2) <= limit && used <= limit;",
     "    return static_cast<std::uint32_t>(rd16(p + at)) + rd16(p + at + 2) <= limit;",
     "actions may share one span of a table"),
    ("D12", "engine/src/package.cpp",
     "        if (rd16(p + l.effectAt + 2 * (static_cast<std::size_t>(rd16(p + s)) + k)) >= limit) {",
     "        if (rd16(p + l.effectAt + 2 * (static_cast<std::size_t>(rd16(p + s)) + k)) > limit) {",
     "a flag or item an action changes may be one past the last"),
    ("D13", "engine/src/package.cpp",
     "    if ((target != kNoIndex16 && target >= counts.scenes) || (flags & ~1u) != 0 || maxLength < 1 ||",
     "    if ((target != kNoIndex16 && target > counts.scenes) || (flags & ~1u) != 0 || maxLength < 1 ||",
     "a move may go to the scene one past the last"),
    ("D14", "engine/src/package.cpp",
     "    if (r[0] > 1 || r[1] > 1 || rd16(r + 2) >= limit) {",
     "    if (r[0] > 1 || r[1] > 1 || rd16(r + 2) > limit) {",
     "a condition may name the flag or item one past the last"),
    ("D15", "engine/src/package.cpp",
     "    if (shown > kMaxSceneTextBytes) {",
     "    (void)shown;\n    if (false) {",
     "a scene's text isn't bounded"),
    ("D16", "engine/src/package.cpp",
     "  // A refused package keeps no memory.\n  bytes_.clear();\n  bytes_.shrink_to_fit();",
     "  // A refused package keeps no memory.",
     "a refused package stays in memory"),
    ("D17", "engine/src/game.cpp",
     "      if (g.adventureId() == adventure.id && g.roleId() == info.id && g.sceneId(g.counts().start) == info.start) {",
     "      if (g.adventureId() == adventure.id && g.roleId() == info.id) {",
     "a package that starts the role elsewhere is played"),
    ("D18", "engine/src/game.cpp",
     "      if (g.adventureId() == adventure.id && g.roleId() == info.id && g.sceneId(g.counts().start) == info.start) {",
     "      if (g.roleId() == info.id && g.sceneId(g.counts().start) == info.start) {",
     "another adventure's package for a role of the same id is played"),
    ("D19", "platform/host/package_writer.cpp",
     "  if (package.size() > limits.maxFileBytes) {",
     "  if (false) {",
     "the compiler doesn't name the package limit"),
    ("D20", "platform/host/package_writer.cpp",
     "  if (record > detail::kMaxSaveRecordBytes) {",
     "  if (false) {",
     "the compiler accepts a role whose save may not fit"),
    ("D21", "platform/host/package_writer.cpp",
     "      for (std::uint16_t i : a.give) {\n        items.insert(role.items[i].id);\n      }",
     "      (void)a.give;",
     "the worst-case save leaves out the items given"),
    ("D22", "platform/host/compiling_storage.cpp",
     "    if (it != cache_.end()) {\n      cache_.erase(it);\n    }\n    return Made::Failed;",
     "    if (it != cache_.end()) {\n      cache_.erase(it);\n    }\n    return Made::NoSource;",
     "a TOML that doesn't compile falls back to an older package"),
    ("D23", "platform/host/compiling_storage.cpp",
     "  if (it != cache_.end() && it->second.sources == sources) {",
     "  if (it != cache_.end()) {",
     "an edited TOML plays its stale package"),
    ("D24", "platform/host/source_comparison.cpp",
     "  if (a.screenText() != b.screenText()) {",
     "  if (false) {",
     "the comparison doesn't compare the screens"),
    # Review fixes: ids that share pool bytes, the names a save copies,
    # chunks that overlap, name counts and duplicates (test_packages.cpp).
    ("D25", "engine/src/package.cpp",
     "    if (idBytes > kMaxCompiledRoleFileBytes) {",
     "    if (idBytes >= kMaxCompiledRoleFileBytes) {",
     "ids at exactly their budget are refused"),
    ("D26", "engine/src/package.cpp",
     "    if (idBytes > kMaxCompiledRoleFileBytes) {",
     "    if (idBytes > 2 * kMaxCompiledRoleFileBytes) {",
     "ids that share bytes may add up to twice a role's TOML"),
    ("D27", "engine/src/package.cpp",
     "    if (c.offset != next || ",
     "    if (c.offset < static_cast<std::uint64_t>(header_.globalOffset) + header_.globalBytes || ",
     "scenes may overlap (any offset after the global section)"),
    ("D28", "engine/src/package.cpp",
     "  if (next != header_.fileBytes) {",
     "  if (false) {",
     "bytes after the last scene are accepted"),
    ("D29", "engine/src/package.cpp",
     "  if (record + longestScene > kMaxSaveRecordBytes) {",
     "  if (record + longestScene >= kMaxSaveRecordBytes) {",
     "names that exactly fill a save are refused"),
    ("D30", "engine/src/package.cpp",
     "  if (record + longestScene > kMaxSaveRecordBytes) {",
     "  if (record > kMaxSaveRecordBytes) {",
     "the save bound leaves out the scene id"),
    ("D31", "engine/src/package.cpp",
     "  if (record + longestScene > kMaxSaveRecordBytes) {",
     "  (void)record;\n  (void)longestScene;\n  if (false) {",
     "the names a save copies aren't bounded"),
    ("D32", "engine/src/package.cpp",
     "counts_.items > kMaxNames || counts_.flags > kMaxNames) {",
     "counts_.items > kMaxNames || counts_.flags > kMaxIndexed) {",
     "a package may name more flags than a role has values"),
    ("D33", "engine/src/package.cpp",
     "    if (name(order[i - 1]) == name(order[i])) {",
     "    if (false) {",
     "two scenes, items or flags may share a name"),

]

# Mutants shown to be equivalent (no input can tell them apart), with why.
# M12 looked equivalent once (a record without its final newline also fails
# the CRC line's length check) but isn't: a final newline replaced by another
# byte leaves a well-formed CRC line, and the single-byte-change test
# catches it.
EQUIVALENT: dict[str, str] = {
    "L6": "Only a playable entry is marked as a duplicate, and a playable entry "
          "always has an id; the Game asks only about a loaded adventure's id. "
          "An empty id therefore never meets otherWithId with an empty id whose "
          "answer matters; the guard is defence in depth.",
    "M10b": "decodeSaveRecord leaves `check` untouched when it fails, so its "
            "sequence stays 0, and the sequence comparison rejects it: the "
            "encoder never writes sequence 0.",
    "K1": "The bytes check implies the slot check unless both slots hold "
          "byte-identical records (two restarts that failed part-way can each "
          "leave the same fresh record, numbered 1; or a crafted card). Then "
          "the slot replaced holds the very record played on from, so nothing "
          "is lost. The slot check is defence in depth.",
}


def run(cmd: list[str], cwd: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)


# make compares modification times, which can leak one mutant into the next
# build (seen on macOS with GNU Make 3.81, /usr/bin/ar and ranlib): a restored
# source can look no newer than the object compiled from its mutant, and a
# rebuilt object no newer than the static library archived a moment before.
# The two helpers below are the defence; other harnesses (the cue and clue
# checks) should use them rather than copy them.


class FreshWriter:
    """Writes a source with a modification time newer than anything built so
    far. A fixed step from a fixed start isn't enough: once the builds have
    taken longer than the head start, real time overtakes the stamps and a
    restored source looks older than its mutant's object. So each stamp is
    the later of the last stamp and now, plus two seconds (make 3.81 compares
    whole seconds)."""

    def __init__(self) -> None:
        self.last = time.time()

    def write(self, path: Path, text: str) -> None:
        path.write_text(text)
        self.last = max(self.last, time.time()) + 2
        os.utime(path, (self.last, self.last))


def discard_objects(build: Path, rel: str) -> None:
    """Deletes what was compiled from the source `rel`, so the next build
    compiles it again whatever the clocks say: its own object files (CMake
    names them <file>.o, in every target) for a .cpp, or every object of the
    engine and its tests for a header, whose dependents aren't known here."""
    name = Path(rel).name
    pattern = name + ".o" if name.endswith(".cpp") else "*.o"
    for obj in build.rglob(pattern):
        obj.unlink()


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    ids = [m[0] for m in MUTANTS]
    if len(ids) != len(set(ids)):
        print(f"error: duplicate mutant ids: {sorted({i for i in ids if ids.count(i) > 1})}", file=sys.stderr)
        return 2
    scratch = Path(sys.argv[1]).resolve()
    src = scratch / "src"
    build = scratch / "build"
    if src.exists():
        print(f"error: {src} exists; use an empty scratch directory", file=sys.stderr)
        return 2
    src.mkdir(parents=True)
    archive = subprocess.run(["git", "-C", str(REPO), "archive", "HEAD"], capture_output=True, check=True).stdout
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        tar.extractall(src, filter="data")
    head = run(["git", "-C", str(REPO), "rev-parse", "--short", "HEAD"], REPO).stdout.strip()

    configure = run(["cmake", "-S", str(src), "-B", str(build), "-DTANDEM_BUILD_SIMULATOR=OFF"], scratch)
    if configure.returncode != 0:
        print(configure.stdout + configure.stderr, file=sys.stderr)
        return 2
    tests = build / "engine" / "tandem_engine_tests"

    # See FreshWriter and discard_objects: every write is newer than any
    # object, what the written file compiled to is deleted before the build,
    # and so are the library and the test binary.
    writer = FreshWriter()
    write = writer.write

    failing: list[str] = []

    def build_and_test(changed: str | None = None) -> str:
        failing.clear()
        if changed is not None:
            discard_objects(build, changed)
        for stale in (build / "engine" / "libtandem_engine.a",
                      build / "platform" / "host" / "libtandem_package_tools.a", tests):
            stale.unlink(missing_ok=True)
        b = run(["cmake", "--build", str(build), "-j", "--target", "tandem_engine_tests"], scratch)
        if b.returncode != 0:
            return "build-failed"
        t = run([str(tests)], scratch)
        for line in t.stdout.splitlines():
            if line.startswith("TEST CASE:") and line[10:].strip() not in failing:
                failing.append(line[10:].strip())
        return "killed" if t.returncode != 0 else "survived"

    baseline = build_and_test()
    if baseline != "survived":
        print(f"error: the unmutated tree must build and pass, got {baseline}", file=sys.stderr)
        return 2

    print(f"Mutation check of {head} (baseline passes)")
    print(f"{'id':4} {'result':12} {'file':22} what it breaks")
    surviving = []
    unbuildable = []
    for mid, rel, original, mutant, what in MUTANTS:
        path = src / rel
        text = path.read_text()
        if text.count(original) != 1:
            print(f"error: {mid}: anchor found {text.count(original)} times in {rel}", file=sys.stderr)
            return 2
        write(path, text.replace(original, mutant))
        try:
            result = build_and_test(rel)
        finally:
            write(path, text)
        if result == "survived" and mid in EQUIVALENT:
            result = "equivalent"
        elif result == "survived":
            surviving.append(mid)
        elif result == "build-failed":
            unbuildable.append(mid)
        print(f"{mid:4} {result:12} {Path(rel).name:22} {what}")
        if failing:
            shown = "; ".join(failing[:3]) + (f"; +{len(failing) - 3} more" if len(failing) > 3 else "")
            print(f"     by: {shown}")
    # Every file is restored: the tree must pass again, or a mutant leaked.
    # Everything the mutants touched compiles afresh first.
    for rel in sorted({m[1] for m in MUTANTS}):
        discard_objects(build, rel)
    final = build_and_test()
    print(f"restored tree: {'passes' if final == 'survived' else final}")
    if final != "survived":
        return 2
    for mid, why in EQUIVALENT.items():
        print(f"note: {mid} is equivalent: {why}")
    if surviving:
        print(f"SURVIVED: {', '.join(surviving)}")
        return 1
    if unbuildable:
        print(f"DIDN'T BUILD (rewrite them): {', '.join(unbuildable)}")
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
