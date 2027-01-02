// SPDX-License-Identifier: GPL-3.0-or-later
// The F1 side panel: how it looks and how it is moved through. It knows nothing about the settings: play_ui.cpp hands it the rows of a
// page and gets back what the player did. Everything is laid out in units of a 1280 x 720 picture and drawn at the size of the real one.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "imgui.h"
#include "play/prompt_resolve.h"

namespace nxrt::play::panel {

struct Row {                            // one setting
    std::string id, label, value, help, note, group;
    std::vector<std::string> stops;     // the names of its choices; empty for a slider or a button
    int idx = -1;                       // the choice that is set
    bool scale = false;                 // its choices go from less to more: drawn filled up to the one that is set
    bool slider = false;
    float pos = 0.0f;                   // a slider's place, 0..1
    float def_pos = -1.0f;              // where its default is, below 0: not shown
    bool button = false;
    bool restart = false, live = false, disabled = false;
    bool changed = false;               // not what it is by default: Default puts it back
    bool waiting = false;               // changed since the game started and in force from the next start
};

struct Tile {
    std::string id, title, sub, help;
    bool on = false;
};

struct Stick {
    std::string name;
    float x = 0.0f, y = 0.0f;           // -1..1, y up
    float cx = 0.0f, cy = 0.0f;         // the centre that is set
};

struct Item {
    enum class Kind : uint8_t { Heading, Text, Row, Tiles, Keys, Search, Sticks };
    Kind kind = Kind::Row;
    std::string id;
    Row row;                            // Row, and the label and help of Keys
    std::string text, right;            // Heading (and what stands on its right), Text, Search (what was typed)
    std::vector<Tile> tiles;            // three to a line
    std::vector<std::string> keys;      // Keys: what the action is on; a + follows them
    int listening = -1;                 // Keys: the one waiting for a press
    std::vector<Stick> sticks;
    std::vector<std::pair<std::string, bool>> lights;   // Sticks: the buttons, and which are down
};

struct Rail {
    int page = 0;
    const char* icon = "";              // icon() in play_panel.cpp says how it is written
    std::string label;
};

struct Dialog {
    std::string id, title, text, yes, no;
    bool danger = false;
};

// How large the panel may be made and how solid its ground, as shares. At kGround it looks as it was designed: nearly solid, not quite.
constexpr float kSizeMin = 0.5f, kSizeMax = 1.3f, kGroundMin = 0.1f, kGround = 0.95f;

struct View {
    bool zh = false;
    float size = 1.0f;                  // of everything in it; a smaller panel has room for more rows
    float ground = kGround;
    bool sliding = false;               // the place of a slider that was let go is not in its setting yet: the size waits for it
    MenuGlyphs glyphs;                  // controller symbols for this pad's mapping and prompt style (play::menu_glyphs)
    std::vector<Rail> rail;
    int page = 0, rail_on = 0;
    bool sub = false;                   // a page below another one: B goes back to it
    std::string title;
    std::vector<Item> items;
    bool own = false;                   // the page draws itself into body(); the panel is as wide as that needs
    std::string restart;                // what waits for a restart; empty: nothing
    bool can_restart = false;
    std::string status;                 // a quiet line in the same place
    std::string toast;
    bool toast_warn = false;
    std::string lang;                   // the language button
    std::string other;                  // the button for the other menu; empty: none
    bool typing = false;                // letters go to the search field
};

struct Action {
    enum class Kind : uint8_t { Click, Pick, Step, Slide, Reset, KeyBind, KeyRemove, KeyAdd, Page, Back, Close, Restart, Quit, Language, Other, Yes, No };
    Kind kind = Kind::Click;
    std::string id;                     // the item
    int n = 0;                          // Click on tiles: which, Pick: the choice, Step: -1 / +1, KeyBind / KeyRemove: which key, Page: the page
    float t = 0.0f;                     // Slide: the new place
    bool fast = false;                  // Step: held for a while
};

void add_fonts(ImFontAtlas* atlas);     // after the overlay's own font

void opened(bool by_pad = false);       // the menu was closed until now; by_pad: a controller opened it, so its buttons are named
// What the player did, measured against what was drawn last. `listening`: a press is being bound, everything else waits.
std::vector<Action> input(const Dialog* dialog, bool listening, bool own_busy);
void draw(const View& view, const Dialog* dialog);
void focus(const std::string& id);      // from the next draw
std::string focused();
const std::vector<Item>& shown();         // what the last draw had, for the tests
ImVec4 body();                          // where a page that draws itself goes: x, y, width, height in pixels
float unit();                           // pixels per unit
float scale();                          // unit() against what it is at size 1
// Pixels per unit in a picture of this size. Text stays large enough to read, and the widest page on the screen, whatever `size` asks for.
float unit_for(ImVec2 display, float size, bool zh = false);
struct Spot { float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; };
Spot track(const std::string& id);      // the line of a slider on the screen, in pixels; w is 0 when it is not there. For the tests
bool inside();                          // everything of the last draw that can be clicked is on the screen. For the tests
float covered();                        // how much of the left side the panel covers in this frame, in pixels; 0 when it is closed

}  // namespace nxrt::play::panel
