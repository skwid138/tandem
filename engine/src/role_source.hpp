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
// For the TOML model and a compiled package held whole (ImageSource) a
// lease costs nothing and acquire() fails only for an index out of range,
// which checked content never produces.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "content.hpp"
#include "package.hpp"
#include "tandem/storage.hpp"

namespace tandem::detail {

// A list of conditions in either representation: the TOML model's vector,
// or a compiled package's 4-byte records.
class ConditionList {
 public:
  ConditionList() = default;
  ConditionList(const std::vector<Condition>& owned)  // NOLINT: implicit, so today's callers compile
      : owned_(owned.data()), count_(owned.size()) {}
  static ConditionList packed(const std::uint8_t* records, std::size_t count) {
    ConditionList l;
    l.packed_ = records;
    l.count_ = count;
    return l;
  }
  std::size_t size() const { return count_; }
  Condition operator[](std::size_t k) const;

 private:
  const Condition* owned_ = nullptr;
  const std::uint8_t* packed_ = nullptr;
  std::size_t count_ = 0;
};

// A list of flag or item indices in either representation.
class IndexList {
 public:
  IndexList() = default;
  IndexList(const std::vector<std::uint16_t>& owned)  // NOLINT: implicit
      : owned_(owned.data()), count_(owned.size()) {}
  static IndexList packed(const std::uint8_t* indices, std::size_t count) {
    IndexList l;
    l.packed_ = indices;
    l.count_ = count;
    return l;
  }
  std::size_t size() const { return count_; }
  std::uint16_t operator[](std::size_t k) const;
  bool contains(std::uint16_t value) const;

 private:
  const std::uint16_t* owned_ = nullptr;
  const std::uint8_t* packed_ = nullptr;
  std::size_t count_ = 0;
};

// One action, in either representation. A view: valid while the lease of
// its scene is held.
class ActionRef {
 public:
  ActionRef(const Action& a) : owned_(&a) {}  // NOLINT: implicit
  ActionRef(const pkg::SceneView& v, std::uint32_t index) : view_(v), index_(index) {}

  std::string_view label() const;
  std::string_view text() const;
  std::string_view prompt() const;
  std::string_view wrongText() const;
  ConditionList showIf() const;
  IndexList clear() const;
  IndexList set() const;
  IndexList take() const;
  IndexList give() const;
  std::size_t answerCount() const;
  std::string_view answer(std::size_t k) const;
  int gotoScene() const;
  bool isPrompt() const;
  std::uint8_t maxLength() const;

 private:
  IndexList indices(pkg::SceneView::List list) const;
  const Action* owned_ = nullptr;
  pkg::SceneView view_;
  std::uint32_t index_ = 0;
};

// One scene, in either representation. A view: valid while its lease is
// held. Default-constructed (a reset lease's), it holds nothing and must
// not be read.
class SceneRef {
 public:
  SceneRef() = default;
  explicit SceneRef(const Scene& s) : owned_(&s) {}
  explicit SceneRef(const pkg::SceneView& v) : view_(v), packed_(true) {}

  std::string_view title() const;
  std::string_view text() const;
  bool ending() const;
  std::size_t detailCount() const;
  ConditionList detailShowIf(std::size_t d) const;
  std::string_view detailText(std::size_t d) const;
  std::size_t actionCount() const;
  ActionRef action(std::size_t a) const;

 private:
  const Scene* owned_ = nullptr;
  pkg::SceneView view_;
  bool packed_ = false;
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

// A compiled role package held whole (package.hpp, WholeImage): the
// package is read and checked once when the role opens, kept in one block,
// and scenes are views into it. Global data and scenes are always resident,
// so a lease costs nothing and an acquire can't fail. The block is the
// package's size for the role's life: no TOML parse, no per-scene
// allocation.
class ImageSource final : public RoleSource {
 public:
  ~ImageSource() override;
  // Reads `<dir>/<file>` from `storage` and checks it whole. False with
  // `why` if it can't be played; then nothing is kept.
  bool open(Storage& storage, const std::string& dir, const std::string& file, const pkg::Limits& limits,
            pkg::Problem& why);
  const pkg::Global& global() const { return image_.global(); }
  std::size_t residentBytes() const { return image_.residentBytes(); }

  std::size_t sceneCount() const override { return global().counts().scenes; }
  std::string_view sceneId(std::size_t i) const override { return global().sceneId(static_cast<std::uint32_t>(i)); }
  std::size_t flagCount() const override { return global().counts().flags; }
  std::string_view flagName(std::size_t i) const override { return global().flagName(static_cast<std::uint32_t>(i)); }
  std::size_t itemCount() const override { return global().counts().items; }
  std::string_view itemId(std::size_t i) const override { return global().itemId(static_cast<std::uint32_t>(i)); }
  std::string_view itemName(std::size_t i) const override {
    return global().itemName(static_cast<std::uint32_t>(i));
  }
  std::string_view itemDescription(std::size_t i) const override {
    return global().itemDescription(static_cast<std::uint32_t>(i));
  }
  std::uint16_t start() const override { return static_cast<std::uint16_t>(global().counts().start); }
  int findScene(std::string_view id) const override { return global().findScene(id); }
  int findFlag(std::string_view name) const override { return global().findFlag(name); }
  int findItem(std::string_view id) const override { return global().findItem(id); }
  std::string_view file() const override { return file_; }

 protected:
  bool hold(std::uint16_t scene, std::uint32_t& slot, SceneRef& ref, std::string& error) override;

 private:
  pkg::WholeImage image_;
  std::string file_;
};

// "<stem>.tpk" for a role file "<stem>.toml" (or "<file>.tpk" for any other
// name): where a role's compiled package sits, beside adventure.toml.
std::string packageFileFor(const std::string& roleFile);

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
// When on, Game reads every role from its compiled package whatever its
// Options say, so the whole suite also runs against the compiled path (the
// tests' storage compiles each package from its TOML on every read). Off by
// default.
void setCompiledRolesForTests(bool on);
bool compiledRolesForTests();
#endif

}  // namespace tandem::detail
