#include "cues.hpp"

namespace tandem {

const char* cueName(Cue cue) {
  switch (cue) {
    case Cue::Reveal:
      return "reveal";
    case Cue::Keystroke:
      return "keystroke";
    case Cue::Move:
      return "move";
    case Cue::Select:
      return "select";
    case Cue::Back:
      return "back";
    case Cue::Accepted:
      return "accepted";
    case Cue::Rejected:
      return "rejected";
    case Cue::Ending:
      return "ending";
    case Cue::Problem:
      return "problem";
  }
  return "unknown";
}

}  // namespace tandem

namespace tandem::detail {

void CueQueue::push(Cue cue) {
  ++offered_;
  if (count_ == kCapacity) {
    ++dropped_;
    return;
  }
  ring_[(head_ + count_) % kCapacity] = cue;
  ++count_;
}

std::size_t CueQueue::take(Cue* out, std::size_t capacity) {
  std::size_t n = 0;
  while (n < capacity && count_ > 0) {
    out[n++] = ring_[head_];
    head_ = (head_ + 1) % kCapacity;
    --count_;
  }
  return n;
}

bool RevealPacer::due(std::uint64_t revealMs) {
  if (revealMs < next_) {
    return false;
  }
  next_ = revealMs + kRevealCueIntervalMs;
  return true;
}

std::size_t cuesForKey(const KeyMark& before, const KeyMark& after, bool backKey, bool queuedByKey,
                       Cue out[kMaxKeyCues]) {
  std::size_t n = 0;
  if (after.errorsShown != before.errorsShown || (after.saveFailed && !before.saveFailed)) {
    out[n++] = Cue::Problem;
  }
  // An ending counts as reached when an action took the player there: the
  // scene changed with this key, or this key left the message of an action
  // that moved. Coming back to it from the menu or the inventory, or
  // choosing a role whose story is over, is ordinary navigation.
  const bool sceneChanged = before.scene >= 0 && after.scene != before.scene;
  if (after.ending && !before.ending && (sceneChanged || before.messageMoves)) {
    out[n++] = Cue::Ending;
  }
  if (n > 0 || queuedByKey) {
    return n;
  }
  if (after.screen != before.screen || after.confirming != before.confirming) {
    out[n++] = backKey ? Cue::Back : Cue::Select;
  } else if (after.inputLength != before.inputLength) {
    out[n++] = Cue::Keystroke;
  } else if (after.selected != before.selected || after.scroll != before.scroll) {
    out[n++] = Cue::Move;
  }
  return n;
}

}  // namespace tandem::detail
