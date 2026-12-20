// The content seam (candidate). See role_source.hpp.

#include "role_source.hpp"

#include <cassert>
#include <utility>

namespace tandem::detail {

namespace {

std::uint16_t rd16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }

}  // namespace

// ---- lists and refs ---------------------------------------------------------

Condition ConditionList::operator[](std::size_t k) const {
  if (owned_ != nullptr) {
    return owned_[k];
  }
  const pkg::Condition c = pkg::SceneView::condition(packed_, static_cast<std::uint32_t>(k));
  Condition d;
  d.kind = c.kind == 1 ? Condition::Kind::Item : Condition::Kind::Flag;
  d.negated = c.negated;
  d.index = c.index;
  return d;
}

std::uint16_t IndexList::operator[](std::size_t k) const {
  return owned_ != nullptr ? owned_[k] : rd16(packed_ + 2 * k);
}

bool IndexList::contains(std::uint16_t value) const {
  for (std::size_t k = 0; k < count_; ++k) {
    if ((*this)[k] == value) {
      return true;
    }
  }
  return false;
}

std::string_view ActionRef::label() const { return owned_ ? std::string_view(owned_->label) : view_.actionLabel(index_); }
std::string_view ActionRef::text() const { return owned_ ? std::string_view(owned_->text) : view_.actionText(index_); }
std::string_view ActionRef::prompt() const {
  return owned_ ? std::string_view(owned_->prompt) : view_.actionPrompt(index_);
}
std::string_view ActionRef::wrongText() const {
  return owned_ ? std::string_view(owned_->wrongText) : view_.actionWrongText(index_);
}
ConditionList ActionRef::showIf() const {
  if (owned_) {
    return ConditionList(owned_->showIf);
  }
  return ConditionList::packed(view_.actionConditions(index_),
                               view_.actionCount(index_, pkg::SceneView::List::Conditions));
}
IndexList ActionRef::indices(pkg::SceneView::List list) const {
  return IndexList::packed(view_.actionIndices(index_, list), view_.actionCount(index_, list));
}
IndexList ActionRef::clear() const { return owned_ ? IndexList(owned_->clear) : indices(pkg::SceneView::List::Clear); }
IndexList ActionRef::set() const { return owned_ ? IndexList(owned_->set) : indices(pkg::SceneView::List::Set); }
IndexList ActionRef::take() const { return owned_ ? IndexList(owned_->take) : indices(pkg::SceneView::List::Take); }
IndexList ActionRef::give() const { return owned_ ? IndexList(owned_->give) : indices(pkg::SceneView::List::Give); }
std::size_t ActionRef::answerCount() const {
  return owned_ ? owned_->answers.size() : view_.actionCount(index_, pkg::SceneView::List::Answers);
}
std::string_view ActionRef::answer(std::size_t k) const {
  return owned_ ? std::string_view(owned_->answers[k]) : view_.actionAnswer(index_, static_cast<std::uint32_t>(k));
}
int ActionRef::gotoScene() const { return owned_ ? owned_->gotoScene : view_.actionGoto(index_); }
bool ActionRef::isPrompt() const { return owned_ ? owned_->isPrompt : view_.actionIsPrompt(index_); }
std::uint8_t ActionRef::maxLength() const { return owned_ ? owned_->maxLength : view_.actionMaxLength(index_); }

// A reset lease's ref holds neither representation; reading it is a bug the
// assertions name (and the sanitizers catch through the null model).
std::string_view SceneRef::title() const {
  assert((owned_ || packed_) && "a SceneRef read without a held scene");
  return packed_ ? view_.title() : std::string_view(owned_->title);
}
std::string_view SceneRef::text() const { return packed_ ? view_.text() : std::string_view(owned_->text); }
bool SceneRef::ending() const { return packed_ ? view_.ending() : owned_->ending; }
std::size_t SceneRef::detailCount() const { return packed_ ? view_.detailCount() : owned_->details.size(); }
ConditionList SceneRef::detailShowIf(std::size_t d) const {
  if (!packed_) {
    return ConditionList(owned_->details[d].showIf);
  }
  const auto i = static_cast<std::uint32_t>(d);
  return ConditionList::packed(view_.detailConditions(i), view_.detailConditionCount(i));
}
std::string_view SceneRef::detailText(std::size_t d) const {
  return packed_ ? view_.detailText(static_cast<std::uint32_t>(d)) : std::string_view(owned_->details[d].text);
}
std::size_t SceneRef::actionCount() const { return packed_ ? view_.actionCount() : owned_->actions.size(); }
ActionRef SceneRef::action(std::size_t a) const {
  return packed_ ? ActionRef(view_, static_cast<std::uint32_t>(a)) : ActionRef(owned_->actions[a]);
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

// ---- ImageSource (a compiled package held whole) ---------------------------------

ImageSource::~ImageSource() = default;

bool ImageSource::open(Storage& storage, const std::string& dir, const std::string& file, const pkg::Limits& limits,
                       pkg::Problem& why) {
  file_ = file;
  return image_.load(storage, dir.empty() ? file : dir + "/" + file, limits, why);
}

bool ImageSource::hold(std::uint16_t scene, std::uint32_t& slot, SceneRef& ref, std::string& error) {
  pkg::SceneView v;
  if (!image_.scene(scene, v)) {
    error = pkg::describe(pkg::Problem::BadChunk);  // acquire() checked the range: unreachable
    return false;
  }
  slot = 0;
  ref = SceneRef(v);
  return true;
}

std::string packageFileFor(const std::string& roleFile) {
  constexpr std::string_view kToml = ".toml";
  if (roleFile.size() > kToml.size() &&
      roleFile.compare(roleFile.size() - kToml.size(), kToml.size(), kToml.data(), kToml.size()) == 0) {
    return roleFile.substr(0, roleFile.size() - kToml.size()) + ".tpk";
  }
  return roleFile + ".tpk";
}

#if defined(TANDEM_TEST_HOOKS)
// ---- the test seam --------------------------------------------------------------

namespace {
RoleSourceWrapper gWrapper = nullptr;
bool gCompiledRoles = false;
}  // namespace

void setRoleSourceWrapperForTests(RoleSourceWrapper wrapper) { gWrapper = wrapper; }
RoleSourceWrapper roleSourceWrapperForTests() { return gWrapper; }
void setCompiledRolesForTests(bool on) { gCompiledRoles = on; }
bool compiledRolesForTests() { return gCompiledRoles; }
#endif

}  // namespace tandem::detail
