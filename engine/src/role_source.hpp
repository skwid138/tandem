#pragma once

// Candidate, not a frozen API: the one way Game and the rules read a role's content,
// whatever holds it. Today only the TOML model holds it (ModelSource). The
// seam exists so that a compiled-content source, whichever residency the
// owner chooses after the hardware baseline, plugs in here without another
// change to Game, the rules or the saves.
//
// The contract, independent of how content is held:
//
// - Global data (scene ids, items, flag names, the start) is always
//   resident: saves, resume, the inventory and the rules need it at any time.
// - Scenes are read only through a SceneLease, which keeps the scene
//   resident until the lease is reset. A reference count per slot, so the
//   scene being played, an action's source scene while its result message
//   shows, and a destination acquired before an action commits can overlap.
// - Acquire before commit: Game asks for a scene before it changes anything
//   (an effect, a save, a slot write). acquire() may fail for a source that
//   reads storage in play; then nothing has changed, and Game stops on the
//   error screen with the progress kept in memory, as a failed reload does.
//   One exception, as before the seam: a restart confirmed from the error
//   screen writes the start state while the content isn't loaded (the
//   player agreed to lose the progress); the start scene is acquired when
//   the role then opens, and a failure there leaves the fresh start saved.
// - A lease never outlives its source: Game resets every lease before it
//   drops a source.
// - The medium the content is read from may be remounted between any two
//   acquires while leases are held (a save refreshes the card, and on the
//   device content and saves share it). Held scenes must stay valid, and a
//   source that reads storage in play must reopen its file as needed.
//
// For the TOML model a lease costs nothing and acquire() fails only for an
// index out of range, which validated content never produces.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "content.hpp"

namespace tandem::detail {

// A list of conditions. Today a view of the model's vector; a compiled
// representation would read its own records behind the same interface.
class ConditionList {
 public:
  ConditionList() = default;
  ConditionList(const std::vector<Condition>& owned)  // NOLINT: implicit, so today's callers compile
      : owned_(owned.data()), count_(owned.size()) {}
  std::size_t size() const { return count_; }
  Condition operator[](std::size_t k) const { return owned_[k]; }

 private:
  const Condition* owned_ = nullptr;
  std::size_t count_ = 0;
};

// A list of flag or item indices.
class IndexList {
 public:
  IndexList() = default;
  IndexList(const std::vector<std::uint16_t>& owned)  // NOLINT: implicit
      : owned_(owned.data()), count_(owned.size()) {}
  std::size_t size() const { return count_; }
  std::uint16_t operator[](std::size_t k) const { return owned_[k]; }
  bool contains(std::uint16_t value) const;

 private:
  const std::uint16_t* owned_ = nullptr;
  std::size_t count_ = 0;
};

// One action. A view: valid while the lease of its scene is held.
class ActionRef {
 public:
  ActionRef(const Action& a) : owned_(&a) {}  // NOLINT: implicit

  std::string_view label() const { return owned_->label; }
  std::string_view text() const { return owned_->text; }
  std::string_view prompt() const { return owned_->prompt; }
  std::string_view wrongText() const { return owned_->wrongText; }
  ConditionList showIf() const { return owned_->showIf; }
  IndexList clear() const { return owned_->clear; }
  IndexList set() const { return owned_->set; }
  IndexList take() const { return owned_->take; }
  IndexList give() const { return owned_->give; }
  std::size_t answerCount() const { return owned_->answers.size(); }
  std::string_view answer(std::size_t k) const { return owned_->answers[k]; }
  int gotoScene() const { return owned_->gotoScene; }
  bool isPrompt() const { return owned_->isPrompt; }
  std::uint8_t maxLength() const { return owned_->maxLength; }

 private:
  const Action* owned_;
};

// One scene. A view: valid while its lease is held. Default-constructed (a
// reset lease's), it holds nothing and must not be read.
class SceneRef {
 public:
  SceneRef() = default;
  explicit SceneRef(const Scene& s) : owned_(&s) {}

  std::string_view title() const { return owned_->title; }
  std::string_view text() const { return owned_->text; }
  bool ending() const { return owned_->ending; }
  std::size_t detailCount() const { return owned_->details.size(); }
  ConditionList detailShowIf(std::size_t d) const { return owned_->details[d].showIf; }
  std::string_view detailText(std::size_t d) const { return owned_->details[d].text; }
  std::size_t actionCount() const { return owned_->actions.size(); }
  ActionRef action(std::size_t a) const { return ActionRef(owned_->actions[a]); }

 private:
  const Scene* owned_ = nullptr;
};

class RoleSource;

// Holds one scene resident. Move-only; resetting or destroying it releases
// the hold, and a reset or moved-from lease holds no view, so a stale use
// reads a null scene that the sanitizers catch at once.
class SceneLease {
 public:
  SceneLease() = default;
  ~SceneLease() { reset(); }
  SceneLease(SceneLease&& other) noexcept { *this = static_cast<SceneLease&&>(other); }
  SceneLease& operator=(SceneLease&& other) noexcept;
  SceneLease(const SceneLease&) = delete;
  SceneLease& operator=(const SceneLease&) = delete;

  void reset();
  bool held() const { return source_ != nullptr; }
  std::uint16_t scene() const { return scene_; }
  const SceneRef& ref() const { return ref_; }

 private:
  friend class RoleSource;
  RoleSource* source_ = nullptr;
  std::uint32_t slot_ = 0;
  std::uint16_t scene_ = 0;
  SceneRef ref_;
};

class RoleSource {
 public:
  virtual ~RoleSource();
  RoleSource() = default;
  RoleSource(const RoleSource&) = delete;
  RoleSource& operator=(const RoleSource&) = delete;

  // ---- global: resident for the source's life ----
  virtual std::size_t sceneCount() const = 0;
  virtual std::string_view sceneId(std::size_t i) const = 0;
  virtual std::size_t flagCount() const = 0;
  virtual std::string_view flagName(std::size_t i) const = 0;
  virtual std::size_t itemCount() const = 0;
  virtual std::string_view itemId(std::size_t i) const = 0;
  virtual std::string_view itemName(std::size_t i) const = 0;
  virtual std::string_view itemDescription(std::size_t i) const = 0;
  virtual std::uint16_t start() const = 0;
  virtual int findScene(std::string_view id) const = 0;
  virtual int findFlag(std::string_view name) const = 0;
  virtual int findItem(std::string_view id) const = 0;
  // The file the source reads, as an error names it (its content directory
  // aside): the role file for TOML; a compiled source's own file.
  virtual std::string_view file() const = 0;

  // ---- scenes ----
  // Makes `scene` resident and holds it in `out` (releasing what `out` held
  // only on success). False, with what the player should be told in
  // `error`, if it can't; then nothing changed, and no scene another lease
  // holds is touched. The message is the source's: only it knows its file
  // and what went wrong with it.
  bool acquire(std::uint16_t scene, SceneLease& out, std::string& error);

  // Leases held now: what a test can check, and what a bounded source's
  // slot count must cover (two suffice for every transition).
  std::uint32_t held() const { return held_; }

 protected:
  // The implementation: `scene` resident in `slot`, its reference count
  // raised. Called only with scene < sceneCount().
  virtual bool hold(std::uint16_t scene, std::uint32_t& slot, SceneRef& ref, std::string& error) = 0;
  virtual void release(std::uint32_t slot) { (void)slot; }

 private:
  friend class SceneLease;
  void dropped(std::uint32_t slot);
  std::uint32_t held_ = 0;
};

// Today's model, the whole role parsed from TOML. Owns its model, or
// borrows one the caller keeps (the rules' RoleContent overloads, the
// walkthrough runner).
class ModelSource final : public RoleSource {
 public:
  ModelSource(RoleContent&& owned, std::string file)
      : owned_(std::move(owned)), role_(&owned_), file_(std::move(file)) {}
  explicit ModelSource(const RoleContent& borrowed) : role_(&borrowed) {}
  ~ModelSource() override;

  const RoleContent& model() const { return *role_; }
  std::size_t sceneCount() const override { return role_->scenes.size(); }
  std::string_view sceneId(std::size_t i) const override { return role_->scenes[i].id; }
  std::size_t flagCount() const override { return role_->flags.size(); }
  std::string_view flagName(std::size_t i) const override { return role_->flags[i]; }
  std::size_t itemCount() const override { return role_->items.size(); }
  std::string_view itemId(std::size_t i) const override { return role_->items[i].id; }
  std::string_view itemName(std::size_t i) const override { return role_->items[i].name; }
  std::string_view itemDescription(std::size_t i) const override { return role_->items[i].description; }
  std::uint16_t start() const override { return role_->start; }
  int findScene(std::string_view id) const override { return role_->findScene(id); }
  int findFlag(std::string_view name) const override { return role_->findFlag(name); }
  int findItem(std::string_view id) const override { return role_->findItem(id); }
  std::string_view file() const override { return file_; }

 protected:
  bool hold(std::uint16_t scene, std::uint32_t& slot, SceneRef& ref, std::string& error) override;

 private:
  RoleContent owned_;
  const RoleContent* role_;
  std::string file_;  // empty when borrowed
};

#if defined(TANDEM_TEST_HOOKS)
// Test seam, not a platform API, compiled only into the desktop build with
// its tests (TANDEM_TEST_HOOKS, engine/CMakeLists.txt): never into the
// firmware, nor a desktop build without tests. When set, Game passes every
// role source it opens through it (choosing a role, a retry, a reload), so
// the engine's tests can stand a source that fails or counts in for one
// that will read storage. Process-wide; null by default. It must stay set
// for the whole life of the Games it serves, and must return a source (Game
// asserts it does).
using RoleSourceWrapper = std::unique_ptr<RoleSource> (*)(std::unique_ptr<RoleSource> opened);
void setRoleSourceWrapperForTests(RoleSourceWrapper wrapper);
RoleSourceWrapper roleSourceWrapperForTests();
#endif

}  // namespace tandem::detail
