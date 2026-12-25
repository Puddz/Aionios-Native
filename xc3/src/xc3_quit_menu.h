// SPDX-License-Identifier: GPL-3.0-or-later
// "Return to Desktop" and "Quit Game" in the game's own menus (xc3_quit_menu.cpp): the texts, and a table of the game with a row more.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace xc3::quit_menu {

struct Words {
    const char* desktop;        // System page
    const char* quit;           // title screen, written the way the game writes that list in each language
    const char* ask;            // the question on the title screen
    const char* ask_unsaved;    // and while playing
};
// English, Japanese, French, German, Italian, Spanish, Chinese (simplified, traditional), Korean.
inline constexpr Words kWords[] = {
    {"Return to Desktop", "QUIT GAME", "Quit the game?", "Quit the game?\nUnsaved progress will be lost."},
    {"デスクトップへ戻る", "QUIT GAME", "ゲームを終了しますか？", "ゲームを終了しますか？\nセーブしていないデータは失われます"},
    {"Retour au bureau", "Quitter le jeu", "Quitter le jeu ?", "Quitter le jeu ?\nToute progression non sauvegardée sera perdue."},
    {"Zum Desktop", "Spiel beenden", "Spiel beenden?", "Spiel beenden?\nNicht gespeicherter Fortschritt geht verloren."},
    {"Torna al desktop", "ESCI DAL GIOCO", "Vuoi uscire dal gioco?", "Vuoi uscire dal gioco?\nI progressi non salvati andranno persi."},
    {"Volver al escritorio", "Salir del juego", "¿Quieres salir del juego?", "¿Quieres salir del juego?\nSe perderá el progreso no guardado."},
    {"返回桌面", "退出游戏", "要退出游戏吗？", "要退出游戏吗？\n未保存的进度将会丢失。"},
    {"返回桌面", "結束遊戲", "要結束遊戲嗎？", "要結束遊戲嗎？\n未儲存的進度將會遺失。"},
    {"바탕 화면으로 돌아가기", "QUIT GAME", "게임을 종료하시겠습니까?", "게임을 종료하시겠습니까?\n저장하지 않은 진행 상황은 사라집니다"},
};

constexpr uint32_t kHeader = 0x30;
constexpr uint32_t kTextAt = 6;     // in a row of a text table (key u32, style u16, place of the text u32)

// A copy of a table ("BDAT") that can take one row and texts more. The header: +0xc rows, +0x10 number of the first, +0x14 length of the
// sorted {key, row} list (0 in the file, filled in on loading: without it the last key is not found), +0x1c its place, +0x20 of the rows, +0x24 size of a row, +0x28 of the texts, +0x2c their length. A row starts with its key.
class Grown {
public:
    explicit Grown(std::vector<uint8_t> table) : b_(std::move(table)) {
        good_ = b_.size() >= kHeader && std::memcmp(b_.data(), "BDAT", 4) == 0 && head(0x24) >= 4 && head(0x1c) >= kHeader && head(0x20) >= head(0x1c) &&
                head(0x20) - head(0x1c) == uint64_t{8} * head(0xc) && head(0x28) >= head(0x20) && head(0x28) - head(0x20) >= uint64_t{head(0xc)} * head(0x24) &&
                uint64_t{head(0x28)} + head(0x2c) == b_.size();
    }
    bool good() const { return good_; }
    int row_of(uint32_t key) const {
        for (uint32_t r = 0; good_ && r < head(0xc); ++r)
            if (u32(static_cast<int>(r), 0) == key) return static_cast<int>(r);
        return -1;
    }
    uint32_t place(int row, uint32_t off) const { return head(0x20) + static_cast<uint32_t>(row) * head(0x24) + off; }
    uint32_t u32(int row, uint32_t off) const { return get(place(row, off)); }
    void set_u32(int row, uint32_t off, uint32_t v) { std::memcpy(&b_[place(row, off)], &v, 4); }
    void set_u16(int row, uint32_t off, uint16_t v) { std::memcpy(&b_[place(row, off)], &v, 2); }

    // One more row at the end, a copy of the row `like` but for its key. Its number from 0, or -1: no such row, or the key is taken.
    int add_row(uint32_t like, uint32_t key) {
        const int from = row_of(like);
        if (from < 0 || row_of(key) >= 0) return -1;
        const uint32_t rows = head(0xc), size = head(0x24), list = head(0x1c);
        const std::vector<uint8_t> row(b_.begin() + place(from, 0), b_.begin() + place(from, 0) + size);
        b_.insert(b_.begin() + place(static_cast<int>(rows), 0), row.begin(), row.end());
        uint32_t i = 0;
        while (i < rows && get(list + 8 * i) < key) ++i;
        const uint32_t entry[2] = {key, rows};
        const auto* e = reinterpret_cast<const uint8_t*>(entry);
        b_.insert(b_.begin() + list + 8 * i, e, e + 8);
        set_head(0xc, rows + 1);
        if (head(0x14)) set_head(0x14, rows + 1);
        set_head(0x20, head(0x20) + 8);
        set_head(0x28, head(0x28) + 8 + size);
        set_u32(static_cast<int>(rows), 0, key);
        return static_cast<int>(rows);
    }
    // One more text; its place, as a row names it.
    uint32_t add_text(std::string_view text) {
        const uint32_t place = head(0x2c);
        b_.insert(b_.end(), text.begin(), text.end());
        b_.push_back(0);
        set_head(0x2c, static_cast<uint32_t>(place + text.size() + 1));
        return place;
    }
    std::vector<uint8_t> take() { return std::move(b_); }

private:
    uint32_t get(uint32_t at) const { uint32_t v; std::memcpy(&v, &b_[at], 4); return v; }
    uint32_t head(uint32_t at) const { return get(at); }
    void set_head(uint32_t at, uint32_t v) { std::memcpy(&b_[at], &v, 4); }
    std::vector<uint8_t> b_;
    bool good_ = false;
};

void install(uint64_t main_base);
void tick();        // on the game's frame gate

}  // namespace xc3::quit_menu
