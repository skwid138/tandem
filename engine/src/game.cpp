// The Game facade: screens, input, the typewriter and persistence, on top of
// the loader (loader.hpp), the rules (rules.hpp) and the save slots
// (save.hpp). See docs/architecture.md, "Screens".
//
// Memory: the content model and the save bookkeeping are allocated at load
// time. Keys and frames reuse the body's row list and the input buffer; only
// a state-changing action allocates (its save record).

#include "tandem/game.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>

#include "content.hpp"
#include "cues.hpp"
#include "draw.hpp"
#include "keys.hpp"
#include "layout.hpp"
#include "library.hpp"
#include "loader.hpp"
#include "role_source.hpp"
#include "rules.hpp"
#include "save.hpp"
#include "text.hpp"

namespace tandem {

using namespace detail;

namespace {

enum class ScreenId : std::uint8_t { Library, Title, Scene, Actions, Prompt, Message, Inventory, Ending, Error, Menu };

// The in-game menu, opened with Escape from a scene or an ending (and, for
// some errors, from the error screen).
enum class MenuEntry : std::uint8_t { Continue, PlayReadable, Restart, ChooseRole, ChooseAdventure };

const char* screenName(ScreenId s) {
  switch (s) {
    case ScreenId::Library:
      return "library";
    case ScreenId::Title:
      return "title";
    case ScreenId::Scene:
      return "scene";
    case ScreenId::Actions:
      return "actions";
    case ScreenId::Prompt:
      return "prompt";
    case ScreenId::Message:
      return "message";
    case ScreenId::Inventory:
      return "inventory";
    case ScreenId::Ending:
      return "ending";
    case ScreenId::Error:
      return "error";
    case ScreenId::Menu:
      return "menu";
  }
  return "error";
}

// Fixed texts the body rows can point at.
// string_view, not std::string: no static constructors and no heap at
// startup on the device (review round 1, A6).
constexpr std::string_view kInventoryTitle = "Inventory";
constexpr std::string_view kErrorTitle = "Error";
constexpr std::string_view kChooseRole = "Choose your role:";
constexpr std::string_view kNothingToDo = "There is nothing to do here.";
constexpr std::string_view kCarryingNothing = "You aren't carrying anything.";
constexpr std::string_view kUnreadableSave =
    "Your saved progress could not be read, so this role starts from the beginning.";
constexpr std::string_view kMenuTitle = "Menu";
constexpr std::string_view kMenuContinue = "Continue";
// The same entry when the menu was opened from the error screen, where
// nothing is being played.
constexpr std::string_view kMenuBack = "Back";
constexpr std::string_view kMenuRestart = "Restart this role";
// On the unreadable-saves error, when the other slot can be read.
constexpr std::string_view kMenuPlayReadable = "Use the save that can still be read";
constexpr std::string_view kMenuChooseRole = "Choose another role";
constexpr std::string_view kMenuChooseAdventure = "Choose another adventure";
constexpr std::string_view kLibraryTitle = "Adventures";
constexpr std::string_view kChooseAdventure = "Choose an adventure:";
constexpr std::string_view kLibraryEmpty = "No adventures: the content folder holds no adventure folders.";
constexpr std::string_view kLibraryMissing = "The content folder is missing.";
constexpr std::string_view kLibraryTooMany =
    "The content folder holds more than 16 folders: remove some, then try again.";
constexpr std::string_view kLibraryUnreadable = "The content folder can't be listed.";
// Leaving a role whose latest progress isn't saved: why, then the question.
// The reason comes from the save itself, so content too large to save isn't
// blamed on the card.
constexpr std::string_view kUnsavedStorage = "Your latest progress isn't saved: the saves can't be written right now.";
constexpr std::string_view kUnsavedClosed = "Your latest progress isn't saved: the saves can't be read right now.";
constexpr std::string_view kUnsavedChanged =
    "Your latest progress isn't saved: this role's save files are no longer the ones this game loaded or saved.";
constexpr std::string_view kUnsavedTooLarge =
    "Your latest progress can't be saved: this adventure records more than a save can hold.";
constexpr std::string_view kUnsavedExhausted =
    "Your latest progress can't be saved: its save files have run out of numbers.";
constexpr std::string_view kLeaveWithout = " Leave without it? It will be lost.";
constexpr std::string_view kConfirmRestart =
    "Start this role over from the beginning? All of its progress will be lost.";
// From the saves error over a file this version can't read but a newer one
// may have written (SaveSlots::Problem): the restart replaces it too, and
// the player should know before agreeing.
constexpr std::string_view kConfirmRestartKept =
    " That includes the save file this version of the game can't read, which may hold newer progress.";
// A restart confirmed without that warning, which then found such a file
// (a remount made it readable only then, or the card changed): not what the
// player agreed to, so nothing is written (review B1-2).
constexpr std::string_view kRestartNotWarned =
    "Nothing was done: the restart's confirmation didn't say it would replace this file.";
// Then the file that can't be read, then the end.
// It may go back: the save that can't be read may be the newer one.
constexpr std::string_view kConfirmPlayReadable =
    "Play on from the save that can still be read? It may be from an earlier point than the one that can't. ";
// When the save that can be read is the role's starting point, such as the
// fresh start a restart that failed part-way left behind (review round 5
// re-check, N1).
constexpr std::string_view kConfirmReadableIsStart = "That save is the role's starting point. ";
constexpr std::string_view kConfirmPlayReadableEnd =
    " can't be read: it will be replaced, and any progress it holds will be lost.";
// A reload dropped progress that couldn't be saved (review round 5, U3, U9):
// why, then where play goes on, said only when it is true.
constexpr std::string_view kDroppedIdChanged =
    "Progress that couldn't be saved was dropped: this adventure's id has changed.";
constexpr std::string_view kDroppedGoesOn = " The role goes on from the save kept under the new id.";
constexpr std::string_view kDroppedStartsOver =
    " There are no saves under the new id, so the role starts from the beginning.";
constexpr std::string_view kDroppedRoleGone =
    "Progress that couldn't be saved was dropped: its role is no longer in this adventure.";
constexpr std::string_view kResetFailed =
    "Couldn't start over: the saves couldn't be changed. Your progress is as it was.";
// A recovery confirmed on a saves error after the card changed under it
// (closeout review N1): the confirmation was for another adventure.
constexpr std::string_view kAdventureChanged =
    "The adventure changed on the card, so nothing was done. Press Enter to load it as it is now.";
constexpr std::string_view kResetPending = "This role will start over once its content loads.";
constexpr std::string_view kResetUnreachable =
    "Can't start over until adventure.toml loads: the saves can't be found without it.";
// Storage::refresh() said the medium isn't there. The platform knows whether
// that is a card or a folder; the engine doesn't.
constexpr std::string_view kContentUnavailable =
    "Can't reach the adventure's files: the card or folder that holds them isn't available.";
constexpr std::string_view kSavesUnavailable =
    "Can't reach the saves: the card or folder that holds them isn't available.";
constexpr std::string_view kSavesDamaged = "The card or folder holding the saves has a problem: ";
constexpr std::string_view kSavesDamagedEnd =
    " can't be read or written, so this role can't start over. Check it on a computer.";
// A restart that wasn't done (SaveSlots::restart): "Couldn't start over: "
// and the file it couldn't clear, then what the slots hold now.
constexpr std::string_view kRestartFailed = "Couldn't start over: ";
constexpr std::string_view kRestartFailedEnd = " can't be read or written.";
constexpr std::string_view kRestartAsItWas = " Your progress is as it was.";
constexpr std::string_view kRestartKeptUnknown =
    " The newest save that could be read is unchanged, but what this file holds now is unknown.";
constexpr std::string_view kRestartKept = " The save that can still be read is unchanged.";
constexpr std::string_view kRestartFreshLeft = " The other save file now holds the fresh start.";

// Enough rows for typical screens; a longer one grows the vector once.
constexpr std::size_t kReservedLines = 128;

// A numbered entry's number in `width` columns: "N. " or "NN." in three,
// " N. " or "NN. " in four.
void formatNumber(std::uint8_t n, int width, char out[kWideNumberColumns]) {
  int i = 0;
  if (width == kWideNumberColumns && n < 10) {
    out[i++] = ' ';
  }
  if (n >= 10) {
    out[i++] = static_cast<char>('0' + (n / 10) % 10);
  }
  out[i++] = static_cast<char>('0' + n % 10);
  out[i++] = '.';
  while (i < width) {
    out[i++] = ' ';
  }
}

// The number column for a list of `count` entries.
int numberColumns(std::size_t count) { return count >= 10 ? kWideNumberColumns : kNumberColumns; }

}  // namespace

struct Game::Impl {
  Impl(Storage& contentStorage, Storage& savesStorage, Options opts)
      : content(contentStorage),
        saves(savesStorage),
        slots(savesStorage),
        options(std::move(opts)),
        adventureDir(options.library ? std::string() : options.adventureDir),
        chosenRole(options.roleId) {
    lines.reserve(kReservedLines);
    visible.reserve(16);
    start();
  }

  // ---- content and role -------------------------------------------------

  // The first load, and each adventure chosen in the library.
  void start() {
    failedRetries = 0;
    if (options.library && adventureDir.empty()) {
      showLibrary({});
      return;
    }
    if (!loadCurrentAdventure()) {
      showError();
      return;
    }
    adventureLoaded = true;
    if (options.roleId.empty()) {
      showTitle();
      return;
    }
    const int index = adventure.findRole(options.roleId);
    if (index < 0) {
      error = contentPath(adventureDir, "adventure.toml") + ": there is no role '" + options.roleId + "'";
      showError();
      return;
    }
    startRole(index);
  }

  // `agreed`: the player chose to play on from the save that can be read,
  // replacing the one that can't, as the confirmation named them
  // (SaveSlots::open).
  void startRole(int index, const SaveSlots::Consent* agreed = nullptr) {
    roleIndex = index;
    const RoleInfo& info = adventure.roles[static_cast<std::size_t>(index)];
    chosenRole = info.id;
    if (!openRole(info)) {
      showError();
      return;
    }
    // After a failed write the card may have been put back since: remount it
    // before reading, or the slots read as damaged.
    if (savesStale) {
      saves.refresh();
    }
    PortableState saved;
    const SaveSlots::Found found = slots.open(adventure.id, info.id, saved, agreed);
    startedFrom = found;
    if (found == SaveSlots::Found::Unavailable) {
      // Not playable, so nothing can be saved over the slot it couldn't
      // read; a retry opens the slots again.
      showUnreadableSaves();
      return;
    }
    RoleState next = found == SaveSlots::Found::Record ? fromPortable(*role, saved) : freshState(*role);
    // The scene to play must be resident before the role is playable (a
    // source that reads storage in play reads it here). The progress is on the card already, so a
    // failure here only shows the error; Enter opens the slots again.
    SceneLease first;
    if (!holdScene(next.scene, first)) {
      return;
    }
    state = std::move(next);
    current = std::move(first);
    roleLoaded = true;
    switch (found) {
      case SaveSlots::Found::Record:
      case SaveSlots::Found::Nothing:
        enterScene(true);
        break;
      case SaveSlots::Found::Unreadable:
        // ADR-0004: start fresh, and say so, because a save file existed.
        showMessage(kUnreadableSave, adventure.title, ScreenId::Scene, true);
        break;
      case SaveSlots::Found::Unavailable:
        break;  // handled above
    }
  }

  // A role chosen on the title screen. The list on screen may be older than
  // the card, so the adventure is loaded again and the role found by its id:
  // its saves are then those of the id the card holds now, never the old
  // id's (closeout review N1). A role that is gone shows the roles as they
  // are now.
  void chooseRole(int pick) {
    const std::string roleId = adventure.roles[static_cast<std::size_t>(pick)].id;
    if (!loadCurrentAdventure()) {
      adventureLoaded = false;
      showError();
      return;
    }
    const int index = adventure.findRole(roleId);
    if (index < 0) {
      showTitle();
      return;
    }
    startRole(index);
  }

  // Before a recovery confirmed on a saves error writes to the slots or
  // plays from them: the card is remounted and the adventure loaded again,
  // and the confirmation stands only if the adventure still has the id and
  // the role it was shown for, with no other folder sharing the id
  // (closeout review N1). Otherwise nothing is written: the error says why,
  // and Enter loads the adventure as it is now, like any retry.
  bool stillTheSameAdventure() {
    const std::string id = adventure.id;
    if (!refreshStorage() || !loadCurrentAdventure()) {
      adventureLoaded = false;
      showError();
      return false;
    }
    if (adventure.id != id || adventure.findRole(chosenRole) < 0) {
      error = kAdventureChanged;
      showError();
      return false;
    }
    savesStale = false;  // just remounted
    return true;
  }

  // Loads the current adventure's adventure.toml. In the library an id that
  // another directory also has is refused, on every load (a choice, a
  // retry, a reload): saves are kept under the id (ADR-0004), so the two
  // would share them.
  bool loadCurrentAdventure() {
    if (!loadAdventure(content, adventureDir, adventure, error)) {
      return false;
    }
    if (options.library) {
      // A fresh scan, not the list on screen: the card may have changed
      // since (a copy that kept the id), and the check must see it. Without
      // a scan to check against, nothing plays.
      library = scanLibrary(content);
      if (library.status != Library::Status::Ok) {
        error = libraryProblem();
        return false;
      }
      if (const LibraryEntry* other = library.otherWithId(adventure.id, adventureDir)) {
        error = contentPath(adventureDir, "adventure.toml") + ": the id '" + adventure.id + "' is also used by " +
                contentPath(other->dir, "adventure.toml") +
                ". Each adventure needs its own id, because its saves are kept under it.";
        return false;
      }
    }
    return true;
  }

  // Lists the adventures again (the medium may have changed) and shows
  // them, with `select` selected if it is still there.
  void showLibrary(std::string_view select) {
    library = scanLibrary(content);
    if (library.status == Library::Status::Ok) {
      screen = ScreenId::Library;
      const int index = library.find(select);
      selected = index >= 0 ? index : 0;
      scroll = 0;
      rebuild();
      return;
    }
    error = libraryProblem();
    showError();
  }

  std::string libraryProblem() const {
    switch (library.status) {
      case Library::Status::Empty:
        return std::string(kLibraryEmpty);
      case Library::Status::Missing:
        return std::string(kLibraryMissing);
      case Library::Status::TooMany:
        return std::string(kLibraryTooMany);
      case Library::Status::Ok:
      case Library::Status::Unreadable:
        break;
    }
    return std::string(kLibraryUnreadable);
  }

  void chooseAdventure(int index) {
    adventureDir = library.entries[static_cast<std::size_t>(index)].dir;
    chosenRole = options.roleId;
    selected = 0;
    start();  // role selection; for an unplayable entry, its error screen
  }

  void returnToLibrary() {
    const std::string left = std::move(adventureDir);
    adventureDir.clear();
    adventureLoaded = false;
    chosenRole = options.roleId;
    showLibrary(left);
  }

  // Whether this role's progress is on the card: after a failed save, one
  // more attempt (refreshing the card first), of the state being played or,
  // on the error screen, of the progress held in memory (`carried`, which
  // belongs to the role the slots are open for).
  bool progressSaved() {
    if (saveFailed && roleLoaded) {
      persist();
    } else if (saveFailed && carried) {
      saveFailed = !(savesReachable() && slots.save(*carried));
      savesStale = saveFailed;
    }
    return !saveFailed;
  }

  // Choose another role or adventure. Progress is on the card after every
  // state change; if it still can't be saved, the menu says why and asks
  // before leaving without it, so a card that won't take saves (or content
  // too large to save) never traps the player.
  void leaveTo(MenuEntry entry) {
    if (!progressSaved()) {
      confirming = true;
      confirmEntry = entry;
      confirmText = std::string(unsavedReason()) + std::string(kLeaveWithout);
      rebuild();
      return;
    }
    leave(entry);
  }

  std::string_view unsavedReason() const {
    switch (slots.lastFailure()) {
      case SaveSlots::Failure::TooLarge:
        return kUnsavedTooLarge;
      case SaveSlots::Failure::Exhausted:
        return kUnsavedExhausted;
      case SaveSlots::Failure::Closed:
        return kUnsavedClosed;
      case SaveSlots::Failure::Changed:
        return kUnsavedChanged;
      case SaveSlots::Failure::None:
      case SaveSlots::Failure::Storage:
        break;
    }
    return kUnsavedStorage;
  }

  // Leaves this role (what wasn't saved is dropped: the player chose to).
  void leave(MenuEntry entry) {
    roleLoaded = false;
    roleIndex = -1;
    dropRole();
    // What was made for the role doesn't outlive it (issue #31): its state,
    // what the slots keep of it, the questions that let the player leave or
    // play on from a save that can be read, its id, and progress held only
    // in memory. On the device most of these were allocated after the
    // role's content loaded, so kept, they could split the free memory the
    // next role needs in one piece. (Vectors free on move-assignment;
    // strings are swapped, because libstdc++ keeps a string's buffer when a
    // shorter one is assigned.) The error screen's texts stay until the next
    // error replaces them, and the screen's rows keep the capacity of the
    // longest screen shown.
    state = RoleState{};
    slots.close();
    std::string().swap(confirmText);
    std::string().swap(consent.readable);
    consent.slot = -1;
    std::string(options.roleId).swap(chosenRole);
    carried.reset();
    saveFailed = false;
    if (entry == MenuEntry::ChooseAdventure) {
      returnToLibrary();
    } else {
      selected = 0;
      showTitle();
    }
  }

  void showUnreadableSaves() {
    // What would help: a retry once the card reads again, or a newer
    // version of the game for a file this one keeps but can't read
    // (ADR-0004, amendment of 2026-12-13).
    switch (slots.problem()) {
      case SaveSlots::Problem::LaterFormat:
        showSavesError("Save file " + slots.unreadablePath() +
                       " is from a newer version of the game, which may be needed to play on from it. Your saved "
                       "progress is left untouched.");
        return;
      case SaveSlots::Problem::TooLarge:
        showSavesError("Save file " + slots.unreadablePath() +
                       " is too large for this version of the game. It may be from a newer version, which may be "
                       "needed to play on from it. Your saved progress is left untouched.");
        return;
      case SaveSlots::Problem::None:
      case SaveSlots::Problem::ReadFailed:
        break;
    }
    showSavesError("Save file " + slots.unreadablePath() +
                   " can't be read. Your saved progress is left untouched until it can be.");
  }

  // An error about the saves, not the content: its screen also offers the
  // menu, whose Restart is the deliberate way out of a damaged save file.
  void showSavesError(std::string message) {
    error = std::move(message);
    showError();
    savesError = true;
  }

  // Asks each storage to re-establish access before anything is read again
  // (Storage::refresh): once per request, the content's first. One object
  // serving both is asked once.
  bool refreshStorage() {
    if (!content.refresh()) {
      error = kContentUnavailable;
      return false;
    }
    if (&saves != &content && !saves.refresh()) {
      error = kSavesUnavailable;
      return false;
    }
    return true;
  }

  // Game::reloadContent(), and Enter on the error screen: one request, one
  // attempt. Nothing retries by itself. A failed attempt on the error screen
  // says how many have failed, so the player sees each key press was tried.
  void reloadContent() {
    const bool retrying = screen == ScreenId::Error;
    reload();
    if (screen != ScreenId::Error) {
      failedRetries = 0;
      return;
    }
    failedRetries = retrying ? failedRetries + 1 : 0;
    if (failedRetries > 0) {
      retryNotice = "Still failing after " + std::to_string(failedRetries) +
                    (failedRetries == 1 ? " retry." : " retries.");
      errorNotice = retryNotice;
      rebuild();
    }
  }

  void reload() {
    std::optional<PortableState> keep = carried;
    if (roleLoaded) {
      keep = toPortable(*role, state);
    }
    // The role's content goes before anything is read again, so the old
    // model and a fresh adventure.toml parse are never resident together;
    // `keep` holds the progress by name.
    dropRole();
    adventureLoaded = false;
    roleLoaded = false;
    roleIndex = -1;
    dirty = true;
    if (options.library && adventureDir.empty()) {
      // No adventure chosen: list them again.
      if (refreshStorage()) {
        showLibrary({});
      } else {
        showError();
      }
      return;
    }
    // Keep the progress in memory on any failure, so fixing the problem and
    // trying again picks up where the player was.
    if (!refreshStorage() || !loadCurrentAdventure()) {
      carried = keep;
      showError();
      return;
    }
    adventureLoaded = true;
    const int index = chosenRole.empty() ? -1 : adventure.findRole(chosenRole);
    if (index < 0) {
      if (!options.roleId.empty()) {
        carried = keep;
        error = contentPath(adventureDir, "adventure.toml") + ": there is no role '" + chosenRole + "'";
        showError();
      } else {
        // The role chosen on the title screen is gone: choose again. What
        // it held in memory goes with it (it never moves to another role),
        // and the player is told if any of it couldn't be saved (U3).
        const bool dropped = keep && saveFailed;
        carried.reset();
        saveFailed = false;
        chosenRole.clear();
        showTitle();
        if (dropped) {
          showMessage(kDroppedRoleGone, adventure.title, ScreenId::Title, false);
        }
      }
      return;
    }
    const RoleInfo& info = adventure.roles[static_cast<std::size_t>(index)];
    // Progress belongs to the saves it came from: one adventure id and one
    // role id, and it never moves to another (ADR-0004, review round 4, R4).
    // The slots are open for the progress in memory; if they aren't for this
    // id (the adventure's id changed), the role starts as if just chosen,
    // from its own saves, and the progress stays on the card under the old
    // id. What couldn't be saved there is dropped, and the player is told.
    // The same with nothing in memory (the first load failed).
    if (!keep || !slots.isFor(adventure.id, info.id)) {
      const bool dropped = keep && saveFailed;
      carried.reset();
      saveFailed = false;
      startRole(index);
      if (dropped) {
        tellProgressDropped();
      }
      return;
    }
    roleIndex = index;
    if (!openRole(info)) {
      carried = keep;
      showError();
      return;
    }
    // Keep the in-memory state: it is as new as any save. The save
    // bookkeeping stays too: re-reading the slots would only replace what
    // the last verified save established with whatever the card returns now
    // (review round 1, T4), and the next save checks the slots anyway (R2).
    RoleState next = fromPortable(*role, *keep);
    SceneLease first;
    if (!holdScene(next.scene, first)) {
      carried = keep;  // nothing changed: the next attempt starts from it again
      return;
    }
    roleLoaded = true;
    carried.reset();
    state = std::move(next);
    current = std::move(first);
    enterScene(true);
  }

  // After a reload that found the adventure's id changed under progress that
  // couldn't be saved: the role has started as if just chosen (its scene,
  // the unreadable save's notice, or an error); say what was lost, and where
  // play goes on only where it does (U9).
  void tellProgressDropped() {
    if (screen == ScreenId::Error) {
      error += ' ';
      error += kDroppedIdChanged;
      errorDisplay = normalizeLine(error);
      rebuild();
      return;
    }
    droppedText.assign(kDroppedIdChanged);
    if (screen == ScreenId::Message) {
      droppedText += ' ';
      droppedText += messageText;  // the unreadable save's notice says where play goes on
    } else {
      droppedText += startedFrom == SaveSlots::Found::Record ? kDroppedGoesOn : kDroppedStartsOver;
    }
    showMessage(droppedText, adventure.title, ScreenId::Scene, true);
  }

  // Starts the role over only if the fresh state is saved: otherwise the
  // old progress would come back after a restart, so nothing changes and the
  // screen says so (review round 1, T3). Every confirmed restart is the
  // player's consent to lose this role's progress on this card, whatever
  // the slots hold, so it writes over them even after a change or a read
  // that failed (SaveSlots::restart, review round 5, P3).
  // `warnedOfKept`: from the menu's confirmation, whether it warned of a file
  // a newer version may have written (kConfirmRestartKept); null for a reset
  // the platform asks for itself (Game::resetProgress).
  bool resetProgress(const bool* warnedOfKept = nullptr) {
    dirty = true;
    if (chosenRole.empty()) {
      return false;  // no role chosen: nothing to reset
    }
    if (roleLoaded) {
      const RoleState fresh = freshState(*role);
      // A restart can come from the platform at any screen (the simulator's
      // reset): a move's message may still hold its source, and a source with
      // two scene slots needs that one for the start scene.
      // Every path below rebuilds the screen, so the message's views die
      // before anything draws.
      messageSource.reset();
      // Acquire before commit: the start scene must be resident before the
      // slots are written, or a restart could save a state nothing can show.
      SceneLease startScene;
      if (!holdScene(fresh.scene, startScene)) {
        return false;  // nothing written; the error screen says why
      }
      if (!savesReachable()) {
        savesStale = true;
        notice = kResetFailed;  // nothing was written
        showMessage(notice, scene().title(), ScreenId::Scene, false);
        return false;
      }
      SaveSlots::Restarted restarted = slots.restart(toPortable(*role, fresh));
      if (!restarted.done) {
        savesStale = true;  // a write failed: refresh before the next one
        // A record kept that isn't the one this game last saved or loaded
        // leaves the progress being played in doubt (closeout review, P-A).
        restarted.unknown = restarted.unknown || (restarted.kept && !restarted.keptLatest);
        // Unless the newest save is untouched and nothing can load in its
        // place, the card may no longer hold the progress being played: say
        // saving failed, so leaving asks first (closeout review N2).
        if (!restarted.kept || restarted.unknown) {
          saveFailed = true;
        }
        restartText = std::string(kRestartFailed) + slots.unreadablePath() + std::string(kRestartFailedEnd) +
                      std::string(restartTail(restarted, kRestartAsItWas));
        showMessage(restartText, scene().title(), ScreenId::Scene, false);
        return false;
      }
      state = fresh;
      current = std::move(startScene);
      messageSource.reset();
      saveFailed = false;
      savesStale = false;
      enterScene(true);
      return true;
    }
    // The error screen: the role's content didn't load, or its saves
    // couldn't be read. Progress kept from before a failed reload must not
    // come back after a reset, so reset the slots now if the adventure tells
    // where they are, and forget the kept progress; the role then starts
    // fresh once its content loads.
    // A restart from here reads and writes the slots: a card put back since
    // the error was shown must be remounted first, or it reads as damaged,
    // and the adventure must still be the one the restart was confirmed for.
    if (adventureLoaded && adventure.findRole(chosenRole) >= 0 && !stillTheSameAdventure()) {
      return false;
    }
    const int index = adventureLoaded ? adventure.findRole(chosenRole) : -1;
    SaveSlots::Restarted restarted;
    if (index >= 0) {
      const RoleInfo& info = adventure.roles[static_cast<std::size_t>(index)];
      // A restart the player confirmed reads the slots again after the
      // remount: what an earlier open or a failed restart left in problem()
      // may be stale, the card having changed since. A platform's own reset
      // only aims the slots at this role.
      if (warnedOfKept != nullptr || !slots.isFor(adventure.id, info.id)) {
        PortableState ignored;
        slots.open(adventure.id, info.id, ignored);  // reads only; writes nothing
      }
      // The restart acts on what the slots hold now, read after the remount.
      // A newer version's file the confirmation didn't warn of wasn't part of
      // the player's consent (ADR-0004, amendment of 2026-12-13; review B1-2).
      if (warnedOfKept != nullptr && !*warnedOfKept &&
          (slots.problem() == SaveSlots::Problem::LaterFormat || slots.problem() == SaveSlots::Problem::TooLarge)) {
        showUnreadableSaves();
        errorNotice = kRestartNotWarned;
        rebuild();
        return false;
      }
      PortableState fresh;
      fresh.scene = info.start;
      restarted = slots.restart(fresh);
    }
    if (restarted.done) {
      carried.reset();
    }
    if (restarted.done && savesError) {
      startRole(index);  // only the saves were in the way
      return true;
    }
    if (index >= 0 && !restarted.done && savesError) {
      showSavesError(std::string(kSavesDamaged) + slots.unreadablePath() + std::string(kSavesDamagedEnd) +
                     std::string(restartTail(restarted, kRestartKept)));
      return false;
    }
    if (index >= 0 && !restarted.done) {
      restartText = std::string(kRestartFailed) + slots.unreadablePath() + std::string(kRestartFailedEnd) +
                    std::string(restartTail(restarted, kRestartAsItWas));
    }
    errorNotice = restarted.done ? kResetPending : index >= 0 ? std::string_view(restartText) : kResetUnreachable;
    if (screen == ScreenId::Error || screen == ScreenId::Menu) {
      screen = ScreenId::Error;  // the menu's Restart comes back here
      rebuild();
    }
    return restarted.done;
  }

  // What a restart that wasn't done leaves on the card, said truthfully:
  // `kept` when the newest readable record is untouched and still the one
  // that loads.
  static std::string_view restartTail(const SaveSlots::Restarted& r, std::string_view kept) {
    if (r.kept) {
      return r.unknown ? kRestartKeptUnknown : kept;
    }
    return r.freshLeft ? kRestartFreshLeft : std::string_view();
  }

  // Whether the record the consent would play on from is the role's start:
  // its start scene, no flags, no items.
  bool readableIsStart() const {
    const int index = adventureLoaded ? adventure.findRole(chosenRole) : -1;
    SaveRecord record;
    return index >= 0 &&
           decodeSaveRecord(consent.readable, adventure.id, chosenRole, record) &&
           record.state.scene == adventure.roles[static_cast<std::size_t>(index)].start && record.state.flags.empty() &&
           record.state.items.empty();
  }

  // The saves error's "Use the save that can still be read", confirmed: the
  // role loads from the slot that can be read, and its next save replaces
  // the one that can't. Like a restart from that error, it remounts the card
  // first, so a card put back since is read afresh.
  void playFromReadable() {
    // The entry is offered only on this role's saves error, so the role is
    // there; a card that can't be remounted, or holds another adventure
    // now, is reported as for a restart.
    if (!adventureLoaded || adventure.findRole(chosenRole) < 0) {
      error = kSavesUnavailable;
      showError();
      return;
    }
    if (stillTheSameAdventure()) {
      startRole(adventure.findRole(chosenRole), &consent);
    }
  }

  // After a write to the saves failed (a save, or a restart), the card may
  // have been pulled and put back, which leaves a stale mount: the next
  // attempt refreshes the saves storage once first. One refresh per attempt,
  // never a loop or a timer; if the storage still can't be reached, nothing
  // is written.
  bool savesReachable() { return !savesStale || saves.refresh(); }

  void persist() {
    saveFailed = !(savesReachable() && slots.save(toPortable(*role, state)));
    savesStale = saveFailed;
  }

  // The scene being played: held by `current` while the role is loaded
  // (never read without the hold).
  const SceneRef& scene() const {
    assert(current.held());
    return current.ref();
  }

  // ---- the content seam (role_source.hpp) ---------------------------------

  // Every lease first, then the source: a lease never outlives its source.
  void dropRole() {
    messageSource.reset();
    current.reset();
    role.reset();
  }

  bool readsPackages() const {
#if defined(TANDEM_TEST_HOOKS)
    if (compiledRolesForTests()) {
      return true;
    }
#endif
    return options.compiledRoles;
  }

  // Opens the role's content: its TOML file parsed into the model, or with
  // Options::compiledRoles its compiled package read whole (ImageSource).
  // Loading writes nothing. False with `error` set.
  bool openRole(const RoleInfo& info) {
    dropRole();
    if (readsPackages()) {
      if (!openPackage(info)) {
        return false;
      }
    } else {
      RoleContent model;
      if (!loadRole(content, adventure, info, model, error)) {
        return false;
      }
      role = std::make_unique<ModelSource>(std::move(model), info.file);
    }
#if defined(TANDEM_TEST_HOOKS)
    if (RoleSourceWrapper wrap = roleSourceWrapperForTests()) {
      role = wrap(std::move(role));
      assert(role && "a test's source wrapper must return a source");
    }
#endif
    return true;
  }

  // The role's compiled package, "<stem>.tpk" beside its "<stem>.toml". Its
  // identity must be what adventure.toml says the role is: a package
  // compiled for another adventure, role or start would play the wrong
  // content and file its saves under the wrong ids.
  bool openPackage(const RoleInfo& info) {
    const std::string file = packageFileFor(info.file);
    auto image = std::make_unique<ImageSource>();
    pkg::Problem why = pkg::Problem::None;
    if (image->open(content, adventure.dir, file, pkg::Limits{}, why)) {
      const pkg::Global& g = image->global();
      if (g.adventureId() == adventure.id && g.roleId() == info.id && g.sceneId(g.counts().start) == info.start) {
        role = std::move(image);
        return true;
      }
      why = pkg::Problem::WrongRole;
    }
    error = contentPath(adventure.dir, file) + ": " + pkg::describe(why);
    return false;
  }

  // Holds `scene` in `out`, before anything changes (acquire before
  // commit). The TOML model can't fail. A source that reads storage in play
  // can: then the role stops on the error screen with its progress kept in
  // memory, exactly as a failed reload keeps it; nothing was applied or
  // saved, and Enter (refresh, reload) carries on from it.
  bool holdScene(std::uint16_t scene, SceneLease& out) {
    std::string why;
    if (role->acquire(scene, out, why)) {
      return true;
    }
    error = contentPath(adventure.dir, std::string(role->file())) + ": " + why;
    if (roleLoaded) {
      carried = toPortable(*role, state);
    }
    roleLoaded = false;
    dropRole();
    showError();
    return false;
  }

  // ---- screens ----------------------------------------------------------

  void showTitle() {
    screen = ScreenId::Title;
    selected = std::max(0, std::min(selected, static_cast<int>(adventure.roles.size()) - 1));
    rebuild();
  }

  void enterScene(bool reveal) {
    screen = scene().ending() ? ScreenId::Ending : ScreenId::Scene;
    scroll = 0;
    rebuild();
    if (reveal) {
      startReveal();
    }
  }

  void openActions(bool keepSelection) {
    screen = ScreenId::Actions;
    scroll = 0;
    visibleActions(scene(), state, visible);
    if (!keepSelection) {
      selected = 0;
    }
    selected = std::max(0, std::min(selected, static_cast<int>(visible.size()) - 1));
    rebuild();
  }

  void openPrompt(int action) {
    screen = ScreenId::Prompt;
    promptAction = action;
    inputLength = 0;
    scroll = 0;
    rebuild();
  }

  void showMessage(std::string_view text, std::string_view title, ScreenId after, bool revealAfter) {
    screen = ScreenId::Message;
    messageText = text;
    messageTitle = title;
    afterMessage = after;
    afterMessageReveal = revealAfter;
    rebuild();
    startReveal();
  }

  void openInventory() {
    inventoryReturn = screen;
    screen = ScreenId::Inventory;
    rebuild();
  }

  void closeInventory() {
    if (inventoryReturn == ScreenId::Actions) {
      openActions(true);
    } else {
      enterScene(false);
    }
  }

  void openMenu() {
    menuReturn = screen;
    screen = ScreenId::Menu;
    confirming = false;
    menuCount = 0;
    menu[menuCount++] = MenuEntry::Continue;
    // A save that can't be read beside one that can: the player may choose
    // to give up the first and play on from the second (review round 4, R1).
    if (menuReturn == ScreenId::Error && savesError && slots.hasReadableRecord()) {
      menu[menuCount++] = MenuEntry::PlayReadable;
    }
    // From the error screen, Restart only for saves that can't be read: it
    // is the way out of a damaged save file. A content error has nothing to
    // restart.
    if (menuReturn != ScreenId::Error || savesError) {
      menu[menuCount++] = MenuEntry::Restart;
    }
    // Another role only when the player chose this one; a platform that
    // fixed the role (one device, one role) keeps it. Not from the error
    // screen: progress held only in memory would be dropped.
    if (options.roleId.empty() && menuReturn != ScreenId::Error) {
      menu[menuCount++] = MenuEntry::ChooseRole;
    }
    if (options.library) {
      menu[menuCount++] = MenuEntry::ChooseAdventure;
    }
    selected = 0;
    scroll = 0;
    rebuild();
  }

  void onMenu(Command command, std::uint8_t number) {
    if (confirming) {
      if (command == Command::Confirm && confirmEntry == MenuEntry::PlayReadable) {
        confirming = false;
        playFromReadable();
      } else if (command == Command::Confirm && confirmEntry != MenuEntry::Restart) {
        confirming = false;
        leave(confirmEntry);  // without the progress that couldn't be saved
      } else if (command == Command::Confirm) {
        confirming = false;
        resetProgress(&restartWarnedOfKept);  // enters the start scene, or says why it couldn't
      } else if (command == Command::Back) {
        confirming = false;
        rebuild();
      }
      return;
    }
    if (command == Command::Back) {
      closeMenu();
      return;
    }
    onList(command, number, menuCount);
  }

  void closeMenu() {
    if (menuReturn == ScreenId::Error) {
      screen = ScreenId::Error;  // the error, its notice and its menu as they were
      rebuild();
    } else {
      enterScene(false);
    }
  }

  void pickMenu(int index) {
    switch (menu[static_cast<std::size_t>(index)]) {
      case MenuEntry::Continue:
        closeMenu();
        break;
      case MenuEntry::PlayReadable:
        // So does giving up a save that can't be read: it names the file.
        confirming = true;
        confirmEntry = MenuEntry::PlayReadable;
        // What the confirmation names is what the consent covers.
        consent = slots.consent();
        confirmText = std::string(kConfirmPlayReadable);
        if (readableIsStart()) {
          confirmText += kConfirmReadableIsStart;
        }
        confirmText += slots.unreadablePath();
        confirmText += kConfirmPlayReadableEnd;
        rebuild();
        break;
      case MenuEntry::Restart:
        // Losing progress takes a second, deliberate key press.
        confirming = true;
        confirmEntry = MenuEntry::Restart;
        confirmText = std::string(kConfirmRestart);
        restartWarnedOfKept =
            menuReturn == ScreenId::Error && savesError &&
            (slots.problem() == SaveSlots::Problem::LaterFormat || slots.problem() == SaveSlots::Problem::TooLarge);
        if (restartWarnedOfKept) {
          confirmText += kConfirmRestartKept;
        }
        rebuild();
        break;
      case MenuEntry::ChooseRole:
      case MenuEntry::ChooseAdventure:
        leaveTo(menu[static_cast<std::size_t>(index)]);  // its own slots keep its progress
        break;
    }
  }

  void showError() {
    ++errorsShown;  // a new error, or the same one again after a failed retry (Cue::Problem)
    screen = ScreenId::Error;
    savesError = false;
    errorNotice = {};
    // Messages may quote raw content; show them in the font's alphabet.
    errorDisplay = normalizeLine(error);
    rebuild();
  }

  void continueAfterMessage() {
    switch (afterMessage) {
      case ScreenId::Actions:
        openActions(true);
        break;
      case ScreenId::Prompt:
        openPrompt(promptAction);
        break;
      case ScreenId::Title:
        showTitle();
        break;
      default:
        enterScene(afterMessageReveal);
        break;
    }
    // The next screen is built from the current scene: the source of the
    // message may go now, not before.
    messageSource.reset();
  }

  // ---- actions ----------------------------------------------------------

  void choose(std::uint16_t actionIndex) {
    const ActionRef action = scene().action(actionIndex);
    if (action.isPrompt()) {
      openPrompt(actionIndex);
      return;
    }
    perform(action);
  }

  // Applies a chosen (or correctly answered) action: its effects, a save if
  // anything changed, then its text, then the move (spec, "Actions").
  void perform(const ActionRef& action) {
    const int target = action.gotoScene();
    const bool moves = target >= 0;
    // Acquire before commit: the destination is resident before any effect
    // is applied or saved, so a scene that can't be read never becomes the
    // newest save's scene.
    SceneLease destination;
    if (moves && !holdScene(static_cast<std::uint16_t>(target), destination)) {
      return;  // nothing applied, nothing saved; the error screen says why
    }
    const std::string_view title = scene().title();
    const std::string_view text = action.text();
    if (applyAction(action, state)) {
      persist();
    }
    if (moves) {
      // The message shows the source's text and title after the move: the
      // source stays held until the message closes.
      messageSource = std::move(current);
      current = std::move(destination);
    }
    // Without a goto the player returns to the scene, which shows any
    // details the action changed; text already seen isn't revealed again.
    if (!text.empty()) {
      showMessage(text, title, ScreenId::Scene, moves);
    } else {
      enterScene(moves);
      messageSource.reset();
    }
  }

  // An empty answer never gets here: Enter on it goes back (goesBack).
  void submitAnswer() {
    const ActionRef action = scene().action(static_cast<std::size_t>(promptAction));
    if (answerAccepted(action, std::string_view(input, inputLength))) {
      cues.push(Cue::Accepted);
      perform(action);
    } else {
      // A wrong answer changes nothing; the prompt comes back, empty.
      cues.push(Cue::Rejected);
      showMessage(action.wrongText(), scene().title(), ScreenId::Prompt, false);
    }
  }

  // ---- input ------------------------------------------------------------

  void handleKey(const KeyEvent& event) {
    if (revealing) {
      // Any key finishes the reveal at once, and does nothing else.
      revealing = false;
      revealShown = revealTotal;
      dirty = true;
      return;
    }
    std::uint8_t number = 0;
    const InputMode mode = screen == ScreenId::Prompt ? InputMode::TextEntry : InputMode::Navigate;
    const Command command = commandFor(mode, event, number);
    switch (screen) {
      case ScreenId::Library:
        onList(command, number, static_cast<int>(library.entries.size()));
        break;
      case ScreenId::Title:
        if (command == Command::Back && options.library) {
          returnToLibrary();  // no role chosen yet: nothing to keep
        } else {
          onList(command, number, static_cast<int>(adventure.roles.size()));
        }
        break;
      case ScreenId::Scene:
        if (command == Command::Confirm) {
          openActions(false);
        } else if (command == Command::Inventory) {
          openInventory();
        } else if (command == Command::Back) {
          openMenu();
        } else {
          scrollBy(command);
        }
        break;
      case ScreenId::Actions:
        if (command == Command::Back) {
          enterScene(false);
        } else if (command == Command::Inventory) {
          openInventory();
        } else {
          onList(command, number, static_cast<int>(visible.size()));
        }
        break;
      case ScreenId::Prompt:
        onPrompt(command, event.ch);
        break;
      case ScreenId::Message:
        if (isScroll(command)) {
          scrollBy(command);
        } else {
          continueAfterMessage();
        }
        break;
      case ScreenId::Inventory:
        if (command == Command::Back || command == Command::Confirm || command == Command::Inventory) {
          closeInventory();
        } else {
          scrollBy(command);
        }
        break;
      case ScreenId::Ending:
        if (command == Command::Inventory) {
          openInventory();
        } else if (command == Command::Back) {
          openMenu();
        } else {
          scrollBy(command);
        }
        break;
      case ScreenId::Menu:
        onMenu(command, number);
        break;
      case ScreenId::Error:
        if (command == Command::Confirm) {
          reloadContent();  // one key press, one attempt
        } else if (command == Command::Back && (savesError || options.library)) {
          // A saves error's Restart is the way out of a damaged save file;
          // in the library, any error can lead to another adventure.
          openMenu();
        } else {
          scrollBy(command);
        }
        break;
    }
  }

  static bool isScroll(Command c) {
    return c == Command::Up || c == Command::Down || c == Command::PageUp || c == Command::PageDown;
  }

  // The title's roles and the actions menu: move, pick by number, confirm.
  void onList(Command command, std::uint8_t number, int count) {
    int pick = -1;
    if (command == Command::Up && selected > 0) {
      --selected;
      keepSelectionVisible();
      dirty = true;
    } else if (command == Command::Down && selected + 1 < count) {
      ++selected;
      keepSelectionVisible();
      dirty = true;
    } else if (command == Command::Pick && number <= count) {
      pick = number - 1;
    } else if (command == Command::Confirm && count > 0) {
      pick = selected;
    } else {
      scrollBy(command);  // a list longer than the screen, at its ends
    }
    if (pick < 0) {
      return;
    }
    selected = pick;
    if (screen == ScreenId::Library) {
      chooseAdventure(pick);
    } else if (screen == ScreenId::Title) {
      chooseRole(pick);
    } else if (screen == ScreenId::Menu) {
      pickMenu(pick);
    } else {
      choose(visible[static_cast<std::size_t>(pick)]);
    }
  }

  void onPrompt(Command command, char ch) {
    const ActionRef action = scene().action(static_cast<std::size_t>(promptAction));
    switch (command) {
      case Command::Type:
        // Spaces are always welcome up to the line's length; max_length
        // limits only the other characters (spec, "max_length").
        if (inputLength < kMaxInputChars && (ch == ' ' || nonSpaceLength({input, inputLength}) < action.maxLength())) {
          input[inputLength++] = ch;
          rebuild();
        }
        break;
      case Command::Erase:
        if (inputLength > 0) {
          --inputLength;
          rebuild();
        }
        break;
      case Command::Confirm:
        if (goesBack(command)) {
          openActions(true);
        } else {
          submitAnswer();
        }
        break;
      case Command::Back:
        openActions(true);
        break;
      default:
        scrollBy(command);
        break;
    }
  }

  // Whether `command` leaves this screen the way Back does: Escape, or Enter
  // on an empty answer. On the Cardputer the bare ` types at a prompt and
  // only Fn+` is Escape, so a player who can't answer yet needs a way out
  // that any keyboard has; the footer says so. Also tells the cues Back
  // from the rest.
  bool goesBack(Command command) const {
    return command == Command::Back || (screen == ScreenId::Prompt && command == Command::Confirm && inputLength == 0);
  }

  void scrollBy(Command command) {
    const int maxScroll = std::max(0, static_cast<int>(lines.size()) - kBodyRows);
    int next = scroll;
    if (command == Command::Up) {
      next = std::max(0, scroll - 1);
    } else if (command == Command::Down) {
      next = std::min(maxScroll, scroll + 1);
    } else if (command == Command::PageUp) {
      next = std::max(0, scroll - (kBodyRows - 1));
    } else if (command == Command::PageDown) {
      next = std::min(maxScroll, scroll + (kBodyRows - 1));
    }
    if (next != scroll) {
      scroll = next;
      dirty = true;
    }
  }

  void keepSelectionVisible() {
    if (selected == 0) {
      scroll = 0;  // also shows any header above the first entry
      return;
    }
    int first = -1;
    int last = -1;
    for (std::size_t i = 0; i < lines.size(); ++i) {
      if (lines[i].entry == selected) {
        if (first < 0) {
          first = static_cast<int>(i);
        }
        last = static_cast<int>(i);
      }
    }
    if (first < 0) {
      return;
    }
    if (last >= scroll + kBodyRows) {
      scroll = last - kBodyRows + 1;
    }
    if (first < scroll) {
      scroll = first;
    }
  }

  // ---- typewriter -------------------------------------------------------

  void startReveal() {
    revealTotal = 0;
    for (const Line& line : lines) {
      revealTotal += line.length;
    }
    revealShown = 0;
    revealMs = 0;
    revealPacer.restart();
    revealing = adventure.textSpeed > 0 && revealTotal > 0;
    if (!revealing) {
      revealShown = revealTotal;
    }
    dirty = true;
  }

  void tick(std::uint32_t elapsedMs) {
    if (!revealing) {
      return;
    }
    // Capped so the product below can't overflow: at 1 char/s this many ms
    // already reveal everything.
    const std::uint64_t cap = static_cast<std::uint64_t>(revealTotal) * 1000u;
    revealMs = std::min(cap, revealMs + elapsedMs);
    std::uint64_t shown = revealMs * adventure.textSpeed / 1000u;
    if (shown >= revealTotal) {
      shown = revealTotal;
      revealing = false;
      dirty = true;  // the footer hint changes
    }
    if (shown != revealShown) {
      revealShown = static_cast<std::uint32_t>(shown);
      followReveal();
      dirty = true;
      if (revealPacer.due(revealMs)) {
        cues.push(Cue::Reveal);
      }
    }
  }

  // Scrolls so the row being revealed stays on screen.
  void followReveal() {
    std::uint32_t total = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
      total += lines[i].length;
      if (lines[i].length > 0 && total >= revealShown) {
        const int row = static_cast<int>(i);
        if (row >= scroll + kBodyRows) {
          scroll = row - kBodyRows + 1;
        }
        return;
      }
    }
  }

  // ---- layout -----------------------------------------------------------

  void rebuild() {
    lines.clear();
    const Line text;
    Line dim;
    dim.style = Style::Dim;
    switch (screen) {
      case ScreenId::Library:
        appendText(kChooseAdventure, dim, lines);
        for (std::size_t i = 0; i < library.entries.size(); ++i) {
          // One row each, so a full library needs little scrolling; an
          // unplayable entry is dimmed, and its label says why.
          Line entry;
          entry.style = library.entries[i].playable() ? Style::Heading : Style::Dim;
          entry.indent = static_cast<std::uint8_t>(numberColumns(library.entries.size()));
          entry.entry = static_cast<std::int16_t>(i);
          entry.number = static_cast<std::uint8_t>(std::min<std::size_t>(i + 1, 99));
          appendText(library.entries[i].label, entry, lines);
        }
        break;
      case ScreenId::Title:
        appendText(kChooseRole, dim, lines);
        for (std::size_t i = 0; i < adventure.roles.size(); ++i) {
          appendBlank(lines);
          Line name;
          name.style = Style::Heading;
          name.indent = static_cast<std::uint8_t>(numberColumns(adventure.roles.size()));
          name.entry = static_cast<std::int16_t>(i);
          name.number = static_cast<std::uint8_t>(std::min<std::size_t>(i + 1, 99));
          appendText(adventure.roles[i].name, name, lines);
          Line description = name;
          description.style = Style::Dim;
          description.number = 0;
          appendText(adventure.roles[i].description, description, lines);
        }
        break;
      case ScreenId::Scene:
      case ScreenId::Ending:
        appendText(scene().text(), text, lines);
        for (std::size_t d = 0; d < scene().detailCount(); ++d) {
          if (conditionsHold(state, scene().detailShowIf(d))) {
            appendBlank(lines);
            appendText(scene().detailText(d), text, lines);
          }
        }
        break;
      case ScreenId::Actions:
        if (visible.empty()) {
          appendText(kNothingToDo, dim, lines);
        }
        for (std::size_t k = 0; k < visible.size(); ++k) {
          Line entry;
          entry.indent = static_cast<std::uint8_t>(numberColumns(visible.size()));
          entry.entry = static_cast<std::int16_t>(k);
          entry.number = static_cast<std::uint8_t>(std::min<std::size_t>(k + 1, 99));
          appendText(scene().action(visible[k]).label(), entry, lines);
        }
        break;
      case ScreenId::Prompt: {
        appendText(scene().action(static_cast<std::size_t>(promptAction)).prompt(), text, lines);
        appendBlank(lines);
        // "> " + the answer so far + a cursor.
        std::size_t n = 0;
        inputRow[n++] = '>';
        inputRow[n++] = ' ';
        for (std::size_t i = 0; i < inputLength; ++i) {
          inputRow[n++] = input[i];
        }
        inputRow[n++] = '_';
        Line row;
        row.style = Style::Input;
        row.text = inputRow;
        row.length = static_cast<std::uint16_t>(n);
        lines.push_back(row);
        break;
      }
      case ScreenId::Message:
        appendText(messageText, text, lines);
        break;
      case ScreenId::Inventory: {
        bool any = false;
        for (std::size_t i = 0; i < role->itemCount(); ++i) {
          if (state.items[i] == 0) {
            continue;
          }
          if (any) {
            appendBlank(lines);
          }
          any = true;
          Line name;
          name.style = Style::Heading;
          appendText(role->itemName(i), name, lines);
          appendText(role->itemDescription(i), text, lines);
        }
        if (!any) {
          appendText(kCarryingNothing, dim, lines);
        }
        break;
      }
      case ScreenId::Menu:
        if (confirming) {
          appendText(confirmText, text, lines);
          break;
        }
        for (int k = 0; k < menuCount; ++k) {
          Line entry;
          entry.indent = kNumberColumns;
          entry.entry = static_cast<std::int16_t>(k);
          entry.number = static_cast<std::uint8_t>(k + 1);
          const MenuEntry e = menu[static_cast<std::size_t>(k)];
          appendText(e == MenuEntry::Continue       ? (menuReturn == ScreenId::Error ? kMenuBack : kMenuContinue)
                     : e == MenuEntry::PlayReadable ? kMenuPlayReadable
                     : e == MenuEntry::Restart      ? kMenuRestart
                     : e == MenuEntry::ChooseRole   ? kMenuChooseRole
                                                    : kMenuChooseAdventure,
                     entry, lines);
        }
        break;
      case ScreenId::Error:
        appendText(errorDisplay, text, lines);
        if (!errorNotice.empty()) {
          appendBlank(lines);
          appendText(errorNotice, dim, lines);
        }
        break;
    }
    if (screen == ScreenId::Library || screen == ScreenId::Title || screen == ScreenId::Actions ||
        screen == ScreenId::Menu) {
      keepSelectionVisible();
    } else if (screen != ScreenId::Scene && screen != ScreenId::Ending && screen != ScreenId::Prompt) {
      scroll = 0;
    }
    scroll = std::min(scroll, std::max(0, static_cast<int>(lines.size()) - kBodyRows));
    revealing = false;
    revealShown = revealTotal = 0;
    dirty = true;
  }

  std::string_view titleText() const {
    switch (screen) {
      case ScreenId::Library:
        return kLibraryTitle;
      case ScreenId::Title:
        return adventure.title;
      case ScreenId::Message:
        return messageTitle;
      case ScreenId::Inventory:
        return kInventoryTitle;
      case ScreenId::Error:
        return kErrorTitle;
      case ScreenId::Menu:
        return kMenuTitle;
      default:
        return scene().title();
    }
  }

  const char* footerText(bool& warning) const {
    warning = false;
    // A failed save shows at once, before a reveal's hint and on the
    // action's own message, as its Problem cue sounds; and until a save
    // succeeds.
    if (saveFailed && (screen == ScreenId::Scene || screen == ScreenId::Actions || screen == ScreenId::Ending ||
                       screen == ScreenId::Message)) {
      warning = true;
      return hints::kSaveFailed;
    }
    if (revealing) {
      return hints::kRevealing;
    }
    switch (screen) {
      case ScreenId::Library:
        return hints::kLibrary;
      case ScreenId::Title:
        return options.library ? hints::kTitleInLibrary : hints::kTitle;
      case ScreenId::Scene:
        return hints::kScene;
      case ScreenId::Actions:
        return hints::kActions;
      case ScreenId::Prompt:
        return hints::kPrompt;
      case ScreenId::Message:
        return hints::kMessage;
      case ScreenId::Inventory:
        return hints::kInventory;
      case ScreenId::Ending:
        return hints::kEnding;
      case ScreenId::Error:
        return savesError || options.library ? hints::kErrorMenu : hints::kError;
      case ScreenId::Menu:
        return !confirming                                  ? hints::kMenu
               : confirmEntry == MenuEntry::PlayReadable      ? hints::kConfirmReadable
               : confirmEntry != MenuEntry::Restart           ? hints::kConfirmLeave
               : menuReturn == ScreenId::Error                ? hints::kConfirmFromError
                                                              : hints::kConfirm;
    }
    return "";
  }

  bool isSelected(const Line& line) const {
    return line.entry >= 0 && line.entry == selected &&
           (screen == ScreenId::Library || screen == ScreenId::Title || screen == ScreenId::Actions ||
            (screen == ScreenId::Menu && !confirming));
  }

  // Calls fn(row, line, shownLength) for each body row on screen, with the
  // typewriter applied.
  // On the prompt screen the last two rows (a gap and the input line) stay
  // at the bottom while a long prompt scrolls above them: the player must
  // always see what they type. The prompt's 120-character limit usually
  // makes this moot, but paragraph breaks can still make it tall.
  int pinnedRows() const {
    const int pinned = screen == ScreenId::Prompt ? 2 : 0;
    return static_cast<int>(lines.size()) > kBodyRows ? pinned : 0;
  }

  template <typename Fn>
  void forEachVisibleRow(Fn&& fn) const {
    std::uint64_t budget = revealing ? revealShown : UINT64_MAX;
    for (int i = 0; i < scroll && i < static_cast<int>(lines.size()); ++i) {
      const std::uint16_t len = lines[static_cast<std::size_t>(i)].length;
      budget = budget > len ? budget - len : 0;
    }
    const int pinned = pinnedRows();
    const std::size_t scrollable = lines.size() - static_cast<std::size_t>(pinned);
    for (int row = 0; row < kBodyRows - pinned; ++row) {
      const std::size_t i = static_cast<std::size_t>(scroll + row);
      if (i >= scrollable) {
        break;
      }
      const Line& line = lines[i];
      const auto len = static_cast<std::uint16_t>(std::min<std::uint64_t>(line.length, budget));
      budget -= len;
      fn(row, line, len);
    }
    for (int p = 0; p < pinned; ++p) {
      const Line& line = lines[scrollable + static_cast<std::size_t>(p)];
      fn(kBodyRows - pinned + p, line, line.length);
    }
  }

  void render(Framebuffer& frame) {
    frame.fill(palette::kBackground);

    const Rgb565 bar = screen == ScreenId::Error    ? palette::kErrorBar
                       : screen == ScreenId::Ending ? palette::kEndingBar
                                                    : palette::kTitleBar;
    fillRect(frame, 0, 0, kScreenWidth, kTitleBarHeight, bar);
    drawText(frame, kMarginX, kTitleTextY, titleText().substr(0, kColumns), palette::kTitleText);

    forEachVisibleRow([&](int row, const Line& line, std::uint16_t len) {
      const int y = kBodyTop + row * kLineHeight;
      Rgb565 color = palette::kText;
      switch (line.style) {
        case Style::Dim:
          color = palette::kDim;
          break;
        case Style::Heading:
          color = palette::kHeading;
          break;
        case Style::Input:
          color = palette::kInput;
          break;
        case Style::Text:
          break;
      }
      if (isSelected(line)) {
        fillRect(frame, 0, y, kScrollBarX - 1, kLineHeight, palette::kSelectedBack);
        // A dimmed entry (an adventure that can't be played) stays dimmed.
        color = line.style == Style::Dim ? palette::kSelectedDim : palette::kSelectedText;
      }
      if (line.number != 0) {
        char number[kWideNumberColumns];
        formatNumber(line.number, line.indent, number);
        drawText(frame, kMarginX, y, std::string_view(number, line.indent), color);
      }
      drawText(frame, kMarginX + line.indent * kGlyphWidth, y, std::string_view(line.text, len), color);
    });

    const int total = static_cast<int>(lines.size());
    if (total > kBodyRows) {
      const int trackHeight = kBodyRows * kLineHeight;
      fillRect(frame, kScrollBarX, kBodyTop, kScrollBarWidth, trackHeight, palette::kScrollTrack);
      const int thumb = std::max(4, trackHeight * kBodyRows / total);
      const int top = kBodyTop + (trackHeight - thumb) * scroll / (total - kBodyRows);
      fillRect(frame, kScrollBarX, top, kScrollBarWidth, thumb, palette::kScrollThumb);
    }

    fillRect(frame, 0, kFooterTop, kScreenWidth, kFooterHeight, palette::kFooterBack);
    bool warning = false;
    const char* footer = footerText(warning);
    drawText(frame, kMarginX, kFooterTextY, std::string_view(footer).substr(0, kColumns),
             warning ? palette::kWarning : palette::kFooterText);
    dirty = false;
  }

  std::string screenText() const {
    auto trimmed = [](std::string s) {
      while (!s.empty() && s.back() == ' ') {
        s.pop_back();
      }
      return s;
    };
    std::string out = trimmed(std::string(titleText().substr(0, kColumns)));
    std::string rows[kBodyRows];
    forEachVisibleRow([&](int row, const Line& line, std::uint16_t len) {
      std::string& r = rows[row];
      r.assign(line.indent, ' ');
      if (line.number != 0) {
        char number[kWideNumberColumns];
        formatNumber(line.number, line.indent, number);
        r.replace(0, line.indent, number, line.indent);
      }
      r.append(line.text, len);
    });
    for (const std::string& r : rows) {
      out += '\n';
      out += trimmed(r);
    }
    bool warning = false;
    out += '\n';
    out += trimmed(std::string(std::string_view(footerText(warning)).substr(0, kColumns)));
    return out;
  }

  GameSnapshot snapshot() const {
    GameSnapshot s;
    s.screen = screenName(screen);
    s.roleId = chosenRole;
    s.adventureDir = adventureDir;
    if (roleLoaded) {
      PortableState p = toPortable(*role, state);
      s.sceneId = std::move(p.scene);
      s.flags = std::move(p.flags);
      s.items = std::move(p.items);
    }
    if (screen == ScreenId::Error) {
      s.error = error;
    }
    return s;
  }

  // ---- cues -------------------------------------------------------------

  // Handles a key, then queues the cues for what it visibly changed
  // (cuesForKey). Accepted and Rejected are queued where they happen.
  void onKey(const KeyEvent& event) {
    const KeyMark before = keyMark();
    // handleKey's own reading of the key, only to tell Back from the rest.
    std::uint8_t number = 0;
    const InputMode mode = screen == ScreenId::Prompt ? InputMode::TextEntry : InputMode::Navigate;
    const bool backKey = !revealing && goesBack(commandFor(mode, event, number));
    const std::uint32_t offered = cues.offered();
    handleKey(event);
    Cue out[kMaxKeyCues];
    const std::size_t n = cuesForKey(before, keyMark(), backKey, cues.offered() != offered, out);
    for (std::size_t i = 0; i < n; ++i) {
      cues.push(out[i]);
    }
  }

  KeyMark keyMark() const {
    KeyMark m;
    m.screen = static_cast<std::uint8_t>(screen);
    m.errorsShown = errorsShown;
    m.ending = screen == ScreenId::Ending;
    m.messageMoves = screen == ScreenId::Message && afterMessage == ScreenId::Scene && afterMessageReveal;
    m.confirming = confirming;
    m.saveFailed = saveFailed;
    m.scene = roleLoaded ? static_cast<int>(state.scene) : -1;
    m.selected = selected;
    m.scroll = scroll;
    m.inputLength = inputLength;
    return m;
  }

  // ---- data -------------------------------------------------------------

  Storage& content;
  Storage& saves;  // only to refresh it; SaveSlots does the reading and writing
  SaveSlots slots;
  Options options;
  // The adventure being played: Options::adventureDir, or the one chosen in
  // the library (empty on the library screen).
  std::string adventureDir;
  Library library;  // the latest scan; empty unless Options::library
  // The role being played: fixed by Options or chosen on the title screen,
  // even while its content fails to load (platforms name windows after it).
  std::string chosenRole;

  Adventure adventure;
  bool adventureLoaded = false;
  int roleIndex = -1;
  // The role's content through the seam (role_source.hpp); the leases below
  // are declared after it, so they go first.
  std::unique_ptr<RoleSource> role;
  // The scene being played (state.scene), held while the role is loaded.
  SceneLease current;
  // An action's source scene while its result message shows: after a goto
  // the message is the source's text and title. Released once the next
  // screen is built.
  SceneLease messageSource;
  bool roleLoaded = false;
  RoleState state;
  // Progress kept across a reload that failed, until a reload succeeds.
  std::optional<PortableState> carried;
  bool saveFailed = false;

  ScreenId screen = ScreenId::Error;
  ScreenId inventoryReturn = ScreenId::Scene;
  ScreenId menuReturn = ScreenId::Scene;
  MenuEntry menu[5] = {};
  int menuCount = 0;
  bool confirming = false;  // the menu asks to confirm a restart or a leave
  MenuEntry confirmEntry = MenuEntry::Restart;  // what is being confirmed
  std::string confirmText;  // a leave's question, with the reason the save failed
  bool restartWarnedOfKept = false;  // the Restart confirmation shown warned of a kept file
  // What the player is asked to agree to by "Use the save that can still be read".
  SaveSlots::Consent consent;
  int selected = 0;
  std::vector<std::uint16_t> visible;

  // Point into the content, a constant or `notice`; all outlive the screen.
  std::string_view messageText;
  std::string_view messageTitle;
  ScreenId afterMessage = ScreenId::Scene;
  bool afterMessageReveal = false;

  int promptAction = -1;
  char input[kMaxInputChars] = {};
  std::uint8_t inputLength = 0;
  char inputRow[kMaxInputChars + 3] = {};  // "> " + input + "_"

  std::string error;
  std::string errorDisplay;
  // A note under the error, such as the outcome of a reset or of a retry;
  // cleared when a new error is shown.
  std::string_view errorNotice;
  // The error is about the saves (Escape opens the menu), not the content.
  bool savesError = false;
  // The last write to the saves failed: refresh them before the next one.
  bool savesStale = false;
  // Attempts from the error screen that failed in a row, and what it says.
  int failedRetries = 0;
  std::string retryNotice;
  // Text for a message screen that isn't content (a refused reset).
  std::string_view notice;
  // What a restart that wasn't done says (resetProgress).
  std::string restartText;
  // The message after a reload that dropped progress (tellProgressDropped).
  std::string droppedText;
  // What the last startRole() found in the slots.
  SaveSlots::Found startedFrom = SaveSlots::Found::Nothing;

  std::vector<Line> lines;
  int scroll = 0;

  bool revealing = false;
  std::uint64_t revealMs = 0;
  std::uint32_t revealTotal = 0;
  std::uint32_t revealShown = 0;

  bool dirty = true;

  CueQueue cues;
  RevealPacer revealPacer;
  std::uint32_t errorsShown = 0;
};

Game::Game(Storage& content, Storage& saves, Options options)
    : impl_(new Impl(content, saves, std::move(options))) {}
Game::~Game() = default;

void Game::handleKey(const KeyEvent& event) { impl_->onKey(event); }
void Game::tick(std::uint32_t elapsedMs) { impl_->tick(elapsedMs); }
void Game::render(Framebuffer& frame) { impl_->render(frame); }
bool Game::needsRender() const { return impl_->dirty; }
std::size_t Game::takeCues(Cue* out, std::size_t capacity) { return impl_->cues.take(out, capacity); }
void Game::reloadContent() { impl_->reloadContent(); }
bool Game::resetProgress() { return impl_->resetProgress(); }
GameSnapshot Game::snapshot() const { return impl_->snapshot(); }
std::string Game::screenText() const { return impl_->screenText(); }

}  // namespace tandem
