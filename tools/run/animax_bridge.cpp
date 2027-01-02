#include "animax_bridge.hpp"
#include "recomp_rt.hpp"
#include "rt_host.hpp"

#include <vorbis/vorbisfile.h>
#ifdef PB3_HAVE_WEBP
#include <webp/decode.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <vector>

namespace host::animax {
namespace {

// Exact shared memory offsets written by the in-game Pause -> MODS menu (cave 0x570dbc / 0x570f10):
//   0x537ecc0 (i32) : SUPER VELOCIDADE    (0=Off, 1=On)
//   0x537ecc8 (i32) : IMORTAL             (0=Off, 1=On)
//   0x537eccc (i32) : MUNIÇÃO INFINITA    (0=Off, 1=On)
//   0x537ec80 (i32) : RENASCER APÓS MORTE (0=Off, 1=On)
//   0x537ec88 (i32) : SKINS               (0=Normal, 1..3=AnimaX skins)
//   0x537ec8c (i32) : MODO DE MOVIMENTOS  (0=Normal, 1=AnimaX / Super Jump)
// Shared control header read by caves 0x5703d8 / 0x5704a8 / 0x5705a0 / 0x570d7c:
//   0x537ecc0 + 0x14 (u32): magic == 0x4d ('M')
//   0x537ecc0 + 0x20 (u64): pointer to AnimaxCtx
constexpr uint64_t kSharedHdrOff    = 0x537ecc0ULL;
constexpr uint64_t kModSpeedOff     = 0x537ecc0ULL;
constexpr uint64_t kModImmortalOff  = 0x537ecc8ULL;
constexpr uint64_t kModInfAmmoOff   = 0x537ecccULL;
constexpr uint64_t kModRespawnOff   = 0x537ec80ULL;
constexpr uint64_t kModSkinOff      = 0x537ec88ULL;
constexpr uint64_t kModMoveModeOff  = 0x537ec8cULL;
constexpr uint64_t kCustomizePedOff = 0x42885d8ULL;
constexpr uint64_t kOrigPhysicsOff  = 0x570720ULL;
constexpr uint64_t kObjectsArrOff   = 0x2fafb38ULL;
constexpr uint64_t kObjectsAliveOff = 0x5de754ULL;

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
    float    max_speed;      // +0xdc : max speed clamp (0 disables cave 0x5705a0 so world stays 1x)
    float    jump_y;         // +0xe0 : vertical jump boost
    uint32_t jump_mode;      // +0xe4
    uint64_t particle_buf;   // +0xe8 : pointer to AnimaxParticleBuf (cave 0x5703d8)
    int32_t  substeps;       // +0xf0
    float    dir_x;          // +0xf4
    float    dir_z;          // +0xf8
    uint32_t use_dir;        // +0xfc
    float    fov_boost;      // +0x100: dynamic FOV boost in degrees (cave 0x5704a8)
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
std::atomic<int>  g_speed_tier{5};   // 0=3x, 1=6x, 2=10x, 3=14x, 4=18x, 5=24x (default: 24x from APK!)
std::atomic<bool> g_super_jump{false};
std::atomic<int>  g_trail_mode{0};   // 0=Dinamico(APK), 1=Vermelho(Reverso), 2=Amarelo(Flash), 3=Azul(Zoom), 4=Roxo(24x), 5=Off
std::atomic<int>  g_time_mode{0};    // 0=Normal, 1=Camera Lenta (25%), 2=Tempo Parado (Flash Time!)

constexpr const char* kTimeNames[3] = {"Normal (100%)", "Camera Lenta (20%)", "Tempo Parado (Estatua!)"};

struct FrozenObj {
    uint64_t ptr = 0;
    float mat[0x2d]{};   // 0x000..0x0b4 (3D orientation matrix + render pos)
    float x = 0, y = 0, z = 0;
    float vx = 0, vy = 0, vz = 0;
    float avx = 0, avy = 0, avz = 0;
    float anim[32]{};    // 0x558..0x5d8 (all ped animation phase/cycle/limb floats from 0x125254)
};
constexpr int kMaxFrozen = 1024;
FrozenObj g_frozen[kMaxFrozen];
int g_last_time_mode = 0;

// Saved original ped appearance (+0xa86..0xae6) for SKINS restore
bool g_saved_outfit = false;
uint8_t g_orig_outfit[0x60]{};

static void apply_ped_outfit_preset(uint64_t ped, int32_t skin_id) {
    if (!ped) return;
    const uint64_t app = ped + 0xa86ULL;
    if (!g_saved_outfit) {
        for (int i = 0; i < 0x60; ++i) g_orig_outfit[i] = rt::ld<uint8_t>(app + i);
        g_saved_outfit = true;
    }
    if (skin_id == 0) {
        for (int i = 0; i < 0x60; ++i) rt::st<uint8_t>(app + i, g_orig_outfit[i]);
    } else if (skin_id == 1) {
        // Flash (Red / Gold preset)
        rt::st<uint8_t>(app + 0x3d, 3);  // headgear/mask
        rt::st<uint8_t>(app + 0x3e, 4);  // suit top
        rt::st<uint8_t>(app + 0x42, 2);  // pants
        rt::st<uint8_t>(app + 0x44, 1);  // primary color (red)
        rt::st<uint8_t>(app + 0x45, 4);  // secondary color (yellow/gold)
    } else if (skin_id == 2) {
        // Reverse Flash (Yellow / Red preset)
        rt::st<uint8_t>(app + 0x3d, 3);
        rt::st<uint8_t>(app + 0x3e, 4);
        rt::st<uint8_t>(app + 0x42, 2);
        rt::st<uint8_t>(app + 0x44, 4);  // primary color (yellow)
        rt::st<uint8_t>(app + 0x45, 1);  // secondary color (red)
    } else if (skin_id == 3) {
        // Zoom (Dark / Blue preset)
        rt::st<uint8_t>(app + 0x3d, 5);
        rt::st<uint8_t>(app + 0x3e, 6);
        rt::st<uint8_t>(app + 0x42, 3);
        rt::st<uint8_t>(app + 0x44, 0);  // primary color (black/dark)
        rt::st<uint8_t>(app + 0x45, 3);  // secondary color (blue)
    }
    if (rt::ld<uint8_t>(ped + 0xa84ULL) != 0) {
        rt::st<uint64_t>(ped + 0xb08ULL, 0ULL);
        rt::st<uint8_t>(ped + 0xb10ULL, 0u);
    }
}

static void capture_frozen(FrozenObj& fr, uint64_t obj) {
    fr.ptr = obj;
    for (int k = 0; k < 0x2d; ++k) fr.mat[k] = rt::ld<float>(obj + static_cast<uint64_t>(k) * 4ULL);
    fr.x   = rt::ld<float>(obj + 0x1ccULL);
    fr.y   = rt::ld<float>(obj + 0x1d0ULL);
    fr.z   = rt::ld<float>(obj + 0x1d4ULL);
    fr.vx  = rt::ld<float>(obj + 0x210ULL);
    fr.vy  = rt::ld<float>(obj + 0x214ULL);
    fr.vz  = rt::ld<float>(obj + 0x218ULL);
    fr.avx = rt::ld<float>(obj + 0x21cULL);
    fr.avy = rt::ld<float>(obj + 0x220ULL);
    fr.avz = rt::ld<float>(obj + 0x224ULL);
    for (int k = 0; k < 32; ++k) fr.anim[k] = rt::ld<float>(obj + 0x558ULL + static_cast<uint64_t>(k) * 4ULL);
}

static void enforce_statue(const FrozenObj& fr, uint64_t obj) {
    // Freeze 3D transform matrix + render position
    for (int k = 0; k < 0x2d; ++k) rt::st<float>(obj + static_cast<uint64_t>(k) * 4ULL, fr.mat[k]);
    // Freeze physics position & zero linear/angular velocity
    rt::st<float>(obj + 0x1ccULL, fr.x);
    rt::st<float>(obj + 0x1d0ULL, fr.y);
    rt::st<float>(obj + 0x1d4ULL, fr.z);
    rt::st<float>(obj + 0x210ULL, 0.0f);
    rt::st<float>(obj + 0x214ULL, 0.0f);
    rt::st<float>(obj + 0x218ULL, 0.0f);
    rt::st<float>(obj + 0x21cULL, 0.0f);
    rt::st<float>(obj + 0x220ULL, 0.0f);
    rt::st<float>(obj + 0x224ULL, 0.0f);
    // Freeze all ped skeletal/limb/idle animation floats + set native anim_done flag (+0x554 = 1)!
    rt::st<uint8_t>(obj + 0x554ULL, 1u);
    for (int k = 0; k < 32; ++k) rt::st<float>(obj + 0x558ULL + static_cast<uint64_t>(k) * 4ULL, fr.anim[k]);
}

static void clear_frozen_restore() {
    for (int i = 0; i < kMaxFrozen; ++i) {
        uint64_t p = g_frozen[i].ptr;
        if (p) {
            rt::st<uint8_t>(p + 0x554ULL, 0u);
            rt::st<float>(p + 0x210ULL, g_frozen[i].vx);
            rt::st<float>(p + 0x214ULL, g_frozen[i].vy);
            rt::st<float>(p + 0x218ULL, g_frozen[i].vz);
            rt::st<float>(p + 0x21cULL, g_frozen[i].avx);
            rt::st<float>(p + 0x220ULL, g_frozen[i].avy);
            rt::st<float>(p + 0x224ULL, g_frozen[i].avz);
            g_frozen[i].ptr = 0;
        }
    }
}

static void update_time_dilation(uint64_t player_obj, bool post_pass) {
    const int mode = g_time_mode.load();
    if (mode == 0) {
        if (g_last_time_mode != 0) {
            clear_frozen_restore();
            g_last_time_mode = 0;
        }
        return;
    }

    const uint64_t player_veh = player_obj ? rt::ld<uint64_t>(player_obj + 0x648ULL) : 0ULL;
    const uint64_t arr = rt::g_base + kObjectsArrOff;
    int alive = rt::ld<int32_t>(rt::g_base + kObjectsAliveOff);
    if (alive <= 0 || alive > kMaxFrozen) alive = 512;

    const bool mode_changed = (!post_pass && mode != g_last_time_mode);
    if (!post_pass) g_last_time_mode = mode;

    constexpr float kSlowScale = 0.20f; // smooth 20% slow-mo at full 60 FPS!

    for (int i = 0; i < alive; ++i) {
        uint64_t obj = rt::ld<uint64_t>(arr + static_cast<uint64_t>(i) * 8ULL);
        if (!obj || obj == player_obj || (player_veh && obj == player_veh)) {
            g_frozen[i].ptr = 0;
            continue;
        }
        if (rt::ld<uint64_t>(obj + 0x648ULL) == player_obj) {
            g_frozen[i].ptr = 0;
            continue;
        }

        auto& fr = g_frozen[i];
        if (mode_changed || fr.ptr != obj) {
            capture_frozen(fr, obj);
        }

        if (mode == 2) {
            // TIME STOP: 100% statue-frozen (both ctl_begin and pre-render post_pass)
            enforce_statue(fr, obj);
        } else if (mode == 1 && !post_pass) {
            // SMOOTH SLOW-MO (20%): blend position, rotation, and animation phases smoothly every frame!
            float nx = rt::ld<float>(obj + 0x1ccULL);
            float ny = rt::ld<float>(obj + 0x1d0ULL);
            float nz = rt::ld<float>(obj + 0x1d4ULL);
            float dx = nx - fr.x, dy = ny - fr.y, dz = nz - fr.z;
            if (dx * dx + dy * dy + dz * dz < 400.0f) {
                fr.x += dx * kSlowScale;
                fr.y += dy * kSlowScale;
                fr.z += dz * kSlowScale;
                rt::st<float>(obj + 0x1ccULL, fr.x);
                rt::st<float>(obj + 0x1d0ULL, fr.y);
                rt::st<float>(obj + 0x1d4ULL, fr.z);
                rt::st<float>(obj + 0xa8ULL,  fr.x);
                rt::st<float>(obj + 0xacULL,  fr.y);
                rt::st<float>(obj + 0xb0ULL,  fr.z);
            } else {
                fr.x = nx; fr.y = ny; fr.z = nz;
            }
            // Scale linear velocity smoothly for slow motion
            fr.vx = rt::ld<float>(obj + 0x210ULL);
            fr.vy = rt::ld<float>(obj + 0x214ULL);
            fr.vz = rt::ld<float>(obj + 0x218ULL);
            // Smoothly slow all ped animation phases/timers (+0x558..+0x5d8) to 20%!
            for (int k = 0; k < 32; ++k) {
                float cur = rt::ld<float>(obj + 0x558ULL + static_cast<uint64_t>(k) * 4ULL);
                float d = cur - fr.anim[k];
                if (std::isfinite(cur) && std::isfinite(d) && std::fabs(d) < 4.0f) {
                    fr.anim[k] += d * kSlowScale;
                    rt::st<float>(obj + 0x558ULL + static_cast<uint64_t>(k) * 4ULL, fr.anim[k]);
                } else {
                    fr.anim[k] = cur;
                }
            }
            // Blend rotation matrix smoothly too (0x000..0x0a8)
            for (int k = 0; k < 42; ++k) {
                float cur = rt::ld<float>(obj + static_cast<uint64_t>(k) * 4ULL);
                float d = cur - fr.mat[k];
                if (std::isfinite(cur) && std::fabs(d) < 1.5f) {
                    fr.mat[k] += d * kSlowScale;
                    rt::st<float>(obj + static_cast<uint64_t>(k) * 4ULL, fr.mat[k]);
                } else {
                    fr.mat[k] = cur;
                }
            }
        }
    }
}

constexpr int   kNumTiers = 6;
constexpr float kSpeedTiers[kNumTiers] = {3.0f, 6.0f, 10.0f, 14.0f, 18.0f, 24.0f};
constexpr int   kSubsteps[kNumTiers]   = {3, 6, 10, 14, 18, 24};
constexpr int   kAnimMult[kNumTiers]   = {2, 3, 4, 5, 5, 6};
constexpr const char* kTrailNames[6] = {
    "Dinamico (por velocidade)", "Vermelho (Flash Reverso)", "Amarelo (Flash)",
    "Azul (Zoom)", "Roxo (24x Speed Force)", "Desligado"
};

static uint32_t lightning_color_for(int trail_mode, float spd_mult) {
    if (trail_mode == 1) return 0xffff2420U; // Vermelho Flash Reverso
    if (trail_mode == 2) return 0xffffd43aU; // Amarelo Flash
    if (trail_mode == 3) return 0xff35c8ffU; // Azul Zoom
    if (trail_mode == 4) return 0xffc27bffU; // Roxo Speed Force
    // Dynamic rb_cor exact palette from libANIMAXMODS.so!
    if (spd_mult <= 6.0f)  return 0xffffd43aU;
    if (spd_mult <= 10.0f) return 0xffff8a1fU;
    if (spd_mult <= 14.0f) return 0xffff3b30U;
    if (spd_mult <= 18.0f) return 0xff35c8ffU;
    return 0xffc27bffU;
}

// ---------------- OGG Audio Loader (uses already-linked libvorbisfile) ----------------
struct Clip {
    std::vector<int16_t> samples; // 48kHz stereo S16LE
};
struct Voice {
    const Clip* clip = nullptr;
    size_t pos = 0;
    float gain = 1.0f;
};

Clip g_launch, g_run_loop, g_estrondo, g_pass, g_zap[3];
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
uint32_t g_rng = 0x1337beefU;

// MODS menu sync state
int32_t g_last_menu_speed = 0;
int32_t g_last_menu_skin = 0;
int32_t g_last_menu_move = 0;
int16_t g_max_hp = 100;
bool    g_has_safe_pos = false;
bool    g_was_dead = false;
int     g_respawn_hold_frames = 0;
float   g_safe_x = 0.0f, g_safe_y = 0.0f, g_safe_z = 0.0f;

static float rng_f() {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return float(g_rng & 0xffffU) / 65535.0f;
}

static void set_flash_state(bool v, bool sync_menu) {
    g_flash_on.store(v);
    g_have_pos = false;
    g_was_fast = false;
    if (sync_menu && rt::g_base) {
        rt::st<int32_t>(rt::g_base + kModSpeedOff, v ? 1 : 0);
        g_last_menu_speed = v ? 1 : 0;
    }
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

static void refresh_ped_skin_cache(uint64_t ped) {
    if (!ped) return;
    // Same exact cache flush performed by skin_poll in libANIMAXMODS.so!
    if (rt::ld<uint8_t>(ped + 0xa84ULL) != 0) {
        rt::st<uint64_t>(ped + 0xb08ULL, 0ULL);
        rt::st<uint8_t>(ped + 0xb10ULL, 0u);
    }
}

static bool read_file_bytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto sz = f.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}

} // namespace

// ---------------- Custom APK Intro Player (corrida.bin + corpos.webp + fx.webp + OGG) ----------------
void play_intro(const std::string& assets_dir, int width, int height, bool fullscreen) {
#ifndef PB3_HAVE_WEBP
    (void)assets_dir; (void)width; (void)height; (void)fullscreen;
    return;
#else
    const std::string dir = assets_dir + "/animax";
    std::vector<uint8_t> bin, body_webp, fx_webp;
    if (!read_file_bytes(dir + "/corrida.bin", bin)) return;
    if (bin.size() < 6 + 90 * 24 || std::memcmp(bin.data(), "AXC2", 4) != 0) return;
    if (!read_file_bytes(dir + "/corpos.webp", body_webp)) return;

    uint16_t nframes = 0;
    std::memcpy(&nframes, bin.data() + 4, 2);
    if (nframes == 0 || bin.size() < 6 + static_cast<size_t>(nframes) * 24) return;

    int bw = 0, bh = 0;
    uint8_t* body_rgba = WebPDecodeRGBA(body_webp.data(), body_webp.size(), &bw, &bh);
    if (!body_rgba || bw <= 0 || bh <= 0) return;

    int fw_img = 0, fh_img = 0;
    uint8_t* fx_rgba = nullptr;
    if (read_file_bytes(dir + "/fx.webp", fx_webp)) {
        fx_rgba = WebPDecodeRGBA(fx_webp.data(), fx_webp.size(), &fw_img, &fh_img);
    }

    // Load intro audio clips (launch, pass, estrondo)
    Clip c_launch, c_pass, c_boom;
    load_ogg_48k_stereo(dir + "/launch.ogg", c_launch);
    load_ogg_48k_stereo(dir + "/pass.ogg", c_pass);
    load_ogg_48k_stereo(dir + "/estrondo.ogg", c_boom);

    const bool had_audio = (SDL_WasInit(SDL_INIT_AUDIO) != 0);
    if (!had_audio) SDL_InitSubSystem(SDL_INIT_AUDIO);

    SDL_AudioStream* astream = nullptr;
    SDL_AudioSpec spec{SDL_AUDIO_S16LE, 2, 48000};
    astream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (astream) SDL_ResumeAudioStreamDevice(astream);

    auto push_clip = [&](const Clip& cl) {
        if (astream && !cl.samples.empty()) {
            SDL_PutAudioStreamData(astream, cl.samples.data(), static_cast<int>(cl.samples.size() * 2));
        }
    };

    SDL_WindowFlags wf = fullscreen ? SDL_WINDOW_FULLSCREEN : 0;
    SDL_Window* win = SDL_CreateWindow("Payback 3 - AnimaX", width > 0 ? width : 1280, height > 0 ? height : 720, wf);
    if (!win) {
        WebPFree(body_rgba);
        if (fx_rgba) WebPFree(fx_rgba);
        if (astream) SDL_DestroyAudioStream(astream);
        return;
    }
    SDL_Renderer* ren = SDL_CreateRenderer(win, nullptr);
    if (!ren) {
        SDL_DestroyWindow(win);
        WebPFree(body_rgba);
        if (fx_rgba) WebPFree(fx_rgba);
        if (astream) SDL_DestroyAudioStream(astream);
        return;
    }

    SDL_Texture* tex_body = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, bw, bh);
    SDL_UpdateTexture(tex_body, nullptr, body_rgba, bw * 4);
    SDL_SetTextureBlendMode(tex_body, SDL_BLENDMODE_BLEND);
    WebPFree(body_rgba);

    SDL_Texture* tex_fx = nullptr;
    if (fx_rgba && fw_img > 0 && fh_img > 0) {
        tex_fx = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, fw_img, fh_img);
        SDL_UpdateTexture(tex_fx, nullptr, fx_rgba, fw_img * 4);
        SDL_SetTextureBlendMode(tex_fx, SDL_BLENDMODE_ADD);
        WebPFree(fx_rgba);
    }

    struct BodyFrame {
        uint16_t sx, sy, sw, sh;
        float nx, ny, nw, nh;
    };
    std::vector<BodyFrame> frames(nframes);
    for (uint16_t i = 0; i < nframes; ++i) {
        const uint8_t* p = bin.data() + 6 + i * 24;
        std::memcpy(&frames[i].sx, p + 0, 2);
        std::memcpy(&frames[i].sy, p + 2, 2);
        std::memcpy(&frames[i].sw, p + 4, 2);
        std::memcpy(&frames[i].sh, p + 6, 2);
        std::memcpy(&frames[i].nx, p + 8, 4);
        std::memcpy(&frames[i].ny, p + 12, 4);
        std::memcpy(&frames[i].nw, p + 16, 4);
        std::memcpy(&frames[i].nh, p + 20, 4);
    }

    std::fprintf(stderr, "[animax] Reproduzindo intro customizada do APK (%u frames AXC2)... (qualquer tecla pula)\n", nframes);
    push_clip(c_launch);

    const Uint64 t_start = SDL_GetTicks();
    constexpr double kFps = 30.0;
    const double total_ms = (static_cast<double>(nframes) / kFps) * 1000.0 + 350.0;
    bool skip = false;
    bool played_pass1 = false, played_pass2 = false, played_boom = false;

    while (!skip) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT ||
                ev.type == SDL_EVENT_KEY_DOWN ||
                ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                skip = true;
            }
        }
        double elapsed = static_cast<double>(SDL_GetTicks() - t_start);
        if (elapsed >= total_ms) break;

        int cur = std::min<int>(nframes - 1, static_cast<int>((elapsed / 1000.0) * kFps));
        if (cur >= 10 && !played_pass1) { push_clip(c_pass); played_pass1 = true; }
        if (cur >= 48 && !played_pass2) { push_clip(c_pass); played_pass2 = true; }
        if (cur >= 72 && !played_boom)  { push_clip(c_boom); played_boom = true; }

        int rw = 1280, rh = 720;
        SDL_GetRenderOutputSize(ren, &rw, &rh);
        const float W = static_cast<float>(rw), H = static_cast<float>(rh);

        // Deep Speed-Force background with subtle red/gold pulse on passes
        float pulse = 0.0f;
        if (cur >= 8 && cur <= 20) pulse = 1.0f - std::fabs(cur - 14.0f) / 6.0f;
        if (cur >= 45 && cur <= 60) pulse = std::max(pulse, 1.0f - std::fabs(cur - 52.0f) / 8.0f);
        if (cur >= 70 && cur <= 85) pulse = std::max(pulse, 1.0f - std::fabs(cur - 76.0f) / 9.0f);
        SDL_SetRenderDrawColor(ren,
                               static_cast<Uint8>(10 + pulse * 48),
                               static_cast<Uint8>(6 + pulse * 14),
                               static_cast<Uint8>(16 + pulse * 10), 255);
        SDL_RenderClear(ren);

        // Horizontal speed-force streaks
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_ADD);
        for (int s = 0; s < 14; ++s) {
            float y = H * (0.10f + 0.80f * std::fmod(s * 0.271f + cur * 0.017f, 1.0f));
            float lx = std::fmod(W * 1.4f - (cur * 65.0f + s * 211.0f), W * 1.6f);
            if (lx < -W * 0.4f) lx += W * 1.6f;
            float lw = 140.0f + (s % 4) * 90.0f;
            SDL_SetRenderDrawColor(ren, 255, static_cast<Uint8>(40 + (s % 3) * 70), 24, 55);
            SDL_FRect bar{lx, y, lw, 2.0f + (s % 2) * 1.5f};
            SDL_RenderFillRect(ren, &bar);
        }

        // Draw Flash afterimages (last 4 frames) + current frame from corpos.webp!
        auto draw_body = [&](int idx, Uint8 alpha, Uint8 r, Uint8 g, Uint8 b) {
            if (idx < 0 || idx >= nframes) return;
            const auto& f = frames[idx];
            if (f.sw == 0 || f.sh == 0) return;
            SDL_FRect src{float(f.sx), float(f.sy), float(f.sw), float(f.sh)};
            float dw = f.nw * H * 1.35f;
            float dh = f.nh * H * 1.35f;
            float dx = W * 0.5f + f.nx * (H * 0.52f) - dw * 0.5f;
            float dy = H * 0.52f + f.ny * (H * 0.50f) - dh * 0.5f;
            SDL_FRect dst{dx, dy, dw, dh};
            SDL_SetTextureColorMod(tex_body, r, g, b);
            SDL_SetTextureAlphaMod(tex_body, alpha);
            SDL_RenderTexture(ren, tex_body, &src, &dst);
        };

        for (int tr = 4; tr >= 1; --tr) {
            Uint8 a = static_cast<Uint8>(35 + (4 - tr) * 28);
            draw_body(cur - tr, a, 255, static_cast<Uint8>(40 + (4 - tr) * 35), 25);
        }
        draw_body(cur, 255, 255, 255, 255);

        // Overlay additive lightning sprites from fx.webp near the Flash!
        if (tex_fx) {
            const auto& f = frames[cur];
            float cx = W * 0.5f + f.nx * (H * 0.52f);
            float cy = H * 0.52f + f.ny * (H * 0.50f);
            int tile = (cur * 3) % 16;
            int tx = (tile % 4) * (fw_img / 4);
            int ty = (tile / 4) * (fh_img / 4);
            SDL_FRect fsrc{float(tx), float(ty), float(fw_img / 4), float(fh_img / 4)};
            float fsz = H * 0.42f;
            SDL_FRect fdst{cx - fsz * 0.65f, cy - fsz * 0.5f, fsz * 1.3f, fsz};
            SDL_SetTextureColorMod(tex_fx, 255, 85, 35);
            SDL_SetTextureAlphaMod(tex_fx, 190);
            SDL_RenderTexture(ren, tex_fx, &fsrc, &fdst);
        }

        // Fade out cleanly in the last 350ms
        if (elapsed > total_ms - 350.0) {
            float t = static_cast<float>((elapsed - (total_ms - 350.0)) / 350.0);
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, static_cast<Uint8>(std::clamp(t, 0.0f, 1.0f) * 255.0f));
            SDL_FRect full{0, 0, W, H};
            SDL_RenderFillRect(ren, &full);
        }

        SDL_RenderPresent(ren);
        SDL_Delay(14);
    }

    if (tex_fx) SDL_DestroyTexture(tex_fx);
    if (tex_body) SDL_DestroyTexture(tex_body);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    if (astream) SDL_DestroyAudioStream(astream);
    if (!had_audio) SDL_QuitSubSystem(SDL_INIT_AUDIO);
#endif
}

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
    ok += load_ogg_48k_stereo(dir + "/pass.ogg", g_pass) ? 1 : 0;
    ok += load_ogg_48k_stereo(dir + "/zap1.ogg", g_zap[0]) ? 1 : 0;
    ok += load_ogg_48k_stereo(dir + "/zap2.ogg", g_zap[1]) ? 1 : 0;
    ok += load_ogg_48k_stereo(dir + "/zap3.ogg", g_zap[2]) ? 1 : 0;
    if (ok > 0) g_sfx_ready.store(true);

    std::fprintf(stderr,
        "[animax] Mod AnimaX 3.0.6 detectado! (%d/7 áudios OGG carregados)\n"
        "[animax] Aba Pausa > MODS 100%% integrada! (Super Velocidade 24x, Imortal, Munição Infinita, Renascer, Skins, Movimentos)\n"
        "[animax] Atalhos: F5 / L3 = Flash ON/OFF | F6 = Velocidade (3x..24x) | F7 = Super Pulo | F8 = Cor dos Raios | F9 = Camera Lenta/Parar Tempo | F10 = Parar Tempo\n",
        ok);
}

bool detected() { return g_detected.load(); }

bool on_key_down(SDL_Scancode sc) {
    if (!g_detected.load()) return false;
    if (sc == SDL_SCANCODE_F5) {
        set_flash_state(!g_flash_on.load(), true);
        return true;
    }
    if (sc == SDL_SCANCODE_F6) {
        int next = (g_speed_tier.load() + 1) % kNumTiers;
        g_speed_tier.store(next);
        std::fprintf(stderr, "[animax] Velocidade do Flash: %.0fx (substeps=%d)\n", kSpeedTiers[next], kSubsteps[next]);
        return true;
    }
    if (sc == SDL_SCANCODE_F7) {
        bool v = !g_super_jump.load();
        g_super_jump.store(v);
        if (rt::g_base) {
            rt::st<int32_t>(rt::g_base + kModMoveModeOff, v ? 1 : 0);
            g_last_menu_move = v ? 1 : 0;
        }
        std::fprintf(stderr, "[animax] Super Pulo / Modo AnimaX: %s\n", v ? "ON" : "OFF");
        return true;
    }
    if (sc == SDL_SCANCODE_F8) {
        int next = (g_trail_mode.load() + 1) % 6;
        g_trail_mode.store(next);
        std::fprintf(stderr, "[animax] Raios 3D: %s\n", kTrailNames[next]);
        return true;
    }
    if (sc == SDL_SCANCODE_F9) {
        int next = (g_time_mode.load() + 1) % 3;
        g_time_mode.store(next);
        play_clip(next == 0 ? g_zap[2] : (next == 2 ? g_estrondo : g_launch), 0.65f);
        std::fprintf(stderr, "[animax] Dilatacao do Tempo: %s\n", kTimeNames[next]);
        return true;
    }
    if (sc == SDL_SCANCODE_F10) {
        int next = (g_time_mode.load() == 2) ? 0 : 2;
        g_time_mode.store(next);
        play_clip(next == 2 ? g_estrondo : g_zap[2], 0.70f);
        std::fprintf(stderr, "[animax] Tempo Parado (Flash Time): %s\n", next == 2 ? "PAUSADO!" : "NORMAL");
        return true;
    }
    return false;
}

bool on_pad_down(SDL_GamepadButton btn, bool on_foot) {
    if (!g_detected.load()) return false;
    if (btn == SDL_GAMEPAD_BUTTON_LEFT_STICK && on_foot) {
        set_flash_state(!g_flash_on.load(), true);
        return true;
    }
    return false;
}

void tick(rt::Ctx* c, int player_idx, uint64_t player_obj, bool on_foot, bool moving_input, float dt) {
    if (!g_detected.load() || !rt::g_base) return;
    const uint64_t hdr = rt::g_base + kSharedHdrOff;

    // 1) Sync all 6 options from the in-game Pause -> MODS menu!
    const int32_t menu_speed    = rt::ld<int32_t>(rt::g_base + kModSpeedOff);
    const int32_t menu_immortal = rt::ld<int32_t>(rt::g_base + kModImmortalOff);
    const int32_t menu_inf_ammo = rt::ld<int32_t>(rt::g_base + kModInfAmmoOff);
    const int32_t menu_respawn  = rt::ld<int32_t>(rt::g_base + kModRespawnOff);
    const int32_t menu_skin     = rt::ld<int32_t>(rt::g_base + kModSkinOff);
    const int32_t menu_move     = rt::ld<int32_t>(rt::g_base + kModMoveModeOff);

    if (menu_speed != g_last_menu_speed) {
        g_last_menu_speed = menu_speed;
        set_flash_state(menu_speed != 0, false);
    }
    if (menu_move != g_last_menu_move) {
        g_last_menu_move = menu_move;
        g_super_jump.store(menu_move != 0);
        std::fprintf(stderr, "[animax] Menu MODS -> Modo de Movimentos: %s\n", menu_move ? "AnimaX (Super Pulo ON)" : "Normal");
    }
    if (menu_skin != g_last_menu_skin) {
        g_last_menu_skin = menu_skin;
        apply_ped_outfit_preset(player_obj, menu_skin);
        apply_ped_outfit_preset(rt::ld<uint64_t>(rt::g_base + kCustomizePedOff), menu_skin);
        // Automatically align lightning palette to chosen skin (0=Dynamic, 1=Yellow, 2=Red Reverse, 3=Blue Zoom)
        if (menu_skin == 0) g_trail_mode.store(0);
        else if (menu_skin == 1) g_trail_mode.store(2);
        else if (menu_skin == 2) g_trail_mode.store(1);
        else if (menu_skin == 3) g_trail_mode.store(3);
        std::fprintf(stderr, "[animax] Menu MODS -> Skin #%d aplicada (raios=%s)\n",
                     menu_skin, kTrailNames[g_trail_mode.load()]);
    }

    // 2) Apply IMORTAL, MUNIÇÃO INFINITA, RENASCER APÓS MORTE, and Time Dilation (F9/F10)
    update_time_dilation(player_obj, false);
    if (player_obj) {
        const int16_t hp = rt::ld<int16_t>(player_obj + 0x600ULL);
        const uint8_t state = rt::ld<uint8_t>(player_obj + 0x7e4ULL);
        if (hp > g_max_hp && hp < 10000) g_max_hp = hp;

        // IMORTAL (God Mode)
        if (menu_immortal != 0) {
            if (hp < g_max_hp) rt::st<int16_t>(player_obj + 0x600ULL, g_max_hp);
            if (state == 7) rt::st<uint8_t>(player_obj + 0x7e4ULL, 0u);
        }

        // MUNIÇÃO INFINITA (all 10 weapon ammo slots from fnAmmo @ 0x25fb88)
        if (menu_inf_ammo != 0) {
            static constexpr uint64_t kAmmoOffs[10] = {
                0x608, 0x60a, 0x60c, 0x60e, 0x610, 0x614, 0x616, 0x618, 0x61a, 0x61c
            };
            for (uint64_t off : kAmmoOffs) {
                int16_t cur = rt::ld<int16_t>(player_obj + off);
                if (cur > 0 && cur < 999) rt::st<int16_t>(player_obj + off, static_cast<int16_t>(999));
            }
        }

        // RENASCER APÓS MORTE (same logic as respawn_watch in libANIMAXMODS.so!)
        if (menu_respawn != 0) {
            const bool alive = (hp > 0 && state != 7);
            if (alive) {
                if (g_was_dead && g_has_safe_pos) {
                    g_was_dead = false;
                    g_respawn_hold_frames = 8;
                    std::fprintf(stderr, "[animax] Renascido no local da morte!\n");
                }
                if (g_respawn_hold_frames > 0) {
                    rt::st<float>(player_obj + 0x1ccULL, g_safe_x);
                    rt::st<float>(player_obj + 0x1d0ULL, g_safe_y + 0.5f);
                    rt::st<float>(player_obj + 0x1d4ULL, g_safe_z);
                    rt::st<float>(player_obj + 0xa8ULL,  g_safe_x);
                    rt::st<float>(player_obj + 0xacULL,  g_safe_y + 0.5f);
                    rt::st<float>(player_obj + 0xb0ULL,  g_safe_z);
                    rt::st<float>(player_obj + 0x210ULL, 0.0f);
                    rt::st<float>(player_obj + 0x214ULL, 0.0f);
                    rt::st<float>(player_obj + 0x218ULL, 0.0f);
                    rt::st<uint32_t>(player_obj + 0x574ULL, 0u);
                    --g_respawn_hold_frames;
                } else {
                    g_safe_x = rt::ld<float>(player_obj + 0x1ccULL);
                    g_safe_y = rt::ld<float>(player_obj + 0x1d0ULL);
                    g_safe_z = rt::ld<float>(player_obj + 0x1d4ULL);
                    g_has_safe_pos = true;
                }
            } else {
                g_was_dead = true;
            }
        } else {
            g_was_dead = false;
            g_respawn_hold_frames = 0;
        }
    }

    // 3) Super Speed (Flash Mode up to 24x, player-only!)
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
    const float target_mult = kSpeedTiers[tier];
    const float px = rt::ld<float>(player_obj + 0x1ccULL);
    const float py = rt::ld<float>(player_obj + 0x1d0ULL);
    const float pz = rt::ld<float>(player_obj + 0x1d4ULL);
    const float vx = rt::ld<float>(player_obj + 0x210ULL);
    const float vy = rt::ld<float>(player_obj + 0x214ULL);
    const float vz = rt::ld<float>(player_obj + 0x218ULL);

    const float hspd_raw = std::sqrt(vx * vx + vz * vz);
    float disp_dx = 0.0f, disp_dz = 0.0f;
    float disp_spd = hspd_raw * 60.0f;
    if (g_have_pos && dt > 0.002f) {
        disp_dx = px - g_lx;
        disp_dz = pz - g_lz;
        float measured = std::sqrt(disp_dx * disp_dx + disp_dz * disp_dz) / dt;
        if (measured < 400.0f) disp_spd = std::max(disp_spd, measured);
    }
    g_lx = px; g_ly = py; g_lz = pz; g_have_pos = true;
    if (!moving_input) g_smooth_spd *= std::max(0.0f, 1.0f - dt * 20.0f);
    else g_smooth_spd += (disp_spd - g_smooth_spd) * std::clamp(dt * 14.0f, 0.0f, 1.0f);

    const float ratio = moving_input ? std::clamp((g_smooth_spd - 2.0f) / 22.0f, 0.0f, 1.0f) : 0.0f;
    const double now_s = static_cast<double>(SDL_GetTicks()) * 0.001;

    // Keep cave 0x5705a0 disabled (max_speed = 0.0f) so cars, traffic, cops and NPCs stay 100% normal 1x!
    // Caves 0x570d7c (player-only anim), 0x5704a8 (FOV) and 0x5703d8 (3D sparks) remain native.
    g_ctx.player_obj = player_obj;
    g_ctx.anim_speed = (moving_input && hspd_raw > 0.005f) ? kAnimMult[tier] : 1;
    g_ctx.speed_mult = 0.0f;
    g_ctx.max_speed  = 0.0f;
    g_ctx.substeps   = 0;
    g_ctx.jump_y     = 0.0f;
    g_ctx.jump_mode  = 0;
    g_ctx.use_dir    = 0;
    g_ctx.fov_boost  = (14.0f + target_mult * 0.5f) * ratio; // up to +26 deg FOV at 24x!

    // Super Jump (player-only, triggered once on takeoff)
    if (g_super_jump.load() && vy > 0.08f && (now_s - g_last_jump_s) > 0.45) {
        rt::st<float>(player_obj + 0x214ULL, std::max(vy * 2.4f, 0.50f));
        g_last_jump_s = now_s;
    }

    // Publish header (max_speed=0 keeps 0x5705a0 off)
    rt::st<uint64_t>(hdr + 0x20ULL, reinterpret_cast<uint64_t>(&g_ctx));
    rt::st<uint32_t>(hdr + 0x14ULL, 0x4dU); // 'M'

    // Player-only Flash Speed substeps up to REAL 24x!
    // Compensates per-step damping inside 0x372670 (*1.35) so 24x feels truly blistering fast
    // while keeping full wall/building collision and 100% instant braking when releasing input!
    if (c && player_idx >= 0 && moving_input && hspd_raw > 0.004f) {
        const int extra_steps = std::max(1, kSubsteps[tier] - 1);
        const float cur_vy = rt::ld<float>(player_obj + 0x214ULL);
        const float sub_vy = (std::fabs(cur_vy) < 0.05f) ? 0.0f : (cur_vy / static_cast<float>(kSubsteps[tier]));
        const float sub_vx = vx * 1.35f;
        const float sub_vz = vz * 1.35f;
        rt::Ctx saved = *c;
        for (int s = 0; s < extra_steps; ++s) {
            rt::st<float>(player_obj + 0x210ULL, sub_vx);
            rt::st<float>(player_obj + 0x214ULL, sub_vy);
            rt::st<float>(player_obj + 0x218ULL, sub_vz);
            rt::call(c, rt::g_base + kOrigPhysicsOff, static_cast<uint64_t>(player_idx), player_obj);
        }
        *c = saved;
        rt::st<float>(player_obj + 0x210ULL, vx);
        rt::st<float>(player_obj + 0x214ULL, cur_vy);
        rt::st<float>(player_obj + 0x218ULL, vz);
    }

    // Re-read post-substep player position for accurate 3D lightning placement
    const float fpx = rt::ld<float>(player_obj + 0x1ccULL);
    const float fpy = rt::ld<float>(player_obj + 0x1d0ULL);
    const float fpz = rt::ld<float>(player_obj + 0x1d4ULL);

    // Native 3D lightning/spark trail via cave 0x5703d8 -> 0x35c70c
    const int tmode = g_trail_mode.load();
    if (tmode < 5 && moving_input && hspd_raw > 0.008f) {
        const uint32_t col = lightning_color_for(tmode, target_mult);
        const float inv_h = 1.0f / std::max(hspd_raw, 0.008f);
        const float dx_dir = vx * inv_h;
        const float dz_dir = vz * inv_h;
        uint32_t n = static_cast<uint32_t>(12 + ratio * 24.0f);
        if (n > 90) n = 90;
        g_pbuf.count = n;
        for (uint32_t i = 0; i < n; ++i) {
            auto& pt = g_pbuf.items[i];
            float t = static_cast<float>(i) / static_cast<float>(n);
            pt.x = fpx - dx_dir * t * (1.4f + ratio * 3.5f) + (rng_f() - 0.5f) * 0.70f;
            pt.y = fpy + 0.25f + rng_f() * 1.45f;
            pt.z = fpz - dz_dir * t * (1.4f + ratio * 3.5f) + (rng_f() - 0.5f) * 0.70f;
            pt.vx = -dx_dir * 1.6f + (rng_f() - 0.5f) * 2.4f;
            pt.vy = (rng_f() - 0.35f) * 1.8f;
            pt.vz = -dz_dir * 1.6f + (rng_f() - 0.5f) * 2.4f;
            pt.size = 0.16f + rng_f() * 0.26f;
            pt.color = col;
            pt.life = 0.18f + rng_f() * 0.24f;
            pt.kind = 0x83; // native Payback 3 additive spark/glow particle
        }
        g_ctx.particle_buf = reinterpret_cast<uint64_t>(&g_pbuf);
    } else {
        g_pbuf.count = 0;
        g_ctx.particle_buf = 0;
    }

    // Real Speed-Force OGG audio triggers
    g_target_run_gain.store(ratio * 0.55f);
    bool fast = (ratio > 0.72f);
    if (fast && !g_was_fast && (now_s - g_last_boom_s) > 2.2) {
        play_clip(g_estrondo, 0.80f);
        g_last_boom_s = now_s;
    }
    g_was_fast = fast;
    if (ratio > 0.35f && (now_s - g_last_zap_s) > 0.70) {
        play_clip(g_zap[g_zap_rr.fetch_add(1) % 3], 0.44f);
        g_last_zap_s = now_s;
    }
}

void post_frame_freeze(uint64_t player_obj) {
    if (!g_detected.load() || !rt::g_base) return;
    if (g_time_mode.load() == 2) {
        update_time_dilation(player_obj, true);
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
            g_loop_gain += (target_g - g_loop_gain) * 0.0015f;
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
                g_voices.erase(g_voices.begin() + static_cast<std::ptrdiff_t>(v));
            }
        }
        dst[i] = static_cast<int16_t>(std::clamp<int32_t>(acc, -32767, 32767));
    }
}

} // namespace host::animax
