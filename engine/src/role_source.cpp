// The content seam (candidate). See role_source.hpp.

#include "role_source.hpp"

#include <cassert>

namespace tandem::detail {

bool IndexList::contains(std::uint16_t value) const {
  for (std::size_t k = 0; k < count_; ++k) {
    if (owned_[k] == value) {
      return true;
    }
  }
  return false;
}

// ---- leases -----------------------------------------------------------------

SceneLease& SceneLease::operator=(SceneLease&& other) noexcept {
  if (this != &other) {
    reset();
    source_ = other.source_;
    slot_ = other.slot_;
    scene_ = other.scene_;
    ref_ = other.ref_;
    other.source_ = nullptr;
    other.ref_ = SceneRef();
    other.scene_ = 0;
  }
  return *this;
}

void SceneLease::reset() {
  if (source_ != nullptr) {
    RoleSource* s = source_;
    source_ = nullptr;
    s->dropped(slot_);
  }
  ref_ = SceneRef();
  scene_ = 0;
}

RoleSource::~RoleSource() {
  // A lease that outlives its source would release into freed memory.
  assert(held_ == 0 && "every SceneLease must be reset before its source goes");
}

bool RoleSource::acquire(std::uint16_t scene, SceneLease& out, std::string& error) {
  if (scene >= sceneCount()) {
    // A caller's index (a save's scene, a goto) is never trusted.
    error = "scene " + std::to_string(scene) + " is out of range";
    return false;
  }
  std::uint32_t slot = 0;
  SceneRef ref;
  if (!hold(scene, slot, ref, error)) {
    return false;
  }
  out.reset();
  out.source_ = this;
  out.slot_ = slot;
  out.scene_ = scene;
  out.ref_ = ref;
  ++held_;
  return true;
}

void RoleSource::dropped(std::uint32_t slot) {
  --held_;
  release(slot);
}

// ---- ModelSource (TOML) ---------------------------------------------------------

ModelSource::~ModelSource() = default;

bool ModelSource::hold(std::uint16_t scene, std::uint32_t& slot, SceneRef& ref, std::string& error) {
  (void)error;
  slot = 0;
  ref = SceneRef(role_->scenes[scene]);
  return true;
}

#if defined(TANDEM_TEST_HOOKS)
// ---- the test seam --------------------------------------------------------------

namespace {
RoleSourceWrapper gWrapper = nullptr;
}  // namespace

void setRoleSourceWrapperForTests(RoleSourceWrapper wrapper) { gWrapper = wrapper; }
RoleSourceWrapper roleSourceWrapperForTests() { return gWrapper; }
#endif

}  // namespace tandem::detail
