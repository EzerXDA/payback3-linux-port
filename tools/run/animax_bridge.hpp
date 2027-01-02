#pragma once

#include <SDL3/SDL.h>
#include <cstddef>
#include <cstdint>
#include <string>

namespace rt { struct Ctx; }

namespace host::animax {

// Plays the custom AnimaX opening animation (corrida.bin + corpos.webp + fx.webp + OGG audio)
// if present in <assets>/animax/. Any key, click, or gamepad button skips immediately.
void play_intro(const std::string& assets_dir, int width, int height, bool fullscreen);

// Detects modded AnimaX 3.0.6 libpayback3.so (code-cave signature at 0x115e60)
// and loads original Speed-Force OGG audio clips from <assets>/animax/.
void init(const std::string& assets_dir);

bool detected();

// Hotkeys (also synced with the in-game Pause -> MODS menu!):
//   F5 / L3 (on foot) : Toggle AnimaX Super Speed (synced with MODS -> SUPER VELOCIDADE)
//   F6                : Cycle Flash Speed (3x / 6x / 10x / 14x / 18x / 24x)
//   F7                : Toggle Super Jump (synced with MODS -> MODO DE MOVIMENTOS)
//   F8                : Cycle 3D Lightning Color (Dynamic / Red Reverse Flash / Yellow Flash / Blue Zoom / Purple 24x / Off)
//   F9                : Cycle Time Dilation (Normal -> Slow-Mo 25% -> Time Stop / Flash Time)
//   F10               : Instant Toggle Time Stop (Freeze/Unfreeze World)
bool on_key_down(SDL_Scancode sc);
bool on_pad_down(SDL_GamepadButton btn, bool on_foot);

// Called every gameplay frame from input.cpp on the game thread
void tick(rt::Ctx* c, int player_idx, uint64_t player_obj, bool on_foot, bool moving_input, float dt);

// Called just before HUD/render in hud_a to enforce statue-frozen poses during Time Stop
void post_frame_freeze(uint64_t player_obj);

// Mixes active AnimaX .ogg clips directly into SDL3 S16LE stereo audio output
void mix_s16le(int16_t* dst, size_t total_samples);

} // namespace host::animax
