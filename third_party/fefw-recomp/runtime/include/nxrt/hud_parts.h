// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of the game's HUD that the player can move, size, fade and hide (the HUD editor of the F1 menu, GitHub issue #12).
//
// Three sides meet here. The game module lists its parts (set_parts) and puts them where root() says. The editor
// (gfx/play/play_hud_edit.cpp) draws a frame over each part and changes its Place. The present pass says where the picture
// is in the window (set_picture). Everything is in HUD units: 1920 x 1080 across the game's 16:9 HUD, y down, whatever the
// resolution. Beside a HUD that is centred on a wide display x runs below 0 and above 1920 (view()).
//
// A part goes through two steps. First what the plain settings make of it (Base: a size and a place, set by the game module),
// then the player's own Place on top of that, about the part's anchor: with p a point of the part at the game's own place,
//   q = base.xy + base.scale * p,   a = base.xy + base.scale * anchor,   shown at a + place.xy + place.scale * (q - a).
// All functions are safe from any thread.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace nxrt::hud {

inline constexpr float kWidth = 1920.0f, kHeight = 1080.0f;
inline constexpr float kMinScale = 0.2f, kMaxScale = 2.0f;

struct Part {
    const char* id;             // its word in the saved layout: letters, digits, '_'
    const char* zh;             // its name in the menu's two languages
    const char* en;
    bool field, battle;         // where it shows
    float x, y, w, h;           // the box it fills at the game's own size and place, at its largest
    float ax, ay;               // the anchor: the point that stays put when the size changes
    bool system = false;        // neither of the field nor of a battle: it shows anywhere, and seldom (the subtitles). The editor draws a sample in it
    bool menu = false;          // a piece of the menu page that is on the screen (set_menu_parts)
    bool pinned = false;        // it stands over something in the world, where the game puts it: no place of its own, only size, opacity and hiding
    bool chain = false;         // shows during a Chain Attack
    bool roams = false;         // the game shows it in more than one place (set_away): all of it is kept inside view(), wherever it is
};
struct Place {
    float x = 0.0f, y = 0.0f;   // from where the part would stand without it
    float scale = 1.0f;
    bool hidden = false;
    float opacity = 1.0f;       // 0 to 1, on top of the game's own fading
    bool own() const { return x == 0.0f && y == 0.0f && scale == 1.0f && !hidden && opacity == 1.0f; }   // the game's
    bool operator==(const Place&) const = default;
};
struct Base { float scale = 1.0f, x = 0.0f, y = 0.0f; bool operator==(const Base&) const = default; };
struct Box { float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; };

// The game module: its parts, once at start. `parts` must stay alive.
void set_parts(const Part* parts, int count);
void set_base(int part, const Base& b);
void set_away(int part, float x, float y);                   // the game shows it this far from its usual box at the moment: box() and root() follow
// What a part's own coordinates go through: a point p of it is shown at (x, y) + scale * p. `hidden`: put it out of sight instead.
struct Root { float scale = 1.0f, x = 0.0f, y = 0.0f; bool hidden = false; float opacity = 1.0f; };
Root root(int part);

int count();                                                 // the parts of set_parts, then the pieces of the menu page
const Part& part(int i);
Place place(int i);
void set_place(int i, const Place& p);                       // size and opacity are kept in their ranges, and a pinned part where it is
void reset();                                                // every part back to the game's place
Box box(int i);                                              // where the part's box is shown now (hidden or not)
Box box_at(int i, const Place& p);                           // the same with another Place
Place keep_in_view(int i, Place p);                          // moved so that some of the box stays inside view(): kKeepInView units, or all of a smaller one
inline constexpr float kKeepInView = 80.0f;

// The game's menus. A page is made of far more pieces than could be listed by hand, so the game module works them out from what is on the
// screen while the editor is open. Each piece stands for one or more groups of the game's own layouts, named by a path with '*' for a number
// ("mnu102_cont01/mc_Status*"); the player's place is kept for every one of these paths, as a size and a move of the whole HUD's plane, so
// that it holds whatever else is on the page the next time. The pieces are parts like any other to the editor, after the fixed ones.
struct MenuPart {
    std::vector<std::string> paths;
    std::string zh, en;
    Box box;                    // where the game itself puts it
};
void set_menu_parts(std::vector<MenuPart> parts);            // the game module; shown from the next edit_frame() on
void set_menu(bool open);                                    // the game module: a menu page is on the screen
bool menu();
bool menu_changing();                                        // a menu place was changed in the last third of a second: no time to look at the page
struct MenuRoot { std::string path; Root root; };
uint64_t menu_roots(std::vector<MenuRoot>* out);             // what the player has changed (none while switched off), and a number that is new after each change
bool menu_moved();                                           // is there any

// The layout as text, "minimap -24 10 90, objective 0 0 100 50%, enemy_count 0 0 100 hidden": id, x, y, size in percent, then what applies of
// "hidden" and the opacity (with a % sign; left out at 100). Parts that are the game's own are left out. Menu pieces follow the parts, a line
// for each path (told by the '/' in it): "mnu102_cont01/mc_LeftAll -200 0 100".
// parse() takes unknown parts and broken entries for nothing, and puts parts the text does not name back to the game's place.
std::string format();
void parse(const std::string& text);
// The saved layout: load() parses a text only when it is not the one loaded or saved last (or places were changed since), so it can be
// called with the setting's value again and again; save() is format(), noted as the saved one.
void load(const std::string& text);
std::string save();

// Off: root() and box() leave the player's places out (they are kept). The editor turns it on while it is open.
void set_enabled(bool on);
bool enabled();
// The editor calls edit_frame() each frame it is on the screen; editing() is true from then for half a second. Meanwhile the game module
// leaves the saved layout and the switch alone.
void edit_frame();
bool editing();
// The part the editor draws a sample in (a `system` one that is selected), -1 for none. The game module keeps the real thing out of sight
// meanwhile, so that the two are not drawn over each other (not a pinned one: that is somewhere else, and shows the change on the spot).
void set_sample(int part);
int sample();
// Set by the game module: the HUD of a battle is on the screen. The editor shows those parts first then.
void set_battle(bool on);
bool battle();
void set_chain(bool on);                                     // the same for a Chain Attack that is running
bool chain();

// Where the game's picture is in the window, in shares of the window's size: the present pass.
void set_picture(float x, float y, float w, float h);
Box picture();
// What of the HUD's plane the picture shows, in HUD units: 0 0 1920 1080, wider or taller beside a centred HUD.
Box view();

}  // namespace nxrt::hud
