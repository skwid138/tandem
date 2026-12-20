#include "status_report.hpp"

#include <cstdio>

namespace tandem::cardputer {

void DurationWindow::add(std::uint32_t us) {
  ++count_;
  sum_ += us;
  if (us > max_) max_ = us;
}

std::uint32_t DurationWindow::average() const {
  return count_ == 0 ? 0 : static_cast<std::uint32_t>(sum_ / count_);
}

void DurationWindow::clear() { *this = DurationWindow(); }

namespace {

const char* eventName(StatusEvent event) {
  switch (event) {
    case StatusEvent::Boot: return "boot";
    case StatusEvent::Start: return "start";
    case StatusEvent::Slow: return "slow";
    case StatusEvent::Play: return "play";
    case StatusEvent::Ask: return "ask";
  }
  return "?";
}

unsigned long u(std::uint32_t v) { return static_cast<unsigned long>(v); }

// True once `periodMs` have passed from `startMs` to `nowMs`, across the
// 49-day wrap of millis(). A start after `now` (set inside the key poll that
// ran after loop() read the time) has not elapsed.
bool periodElapsed(std::uint32_t nowMs, std::uint32_t startMs, std::uint32_t periodMs) {
  const auto diff = static_cast<std::int32_t>(nowMs - startMs);
  return diff >= 0 && static_cast<std::uint32_t>(diff) >= periodMs;
}

}  // namespace

std::size_t formatStatusLine(const StatusSample& s, char* buf, std::size_t cap) {
  // Keys and their order are an interface (firmware/cardputer/README.md):
  // add new keys at the end, and bump v when a meaning changes.
  const DeviceReadings& r = s.readings;
  const int n = std::snprintf(
      buf, cap,
      "[tandem] status v=1 ev=%s up_ms=%lu heap_total=%lu heap_free=%lu heap_largest=%lu heap_min=%lu "
      "stack_size=%lu stack_free_min=%lu frames=%lu push_avg_us=%lu push_max_us=%lu render_avg_us=%lu "
      "render_max_us=%lu key_max_us=%lu key_us=%lu dropped=%lu flash_refused=%lu formats_refused=%lu fw=%s boot=%08lx reset=%s "
      "disp_w=%lu disp_h=%lu\n",
      eventName(s.event), u(s.uptimeMs), u(r.heapTotal), u(r.heapFree), u(r.heapLargest), u(r.heapMin),
      u(s.stackSize), u(r.stackFreeMin), u(s.frames), u(s.pushAvgUs), u(s.pushMaxUs), u(s.renderAvgUs),
      u(s.renderMaxUs), u(s.keyMaxUs), u(s.keyUs), u(s.dropped), u(r.flashRefused), u(r.formatsRefused),
      s.firmware, u(s.bootId), s.reset, u(s.displayWidth), u(s.displayHeight));
  if (n < 0 || static_cast<std::size_t>(n) >= cap) {
    return 0;  // truncated: a partial line would parse as wrong numbers
  }
  return static_cast<std::size_t>(n);
}

StatusSample StatusReporter::sample(StatusEvent event, std::uint32_t nowMs, std::uint32_t keyUs) const {
  StatusSample s;
  s.event = event;
  s.uptimeMs = nowMs;
  s.readings = read_();
  s.stackSize = stackSize_;
  s.frames = push_.count();
  s.pushAvgUs = push_.average();
  s.pushMaxUs = push_.max();
  s.renderAvgUs = render_.average();
  s.renderMaxUs = render_.max();
  s.keyMaxUs = keyMaxUs_;
  s.keyUs = keyUs;
  s.dropped = dropped_;
  s.firmware = firmware_;
  s.bootId = bootId_;
  s.reset = reset_;
  s.displayWidth = displayWidth_;
  s.displayHeight = displayHeight_;
  return s;
}

void StatusReporter::emit(const StatusSample& s) {
  const std::size_t n = formatStatusLine(s, line_, sizeof line_);
  // All or nothing: never more than the port can take without waiting.
  if (n == 0 || sink_.room() < n) {
    ++dropped_;
    return;
  }
  sink_.write(line_, n);
}

void StatusReporter::clearWindow() {
  render_.clear();
  push_.clear();
  keyMaxUs_ = 0;
}

void StatusReporter::boot(std::uint32_t nowMs) {
  periodStartMs_ = nowMs;
  boot_ = sample(StatusEvent::Boot, nowMs, 0);
  haveBoot_ = true;
  emit(boot_);
}

void StatusReporter::started(std::uint32_t nowMs) {
  clearWindow();
  periodStartMs_ = nowMs;
  start_ = sample(StatusEvent::Start, nowMs, 0);
  haveStart_ = true;
  emit(start_);
}

void StatusReporter::frame(std::uint32_t renderUs, std::uint32_t pushUs) {
  render_.add(renderUs);
  push_.add(pushUs);
}

void StatusReporter::key(std::uint32_t nowMs, std::uint32_t us) {
  if (us > keyMaxUs_) keyMaxUs_ = us;
  if (us >= kSlowKeyUs) {
    emit(sample(StatusEvent::Slow, nowMs, us));
  }
}

void StatusReporter::poll(std::uint32_t nowMs, bool playing, bool asked) {
  if (asked) {
    if (haveBoot_) emit(boot_);
    if (haveStart_) emit(start_);
    emit(sample(StatusEvent::Ask, nowMs, 0));
  }
  if (playing && periodElapsed(nowMs, periodStartMs_, kPeriodMs)) {
    emit(sample(StatusEvent::Play, nowMs, 0));
    clearWindow();
    periodStartMs_ = nowMs;
  }
}

}  // namespace tandem::cardputer
