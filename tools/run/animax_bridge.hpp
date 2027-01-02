#pragma once

#include <SDL3/SDL.h>
#include <cstddef>
#include <cstdint>
#include <string>

namespace rt { struct Ctx; }

namespace host::animax {

// Detects modded AnimaX 3.0.6 libpayback3.so (code-cave signature at 0x115e60)
// and loads original Speed-Force OGG audio clips from <assets>/animax/.
void init(const std::string& assets_dir);

bool detected();

// Hotkeys:
//   F5 / L3 (on foot) : Toggle AnimaX Flash Speed Mode (player-only substeps + native mod caves 0x570d7c / 0x5704a8 / 0x5703d8)
//   F6                : Cycle Flash Speed (3x / 5x / 8x / 12x)
//   F7                : Toggle Super Jump
//   F8                : Cycle 3D Lightning Color (Red Reverse Flash / Yellow Flash / Blue Zoom / Off)
bool on_key_down(SDL_Scancode sc);
bool on_pad_down(SDL_GamepadButton btn, bool on_foot);

// Called every gameplay frame from input.cpp on the game thread
void tick(rt::Ctx* c, int player_idx, uint64_t player_obj, bool on_foot, bool moving_input, float dt);

// Mixes active AnimaX .ogg clips directly into SDL3 S16LE stereo audio output
void mix_s16le(int16_t* dst, size_t total_samples);

} // namespace host::animax
