// SPDX-License-Identifier: GPL-3.0-or-later
// HD Rumble on real controllers through RenHDrum (third_party/renhdrum: renhdrum.dll next to the executable, and its recomp bridge).
// The game's vibration values (two amplitudes and two frequencies per hand) go to the controller as they are, instead of being reduced
// to two motor strengths. Everything here is optional: without the DLL, with a DLL of the wrong version, or for a controller RenHDrum
// does not take, nothing is claimed and the plain SDL rumble of platform::gamepad_rumble stays in use.
#pragma once

namespace nxrt::hdrumble {

// Loads renhdrum.dll (once per process) and hands it the pads that are open. Called when play mode starts. Returns false when the DLL
// is not there or is refused; the reason is in the log and in status().
bool init();
// Stops everything RenHDrum drives (motors, DualSense speaker and triggers, HID handles). Called on every way out of play mode, before
// the process ends; not from a crash handler. init() may be called again afterwards.
void shutdown();

// The host's switch: off releases every pad to the plain rumble at once, on takes them again. Kept when called before init().
void set_enabled(bool on);

// A gamepad (SDL_Gamepad*) was opened or is about to be closed. Called by the platform layer on its own thread.
void pad_opened(void* sdl_gamepad);
void pad_closed(void* sdl_gamepad);
// True while RenHDrum drives this pad: the plain rumble must leave it alone.
bool pad_claimed(void* sdl_gamepad);

// One vibration value of the game for one hand (0 left, 1 right), amplitudes 0..1 and frequencies in Hz, unscaled apart from the host's
// strength setting. switch2: the value came through the Switch 2 command (hid 214), whose amplitudes follow another law. Callable from
// any thread. Returns true when every connected pad is driven by RenHDrum.
bool vibration(int hand, bool switch2, float amp_low, float freq_low, float amp_high, float freq_high);

// One line for a log or a settings page: what is connected and how it is driven, or why HD Rumble is not in use.
const char* status();

}  // namespace nxrt::hdrumble
