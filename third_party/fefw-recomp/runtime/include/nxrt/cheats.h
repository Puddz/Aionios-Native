// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace nxrt::cheats {

enum class RegionMode : uint8_t {
    LiveMemory = 0, // Resolve Main/Heap/Alias against guest bases + VirtualQuery/mem::is_mapped
};

struct RuntimeConfig {
    uint64_t main_base = 0;      // 0 -> nxrt::mem::kMainBase
    uint64_t heap_base = 0;      // 0 -> nxrt::mem::kHeapBase
    uint64_t alias_base = 0;     // 0 -> nxrt::mem::alias_base()
    uint64_t main_text_end = 0;  // offsets < main_text_end in Type 0 Main are handled statically by M3 (skipped at runtime)
    uint64_t aslr_base = 0;      // 0 -> the address svcGetInfo answers for AslrRegionAddress
};

struct CheatProgram {
    std::string mod_name;
    std::string title;
    std::vector<uint32_t> words;
};

// Parses active cheat sections matching `enabled_titles` from one Atmosphere `<bid>.txt` file.
// Pure static Type-0 writes targeting Main `.text` (`< main_text_end`) are excluded (handled by M3 NSO patching).
std::vector<CheatProgram> parse_txt_filtered(
    const std::string& mod_name,
    const std::string& text,
    uint64_t main_text_end,
    const std::vector<std::string>& enabled_titles);

// Loads enabled cheats from `mods_dir/.cheats_enabled.tsv` matching `main_build_id` (64 hex chars lowercase, or empty to match any hex filename),
// respecting `[mods] order / disabled / pending_rebuild` just like fs_romfs.
void load_from_mods_dir(
    const std::filesystem::path& mods_dir,
    const std::string& main_build_id,
    const RuntimeConfig& cfg,
    const std::vector<std::string>& disabled_mods,
    const std::vector<std::string>& pending_rebuild_mods);

// Reads `[fs] mods`, `[fs] exefs`, `[mods] disabled`, `[mods] pending_rebuild` from nxrt config and loads cheats once.
void init_from_config(uint64_t main_base = 0);

// Records the mapped `main` NSO build_id and `.text` end offset directly from nso.cpp (used when `--exefs` is passed on CLI without `[fs] exefs`).
void register_main_nso(const std::string& build_id, uint64_t text_end);

// Executes all loaded cheat programs once using `held_buttons` (nn::hid::NpadButton bits) and active region bases.
void tick_with_buttons(uint64_t held_buttons);

// Convenience frame tick: polls nxrt::hid::input_source() for held NpadButton bits and runs all loaded cheats.
void tick();

// Executes a single decoded word stream directly (used by unit tests). The sixteen registers start at zero on every call;
// the saved registers (types C1, C2) and the state of a once-per-press key block (type C4) are kept between calls for the
// same mod name, title and words.
void exec_program(const CheatProgram& prog, const RuntimeConfig& cfg, uint64_t held_buttons);

// The static registers of type C3, shared by all cheats: a cheat reads 0x00 to 0x7F and writes 0x80 to 0xFF, the host
// does the opposite through these two.
uint64_t static_register(uint8_t index);
void set_static_register(uint8_t index, uint64_t value);

size_t loaded_count();
void clear();

// ---- Switching cheats while the game runs (the F1 menu's Cheats tab) ----
// A cheat titled "Group = choice" belongs to that group of its mod: switching one choice on switches the others off.
struct CheatEntry {
    std::string mod;
    std::string title;
    std::string group;    // empty for a plain switch
    std::string choice;   // the part after " = ", or the whole title
    bool enabled = false;
    bool code = false;    // rewrites the game's code: built in by the setup, so a switch applies at the next start
};

// "Group = choice" -> "Group", anything else -> "".
std::string group_of(const std::string& title);
// Every cheat this game build can run from the mods folder ([fs] mods), switched on or not, mods in name order, cheats in
// file order. Disabled mods are left out. A cheat that only rewrites the program is listed with `code` set: the setup builds it
// into the game, so switching it applies the next time the game starts. Empty without [fs] mods.
std::vector<CheatEntry> list_available();
// Switches one cheat on or off: rewrites mods/.cheats_enabled.tsv and reloads the cheats before the next frame.
bool set_enabled(const std::string& mod, const std::string& title, bool on, std::string* err = nullptr);
// The text of .cheats_enabled.tsv after that switch (other lines and comments kept). Used by set_enabled and the tests.
std::string rewrite_enabled_tsv(const std::string& text, const std::string& mod, const std::string& title, bool on);
// Reads the cheat list again before the next frame. The frame tick also does this by itself when .cheats_enabled.tsv
// changes on disk (checked once a second), so a tool that edits the file applies without a restart.
void reload();

// ---- The port's own cheats, and mods that do the same ----
// One of the title's own cheats: `code` says whether a change of [at, at + size) in main's code does the same, `title` whether a
// cheat with that title does.
struct OwnCheat {
    std::string key;
    std::function<bool(uint64_t at, uint64_t size)> code;
    std::function<bool(const std::string& title)> title;
};
// The mod, and its cheat (or patch file), that does it.
struct TakenBy {
    enum class Kind : uint8_t { Running, BuiltIn, Patch };   // a cheat run beside the game, a code cheat, an .ips or .pchtxt
    std::string mod;
    std::string title;
    Kind kind = Kind::Running;
};
void set_own_cheats(std::vector<OwnCheat> list);
// The mods' code patches and code cheats that were built into the program in this folder: `patched_code.tsv`, written by
// exefs_patch.py beside the patched program (module, offset, size, source; tabs between). Without that file: none.
void load_built_in(const std::filesystem::path& exefs_dir);
// Is one of the title's own cheats done by a mod in the running game? A code cheat counts while it is built in, any other while it is
// switched on.
bool taken_by_mod(const std::string& key, TakenBy* by = nullptr);

}  // namespace nxrt::cheats
