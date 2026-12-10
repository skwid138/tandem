// The Game facade: screens, input, the typewriter and persistence, on top of
// the loader (loader.hpp), the rules (rules.hpp) and the save slots
// (save.hpp). See docs/architecture.md, "Screens".
//
// Memory: the content model and the save bookkeeping are allocated at load
// time. Keys and frames reuse the body's row list and the input buffer; only
// a state-changing action allocates (its save record).

#include "tandem/game.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string_view>

#include "content.hpp"
#include "draw.hpp"
#include "keys.hpp"
#include "layout.hpp"
#include "loader.hpp"
#include "rules.hpp"
#include "save.hpp"
#include "text.hpp"

namespace tandem {

using namespace detail;

namespace {

enum class ScreenId : std::uint8_t { Title, Scene, Actions, Prompt, Message, Inventory, Ending, Error };

const char* screenName(ScreenId s) {
  switch (s) {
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
constexpr std::string_view kResetFailed =
    "Couldn't start over: the saves couldn't be changed. Your progress is as it was.";
constexpr std::string_view kResetPending = "This role will start over once its content loads.";
constexpr std::string_view kResetUnreachable =
    "Can't start over until adventure.toml loads: the saves can't be found without it.";

// Enough rows for typical screens; a longer one grows the vector once.
constexpr std::size_t kReservedLines = 128;

// "N. " or "NN." for numbered entries.
void formatNumber(std::uint8_t n, char out[kNumberColumns]) {
  if (n < 10) {
    out[0] = static_cast<char>('0' + n);
    out[1] = '.';
    out[2] = ' ';
  } else {
    out[0] = static_cast<char>('0' + (n / 10) % 10);
    out[1] = static_cast<char>('0' + n % 10);
    out[2] = '.';
  }
}

}  // namespace

struct Game::Impl {
  Impl(Storage& contentStorage, Storage& savesStorage, Options opts)
      : content(contentStorage), slots(savesStorage), options(std::move(opts)), chosenRole(options.roleId) {
    lines.reserve(kReservedLines);
    visible.reserve(16);
    start();
  }

  // ---- content and role -------------------------------------------------

  void start() {
    if (!loadAdventure(content, options.adventureDir, adventure, error)) {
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
      error = contentPath(options.adventureDir, "adventure.toml") + ": there is no role '" + options.roleId + "'";
      showError();
      return;
    }
    startRole(index);
  }

  void startRole(int index) {
    roleIndex = index;
    const RoleInfo& info = adventure.roles[static_cast<std::size_t>(index)];
    chosenRole = info.id;
    if (!loadRole(content, adventure, info, role, error)) {
      showError();
      return;
    }
    roleLoaded = true;
    PortableState saved;
    switch (slots.open(adventure.id, info.id, saved)) {
      case SaveSlots::Found::Record:
        state = fromPortable(role, saved);
        enterScene(true);
        break;
      case SaveSlots::Found::Nothing:
        state = freshState(role);
        enterScene(true);
        break;
      case SaveSlots::Found::Unreadable:
        // ADR-0004: start fresh, and say so, because a save file existed.
        state = freshState(role);
        showMessage(kUnreadableSave, adventure.title, ScreenId::Scene, true);
        break;
    }
  }

  void reload() {
    std::optional<PortableState> keep = carried;
    if (roleLoaded) {
      keep = toPortable(role, state);
    }
    adventureLoaded = false;
    roleLoaded = false;
    roleIndex = -1;
    dirty = true;
    if (!loadAdventure(content, options.adventureDir, adventure, error)) {
      // Keep the progress in memory, so fixing the files and reloading
      // again picks up where the player was.
      carried = keep;
      showError();
      return;
    }
    adventureLoaded = true;
    const int index = chosenRole.empty() ? -1 : adventure.findRole(chosenRole);
    if (index < 0) {
      if (!options.roleId.empty()) {
        carried = keep;
        error = contentPath(options.adventureDir, "adventure.toml") + ": there is no role '" + chosenRole + "'";
        showError();
      } else {
        // The role chosen on the title screen is gone: choose again.
        carried.reset();
        chosenRole.clear();
        showTitle();
      }
      return;
    }
    if (!keep) {
      // Nothing in memory (the first load failed): start as usual.
      startRole(index);
      return;
    }
    roleIndex = index;
    const RoleInfo& info = adventure.roles[static_cast<std::size_t>(index)];
    if (!loadRole(content, adventure, info, role, error)) {
      carried = keep;
      showError();
      return;
    }
    roleLoaded = true;
    carried.reset();
    // Keep the in-memory state: it is as new as any save. The save
    // bookkeeping stays too, unless the adventure id changed: re-reading the
    // slots would only replace what the last verified save established with
    // whatever the card returns now (review round 1, T4).
    if (!slots.isFor(adventure.id, info.id)) {
      PortableState ignored;
      slots.open(adventure.id, info.id, ignored);
    }
    state = fromPortable(role, *keep);
    enterScene(true);
  }

  // Starts the role over only if the fresh state is saved: otherwise the
  // old progress would come back after a restart, so nothing changes and the
  // screen says so (review round 1, T3).
  bool resetProgress() {
    dirty = true;
    if (chosenRole.empty()) {
      return false;  // no role chosen: nothing to reset
    }
    if (roleLoaded) {
      const RoleState fresh = freshState(role);
      if (!slots.reset(toPortable(role, fresh))) {
        notice = kResetFailed;
        showMessage(notice, scene().title, ScreenId::Scene, false);
        return false;
      }
      state = fresh;
      saveFailed = false;
      enterScene(true);
      return true;
    }
    // The role's content didn't load (the error screen). Progress kept from
    // before a failed reload must not come back after a reset, so reset the
    // slots now if the adventure tells where they are, and forget the kept
    // progress; the role then starts fresh once its content loads.
    const int index = adventureLoaded ? adventure.findRole(chosenRole) : -1;
    bool done = false;
    if (index >= 0) {
      const RoleInfo& info = adventure.roles[static_cast<std::size_t>(index)];
      if (!slots.isFor(adventure.id, info.id)) {
        PortableState ignored;
        slots.open(adventure.id, info.id, ignored);
      }
      PortableState fresh;
      fresh.scene = info.start;
      done = slots.reset(fresh);
    }
    if (done) {
      carried.reset();
    }
    errorNotice = done ? kResetPending : index >= 0 ? kResetFailed : kResetUnreachable;
    if (screen == ScreenId::Error) {
      rebuild();
    }
    return done;
  }

  void persist() { saveFailed = !slots.save(toPortable(role, state)); }

  const Scene& scene() const { return role.scenes[state.scene]; }

  // ---- screens ----------------------------------------------------------

  void showTitle() {
    screen = ScreenId::Title;
    selected = std::max(0, std::min(selected, static_cast<int>(adventure.roles.size()) - 1));
    rebuild();
  }

  void enterScene(bool reveal) {
    screen = scene().ending ? ScreenId::Ending : ScreenId::Scene;
    scroll = 0;
    rebuild();
    if (reveal) {
      startReveal();
    }
  }

  void openActions(bool keepSelection) {
    screen = ScreenId::Actions;
    scroll = 0;
    visibleActions(role, state, visible);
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

  void showError() {
    screen = ScreenId::Error;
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
      default:
        enterScene(afterMessageReveal);
        break;
    }
  }

  // ---- actions ----------------------------------------------------------

  void choose(std::uint16_t actionIndex) {
    const Action& action = scene().actions[actionIndex];
    if (action.isPrompt) {
      openPrompt(actionIndex);
      return;
    }
    perform(action);
  }

  // Applies a chosen (or correctly answered) action: its effects, a save if
  // anything changed, then its text, then the move (spec, "Actions").
  void perform(const Action& action) {
    const std::string_view title = scene().title;
    const bool moves = action.gotoScene >= 0;
    if (applyAction(action, state)) {
      persist();
    }
    if (!action.text.empty()) {
      showMessage(action.text, title, moves ? ScreenId::Scene : ScreenId::Actions, moves);
    } else if (moves) {
      enterScene(true);
    } else {
      openActions(true);
    }
  }

  void submitAnswer() {
    if (inputLength == 0) {
      return;  // Enter on an empty line is a slip, not a wrong answer
    }
    const Action& action = scene().actions[static_cast<std::size_t>(promptAction)];
    if (answerAccepted(action, std::string_view(input, inputLength))) {
      perform(action);
    } else {
      // A wrong answer changes nothing; the prompt comes back, empty.
      showMessage(action.wrongText, scene().title, ScreenId::Prompt, false);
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
      case ScreenId::Title:
        onList(command, number, static_cast<int>(adventure.roles.size()));
        break;
      case ScreenId::Scene:
        if (command == Command::Confirm) {
          openActions(false);
        } else if (command == Command::Inventory) {
          openInventory();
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
        if (command == Command::Up || command == Command::Down) {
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
        } else {
          scrollBy(command);
        }
        break;
      case ScreenId::Error:
        break;
    }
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
    if (screen == ScreenId::Title) {
      startRole(pick);
    } else {
      choose(visible[static_cast<std::size_t>(pick)]);
    }
  }

  void onPrompt(Command command, char ch) {
    const Action& action = scene().actions[static_cast<std::size_t>(promptAction)];
    switch (command) {
      case Command::Type:
        // Spaces are always welcome up to the line's length; max_length
        // limits only the other characters (spec, "max_length").
        if (inputLength < kMaxInputChars && (ch == ' ' || nonSpaceLength({input, inputLength}) < action.maxLength)) {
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
        submitAnswer();
        break;
      case Command::Back:
        openActions(true);
        break;
      default:
        scrollBy(command);
        break;
    }
  }

  void scrollBy(Command command) {
    const int maxScroll = std::max(0, static_cast<int>(lines.size()) - kBodyRows);
    int next = scroll;
    if (command == Command::Up) {
      next = std::max(0, scroll - 1);
    } else if (command == Command::Down) {
      next = std::min(maxScroll, scroll + 1);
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
      case ScreenId::Title:
        appendText(kChooseRole, dim, lines);
        for (std::size_t i = 0; i < adventure.roles.size(); ++i) {
          appendBlank(lines);
          Line name;
          name.style = Style::Heading;
          name.indent = kNumberColumns;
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
        appendText(scene().text, text, lines);
        for (const Detail& d : scene().details) {
          if (conditionsHold(state, d.showIf)) {
            appendBlank(lines);
            appendText(d.text, text, lines);
          }
        }
        break;
      case ScreenId::Actions:
        if (visible.empty()) {
          appendText(kNothingToDo, dim, lines);
        }
        for (std::size_t k = 0; k < visible.size(); ++k) {
          Line entry;
          entry.indent = kNumberColumns;
          entry.entry = static_cast<std::int16_t>(k);
          entry.number = static_cast<std::uint8_t>(std::min<std::size_t>(k + 1, 99));
          appendText(scene().actions[visible[k]].label, entry, lines);
        }
        break;
      case ScreenId::Prompt: {
        const Action& action = scene().actions[static_cast<std::size_t>(promptAction)];
        appendText(action.prompt, text, lines);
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
        for (std::size_t i = 0; i < role.items.size(); ++i) {
          if (state.items[i] == 0) {
            continue;
          }
          if (any) {
            appendBlank(lines);
          }
          any = true;
          Line name;
          name.style = Style::Heading;
          appendText(role.items[i].name, name, lines);
          appendText(role.items[i].description, text, lines);
        }
        if (!any) {
          appendText(kCarryingNothing, dim, lines);
        }
        break;
      }
      case ScreenId::Error:
        appendText(errorDisplay, text, lines);
        if (!errorNotice.empty()) {
          appendBlank(lines);
          appendText(errorNotice, dim, lines);
        }
        break;
    }
    if (screen == ScreenId::Title || screen == ScreenId::Actions) {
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
      case ScreenId::Title:
        return adventure.title;
      case ScreenId::Message:
        return messageTitle;
      case ScreenId::Inventory:
        return kInventoryTitle;
      case ScreenId::Error:
        return kErrorTitle;
      default:
        return scene().title;
    }
  }

  const char* footerText(bool& warning) const {
    warning = false;
    if (revealing) {
      return hints::kRevealing;
    }
    if (saveFailed && (screen == ScreenId::Scene || screen == ScreenId::Actions || screen == ScreenId::Ending)) {
      warning = true;
      return hints::kSaveFailed;
    }
    switch (screen) {
      case ScreenId::Title:
        return hints::kTitle;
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
        return hints::kError;
    }
    return "";
  }

  bool isSelected(const Line& line) const {
    return line.entry >= 0 && line.entry == selected && (screen == ScreenId::Title || screen == ScreenId::Actions);
  }

  // Calls fn(row, line, shownLength) for each body row on screen, with the
  // typewriter applied.
  template <typename Fn>
  void forEachVisibleRow(Fn&& fn) const {
    std::uint64_t budget = revealing ? revealShown : UINT64_MAX;
    for (int i = 0; i < scroll && i < static_cast<int>(lines.size()); ++i) {
      const std::uint16_t len = lines[static_cast<std::size_t>(i)].length;
      budget = budget > len ? budget - len : 0;
    }
    for (int row = 0; row < kBodyRows; ++row) {
      const std::size_t i = static_cast<std::size_t>(scroll + row);
      if (i >= lines.size()) {
        break;
      }
      const Line& line = lines[i];
      const auto len = static_cast<std::uint16_t>(std::min<std::uint64_t>(line.length, budget));
      budget -= len;
      fn(row, line, len);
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
        color = palette::kSelectedText;
      }
      if (line.number != 0) {
        char number[kNumberColumns];
        formatNumber(line.number, number);
        drawText(frame, kMarginX, y, std::string_view(number, kNumberColumns), color);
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
        char number[kNumberColumns];
        formatNumber(line.number, number);
        r.replace(0, kNumberColumns, number, kNumberColumns);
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
    if (roleLoaded) {
      PortableState p = toPortable(role, state);
      s.sceneId = std::move(p.scene);
      s.flags = std::move(p.flags);
      s.items = std::move(p.items);
    }
    if (screen == ScreenId::Error) {
      s.error = error;
    }
    return s;
  }

  // ---- data -------------------------------------------------------------

  Storage& content;
  SaveSlots slots;
  Options options;
  // The role being played: fixed by Options or chosen on the title screen,
  // even while its content fails to load (platforms name windows after it).
  std::string chosenRole;

  Adventure adventure;
  bool adventureLoaded = false;
  int roleIndex = -1;
  RoleContent role;
  bool roleLoaded = false;
  RoleState state;
  // Progress kept across a reload that failed, until a reload succeeds.
  std::optional<PortableState> carried;
  bool saveFailed = false;

  ScreenId screen = ScreenId::Error;
  ScreenId inventoryReturn = ScreenId::Scene;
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
  // A note under the error, such as the outcome of a reset; cleared when a
  // new error is shown.
  std::string_view errorNotice;
  // Text for a message screen that isn't content (a refused reset).
  std::string_view notice;

  std::vector<Line> lines;
  int scroll = 0;

  bool revealing = false;
  std::uint64_t revealMs = 0;
  std::uint32_t revealTotal = 0;
  std::uint32_t revealShown = 0;

  bool dirty = true;
};

Game::Game(Storage& content, Storage& saves, Options options)
    : impl_(new Impl(content, saves, std::move(options))) {}
Game::~Game() = default;

void Game::handleKey(const KeyEvent& event) { impl_->handleKey(event); }
void Game::tick(std::uint32_t elapsedMs) { impl_->tick(elapsedMs); }
void Game::render(Framebuffer& frame) { impl_->render(frame); }
bool Game::needsRender() const { return impl_->dirty; }
void Game::reloadContent() { impl_->reload(); }
bool Game::resetProgress() { return impl_->resetProgress(); }
GameSnapshot Game::snapshot() const { return impl_->snapshot(); }
std::string Game::screenText() const { return impl_->screenText(); }

}  // namespace tandem
