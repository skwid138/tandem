#include <doctest.h>

#include <memory>
#include <string>

#include "draw.hpp"
#include "layout.hpp"
#include "support.hpp"
#include "tandem/cue.hpp"
#include "tandem/game.hpp"

using namespace tandem;
using namespace tandem::test;
namespace palette = tandem::detail::palette;

namespace {

struct Play {
  MemoryStorage content;
  MemoryStorage saves;
  std::unique_ptr<Game> game;

  explicit Play(MemoryStorage c, const std::string& role = "solo", const std::string& dir = "mini")
      : content(std::move(c)) {
    game = std::make_unique<Game>(content, saves, Game::Options{dir, role});
  }
  Game& g() { return *game; }
  GameSnapshot snap() const { return game->snapshot(); }
  std::string screen() const { return game->snapshot().screen; }
  // Starts the same game again on the same storage: a restart or power cycle.
  void restart(const std::string& role = "solo", const std::string& dir = "mini") {
    game.reset();
    game = std::make_unique<Game>(content, saves, Game::Options{dir, role});
  }
};

// The body as one line of words, so a search doesn't depend on wrapping.
std::string flatBody(const Game& g) {
  std::string out;
  for (int row = 0; row < detail::kBodyRows; ++row) {
    const std::string r = bodyRow(g, row);
    if (!r.empty()) {
      out += (out.empty() ? "" : " ") + r;
    }
  }
  return out;
}

std::string withSpeed(int speed) {
  return replaced(kMiniAdventure, "text_speed = 0", "text_speed = " + std::to_string(speed));
}

int countColor(const Framebuffer& f, int x0, int y0, int x1, int y1, Rgb565 color) {
  int n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      n += f.pixel(x, y) == color ? 1 : 0;
    }
  }
  return n;
}

}  // namespace

// ---- errors ---------------------------------------------------------------

TEST_CASE("content errors show the error screen naming the file and problem") {
  Play p(miniContent("format = 2\n"));
  CHECK(p.screen() == "error");
  CHECK(p.snap().error == "mini/adventure.toml, line 1: unsupported format 2 (this engine reads format 1)");
  CHECK(bodyRow(p.g(), 0) == "mini/adventure.toml, line 1:");
  CHECK(bodyRow(p.g(), 1) == "unsupported format 2 (this engine reads");
  CHECK(p.g().screenText().rfind("Error\n", 0) == 0);
}

TEST_CASE("a missing adventure, an unknown role and a broken role file are errors too") {
  MemoryStorage empty;
  MemoryStorage saves;
  Game missing(empty, saves, Game::Options{"nowhere", ""});
  CHECK(missing.snapshot().error == "nowhere/adventure.toml: file not found");

  Play unknown(miniContent(), "ghost");
  CHECK(unknown.screen() == "error");
  CHECK(unknown.snap().error == "mini/adventure.toml: there is no role 'ghost'");
  CHECK(unknown.snap().roleId == "ghost");

  Play broken(miniContent(kMiniAdventure, "[scenes]\n"));
  CHECK(broken.screen() == "error");
  CHECK(broken.snap().error.find(roleFile("mini/solo.toml")) == 0);
  CHECK(broken.snap().roleId == "solo");  // chosen, though its file failed
  CHECK(broken.snap().sceneId.empty());
}

TEST_CASE("the error screen is still: no animation, and only Enter (a retry) changes it") {
  Play p(miniContent("format = 2\n"));
  Framebuffer frame;
  CHECK(p.g().needsRender());
  p.g().render(frame);
  CHECK_FALSE(p.g().needsRender());
  p.g().tick(1000);
  CHECK_FALSE(p.g().needsRender());
  type(p.g(), "1i.");
  CHECK_FALSE(p.g().needsRender());
  press(p.g(), Key::Enter);  // tries again, and says so
  CHECK(p.g().needsRender());
  CHECK(p.screen() == "error");
}

// ---- title and role selection --------------------------------------------

TEST_CASE("without a fixed role the title screen lists the roles") {
  Play p(exampleContent(), "", "example");
  CHECK(p.screen() == "title");
  CHECK(p.snap().roleId.empty());
  const std::string text = p.g().screenText();
  CHECK(text.rfind("The Two Keys\nChoose your role:\n\n1. The Archivist\n   Keeper of a quiet library", 0) == 0);
  CHECK(text.find("2. The Gardener") != std::string::npos);
}

TEST_CASE("a role is chosen by number, or by moving and confirming") {
  SUBCASE("by number") {
    Play p(exampleContent(), "", "example");
    type(p.g(), "2");
    CHECK(p.snap().roleId == "gardener");
    CHECK(p.snap().sceneId == "potting_shed");
  }
  SUBCASE("by moving") {
    Play p(exampleContent(), "", "example");
    press(p.g(), Key::Down);
    press(p.g(), Key::Down);  // stays on the last role
    press(p.g(), Key::Up);
    type(p.g(), ".");  // the Cardputer-style alias for down
    press(p.g(), Key::Enter);
    CHECK(p.snap().roleId == "gardener");
  }
  SUBCASE("a number with no role does nothing") {
    Play p(exampleContent(), "", "example");
    type(p.g(), "3");
    CHECK(p.screen() == "title");
  }
}

TEST_CASE("the selected role is highlighted") {
  Play p(exampleContent(), "", "example");
  Framebuffer frame;
  press(p.g(), Key::Down);
  p.g().render(frame);
  // Rows: header, blank, role 1 (a name and two rows of description), blank,
  // role 2.
  const int gardenerRow = 6;
  REQUIRE(bodyRow(p.g(), gardenerRow) == "2. The Gardener");
  CHECK(frame.pixel(1, detail::kBodyTop + gardenerRow * detail::kLineHeight) == palette::kSelectedBack);
  CHECK(frame.pixel(1, detail::kBodyTop + 2 * detail::kLineHeight) == palette::kBackground);
}

// ---- scene, actions, inventory --------------------------------------------

TEST_CASE("the scene screen: title bar, text, footer hints") {
  Play p(miniContent());
  CHECK(p.screen() == "scene");
  CHECK(p.g().screenText() == "Hall\nA hall.\n\n\n\n\n\n\n\n\n\n\nEnter: act  i: items  Esc: menu  ;/.");
}

TEST_CASE("details follow the scene text while their conditions hold") {
  const std::string role = replaced(kMiniRole, "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"",
                                    "[[scenes.hall.details]]\nshow_if = [\"has:lamp\"]\ntext = \"Your lamp glows.\"\n\n"
                                    "[[scenes.hall.details]]\ntext = \"Always here.\"\n\n"
                                    "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"");
  Play p(miniContent(kMiniAdventure, role));
  CHECK(bodyRow(p.g(), 2) == "Always here.");
  REQUIRE(chooseAction(p.g(), "Take the lamp"));
  press(p.g(), Key::Enter);  // the message, then back to the scene
  CHECK(p.screen() == "scene");
  CHECK(bodyRow(p.g(), 2) == "Your lamp glows.");
  CHECK(bodyRow(p.g(), 4) == "Always here.");
}

TEST_CASE("after an action without goto the scene shows again, at once, with its changed details") {
  const std::string role = replaced(kMiniRole, "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"",
                                    "[[scenes.hall.details]]\nshow_if = [\"lit\"]\ntext = \"It is lit.\"\n\n"
                                    "[[scenes.hall.actions]]\nlabel = \"Light it\"\nshow_if = [\"!lit\"]\nset = [\"lit\"]\n\n"
                                    "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"");
  Play p(miniContent(withSpeed(10), role));
  press(p.g(), Key::Enter);  // finish the first reveal
  press(p.g(), Key::Enter);
  type(p.g(), "1");  // an action without text or goto
  CHECK(p.screen() == "scene");
  CHECK(bodyRow(p.g(), 0) == "A hall.");  // not revealed again
  CHECK(bodyRow(p.g(), 2) == "It is lit.");
  CHECK(p.g().screenText().find("Any key") == std::string::npos);
}

TEST_CASE("the actions menu: numbered visible actions, chosen by number or by moving") {
  Play p(miniContent());
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "actions");
  CHECK(bodyRow(p.g(), 0) == "1. Take the lamp");
  CHECK(bodyRow(p.g(), 1) == "2. Open the door");
  type(p.g(), "1");
  CHECK(p.screen() == "message");
  CHECK(bodyRow(p.g(), 0) == "You take the lamp.");
  CHECK(p.snap().items == std::vector<std::string>{"lamp"});
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "scene");  // back to the scene, then its menu
  press(p.g(), Key::Enter);
  // The lamp action is hidden now.
  CHECK(p.screen() == "actions");
  CHECK(bodyRow(p.g(), 0) == "1. Open the door");
  CHECK(bodyRow(p.g(), 1).empty());
  type(p.g(), "5");  // no such entry
  CHECK(p.screen() == "actions");
  press(p.g(), Key::Escape);
  CHECK(p.screen() == "scene");
  press(p.g(), Key::Enter);
  press(p.g(), Key::Down);
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "prompt");
}

TEST_CASE("Backspace outside text entry goes back, like Escape") {
  Play p(miniContent());
  press(p.g(), Key::Enter);
  press(p.g(), Key::Backspace);
  CHECK(p.screen() == "scene");
}

TEST_CASE("the selected action is highlighted and moves with ; and .") {
  Play p(miniContent());
  Framebuffer frame;
  press(p.g(), Key::Enter);
  p.g().render(frame);
  CHECK(frame.pixel(1, detail::kBodyTop) == palette::kSelectedBack);
  CHECK(frame.pixel(1, detail::kBodyTop + detail::kLineHeight) == palette::kBackground);
  type(p.g(), ".");
  p.g().render(frame);
  CHECK(frame.pixel(1, detail::kBodyTop) == palette::kBackground);
  CHECK(frame.pixel(1, detail::kBodyTop + detail::kLineHeight) == palette::kSelectedBack);
  type(p.g(), ";");
  p.g().render(frame);
  CHECK(frame.pixel(1, detail::kBodyTop) == palette::kSelectedBack);
}

TEST_CASE("the inventory lists names and descriptions and returns where it was opened") {
  Play p(miniContent());
  type(p.g(), "i");
  CHECK(p.screen() == "inventory");
  CHECK(bodyRow(p.g(), 0) == "You aren't carrying anything.");
  press(p.g(), Key::Escape);
  CHECK(p.screen() == "scene");
  REQUIRE(chooseAction(p.g(), "Take the lamp"));
  press(p.g(), Key::Enter);  // the message
  press(p.g(), Key::Enter);  // the actions
  CHECK(p.screen() == "actions");
  type(p.g(), "I");
  CHECK(p.g().screenText().rfind("Inventory\nLamp\nBright.\n", 0) == 0);
  type(p.g(), "i");
  CHECK(p.screen() == "actions");
}

// ---- prompts --------------------------------------------------------------

TEST_CASE("text entry: every printable key types, Backspace erases, max_length holds") {
  const std::string role = replaced(kMiniRole, "answers = [\"open\"]", "answers = [\"open\"]\nmax_length = 6");
  Play p(miniContent(kMiniAdventure, role));
  REQUIRE(chooseAction(p.g(), "Open the door"));
  CHECK(p.screen() == "prompt");
  CHECK(bodyRow(p.g(), 0) == "Say the word.");
  CHECK(bodyRow(p.g(), 2) == "> _");
  type(p.g(), "1i.;q");  // digits, 'i', ';' and '.' type here
  CHECK(bodyRow(p.g(), 2) == "> 1i.;q_");
  type(p.g(), "xyz");
  CHECK(bodyRow(p.g(), 2) == "> 1i.;qx_");  // max_length 6
  press(p.g(), Key::Backspace);
  press(p.g(), Key::Backspace);
  CHECK(bodyRow(p.g(), 2) == "> 1i.;_");
  CHECK(p.screen() == "prompt");
}

TEST_CASE("a wrong answer shows wrong_text, changes nothing and saves nothing") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Open the door"));
  const GameSnapshot before = p.snap();
  const int writes = p.saves.writes;
  answerPrompt(p.g(), "shut");
  CHECK(p.screen() == "message");
  CHECK(bodyRow(p.g(), 0) == "Nothing happens.");
  CHECK(p.snap().flags == before.flags);
  CHECK(p.snap().items == before.items);
  CHECK(p.snap().sceneId == before.sceneId);
  CHECK(p.saves.writes == writes);
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "prompt");  // try again, with an empty line
  CHECK(bodyRow(p.g(), 2) == "> _");
}

// On the Cardputer the bare ` types at a prompt and only Fn+` is Escape, so
// a player who can't answer yet needs a way out that any keyboard has.
TEST_CASE("Enter on an empty answer leaves the prompt, like Escape: nothing tried, nothing saved") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Open the door"));
  REQUIRE(p.screen() == "prompt");
  CHECK(p.g().screenText().find("Enter: try it  Empty Enter: back") != std::string::npos);
  const GameSnapshot before = p.snap();
  const int writes = p.saves.writes;
  Cue cue[8];
  while (p.g().takeCues(cue, 8) > 0) {
  }

  press(p.g(), Key::Enter);
  CHECK(p.screen() == "actions");
  CHECK(menuNumber(p.g(), "Open the door") == 2);
  CHECK(p.g().screenText().find("2. Open the door") != std::string::npos);
  REQUIRE(p.g().takeCues(cue, 8) == 1);
  CHECK(cue[0] == Cue::Back);  // leaving, not a wrong answer
  CHECK(p.snap().flags == before.flags);
  CHECK(p.snap().items == before.items);
  CHECK(p.saves.writes == writes);

  // Typed, then erased: empty again, so Enter leaves.
  press(p.g(), Key::Enter);  // the prompt's action is still selected
  REQUIRE(p.screen() == "prompt");
  type(p.g(), "op");
  press(p.g(), Key::Backspace);
  press(p.g(), Key::Backspace);
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "actions");

  // A space is an answer: Enter tries it (and it is wrong).
  press(p.g(), Key::Enter);
  type(p.g(), " ");
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "message");
  CHECK(bodyRow(p.g(), 0) == "Nothing happens.");

  // Escape still cancels, with or without an answer typed.
  press(p.g(), Key::Enter);  // back to the prompt
  type(p.g(), "op");
  press(p.g(), Key::Escape);
  CHECK(p.screen() == "actions");
}

TEST_CASE("a right answer applies the effects and moves; an ending ends") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Open the door"));
  answerPrompt(p.g(), " o P e N ");
  CHECK(p.screen() == "ending");
  CHECK(p.snap().sceneId == "out");
  CHECK(p.snap().flags == std::vector<std::string>{"door_open"});
  CHECK(p.g().screenText().find("Fresh air.") != std::string::npos);
  press(p.g(), Key::Enter);
  type(p.g(), "1");
  CHECK(p.screen() == "ending");  // an ending has no actions
  type(p.g(), "i");
  CHECK(p.screen() == "inventory");
  press(p.g(), Key::Escape);
  CHECK(p.screen() == "ending");
}

// ---- typewriter -----------------------------------------------------------

TEST_CASE("the typewriter reveals text_speed characters per second, driven only by tick") {
  Play p(miniContent(withSpeed(10)));  // 100 ms per character
  CHECK(p.screen() == "scene");
  CHECK(bodyRow(p.g(), 0).empty());
  CHECK(p.g().screenText().find("Any key: show all") != std::string::npos);
  p.g().tick(99);
  CHECK(bodyRow(p.g(), 0).empty());
  p.g().tick(1);
  CHECK(bodyRow(p.g(), 0) == "A");
  p.g().tick(250);
  CHECK(bodyRow(p.g(), 0) == "A h");
  p.g().tick(400);  // 750 ms: all 7 characters
  CHECK(bodyRow(p.g(), 0) == "A hall.");
  CHECK(p.g().screenText().find("Enter: act") != std::string::npos);
  Framebuffer frame;
  p.g().render(frame);
  p.g().tick(1000);
  CHECK_FALSE(p.g().needsRender());  // nothing animates once revealed
}

TEST_CASE("any key completes a reveal and does nothing else") {
  Play p(miniContent(withSpeed(10)));
  p.g().tick(150);
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "scene");  // not the actions menu
  CHECK(bodyRow(p.g(), 0) == "A hall.");
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "actions");
  type(p.g(), "1");
  CHECK(p.screen() == "message");
  CHECK(bodyRow(p.g(), 0).empty());  // the message reveals too
  type(p.g(), "x");
  CHECK(p.screen() == "message");
  CHECK(bodyRow(p.g(), 0) == "You take the lamp.");
  type(p.g(), "x");
  CHECK(p.screen() == "scene");
  CHECK(bodyRow(p.g(), 0) == "A hall.");  // seen already: no second reveal
}

TEST_CASE("text_speed 0 shows text at once") {
  Play p(miniContent(withSpeed(0)));
  CHECK(bodyRow(p.g(), 0) == "A hall.");
  CHECK(p.g().screenText().find("Any key") == std::string::npos);
}

TEST_CASE("a long text scrolls: the reveal follows it, and ; . scroll") {
  std::string text = "text = \"\"\"\n";
  for (int i = 1; i <= 12; ++i) {
    text += "Paragraph " + std::to_string(i) + ".\n\n";
  }
  text += "\"\"\"";
  const std::string role = replaced(kMiniRole, "text = \"A hall.\"", text);
  Play p(miniContent(withSpeed(1000), role));
  p.g().tick(1000000);
  // 12 paragraphs with gaps are 23 rows; the reveal ended at the bottom.
  CHECK(bodyRow(p.g(), 10) == "Paragraph 12.");
  for (int i = 0; i < 30; ++i) {
    type(p.g(), ";");
  }
  CHECK(bodyRow(p.g(), 0) == "Paragraph 1.");
  press(p.g(), Key::Down);
  CHECK(bodyRow(p.g(), 1) == "Paragraph 2.");
  Framebuffer frame;
  p.g().render(frame);
  const int bar = countColor(frame, detail::kScrollBarX, detail::kBodyTop, detail::kScrollBarX + 2,
                             detail::kFooterTop - 1, palette::kScrollThumb);
  CHECK(bar > 0);

  // Skipping the reveal at once leaves the top in view.
  Play q(miniContent(withSpeed(1000), role));
  press(q.g(), Key::Enter);
  CHECK(bodyRow(q.g(), 0) == "Paragraph 1.");
}

// ---- rendering --------------------------------------------------------------

TEST_CASE("rendering puts the title, body text and footer in their regions") {
  Play p(miniContent());
  Framebuffer frame;
  p.g().render(frame);
  using namespace detail;
  // The title bar: its colour at the edges, white glyph pixels only where
  // "Hall" (4 columns) is drawn.
  CHECK(frame.pixel(0, 0) == palette::kTitleBar);
  CHECK(frame.pixel(239, kTitleBarHeight - 1) == palette::kTitleBar);
  CHECK(countColor(frame, kMarginX, 0, kMarginX + 4 * kGlyphWidth, kTitleBarHeight, palette::kTitleText) > 10);
  CHECK(countColor(frame, kMarginX + 4 * kGlyphWidth, 0, 240, kTitleBarHeight, palette::kTitleText) == 0);
  // Body row 0 holds "A hall." (7 columns); row 1 is empty.
  const int row0 = countColor(frame, kMarginX, kBodyTop, kMarginX + 7 * kGlyphWidth, kBodyTop + kLineHeight,
                              palette::kText);
  CHECK(row0 > 20);
  CHECK(countColor(frame, 0, kBodyTop, 240, kBodyTop + kLineHeight, palette::kText) == row0);
  CHECK(countColor(frame, 0, kBodyTop + kLineHeight, 240, kFooterTop, palette::kBackground) ==
        240 * (kFooterTop - kBodyTop - kLineHeight));
  // The footer: its background and hint text.
  CHECK(frame.pixel(239, 134) == palette::kFooterBack);
  CHECK(countColor(frame, 0, kFooterTop, 240, 135, palette::kFooterText) > 50);
  CHECK_FALSE(p.g().needsRender());
}

TEST_CASE("an ending and an error have their own title bar colours") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Open the door"));
  answerPrompt(p.g(), "open");
  Framebuffer frame;
  p.g().render(frame);
  CHECK(frame.pixel(0, 0) == palette::kEndingBar);
  Play e(miniContent("format = 2\n"));
  e.g().render(frame);
  CHECK(frame.pixel(0, 0) == palette::kErrorBar);
}

TEST_CASE("needsRender: true after a change, false after render") {
  Play p(miniContent());
  Framebuffer frame;
  CHECK(p.g().needsRender());
  p.g().render(frame);
  CHECK_FALSE(p.g().needsRender());
  press(p.g(), Key::Up);  // nothing to scroll
  CHECK_FALSE(p.g().needsRender());
  press(p.g(), Key::Enter);
  CHECK(p.g().needsRender());
  p.g().render(frame);
  p.g().reloadContent();
  CHECK(p.g().needsRender());
  p.g().render(frame);
  p.g().resetProgress();
  CHECK(p.g().needsRender());
}

// ---- reload and reset -----------------------------------------------------

TEST_CASE("reloadContent keeps the state where it still fits") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Take the lamp"));
  CHECK(p.snap().items == std::vector<std::string>{"lamp"});
  // The same content: nothing changes.
  p.g().reloadContent();
  CHECK(p.screen() == "scene");
  CHECK(p.snap().items == std::vector<std::string>{"lamp"});
  // The lamp is renamed in the files: the unknown item is dropped.
  p.content.files["mini/solo.toml"] = replaced(replaced(kMiniRole, "[items.lamp]", "[items.torch]"), "\"!has:lamp\"",
                                               "\"!has:torch\"");
  p.content.files["mini/solo.toml"] = replaced(p.content.files["mini/solo.toml"], "give = [\"lamp\"]",
                                               "give = [\"torch\"]");
  p.g().reloadContent();
  CHECK(p.screen() == "scene");
  CHECK(p.snap().items.empty());
}

TEST_CASE("a reload that fails shows the error and keeps the progress for the next reload") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Open the door"));
  answerPrompt(p.g(), "open");
  REQUIRE(p.snap().sceneId == "out");
  const std::string good = p.content.files["mini/solo.toml"];
  p.content.files["mini/solo.toml"] = "not toml [";
  p.g().reloadContent();
  CHECK(p.screen() == "error");
  CHECK(p.snap().roleId == "solo");
  CHECK(p.snap().error.find(roleError("mini/solo.toml, line 1: not valid TOML")) == 0);
  p.content.files["mini/solo.toml"] = good;
  p.g().reloadContent();
  CHECK(p.screen() == "ending");
  CHECK(p.snap().flags == std::vector<std::string>{"door_open"});
}

TEST_CASE("a reload sends the role to its start when its scene is gone") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Open the door"));
  answerPrompt(p.g(), "open");
  p.content.files["mini/solo.toml"] = replaced(replaced(kMiniRole, "[scenes.out]", "[scenes.garden]"),
                                               "goto = \"out\"", "goto = \"garden\"");
  p.g().reloadContent();
  CHECK(p.snap().sceneId == "hall");
  CHECK(p.snap().flags == std::vector<std::string>{"door_open"});  // flags are kept
}

TEST_CASE("a reload after the adventure failed to load starts normally") {
  Play p(miniContent("format = 2\n"));
  CHECK(p.screen() == "error");
  p.content.files["mini/adventure.toml"] = kMiniAdventure;
  p.g().reloadContent();
  CHECK(p.screen() == "scene");
  CHECK(p.snap().sceneId == "hall");
}

TEST_CASE("resetProgress starts the role over and discards its saves") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Take the lamp"));
  REQUIRE(chooseAction(p.g(), "Open the door"));
  answerPrompt(p.g(), "open");
  REQUIRE(p.snap().sceneId == "out");
  p.g().resetProgress();
  CHECK(p.screen() == "scene");
  CHECK(p.snap().sceneId == "hall");
  CHECK(p.snap().flags.empty());
  CHECK(p.snap().items.empty());
  p.restart();
  CHECK(p.snap().sceneId == "hall");
  CHECK(p.snap().items.empty());
}

TEST_CASE("resetProgress before a role is chosen does nothing") {
  Play p(exampleContent(), "", "example");
  CHECK_FALSE(p.g().resetProgress());
  CHECK(p.screen() == "title");
  CHECK(p.saves.writes == 0);
}

// ---- persistence through the facade ---------------------------------------

TEST_CASE("progress is saved after each state-changing action and resumed on restart") {
  Play p(miniContent());
  CHECK(p.saves.writes == 0);
  REQUIRE(chooseAction(p.g(), "Take the lamp"));
  CHECK(p.saves.writes == 1);
  CHECK(p.saves.files.count("mini/slot0/solo.sav") == 1);
  p.restart();
  CHECK(p.screen() == "scene");
  CHECK(p.snap().items == std::vector<std::string>{"lamp"});
  REQUIRE(chooseAction(p.g(), "Open the door"));
  answerPrompt(p.g(), "open");
  CHECK(p.saves.writes == 2);
  CHECK(p.saves.files.count("mini/slot1/solo.sav") == 1);
  p.restart();
  CHECK(p.screen() == "ending");
  CHECK(p.snap().flags == std::vector<std::string>{"door_open"});
}

TEST_CASE("looking around saves nothing") {
  const std::string role = replaced(kMiniRole, "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"",
                                    "[[scenes.hall.actions]]\nlabel = \"Look\"\ntext = \"Dust.\"\n\n"
                                    "[[scenes.hall.actions]]\nlabel = \"Take the lamp\"");
  Play p(miniContent(kMiniAdventure, role));
  REQUIRE(chooseAction(p.g(), "Look"));
  CHECK(bodyRow(p.g(), 0) == "Dust.");
  CHECK(p.saves.writes == 0);
}

TEST_CASE("an unreadable save starts fresh and says so") {
  MemoryStorage content = miniContent();
  Play p(content);
  p.saves.files["mini/slot0/solo.sav"] = "tandem-save 1\nseq 4\ngarbage";
  p.restart();
  CHECK(p.screen() == "message");
  CHECK(p.g().screenText().find("could not be read") != std::string::npos);
  CHECK(p.snap().sceneId == "hall");
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "scene");
}

TEST_CASE("a failed save is shown in the footer until a save succeeds") {
  MemoryStorage content = miniContent();
  MemoryStorage card;
  FaultyStorage saves(card);
  Game g(content, saves, Game::Options{"mini", "solo"});
  saves.failAllWrites = true;
  REQUIRE(chooseAction(g, "Take the lamp"));
  press(g, Key::Enter);
  CHECK(g.screenText().find("Saving failed! Progress may be lost.") != std::string::npos);
  Framebuffer frame;
  g.render(frame);
  CHECK(countColor(frame, 0, detail::kFooterTop, 240, 135, palette::kWarning) > 50);
  saves.failAllWrites = false;
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  CHECK(g.screenText().find("Saving failed") == std::string::npos);
}

TEST_CASE("a failed save shows on the action's message at once, as its Problem cue sounds") {
  MemoryStorage content = miniContent(withSpeed(10));  // the message is revealed
  MemoryStorage card;
  FaultyStorage saves(card);
  saves.failAllWrites = true;
  Game g(content, saves, Game::Options{"mini", "solo"});
  g.tick(1000000);
  press(g, Key::Enter);
  type(g, "1");  // Take the lamp: "You take the lamp."
  REQUIRE(g.snapshot().screen == "message");
  CHECK(g.screenText().find("Saving failed! Progress may be lost.") != std::string::npos);  // mid-reveal
  Framebuffer frame;
  g.render(frame);
  CHECK(countColor(frame, 0, detail::kFooterTop, 240, 135, palette::kWarning) > 50);
  g.tick(1000000);
  CHECK(bodyRow(g, 0) == "You take the lamp.");
  CHECK(g.screenText().find("Saving failed! Progress may be lost.") != std::string::npos);
  // Until a save succeeds, the warning stays, on messages too.
  saves.failAllWrites = false;
  REQUIRE(chooseAction(g, "Open the door"));
  answerPrompt(g, "open");
  CHECK(g.screenText().find("Saving failed") == std::string::npos);
}

TEST_CASE("each role keeps its own slots") {
  MemoryStorage content = exampleContent();
  MemoryStorage saves;
  {
    Game archivist(content, saves, Game::Options{"example", "archivist"});
    REQUIRE(chooseAction(archivist, "Walk to the stacks"));
    Game gardener(content, saves, Game::Options{"example", "gardener"});
    REQUIRE(chooseAction(gardener, "Take the watering can"));
  }
  CHECK(saves.files.count("example/slot0/archivist.sav") == 1);
  CHECK(saves.files.count("example/slot0/gardener.sav") == 1);
  Game archivist(content, saves, Game::Options{"example", "archivist"});
  CHECK(archivist.snapshot().sceneId == "stacks");
  CHECK(archivist.snapshot().items.empty());
}

// ---- the reference adventure through the keyboard --------------------------

TEST_CASE("both example roles can be played to their endings with keys") {
  SUBCASE("archivist") {
    Play p(exampleContent(), "archivist", "example");
    REQUIRE(chooseAction(p.g(), "Walk to the stacks"));
    REQUIRE(chooseAction(p.g(), "Open the botany book"));
    CHECK(flatBody(p.g()).find("FERN, FERN, FERN, FERN.") != std::string::npos);
    REQUIRE(chooseAction(p.g(), "Return to the reading room"));
    REQUIRE(chooseAction(p.g(), "Try the cabinet dials"));
    answerPrompt(p.g(), "1234");
    CHECK(flatBody(p.g()).rfind("The dials click, but the door holds.", 0) == 0);
    press(p.g(), Key::Enter);
    answerPrompt(p.g(), "4127");
    REQUIRE(chooseAction(p.g(), "Try the drawer's letter wheels"));
    answerPrompt(p.g(), "roots");
    CHECK(p.screen() == "ending");
    CHECK(p.snap().sceneId == "drawer");
    CHECK(p.snap().flags == std::vector<std::string>{"cabinet_open", "read_botany"});
    CHECK(p.snap().items == std::vector<std::string>{"note"});
  }
  SUBCASE("gardener") {
    Play p(exampleContent(), "gardener", "example");
    REQUIRE(chooseAction(p.g(), "Take the watering can"));
    REQUIRE(chooseAction(p.g(), "Turn the letter wheels"));
    answerPrompt(p.g(), "fern");
    REQUIRE(chooseAction(p.g(), "Enter the greenhouse"));
    CHECK(flatBody(p.g()).find("4, 1, 2, 7.") != std::string::npos);
    REQUIRE(chooseAction(p.g(), "Water the trays"));
    answerPrompt(p.g(), "3 1 4");
    CHECK(p.screen() == "ending");
    CHECK(p.snap().sceneId == "bloom");
  }
}

// ---- the in-game menu and the Cardputer keys (review round 1) ---------------

TEST_CASE("Escape (or bare `) on a scene opens the menu; Continue and Escape return") {
  Play p(miniContent());
  type(p.g(), "`");
  CHECK(p.screen() == "menu");
  CHECK(p.g().screenText().rfind("Menu\n1. Continue\n2. Restart this role\n\n", 0) == 0);  // role fixed: no third entry
  press(p.g(), Key::Escape);
  CHECK(p.screen() == "scene");
  press(p.g(), Key::Escape);
  press(p.g(), Key::Enter);  // Continue is selected first
  CHECK(p.screen() == "scene");
}

TEST_CASE("Restart this role takes a confirming key press, then starts over") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Take the lamp"));
  press(p.g(), Key::Enter);
  press(p.g(), Key::Escape);
  type(p.g(), "2");
  CHECK(p.screen() == "menu");
  CHECK(flatText(p.g()).find("Start this role over from the beginning?") != std::string::npos);
  CHECK(p.g().screenText().find("Enter: start over  Esc: keep playing") != std::string::npos);
  type(p.g(), "1");  // not a confirmation
  CHECK(p.snap().items == std::vector<std::string>{"lamp"});
  press(p.g(), Key::Escape);  // keep playing: back to the menu
  CHECK(p.g().screenText().find("2. Restart this role") != std::string::npos);
  type(p.g(), "2");
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "scene");
  CHECK(p.snap().items.empty());
  p.restart();
  CHECK(p.snap().items.empty());
}

TEST_CASE("Choose another role is offered only when the player chose the role") {
  Play p(exampleContent(), "", "example");
  type(p.g(), "1");
  REQUIRE(chooseAction(p.g(), "Walk to the stacks"));
  press(p.g(), Key::Escape);
  CHECK(p.g().screenText().find("3. Choose another role") != std::string::npos);
  type(p.g(), "3");
  CHECK(p.screen() == "title");
  CHECK(p.snap().roleId.empty());
  type(p.g(), "2");
  CHECK(p.snap().roleId == "gardener");
  // The archivist's progress was saved in its own slots.
  p.g().tick(1000000);  // a key during the reveal would only finish it
  press(p.g(), Key::Escape);
  type(p.g(), "3");
  type(p.g(), "1");
  CHECK(p.snap().sceneId == "stacks");
}

TEST_CASE("an ending's Escape opens the menu too, so a finished role can start over") {
  Play p(miniContent());
  REQUIRE(chooseAction(p.g(), "Open the door"));
  answerPrompt(p.g(), "open");
  REQUIRE(p.screen() == "ending");
  press(p.g(), Key::Escape);
  CHECK(p.screen() == "menu");
  type(p.g(), "2");
  press(p.g(), Key::Enter);
  CHECK(p.snap().sceneId == "hall");
}

TEST_CASE("',' and '/' (and Left/Right) page through long text; in text entry they type") {
  std::string text = "text = \"\"\"\n";
  for (int i = 1; i <= 15; ++i) {
    text += "Paragraph " + std::to_string(i) + ".\n\n";
  }
  text += "\"\"\"";
  Play p(miniContent(kMiniAdventure, replaced(kMiniRole, "text = \"A hall.\"", text)));
  CHECK(bodyRow(p.g(), 0) == "Paragraph 1.");
  type(p.g(), "/");
  CHECK(bodyRow(p.g(), 0) == "Paragraph 6.");  // a page is ten rows: one row of overlap
  press(p.g(), Key::Right);
  press(p.g(), Key::Right);  // stops at the end
  CHECK(bodyRow(p.g(), 10) == "Paragraph 15.");
  type(p.g(), ",");
  press(p.g(), Key::Left);
  CHECK(bodyRow(p.g(), 0) == "Paragraph 1.");
  REQUIRE(chooseAction(p.g(), "Open the door"));
  type(p.g(), ",/`");
  CHECK(bodyRow(p.g(), 2) == "> ,/`_");
}

TEST_CASE("a tall prompt scrolls above an input line that stays on screen") {
  std::string prompt;
  for (int i = 1; i <= 15; ++i) {
    prompt += std::to_string(i % 10) + "\n\n";
  }
  Play p(miniContent(kMiniAdventure,
                     replaced(kMiniRole, "prompt = \"Say the word.\"", "prompt = \"\"\"\n" + prompt + "\"\"\"")));
  REQUIRE(chooseAction(p.g(), "Open the door"));
  CHECK(bodyRow(p.g(), 0) == "1");
  CHECK(bodyRow(p.g(), 9).empty());
  CHECK(bodyRow(p.g(), 10) == "> _");
  type(p.g(), "op");
  press(p.g(), Key::Down);
  press(p.g(), Key::Down);
  CHECK(bodyRow(p.g(), 0) == "2");
  CHECK(bodyRow(p.g(), 10) == "> op_");
  for (int i = 0; i < 40; ++i) {
    press(p.g(), Key::Down);
  }
  CHECK(bodyRow(p.g(), 8) == "5");  // the prompt's last paragraph (15 % 10)
  CHECK(bodyRow(p.g(), 10) == "> op_");
  type(p.g(), "en");
  press(p.g(), Key::Enter);
  CHECK(p.screen() == "ending");
}

TEST_CASE("the error screen's hint says how to try again") {
  Play p(miniContent("format = 2\n"));
  CHECK(p.g().screenText().find("Fix it, then Enter: try again  ;/.") != std::string::npos);
  CHECK(p.g().screenText().find("restart") == std::string::npos);
}
