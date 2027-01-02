#include "animax_bridge.hpp"
#include "recomp_rt.hpp"
#include "rt_host.hpp"

#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace host::animax {
namespace {

// Exact shared control header read by the AnimaX mod code-caves at rt::g_base + 0x537ecc0:
//   +0x14 (uint32_t): magic == 0x4d ('M') enables caves 0x5703d8 / 0x5704a8 / 0x5705a0 / 0x570d7c
//   +0x20 (uint64_t): pointer to AnimaxCtx below
constexpr uint64_t kSharedHdrOff = 0x537ecc0ULL;

// Exact 40-byte particle record read by cave 0x5703d8 -> bl 0x35c70c
struct alignas(8) AnimaxParticle {
    float x, y, z;       // +0x00
    float vx, vy, vz;    // +0x0c
    float size;          // +0x18
    uint32_t color;      // +0x1c (ARGB)
    float life;          // +0x20
    uint32_t kind;       // +0x24
};
static_assert(sizeof(AnimaxParticle) == 0x28);

struct alignas(16) AnimaxParticleBuf {
    uint32_t count;      // +0x00 (max 600 = 0x258)
    uint32_t pad[3];     // +0x04..+0x0c
    AnimaxParticle items[96]; // +0x10
};

// Exact context struct layout verified directly from caves 0x5703d8, 0x5704a8, 0x5705a0, 0x570d7c:
struct alignas(16) AnimaxCtx {
    uint8_t  pad0[0xc8];
    uint64_t player_obj;     // +0xc8 : checked against current ped/object
    int32_t  anim_speed;     // +0xd0 : animation speed multiplier (cave 0x570d7c)
    uint32_t pad1;           // +0xd4
    float    speed_mult;     // +0xd8 : movement speed multiplier (cave 0x5705a0)
    float    max_speed;      // +0xdc : max speed clamp (cave 0x5705a0)
    float    jump_y;         // +0xe0 : vertical jump boost (cave 0x5705a0)
    uint32_t jump_mode;      // +0xe4 : 0=off, 1=max(vy, jump_y), 2=set vy
    uint64_t particle_buf;   // +0xe8 : pointer to AnimaxParticleBuf (cave 0x5703d8)
    int32_t  substeps;       // +0xf0 : physics substeps (up to 24, cave 0x5705a0)
    float    dir_x;          // +0xf4
    float    dir_z;          // +0xf8
    uint32_t use_dir;        // +0xfc : 0=preserve game direction
    float    fov_boost;      // +0x100: dynamic FOV/camera boost (cave 0x5704a8)
    uint8_t  pad2[0x40];
};
static_assert(offsetof(AnimaxCtx, player_obj) == 0xc8);
static_assert(offsetof(AnimaxCtx, anim_speed) == 0xd0);
static_assert(offsetof(AnimaxCtx, speed_mult) == 0xd8);
static_assert(offsetof(AnimaxCtx, max_speed) == 0xdc);
static_assert(offsetof(AnimaxCtx, jump_y) == 0xe0);
static_assert(offsetof(AnimaxCtx, jump_mode) == 0xe4);
static_assert(offsetof(AnimaxCtx, particle_buf) == 0xe8);
static_assert(offsetof(AnimaxCtx, substeps) == 0xf0);
static_assert(offsetof(AnimaxCtx, fov_boost) == 0x100);

AnimaxCtx g_ctx{};
AnimaxParticleBuf g_pbuf{};

std::atomic<bool> g_detected{false};
std::atomic<bool> g_flash_on{false};
std::atomic<int>  g_speed_tier{1};   // 0=3x, 1=5x, 2=8x, 3=12x
std::atomic<bool> g_super_jump{false};
std::atomic<int>  g_trail_mode{0};   // 0=Red (Reverse Flash), 1=Yellow (Flash), 2=Blue (Zoom), 3=Off

constexpr float kSpeedTiers[4] = {3.0f, 5.0f, 8.0f, 12.0f};
constexpr int   kSubsteps[4]   = {4, 6, 10, 14};
constexpr int   kAnimMult[4]   = {2, 3, 4, 5};
constexpr uint64_t kObjListPtrOff = 0x5cdc98ULL;
constexpr uint64_t kOrigPhysicsOff = 0x570720ULL;
constexpr const char* kTrailNames[4] = {"Vermelho (Flash Reverso)", "Amarelo (Flash)", "Azul (Zoom)", "Desligado"};
constexpr uint32_t kTrailColors[3]   = {0xffff1818U, 0xffffd820U, 0xff28a8ffU};

// ---------------- OGG Audio Loader (uses already-linked libvorbisfile) ----------------
struct Clip {
    std::vector<int16_t> samples; // 48kHz stereo S16LE
};
struct Voice {
    const Clip* clip = nullptr;
    size_t pos = 0;
    float gain = 1.0f;
};

Clip g_launch, g_run_loop, g_estrondo, g_zap[3];
std::mutex g_aud_mu;
std::vector<Voice> g_voices;
size_t g_loop_pos = 0;
float g_loop_gain = 0.0f;
std::atomic<float> g_target_run_gain{0.0f};
std::atomic<bool> g_sfx_ready{false};
std::atomic<uint32_t> g_zap_rr{0};

static bool load_ogg_48k_stereo(const std::string& path, Clip& out) {
    OggVorbis_File vf{};
    if (ov_fopen(path.c_str(), &vf) != 0) return false;
    vorbis_info* vi = ov_info(&vf, -1);
    if (!vi || vi->channels < 1 || vi->channels > 2 || vi->rate < 8000) {
        ov_clear(&vf);
        return false;
    }
    const int src_ch = vi->channels;
    const long src_rate = vi->rate;
    std::vector<int16_t> raw;
    char buf[4096];
    int section = 0;
    while (true) {
        long n = ov_read(&vf, buf, sizeof(buf), 0, 2, 1, &section);
        if (n <= 0) break;
        size_t ns = static_cast<size_t>(n) / 2;
        size_t old = raw.size();
        raw.resize(old + ns);
        std::memcpy(raw.data() + old, buf, ns * 2);
    }
    ov_clear(&vf);
    if (raw.empty()) return false;

    const size_t src_frames = raw.size() / static_cast<size_t>(src_ch);
    const size_t dst_frames = static_cast<size_t>((static_cast<double>(src_frames) * 48000.0) / static_cast<double>(src_rate));
    out.samples.resize(dst_frames * 2);
    for (size_t i = 0; i < dst_frames; ++i) {
        double sf = (static_cast<double>(i) * static_cast<double>(src_rate)) / 48000.0;
        size_t idx = std::min(src_frames - 1, static_cast<size_t>(sf));
        int16_t l = raw[idx * src_ch];
        int16_t r = (src_ch == 2) ? raw[idx * 2 + 1] : l;
        out.samples[i * 2 + 0] = l;
        out.samples[i * 2 + 1] = r;
    }
    return !out.samples.empty();
}

static void play_clip(const Clip& c, float gain) {
    if (c.samples.empty()) return;
    std::lock_guard<std::mutex> lk(g_aud_mu);
    if (g_voices.size() > 8) g_voices.erase(g_voices.begin());
    g_voices.push_back({&c, 0, gain});
}

// Runtime tracking
bool g_have_pos = false;
float g_lx = 0.0f, g_ly = 0.0f, g_lz = 0.0f;
float g_smooth_spd = 0.0f;
bool g_was_fast = false;
double g_last_zap_s = 0.0;
double g_last_boom_s = 0.0;
double g_last_jump_s = 0.0;
int g_cached_player_idx = -1;
uint32_t g_rng = 0x1337beefU;

static int find_player_idx(uint64_t player_obj) {
    if (!rt::g_base || !player_obj) return -1;
    const uint64_t obj_list = rt::ld<uint64_t>(rt::g_base + kObjListPtrOff);
    if (!obj_list) return -1;
    if (g_cached_player_idx >= 0 && g_cached_player_idx < 2048) {
        if (rt::ld<uint64_t>(obj_list + static_cast<uint64_t>(g_cached_player_idx) * 8ULL) == player_obj)
            return g_cached_player_idx;
    }
    for (int i = 0; i < 2048; ++i) {
        if (rt::ld<uint64_t>(obj_list + static_cast<uint64_t>(i) * 8ULL) == player_obj) {
            g_cached_player_idx = i;
            return i;
        }
    }
    return -1;
}

static float rng_f() {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return float(g_rng & 0xffffU) / 65535.0f;
}

static void toggle_flash() {
    bool v = !g_flash_on.load();
    g_flash_on.store(v);
    g_have_pos = false;
    g_was_fast = false;
    if (v) {
        play_clip(g_launch, 0.85f);
        play_clip(g_zap[0], 0.50f);
    } else {
        g_target_run_gain.store(0.0f);
        play_clip(g_zap[2], 0.40f);
    }
    int tier = g_speed_tier.load();
    std::fprintf(stderr, "[animax] Modo Flash %s (vel=%.0fx, raios=%s)\n",
                 v ? "ATIVADO" : "DESATIVADO", kSpeedTiers[tier], kTrailNames[g_trail_mode.load()]);
}

} // namespace

void init(const std::string& assets_dir) {
    if (!rt::g_base) return;
    // Exact signature of AnimaX 3.0.6 modded libpayback3.so at 0x115e60: b 0x5704e8 (0x141169a2)
    uint32_t insn = rt::ld<uint32_t>(rt::g_base + 0x115e60ULL);
    if (insn != 0x141169a2U) return;

    g_detected.store(true);
    std::memset(&g_ctx, 0, sizeof(g_ctx));
    std::memset(&g_pbuf, 0, sizeof(g_pbuf));

    const std::string dir = assets_dir + "/animax";
    int ok = 0;
    ok += load_ogg_48k_stereo(dir + "/launch.ogg", g_launch) ? 1 : 0;
    ok += load_ogg_48k_stereo(dir + "/run_loop.ogg", g_run_loop) ? 1 : 0;
    ok += load_ogg_48k_stereo(dir + "/estrondo.ogg", g_estrondo) ? 1 : 0;
    ok += load_ogg_48k_stereo(dir + "/zap1.ogg", g_zap[0]) ? 1 : 0;
    ok += load_ogg_48k_stereo(dir + "/zap2.ogg", g_zap[1]) ? 1 : 0;
    ok += load_ogg_48k_stereo(dir + "/zap3.ogg", g_zap[2]) ? 1 : 0;
    if (ok > 0) g_sfx_ready.store(true);

    std::fprintf(stderr,
        "[animax] Mod AnimaX 3.0.6 detectado! (%d/6 áudios OGG carregados)\n"
        "[animax] Roupas AnimaX já ativas em Customize!\n"
        "[animax] Atalhos: F5 / L3 (a pé) = Flash ON/OFF | F6 = Velocidade (3x/5x/8x/12x) | F7 = Super Pulo | F8 = Cor dos Raios 3D\n",
        ok);
}

bool detected() { return g_detected.load(); }

bool on_key_down(SDL_Scancode sc) {
    if (!g_detected.load()) return false;
    if (sc == SDL_SCANCODE_F5) {
        toggle_flash();
        return true;
    }
    if (sc == SDL_SCANCODE_F6) {
        int next = (g_speed_tier.load() + 1) % 4;
        g_speed_tier.store(next);
        std::fprintf(stderr, "[animax] Velocidade do Flash: %.0fx (substeps=%d)\n", kSpeedTiers[next], kSubsteps[next]);
        return true;
    }
    if (sc == SDL_SCANCODE_F7) {
        bool v = !g_super_jump.load();
        g_super_jump.store(v);
        std::fprintf(stderr, "[animax] Super Pulo: %s\n", v ? "ON" : "OFF");
        return true;
    }
    if (sc == SDL_SCANCODE_F8) {
        int next = (g_trail_mode.load() + 1) % 4;
        g_trail_mode.store(next);
        std::fprintf(stderr, "[animax] Raios 3D: %s\n", kTrailNames[next]);
        return true;
    }
    return false;
}

bool on_pad_down(SDL_GamepadButton btn, bool on_foot) {
    if (!g_detected.load()) return false;
    if (btn == SDL_GAMEPAD_BUTTON_LEFT_STICK && on_foot) {
        toggle_flash();
        return true;
    }
    return false;
}

void tick(rt::Ctx* c, uint64_t player_obj, bool on_foot, float dt) {
    if (!g_detected.load() || !rt::g_base) return;
    const uint64_t hdr = rt::g_base + kSharedHdrOff;

    if (!g_flash_on.load() || !on_foot || !player_obj) {
        rt::st<uint32_t>(hdr + 0x14ULL, 0u);
        rt::st<uint64_t>(hdr + 0x20ULL, 0ull);
        g_pbuf.count = 0;
        g_target_run_gain.store(0.0f);
        g_have_pos = false;
        g_smooth_spd = 0.0f;
        return;
    }

    const int tier = g_speed_tier.load();
    const float px = rt::ld<float>(player_obj + 0x1ccULL);
    const float py = rt::ld<float>(player_obj + 0x1d0ULL);
    const float pz = rt::ld<float>(player_obj + 0x1d4ULL);
    const float vx = rt::ld<float>(player_obj + 0x210ULL);
    const float vy = rt::ld<float>(player_obj + 0x214ULL);
    const float vz = rt::ld<float>(player_obj + 0x218ULL);

    float hspd = std::sqrt(vx * vx + vz * vz);
    float disp_spd = hspd;
    if (g_have_pos && dt > 0.002f) {
        float dx = px - g_lx, dz = pz - g_lz;
        float measured = std::sqrt(dx * dx + dz * dz) / dt;
        if (measured < 90.0f) disp_spd = std::max(disp_spd, measured);
    }
    g_lx = px; g_ly = py; g_lz = pz; g_have_pos = true;
    g_smooth_spd += (disp_spd - g_smooth_spd) * std::clamp(dt * 10.0f, 0.0f, 1.0f);

    const float ratio = std::clamp((g_smooth_spd - 1.5f) / 14.0f, 0.0f, 1.0f);
    const double now_s = static_cast<double>(SDL_GetTicks()) * 0.001;

    // IMPORTANT: Keep cave 0x5705a0 disabled (max_speed = 0.0f) because 0x378cd8 passes
    // x1=player_obj for EVERY world object (cars/NPCs), so 0x5705a0 would speed up the entire
    // world! Instead, we keep caves 0x570d7c (player-only anim), 0x5704a8 (FOV) and 0x5703d8
    // (3D sparks) active, and run the extra physics substeps ONLY for the player's own index.
    g_ctx.player_obj = player_obj;
    g_ctx.anim_speed = (ratio > 0.15f) ? kAnimMult[tier] : 1;
    g_ctx.speed_mult = 0.0f;
    g_ctx.max_speed  = 0.0f;
    g_ctx.substeps   = 0;
    g_ctx.jump_y     = 0.0f;
    g_ctx.jump_mode  = 0;
    g_ctx.use_dir    = 0;
    g_ctx.fov_boost  = 18.0f * ratio; // degrees (cave 0x5704a8 adds to FOV in degrees)

    // Super Jump (player-only, triggered once on takeoff)
    if (g_super_jump.load() && vy > 1.8f && (now_s - g_last_jump_s) > 0.45) {
        rt::st<float>(player_obj + 0x214ULL, std::max(vy, 11.5f));
        g_last_jump_s = now_s;
    }

    // Publish header before running player-only substeps (with max_speed=0 so 0x5705a0 never fires)
    rt::st<uint64_t>(hdr + 0x20ULL, reinterpret_cast<uint64_t>(&g_ctx));
    rt::st<uint32_t>(hdr + 0x14ULL, 0x4dU); // 'M'

    // Player-only Flash Speed substeps using native physics step 0x570720 (0x372670)
    // Cars, traffic, cops and NPCs stay at 100% normal 1x speed!
    if (c && hspd > 0.35f) {
        const int pidx = find_player_idx(player_obj);
        if (pidx >= 0) {
            const float target_mult = kSpeedTiers[tier];
            const float max_spd = 18.0f + target_mult * 4.5f;
            const float eff_mult = std::min(target_mult, max_spd / std::max(hspd, 0.001f));
            const float extra_mult = eff_mult - 1.0f;
            if (extra_mult > 0.05f) {
                const int extra_steps = std::max(1, kSubsteps[tier] - 1);
                const float per_step = std::min(1.35f, extra_mult / static_cast<float>(extra_steps));
                const float cur_vy = rt::ld<float>(player_obj + 0x214ULL);
                const float sub_vx = vx * per_step;
                const float sub_vz = vz * per_step;
                rt::Ctx saved = *c;
                for (int s = 0; s < extra_steps; ++s) {
                    rt::st<float>(player_obj + 0x210ULL, sub_vx);
                    rt::st<float>(player_obj + 0x214ULL, 0.0f);
                    rt::st<float>(player_obj + 0x218ULL, sub_vz);
                    rt::call(c, rt::g_base + kOrigPhysicsOff, static_cast<uint64_t>(pidx), player_obj);
                }
                *c = saved;
                // Restore original velocity for the game's normal 1x frame step
                rt::st<float>(player_obj + 0x210ULL, vx);
                rt::st<float>(player_obj + 0x214ULL, cur_vy);
                rt::st<float>(player_obj + 0x218ULL, vz);
            }
        }
    }

    // Re-read post-substep player position for accurate 3D lightning placement
    const float fpx = rt::ld<float>(player_obj + 0x1ccULL);
    const float fpy = rt::ld<float>(player_obj + 0x1d0ULL);
    const float fpz = rt::ld<float>(player_obj + 0x1d4ULL);

    // Native 3D lightning/spark trail via cave 0x5703d8 -> 0x35c70c
    const int tmode = g_trail_mode.load();
    if (tmode < 3 && ratio > 0.15f) {
        const uint32_t col = kTrailColors[tmode];
        uint32_t n = static_cast<uint32_t>(8 + ratio * 16.0f);
        g_pbuf.count = n;
        for (uint32_t i = 0; i < n; ++i) {
            auto& pt = g_pbuf.items[i];
            float t = static_cast<float>(i) / static_cast<float>(n);
            pt.x = fpx - vx * t * 0.045f + (rng_f() - 0.5f) * 0.70f;
            pt.y = fpy + 0.30f + rng_f() * 1.35f;
            pt.z = fpz - vz * t * 0.045f + (rng_f() - 0.5f) * 0.70f;
            pt.vx = -vx * 0.10f + (rng_f() - 0.5f) * 2.2f;
            pt.vy = (rng_f() - 0.35f) * 1.6f;
            pt.vz = -vz * 0.10f + (rng_f() - 0.5f) * 2.2f;
            pt.size = 0.14f + rng_f() * 0.22f;
            pt.color = col;
            pt.life = 0.16f + rng_f() * 0.20f;
            pt.kind = 0x83; // native Payback 3 additive spark/glow particle
        }
        g_ctx.particle_buf = reinterpret_cast<uint64_t>(&g_pbuf);
    } else {
        g_pbuf.count = 0;
        g_ctx.particle_buf = 0;
    }

    // Real Speed-Force OGG audio triggers
    g_target_run_gain.store(ratio * 0.55f);
    bool fast = (ratio > 0.75f);
    if (fast && !g_was_fast && (now_s - g_last_boom_s) > 2.5) {
        play_clip(g_estrondo, 0.78f);
        g_last_boom_s = now_s;
    }
    g_was_fast = fast;
    if (ratio > 0.38f && (now_s - g_last_zap_s) > 0.75) {
        play_clip(g_zap[g_zap_rr.fetch_add(1) % 3], 0.42f);
        g_last_zap_s = now_s;
    }
}

void mix_s16le(int16_t* dst, size_t total_samples) {
    if (!g_sfx_ready.load() || !dst || total_samples == 0) return;
    const float target_g = g_target_run_gain.load();
    std::lock_guard<std::mutex> lk(g_aud_mu);
    if (g_voices.empty() && target_g < 0.002f && g_loop_gain < 0.002f) return;

    const bool has_loop = !g_run_loop.samples.empty();
    const size_t loop_len = g_run_loop.samples.size();
    for (size_t i = 0; i < total_samples; ++i) {
        int32_t acc = dst[i];
        if (has_loop) {
            if ((i & 1u) == 0) g_loop_gain += (target_g - g_loop_gain) * 0.0012f;
            if (g_loop_gain > 0.002f) {
                acc += static_cast<int32_t>(g_run_loop.samples[g_loop_pos] * g_loop_gain);
                if (++g_loop_pos >= loop_len) g_loop_pos = 0;
            }
        }
        for (size_t v = 0; v < g_voices.size(); ) {
            auto& vc = g_voices[v];
            if (vc.pos < vc.clip->samples.size()) {
                acc += static_cast<int32_t>(vc.clip->samples[vc.pos++] * vc.gain);
                ++v;
            } else {
                g_voices.erase(g_voices.begin() + static_cast<ptrdiff_t>(v));
            }
        }
        dst[i] = static_cast<int16_t>(std::clamp<int32_t>(acc, -32768, 32767));
    }
}

} // namespace host::animax
