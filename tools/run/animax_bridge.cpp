#include "animax_bridge.hpp"
#include "recomp_rt.hpp"
#include "rt_host.hpp"

#include <vorbis/vorbisfile.h>
#ifdef PB3_HAVE_WEBP
#include <webp/decode.h>
#endif
#ifndef _WIN32
#include <dlfcn.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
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
//   0x537ec88 (i32) : SKINS               (0=Normal, 1=Flash, 2=Reverse Flash, 3=Zoom)
//   0x537ec8c (i32) : MODO DE MOVIMENTOS  (0=Normal, 1=AnimaX / Super Jump)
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
constexpr uint64_t kGuestMallocOff  = 0x5b65f0ULL;
constexpr uint64_t kGuestFreeOff    = 0x5b6600ULL;
constexpr uint64_t kAddStatOff      = 0x386f38ULL; // AddStat(stat_id, delta): 0xa5=coins earned, 0xb0=coins spent
constexpr uint64_t kSaveLoadedOff   = 0x427f448ULL; // u8: save/profile stats initialized
constexpr uint64_t kStatCountOff    = 0x427c518ULL; // s32: number of profile stat records
constexpr uint64_t kStatRecordsOff  = 0x4276918ULL; // StatRecord[N], stride 0x2e0, stat[k] at +0x0c + k*4
constexpr uint64_t kGetDriverPedOff = 0x351680ULL; // rp_pessoa_minha(veh, 0xbc) -> driver ped inside vehicle
constexpr uint64_t kPedPoseAnimOff  = 0x125254ULL; // Ped skeletal animation update (entry -> 0x570d7c)
constexpr uint64_t kWaterHeightOff  = 0x38fc08ULL; // Returns water surface Y at float[3] pos, or NaN if no water
constexpr int64_t  kInfiniteCoins   = 9999999LL;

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

struct alignas(16) AnimaxCtx {
    uint8_t  pad0[0xc8];
    uint64_t player_obj;     // +0xc8
    int32_t  anim_speed;     // +0xd0
    uint32_t pad1;           // +0xd4
    float    speed_mult;     // +0xd8
    float    max_speed;      // +0xdc
    float    jump_y;         // +0xe0
    uint32_t jump_mode;      // +0xe4
    uint64_t particle_buf;   // +0xe8
    int32_t  substeps;       // +0xf0
    float    dir_x;          // +0xf4
    float    dir_z;          // +0xf8
    uint32_t use_dir;        // +0xfc
    float    fov_boost;      // +0x100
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
std::atomic<int>  g_speed_tier{5};   // 0=3x, 1=6x, 2=10x, 3=14x, 4=18x, 5=24x (default: 24x!)
std::atomic<bool> g_super_jump{false};
std::atomic<int>  g_trail_mode{0};   // 0=Dinamico, 1=Vermelho(Reverso), 2=Amarelo(Flash), 3=Azul(Zoom), 4=Roxo(24x), 5=Off
std::atomic<int>  g_time_mode{0};    // 0=Normal, 1=Camera Lenta (25%), 2=Tempo Parado (100% Estatua!)
std::atomic<uint64_t> g_cur_player{0};
std::atomic<bool> g_hooks_wired{false};

constexpr int   kNumTiers = 6;
constexpr float kSpeedTiers[kNumTiers] = {3.0f, 6.0f, 10.0f, 14.0f, 18.0f, 24.0f};
constexpr int   kSubsteps[kNumTiers]   = {3, 6, 10, 14, 18, 24};
constexpr int   kAnimMult[kNumTiers]   = {2, 3, 4, 5, 5, 6};
constexpr const char* kTrailNames[6] = {
    "Dinamico (por velocidade)", "Vermelho (Flash Reverso)", "Amarelo (Flash)",
    "Azul (Zoom)", "Roxo (24x Speed Force)", "Desligado"
};
constexpr const char* kTimeNames[3] = {"Normal (100%)", "Camera Lenta (25%)", "Tempo Parado (100% Estatua!)"};

// ---------------- 3D Flash / Reverse Flash / Zoom Skins loaded from user's libANIMAXMODS.so ----------------
struct SkinMesh {
    std::vector<uint8_t> verts; // 36 bytes per vertex (sk_v)
    std::vector<uint8_t> tris;  // 6 bytes per triangle (sk_t)
    uint32_t nverts = 0;
    uint32_t ntris = 0;
};
SkinMesh g_skins[4]; // index 1=Flash, 2=Reverse Flash, 3=Zoom
bool g_skins_loaded = false;
std::vector<uint8_t> g_gp_bin; // Custom AnimaX walk/run keyframes (0x2f10d0, 2 * 0x37abc = 0x6f578 bytes)
bool g_gp_bin_loaded = false;
std::atomic<uint64_t> g_cur_player_ped{0}; // Actual player PED pointer even when driving a vehicle!
uint8_t g_player_app[0x56]{};
std::atomic<bool> g_has_player_app{false};

static bool read_file_bytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto sz = f.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), sz));
}

static bool load_skins_from_mod_so(const std::string& assets_dir) {
    std::filesystem::path mod_so = std::filesystem::path(assets_dir).parent_path() / "libANIMAXMODS.so";
    std::vector<uint8_t> elf;
    if (!read_file_bytes(mod_so.string(), elf) || elf.size() < 64) return false;
    if (elf[0] != 0x7f || elf[1] != 'E' || elf[2] != 'L' || elf[3] != 'F') return false;

    uint64_t phoff = 0;
    uint16_t phentsize = 0, phnum = 0;
    std::memcpy(&phoff, elf.data() + 32, 8);
    std::memcpy(&phentsize, elf.data() + 54, 2);
    std::memcpy(&phnum, elf.data() + 56, 2);

    struct Seg { uint64_t vaddr, filesz, off; };
    std::vector<Seg> segs;
    for (uint16_t i = 0; i < phnum; ++i) {
        uint64_t p = phoff + static_cast<uint64_t>(i) * phentsize;
        if (p + 56 > elf.size()) break;
        uint32_t p_type = 0;
        uint64_t p_off = 0, p_vaddr = 0, p_filesz = 0;
        std::memcpy(&p_type, elf.data() + p, 4);
        std::memcpy(&p_off, elf.data() + p + 8, 8);
        std::memcpy(&p_vaddr, elf.data() + p + 16, 8);
        std::memcpy(&p_filesz, elf.data() + p + 32, 8);
        if (p_type == 1) segs.push_back({p_vaddr, p_filesz, p_off});
    }

    auto copy_vaddr = [&](uint64_t va, size_t len, std::vector<uint8_t>& dst) -> bool {
        for (const auto& s : segs) {
            if (va >= s.vaddr && (va - s.vaddr) + len <= s.filesz) {
                uint64_t fo = s.off + (va - s.vaddr);
                if (fo + len <= elf.size()) {
                    dst.assign(elf.begin() + fo, elf.begin() + fo + len);
                    return true;
                }
            }
        }
        return false;
    };

    // Exact mesh addresses & counts verified in sk_calc (0x4c4500..0x4c4588) of libANIMAXMODS.so v3.0.6-187:
    struct Spec { uint64_t v_va, t_va; uint32_t nv, nt; };
    static constexpr Spec kSpecs[3] = {
        {0x43faf8ULL, 0x47b720ULL, 0x0d8aU, 0x11aeU}, // Skin 1: Flash (3466 verts, 4526 tris)
        {0x3fb59cULL, 0x46d620ULL, 0x1e5fU, 0x2580U}, // Skin 2: Reverse Flash (7775 verts, 9600 tris)
        {0x3aef28ULL, 0x45e260ULL, 0x21f5U, 0x28a0U}, // Skin 3: Zoom (8693 verts, 10400 tris)
    };

    int ok = 0;
    for (int i = 0; i < 3; ++i) {
        auto& sm = g_skins[i + 1];
        if (copy_vaddr(kSpecs[i].v_va, static_cast<size_t>(kSpecs[i].nv) * 36u, sm.verts) &&
            copy_vaddr(kSpecs[i].t_va, static_cast<size_t>(kSpecs[i].nt) * 6u, sm.tris)) {
            sm.nverts = kSpecs[i].nv;
            sm.ntris  = kSpecs[i].nt;
            ++ok;
        }
    }
    g_skins_loaded = (ok == 3);
    // Load real AnimaX custom walk/run animation table gp_bin (0x2f10d0, size 0x6f578 = Male + Female)
    if (copy_vaddr(0x2f10d0ULL, 0x6f578u, g_gp_bin)) {
        g_gp_bin_loaded = true;
        std::fprintf(stderr, "[animax] Animacoes customizadas gp_bin carregadas (%.1f KiB)!\n",
                     static_cast<double>(g_gp_bin.size()) / 1024.0);
    }
    return g_skins_loaded;
}

static uint64_t guest_malloc(rt::Ctx*, uint64_t sz) {
    // Guest malloc/free in payback3-up map directly to host std::malloc / std::free (runtime/shims.cpp)!
    return reinterpret_cast<uint64_t>(std::malloc(static_cast<size_t>(sz ? sz : 1)));
}

static void guest_free(rt::Ctx*, uint64_t ptr) {
    if (!ptr) return;
    std::free(reinterpret_cast<void*>(ptr));
}

// Direct C++ port of sk_calc (0x4c4500..0x4c52b0) replacing MeshOut* slot 1 with the real 3D suit
static void apply_3d_skin_mesh(rt::Ctx* c, uint64_t mesh_out, int32_t skin_id) {
    if (!g_skins_loaded || !mesh_out || skin_id < 1 || skin_id > 3) return;
    const auto& sm = g_skins[skin_id];
    if (sm.nverts == 0 || sm.ntris == 0) return;

    // Exact safety guards from sk_calc (0x4c4590..0x4c45b8):
    if (rt::ld<uint64_t>(mesh_out + 0x00ULL) == 0) return;
    uint64_t t0 = rt::ld<uint64_t>(mesh_out + 0xa0ULL);
    if (t0 == 0) return;
    if (rt::ld<uint64_t>(mesh_out + 0x140ULL) < 0x6cULL) return;
    if (rt::ld<int32_t>(mesh_out + 0x1e0ULL) < 1) return;
    if (rt::ld<uint8_t>(mesh_out + 0x280ULL) != 0) return;

    const uint64_t v_bytes  = static_cast<uint64_t>(sm.nverts) * 36ULL;
    const uint64_t sv_bytes = static_cast<uint64_t>(sm.nverts) * 20ULL;
    const uint64_t t_bytes  = static_cast<uint64_t>(sm.ntris)  * 6ULL;

    uint64_t v_buf  = guest_malloc(c, v_bytes);
    uint64_t sv_buf = guest_malloc(c, sv_bytes);
    uint64_t t_buf  = guest_malloc(c, t_bytes);
    uint64_t st_buf = guest_malloc(c, t_bytes);
    if (!v_buf || !sv_buf || !t_buf || !st_buf) {
        guest_free(c, v_buf);
        guest_free(c, sv_buf);
        guest_free(c, t_buf);
        guest_free(c, st_buf);
        return;
    }

    // Copy 36-byte skinned vertices & 6-byte triangle indices directly into guest buffers
    std::memcpy(reinterpret_cast<void*>(v_buf), sm.verts.data(), v_bytes);
    std::memcpy(reinterpret_cast<void*>(t_buf), sm.tris.data(), t_bytes);
    std::memcpy(reinterpret_cast<void*>(st_buf), sm.tris.data(), t_bytes);

    // Remap AnimaX custom finger bones (27..29 = left fingers -> bone 15 left hand [45];
    // 30..32 = right fingers -> bone 23 right hand [69]) because Payback 3's default skeleton
    // only computes bones 0..26, leaving slots 27..32 uninitialized (which stretched the hands sideways!).
    auto remap_bone = [](uint8_t b) -> uint8_t {
        if (b == 81u || b == 84u || b == 87u) return 45u; // Left fingers -> Left wrist/hand
        if (b == 90u || b == 93u || b == 96u) return 69u; // Right fingers -> Right wrist/hand
        return b;
    };
    uint8_t* v_dst = reinterpret_cast<uint8_t*>(v_buf);
    for (uint32_t i = 0; i < sm.nverts; ++i) {
        uint8_t* v = v_dst + static_cast<size_t>(i) * 36u;
        v[0x14] = remap_bone(v[0x14]);
        v[0x15] = remap_bone(v[0x15]);
        v[0x16] = remap_bone(v[0x16]);
    }

    // Build 20-byte shadow vertices exactly as in sk_calc @ 0x4c5100..0x4c5154 (using remapped bones!)
    const uint8_t* src = v_dst;
    uint8_t* dst = reinterpret_cast<uint8_t*>(sv_buf);
    for (uint32_t i = 0; i < sm.nverts; ++i) {
        const uint8_t* v = src + static_cast<size_t>(i) * 36u;
        uint8_t* d = dst + static_cast<size_t>(i) * 20u;
        std::memcpy(d + 0x00, v + 0x00, 12); // pos x,y,z
        d[0x0c] = v[0x14];
        d[0x0d] = v[0x15];
        d[0x0e] = v[0x16];
        d[0x0f] = 0;
        d[0x10] = v[0x1f];
        d[0x11] = v[0x23];
        d[0x12] = 0;
        d[0x13] = 0;
    }

    // Free previous slot 1..4 buffers (exact sequence @ 0x4c5158..0x4c5234)
    guest_free(c, rt::ld<uint64_t>(mesh_out + 0x08ULL));
    guest_free(c, rt::ld<uint64_t>(mesh_out + 0xa8ULL));
    guest_free(c, rt::ld<uint64_t>(mesh_out + 0x10ULL));
    guest_free(c, rt::ld<uint64_t>(mesh_out + 0xb0ULL));
    guest_free(c, rt::ld<uint64_t>(mesh_out + 0x18ULL));
    guest_free(c, rt::ld<uint64_t>(mesh_out + 0xb8ULL));
    guest_free(c, rt::ld<uint64_t>(mesh_out + 0x20ULL));
    guest_free(c, rt::ld<uint64_t>(mesh_out + 0xc0ULL));

    // Clear slots 2 & 4
    rt::st<uint64_t>(mesh_out + 0x10ULL, 0ULL);
    rt::st<uint64_t>(mesh_out + 0xb0ULL, 0ULL);
    rt::st<uint64_t>(mesh_out + 0x150ULL, 0ULL);
    rt::st<uint32_t>(mesh_out + 0x1e8ULL, 0u);
    rt::st<uint32_t>(mesh_out + 0x238ULL, 0u);

    rt::st<uint64_t>(mesh_out + 0x20ULL, 0ULL);
    rt::st<uint64_t>(mesh_out + 0xc0ULL, 0ULL);
    rt::st<uint64_t>(mesh_out + 0x160ULL, 0ULL);
    rt::st<uint32_t>(mesh_out + 0x1f0ULL, 0u);
    rt::st<uint32_t>(mesh_out + 0x240ULL, 0u);

    // Install real 3D suit in slot 1 (TexGroupAnimaXS) + shadow mesh in slot 3 (exact @ 0x4c5248..0x4c5298)
    rt::st<uint64_t>(mesh_out + 0x08ULL,  v_buf);
    rt::st<uint64_t>(mesh_out + 0xa8ULL,  t_buf);
    rt::st<uint64_t>(mesh_out + 0x148ULL, v_bytes);
    rt::st<uint32_t>(mesh_out + 0x1e4ULL, sm.ntris);
    rt::st<uint32_t>(mesh_out + 0x234ULL, sm.ntris);

    rt::st<uint64_t>(mesh_out + 0x18ULL,  sv_buf);
    rt::st<uint64_t>(mesh_out + 0xb8ULL,  st_buf);
    rt::st<uint64_t>(mesh_out + 0x158ULL, sv_bytes);
    rt::st<uint32_t>(mesh_out + 0x1ecULL, sm.ntris);
    rt::st<uint32_t>(mesh_out + 0x23cULL, sm.ntris);

    // Hide base ped head/body geometry in slot 0 so only the full 3D Flash suit renders!
    rt::st<uint32_t>(t0 + 0ULL, 0u);
    rt::st<uint16_t>(t0 + 4ULL, 0u);
    rt::st<uint64_t>(mesh_out + 0x140ULL, 0x6cULL);
    rt::st<uint32_t>(mesh_out + 0x1e0ULL, 1u);
    rt::st<uint32_t>(mesh_out + 0x230ULL, 1u);
    rt::st<uint32_t>(mesh_out + 0x5b0ULL, 0u);
}

// ---------------- Native Recompiler Hooks (exact equivalents of dil_loop 0x2d5718->0x2d56f4, phys, anim, sk_calc!) ----------------
float g_loop_acc[2048]{};
float g_phys_acc[2048]{};
float g_anim_acc[2048]{};

static bool is_player_or_mount(uint64_t obj, uint64_t player) {
    if (!obj || !player) return false;
    if (obj == player) return true;
    const uint64_t pped = g_cur_player_ped.load(std::memory_order_relaxed);
    if (pped && obj == pped) return true;
    uint64_t pveh = rt::ld<uint64_t>(player + 0x648ULL);
    if (pveh && obj == pveh) return true;
    // IMPORTANT: Do NOT exempt projectiles/bullets whose owner (+0x648) is player!
    // Only exempt passengers riding inside the player's current vehicle.
    if (pveh && rt::ld<uint64_t>(obj + 0x648ULL) == pveh) {
        uint64_t ty = rt::ld<uint64_t>(obj + 0x18ULL);
        if (ty >= 0x10000ULL && (ty & 7ULL) == 0 && rt::ld<uint8_t>(ty + 0x41ULL) == 1u)
            return true;
    }
    return false;
}

// Hook at 0x570720 (destino = "ret"): exact native physics simulation gate (dil_loop)!
// Freezes cars, wheels, bullets, dying/falling NPCs 100% solid in Time Stop, and 25% Slow-Mo!
bool hook_cb_phys(rt::Ctx* c) {
    const int mode = g_time_mode.load(std::memory_order_relaxed);
    if (mode == 0) return false;
    const uint32_t idx = static_cast<uint32_t>(c->x[0]);
    if (idx >= 2048u) return false;
    const uint64_t obj = rt::ld<uint64_t>(rt::g_base + kObjectsArrOff + static_cast<uint64_t>(idx) * 8ULL);
    if (!obj) return false;
    const uint64_t player = g_cur_player.load(std::memory_order_relaxed);
    if (is_player_or_mount(obj, player)) return false;

    if (mode == 2) return true; // TIME STOP: skip physics 100% (cars, wheels, falling dead NPCs frozen solid!)
    // SLOW-MO (25%): advance 1 out of every 4 simulation ticks
    g_phys_acc[idx] += 0.25f;
    if (g_phys_acc[idx] < 1.0f) return true;
    g_phys_acc[idx] -= 1.0f;
    return false;
}

// Hook at 0x570d7c (destino = "ret"):
// 1) Runs exact AnimaX custom movement animations (pose_mv @ 0x4bbbf0 using gp_bin) when Modo de Movimentos == 1!
// 2) Runs exact native ped animation gate (dil_anim) for Time Stop / Slow-Mo!
bool hook_cb_anim(rt::Ctx* c) {
    static thread_local bool s_in_pose_mv = false;
    if (s_in_pose_mv) return false;

    const uint64_t ped = c->x[0];
    const uint64_t player = g_cur_player.load(std::memory_order_relaxed);
    const uint64_t pped   = g_cur_player_ped.load(std::memory_order_relaxed);

    // 1) Exact C++ port of libANIMAXMODS.so pose_mv (0x4bbbf0..0x4bbcc4) + hooked_pose clamp (0x4ba498..0x4ba528)
    if (ped && (ped == pped || ped == player) && g_gp_bin_loaded && rt::g_base &&
        rt::ld<int32_t>(rt::g_base + kModMoveModeOff) == 1) {
        const uint64_t got_base   = rt::g_base + 0x5cd9b0ULL;
        const uint64_t p_male_ptr = rt::ld<uint64_t>(got_base + 0x00ULL);
        const uint64_t anim_tbl   = rt::ld<uint64_t>(got_base + 0x48ULL);
        const uint64_t spd_tbl    = rt::ld<uint64_t>(got_base + 0x50ULL);
        if (p_male_ptr && anim_tbl && spd_tbl) {
            const uint64_t male_type = rt::ld<uint64_t>(p_male_ptr);
            const uint64_t obj_type  = rt::ld<uint64_t>(ped + 0x18ULL);
            const bool is_female     = (obj_type != male_type);
            const uint64_t entry     = anim_tbl + (is_female ? 0x588ULL : 0ULL);
            const uint64_t spd_p     = spd_tbl  + (is_female ? 16ULL : 0ULL);
            const uint64_t orig_walk = rt::ld<uint64_t>(entry + 0x70ULL);
            const uint64_t orig_run  = rt::ld<uint64_t>(entry + 0xa0ULL);
            if (orig_walk && orig_run &&
                rt::ld<uint32_t>(entry + 0x64ULL) == 0x20u &&
                rt::ld<uint32_t>(entry + 0x94ULL) == 0x20u) {
                const uint8_t* gp = g_gp_bin.data() + (is_female ? 0x37abcULL : 0ULL);
                const float orig_s0 = rt::ld<float>(spd_p + 0x0ULL);
                const float orig_s8 = rt::ld<float>(spd_p + 0x8ULL);
                float gp_s0 = 0.0f, gp_s8 = 0.0f;
                std::memcpy(&gp_s0, gp + 0xe700ULL, 4);
                std::memcpy(&gp_s8, gp + 0xe704ULL, 4);

                const uint32_t orig_st  = rt::ld<uint32_t>(ped + 0x604ULL);
                const int32_t  orig_598 = rt::ld<int32_t>(ped + 0x598ULL);

                rt::st<uint64_t>(entry + 0x70ULL, reinterpret_cast<uint64_t>(gp));
                rt::st<uint64_t>(entry + 0xa0ULL, reinterpret_cast<uint64_t>(gp + 0x7380ULL));
                rt::st<float>(spd_p + 0x0ULL, gp_s0);
                rt::st<float>(spd_p + 0x8ULL, gp_s8);

                s_in_pose_mv = true;
                rt::Ctx saved = *c;
                rt::call(c, rt::g_base + kPedPoseAnimOff, c->x[0], c->x[1], c->x[2]);
                *c = saved;
                s_in_pose_mv = false;

                rt::st<uint64_t>(entry + 0x70ULL, orig_walk);
                rt::st<uint64_t>(entry + 0xa0ULL, orig_run);
                rt::st<float>(spd_p + 0x0ULL, orig_s0);
                rt::st<float>(spd_p + 0x8ULL, orig_s8);

                // Exact hooked_pose @ 0x4ba498..0x4ba528 transition clamp
                if (orig_st == 0x14u && orig_598 <= 1) {
                    const int32_t cur_598 = rt::ld<int32_t>(ped + 0x598ULL);
                    if (cur_598 == 2 || cur_598 == 3)
                        rt::st<int32_t>(ped + 0x598ULL, 1);
                }
                return true; // Done — already ran 0x125254 with AnimaX gp_bin!
            }
        }
    }

    // 2) Time Stop / Slow-Mo gate (dil_anim)
    const int mode = g_time_mode.load(std::memory_order_relaxed);
    if (mode == 0) return false;
    if (!ped || is_player_or_mount(ped, player)) return false;

    if (mode == 2) return true; // TIME STOP: skip ped skeletal animation 100%!
    // SLOW-MO (25%): fractional tick accumulator exactly like dil_anim @ 0x4c3ac0!
    const uint32_t slot = static_cast<uint32_t>((ped >> 6) & 2047ULL);
    const int32_t ticks = static_cast<int32_t>(c->x[1]);
    if (ticks <= 0) return true;
    g_anim_acc[slot] += static_cast<float>(ticks) * 0.25f;
    int32_t out_ticks = static_cast<int32_t>(g_anim_acc[slot]);
    g_anim_acc[slot] -= static_cast<float>(out_ticks);
    if (out_ticks <= 0) return true;
    c->x[1] = static_cast<uint64_t>(out_ticks);
    return false;
}

// Exact C++ port of libANIMAXMODS.so dil_loop (hook at 0x2d5718 -> goto L_2d56f4):
// Skips the ENTIRE world object update loop for every non-player object (bullets, rockets, grenades, NPCs, cars, AI)!
// Shoot while Time Stop (F10) is active -> bullets hang frozen in mid-air -> unfreeze -> bullets fly and hit!
bool hook_cb_loop(rt::Ctx* c) {
    const int mode = g_time_mode.load(std::memory_order_relaxed);
    if (mode == 0) return false;
    const uint64_t idx = c->x[8];
    const uint64_t tbl = c->x[28];
    if (!tbl || idx >= 2048ULL) return false;
    const uint64_t obj = rt::ld<uint64_t>(tbl + (idx << 3));
    const uint64_t player = g_cur_player.load(std::memory_order_relaxed);
    if (!obj || is_player_or_mount(obj, player)) return false;

    if (mode == 2) return true; // TIME STOP: bullets, NPCs, cars & AI 100% frozen in mid-air!
    const uint32_t slot = static_cast<uint32_t>(idx & 2047ULL);
    g_loop_acc[slot] += 0.25f;
    if (g_loop_acc[slot] < 1.0f) return true;
    g_loop_acc[slot] -= 1.0f;
    return false;
}

// Hook at 0x14b794 (after bl 0x146668 in gameplay): x19 = ped, w20 = lod, sp + 0x38 = MeshOut*
bool hook_cb_skin_play(rt::Ctx* c) {
    if (!g_skins_loaded || !rt::g_base) return false;
    const int32_t skin = rt::ld<int32_t>(rt::g_base + kModSkinOff);
    if (skin < 1 || skin > 3) return false;
    const uint64_t ped = c->x[19];
    const uint32_t lod = static_cast<uint32_t>(c->x[20]);
    if (lod > 8u) return false;
    const uint64_t player = g_cur_player.load(std::memory_order_relaxed);
    const uint64_t pped   = g_cur_player_ped.load(std::memory_order_relaxed);
    const uint64_t cust   = rt::ld<uint64_t>(rt::g_base + kCustomizePedOff);
    bool is_ours = (ped == player || ped == pped || ped == cust);
    if (!is_ours && g_has_player_app.load(std::memory_order_relaxed) && ped >= 0x10000ULL && (ped & 7ULL) == 0) {
        if (std::memcmp(reinterpret_cast<const void*>(ped + 0xa86ULL), g_player_app, 0x56) == 0)
            is_ours = true;
    }
    if (!is_ours) return false;
    apply_3d_skin_mesh(c, c->sp + 0x38ULL, skin);
    return false;
}

// Hook at 0x130df4 (after bl 0x146668 in async ped mesh worker): w27 = lod, sp + 0x38 = MeshOut*, sp + 0x5f0 = 0x56-byte appearance copy
bool hook_cb_skin_cust(rt::Ctx* c) {
    if (!g_skins_loaded || !rt::g_base) return false;
    const int32_t skin = rt::ld<int32_t>(rt::g_base + kModSkinOff);
    if (skin < 1 || skin > 3) return false;
    // Skip vehicles (sp + 0x2c != 0 means 0x13ac8c vehicle mesh path, not ped 0x146668!)
    if (rt::ld<uint32_t>(c->sp + 0x2cULL) != 0u) return false;
    const uint32_t lod = static_cast<uint32_t>(c->x[27]);
    if (lod > 8u) return false;

    // Match the 0x56-byte appearance struct at sp+0x5f0 ONLY against player ped (on foot OR inside car!) or customize_ped
    const uint64_t app_copy = c->sp + 0x5f0ULL;
    const uint64_t pped = g_cur_player_ped.load(std::memory_order_relaxed);
    const uint64_t cust = rt::ld<uint64_t>(rt::g_base + kCustomizePedOff);
    bool is_ours = false;
    if (pped && std::memcmp(reinterpret_cast<const void*>(app_copy), reinterpret_cast<const void*>(pped + 0xa86ULL), 0x56) == 0)
        is_ours = true;
    else if (g_has_player_app.load(std::memory_order_relaxed) && std::memcmp(reinterpret_cast<const void*>(app_copy), g_player_app, 0x56) == 0)
        is_ours = true;
    else if (cust && std::memcmp(reinterpret_cast<const void*>(app_copy), reinterpret_cast<const void*>(cust + 0xa86ULL), 0x56) == 0)
        is_ours = true;
    if (!is_ours) return false;

    apply_3d_skin_mesh(c, c->sp + 0x38ULL, skin);
    return false;
}

static void wire_native_hooks() {
#ifndef _WIN32
    using HookFn = bool (*)(rt::Ctx*);
    auto bind = [](const char* sym, HookFn fn) -> bool {
        void* p = dlsym(RTLD_DEFAULT, sym);
        if (!p) return false;
        *reinterpret_cast<HookFn*>(p) = fn;
        return true;
    };
    int n = 0;
    n += bind("hook_animax_loop", hook_cb_loop) ? 1 : 0;
    n += bind("hook_animax_phys", hook_cb_phys) ? 1 : 0;
    n += bind("hook_animax_anim", hook_cb_anim) ? 1 : 0;
    n += bind("hook_animax_skin_play", hook_cb_skin_play) ? 1 : 0;
    n += bind("hook_animax_skin_cust", hook_cb_skin_cust) ? 1 : 0;
    if (n > 0) {
        g_hooks_wired.store(true);
        std::fprintf(stderr, "[animax] %d/5 hooks nativos conectados no libpb3.so (dil_loop + phys + anim + sk_calc 3D)!\n", n);
    }
#endif
}

static uint32_t lightning_color_for(int trail_mode, float spd_mult) {
    if (trail_mode == 1) return 0xffff2420U; // Vermelho Flash Reverso
    if (trail_mode == 2) return 0xffffd43aU; // Amarelo Flash
    if (trail_mode == 3) return 0xff35c8ffU; // Azul Zoom
    if (trail_mode == 4) return 0xffc27bffU; // Roxo Speed Force
    if (spd_mult <= 6.0f)  return 0xffffd43aU;
    if (spd_mult <= 10.0f) return 0xffff8a1fU;
    if (spd_mult <= 14.0f) return 0xffff3b30U;
    if (spd_mult <= 18.0f) return 0xff35c8ffU;
    return 0xffc27bffU;
}

// ---------------- OGG Audio Loader ----------------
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
bool g_was_grounded = true;
uint32_t g_rng = 0x1337beefU;

// MODS menu sync state
int32_t g_last_menu_speed = 0;
int32_t g_last_menu_skin = 0;
int32_t g_last_menu_move = 0;
uint64_t g_last_skin_ped = 0;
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
    if (rt::ld<uint8_t>(ped + 0xa84ULL) != 0) {
        rt::st<uint64_t>(ped + 0xb08ULL, 0ULL);
        rt::st<uint8_t>(ped + 0xb10ULL, 0u);
    }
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

    Clip c_launch, c_pass, c_boom;
    load_ogg_48k_stereo(dir + "/launch.ogg", c_launch);
    load_ogg_48k_stereo(dir + "/pass.ogg", c_pass);
    load_ogg_48k_stereo(dir + "/estrondo.ogg", c_boom);

    const bool had_audio = (SDL_WasInit(SDL_INIT_AUDIO) != 0);
    if (!had_audio) SDL_InitSubSystem(SDL_INIT_AUDIO);

    SDL_AudioSpec spec{SDL_AUDIO_S16LE, 2, 48000};
    SDL_AudioStream* astream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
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

        float pulse = 0.0f;
        if (cur >= 8 && cur <= 20) pulse = 1.0f - std::fabs(cur - 14.0f) / 6.0f;
        if (cur >= 45 && cur <= 60) pulse = std::max(pulse, 1.0f - std::fabs(cur - 52.0f) / 8.0f);
        if (cur >= 70 && cur <= 85) pulse = std::max(pulse, 1.0f - std::fabs(cur - 76.0f) / 9.0f);
        SDL_SetRenderDrawColor(ren,
                               static_cast<Uint8>(10 + pulse * 48),
                               static_cast<Uint8>(6 + pulse * 14),
                               static_cast<Uint8>(16 + pulse * 10), 255);
        SDL_RenderClear(ren);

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
    uint32_t insn = rt::ld<uint32_t>(rt::g_base + 0x115e60ULL);
    if (insn != 0x141169a2U) return;

    g_detected.store(true);
    std::memset(&g_ctx, 0, sizeof(g_ctx));
    std::memset(&g_pbuf, 0, sizeof(g_pbuf));

    const bool skins_ok = load_skins_from_mod_so(assets_dir);
    wire_native_hooks();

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
        "[animax] Mod AnimaX 3.0.6 detectado! (%d/7 audios OGG | Skins 3D Flash/Reverso/Zoom: %s)\n"
        "[animax] Aba Pausa > MODS 100%% nativa (Super Velocidade 24x, Imortal, Municao Infinita, Renascer, Skins 3D, Movimentos)\n"
        "[animax] Atalhos: F5/L3=Flash | F6=Vel(3x..24x) | F7=Super Pulo | F8=Raios | F9=Camera Lenta/Parar Tempo | F10=Parar Tempo\n",
        ok, skins_ok ? "CARREGADAS (3/3)" : "nao encontradas");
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
        std::memset(g_loop_acc, 0, sizeof(g_loop_acc));
        std::memset(g_phys_acc, 0, sizeof(g_phys_acc));
        std::memset(g_anim_acc, 0, sizeof(g_anim_acc));
        play_clip(next == 0 ? g_zap[2] : (next == 2 ? g_estrondo : g_launch), 0.65f);
        std::fprintf(stderr, "[animax] Dilatacao do Tempo: %s\n", kTimeNames[next]);
        return true;
    }
    if (sc == SDL_SCANCODE_F10) {
        int next = (g_time_mode.load() == 2) ? 0 : 2;
        g_time_mode.store(next);
        std::memset(g_loop_acc, 0, sizeof(g_loop_acc));
        std::memset(g_phys_acc, 0, sizeof(g_phys_acc));
        std::memset(g_anim_acc, 0, sizeof(g_anim_acc));
        play_clip(next == 2 ? g_estrondo : g_zap[2], 0.70f);
        std::fprintf(stderr, "[animax] Tempo Parado (Flash Time): %s\n", next == 2 ? "100% PARADO!" : "NORMAL");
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
    g_cur_player.store(player_obj, std::memory_order_relaxed);

    // Resolve actual player PED even when inside a vehicle (exact rp_pessoa_minha @ 0x4889e4)!
    uint64_t player_ped = 0;
    if (player_obj) {
        const uint64_t ty = rt::ld<uint64_t>(player_obj + 0x18ULL);
        const uint8_t kind = (ty >= 0x10000ULL && (ty & 7ULL) == 0) ? rt::ld<uint8_t>(ty + 0x41ULL) : 0xffu;
        if (kind == 1u) {
            player_ped = player_obj;
            std::memcpy(g_player_app, reinterpret_cast<const void*>(player_ped + 0xa86ULL), 0x56);
            g_has_player_app.store(true, std::memory_order_relaxed);
        } else if (kind == 0u && c) {
            rt::Ctx saved = *c;
            rt::call(c, rt::g_base + kGetDriverPedOff, player_obj, 0xbcULL);
            const uint64_t drv = c->x[0];
            *c = saved;
            if (drv >= 0x10000ULL && (drv & 7ULL) == 0) {
                player_ped = drv;
                std::memcpy(g_player_app, reinterpret_cast<const void*>(player_ped + 0xa86ULL), 0x56);
                g_has_player_app.store(true, std::memory_order_relaxed);
            }
        }
    }
    if (player_ped) g_cur_player_ped.store(player_ped, std::memory_order_relaxed);
    const uint64_t hdr = rt::g_base + kSharedHdrOff;

    // 0) Infinite Gold Coins (9,999,999) matching the modded APK:
    //    Checks every ~30 frames once the save profile is loaded and tops up via AddStat(0xa5, delta).
    static int s_coin_tick = 0;
    static bool s_coin_logged = false;
    if (c && (++s_coin_tick >= 30) && rt::ld<uint8_t>(rt::g_base + kSaveLoadedOff) != 0) {
        s_coin_tick = 0;
        int32_t cnt = rt::ld<int32_t>(rt::g_base + kStatCountOff);
        if (cnt < 0) cnt = 0;
        if (cnt > 32) cnt = 32;
        int64_t earned = 0, spent = 0;
        for (int32_t i = 0; i < cnt; ++i) {
            const uint64_t rec = rt::g_base + kStatRecordsOff + static_cast<uint64_t>(i) * 0x2e0ULL;
            earned += rt::ld<int32_t>(rec + 0x0cULL + 0xa5ULL * 4ULL);
            spent  += rt::ld<int32_t>(rec + 0x0cULL + 0xb0ULL * 4ULL);
        }
        const int64_t balance = earned - spent;
        if (balance < kInfiniteCoins) {
            const int64_t delta = std::min<int64_t>(kInfiniteCoins - balance, kInfiniteCoins);
            if (delta > 0) {
                rt::Ctx saved = *c;
                rt::call(c, rt::g_base + kAddStatOff, 0xa5ULL, static_cast<uint64_t>(delta));
                *c = saved;
                if (!s_coin_logged) {
                    s_coin_logged = true;
                    std::fprintf(stderr, "[animax] Moedas infinitas ativadas (%lld moedas)!\n",
                                 static_cast<long long>(kInfiniteCoins));
                }
            }
        }
    }

    // 1) Sync all 6 options from the in-game Pause -> MODS menu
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
    // Trigger 3D skin rebuild whenever skin changes OR player_ped spawns / enters / exits a car while a Flash skin is active!
    if (menu_skin != g_last_menu_skin || (menu_skin > 0 && player_ped != 0 && player_ped != g_last_skin_ped)) {
        const bool changed = (menu_skin != g_last_menu_skin);
        g_last_menu_skin = menu_skin;
        g_last_skin_ped = player_ped;
        refresh_ped_skin_cache(player_ped);
        refresh_ped_skin_cache(rt::ld<uint64_t>(rt::g_base + kCustomizePedOff));
        if (changed) {
            if (menu_skin == 0) g_trail_mode.store(0);
            else if (menu_skin == 1) g_trail_mode.store(2);
            else if (menu_skin == 2) g_trail_mode.store(1);
            else if (menu_skin == 3) g_trail_mode.store(3);
            std::fprintf(stderr, "[animax] Menu MODS -> Skin 3D #%d aplicada (raios=%s)\n",
                         menu_skin, kTrailNames[g_trail_mode.load()]);
        }
    }

    // 2) Apply IMORTAL, MUNIÇÃO INFINITA, and RENASCER APÓS MORTE
    if (player_obj) {
        const int16_t hp = rt::ld<int16_t>(player_obj + 0x600ULL);
        const uint8_t state = rt::ld<uint8_t>(player_obj + 0x7e4ULL);
        if (hp > g_max_hp && hp < 10000) g_max_hp = hp;

        if (menu_immortal != 0) {
            if (hp < g_max_hp) rt::st<int16_t>(player_obj + 0x600ULL, g_max_hp);
            if (state == 7) rt::st<uint8_t>(player_obj + 0x7e4ULL, 0u);
        }

        if (menu_inf_ammo != 0) {
            static constexpr uint64_t kAmmoOffs[10] = {
                0x608, 0x60a, 0x60c, 0x60e, 0x610, 0x614, 0x616, 0x618, 0x61a, 0x61c
            };
            for (uint64_t off : kAmmoOffs) {
                int16_t cur = rt::ld<int16_t>(player_obj + off);
                if (cur > 0 && cur < 999) rt::st<int16_t>(player_obj + off, static_cast<int16_t>(999));
            }
        }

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
    float disp_spd = hspd_raw * 60.0f;
    if (g_have_pos && dt > 0.002f) {
        float dx = px - g_lx, dz = pz - g_lz;
        float measured = std::sqrt(dx * dx + dz * dz) / dt;
        if (measured < 400.0f) disp_spd = std::max(disp_spd, measured);
    }
    g_lx = px; g_ly = py; g_lz = pz; g_have_pos = true;
    if (!moving_input) g_smooth_spd *= std::max(0.0f, 1.0f - dt * 20.0f);
    else g_smooth_spd += (disp_spd - g_smooth_spd) * std::clamp(dt * 14.0f, 0.0f, 1.0f);

    const float ratio = moving_input ? std::clamp((g_smooth_spd - 2.0f) / 22.0f, 0.0f, 1.0f) : 0.0f;
    const double now_s = static_cast<double>(SDL_GetTicks()) * 0.001;

    g_ctx.player_obj = player_obj;
    g_ctx.anim_speed = (moving_input && hspd_raw > 0.005f) ? kAnimMult[tier] : 1;
    g_ctx.speed_mult = 0.0f;
    g_ctx.max_speed  = 0.0f;
    g_ctx.substeps   = 0;
    g_ctx.jump_y     = 0.0f;
    g_ctx.jump_mode  = 0;
    g_ctx.use_dir    = 0;
    g_ctx.fov_boost  = (14.0f + target_mult * 0.5f) * ratio;

    // Flash Run-on-Water (exact Payback 3 water query 0x38fc08 + buoyancy/swim clear from hooked_boia @ 0x4d55b8):
    // While running fast with Flash active, feet skim right across the water surface; stop/slow down -> sink & swim!
    bool running_on_water = false;
    float water_y = 0.0f;
    float surf_y  = 0.0f;
    if (c && rt::ld<int16_t>(player_obj + 0x600ULL) > 0 && rt::ld<uint8_t>(player_obj + 0x7e4ULL) != 7u) {
        alignas(16) float probe[4] = {px, py - 0.81f, pz, 0.0f};
        rt::Ctx saved = *c;
        rt::call(c, rt::g_base + kWaterHeightOff, reinterpret_cast<uint64_t>(probe));
        water_y = rt::lane<float>(c->vr[0], 0);
        *c = saved;
        if (std::isfinite(water_y)) {
            surf_y = water_y + 0.88f;
            const bool fast_enough = moving_input && (g_smooth_spd >= 3.2f || hspd_raw > 0.010f);
            if (fast_enough && py <= surf_y + 0.45f) {
                running_on_water = true;
                if (py < surf_y || (py <= surf_y + 0.16f && vy <= 0.05f)) {
                    rt::st<float>(player_obj + 0x1d0ULL, surf_y);
                    rt::st<float>(player_obj + 0xacULL,  surf_y);
                    if (vy < 0.0f) rt::st<float>(player_obj + 0x214ULL, 0.0f);
                    g_was_grounded = true; // allows jumping right off the water!
                }
                // Clear buoyancy & swimming state (exact hooked_boia @ 0x4d55b8..0x4d55f4)
                rt::st<uint32_t>(player_obj + 0x274ULL, 0u);
                rt::st<uint32_t>(player_obj + 0x278ULL, 0u);
                rt::st<uint32_t>(player_obj + 0x27cULL, 0u);
                rt::st<uint32_t>(player_obj + 0x280ULL, 0u);
                rt::st<uint32_t>(player_obj + 0x284ULL, 0u);
                if (rt::ld<uint8_t>(player_obj + 0x5e3ULL) != 0u) {
                    rt::st<uint8_t>(player_obj + 0x5e3ULL, 0u);
                    const uint32_t st604 = rt::ld<uint32_t>(player_obj + 0x604ULL);
                    if (rt::ld<uint32_t>(player_obj + 0xadcULL) != st604) {
                        rt::st<uint32_t>(player_obj + 0xadcULL, st604);
                        rt::st<uint64_t>(player_obj + 0xb08ULL, 0ULL);
                        rt::st<uint8_t>(player_obj + 0xb10ULL, 0u);
                    }
                }
            }
        }
    }

    // Super Jump: fires ONCE per ground->air takeoff (prevents launching into outer space!)
    if (std::fabs(vy) < 0.015f) {
        g_was_grounded = true;
    } else if (g_super_jump.load() && g_was_grounded && vy > 0.05f && vy < 0.32f) {
        g_was_grounded = false;
        const float boosted = std::clamp(vy * 1.85f, 0.24f, 0.38f);
        rt::st<float>(player_obj + 0x214ULL, boosted);
    }

    rt::st<uint64_t>(hdr + 0x20ULL, reinterpret_cast<uint64_t>(&g_ctx));
    rt::st<uint32_t>(hdr + 0x14ULL, 0x4dU); // 'M'

    if (c && player_idx >= 0 && moving_input && hspd_raw > 0.004f) {
        const int extra_steps = std::max(1, kSubsteps[tier] - 1);
        const float cur_vy = rt::ld<float>(player_obj + 0x214ULL);
        const float sub_vy = (running_on_water || std::fabs(cur_vy) < 0.05f) ? 0.0f : (cur_vy / static_cast<float>(kSubsteps[tier]));
        const float sub_vx = vx * 1.35f;
        const float sub_vz = vz * 1.35f;
        rt::Ctx saved = *c;
        for (int s = 0; s < extra_steps; ++s) {
            rt::st<float>(player_obj + 0x210ULL, sub_vx);
            rt::st<float>(player_obj + 0x214ULL, sub_vy);
            rt::st<float>(player_obj + 0x218ULL, sub_vz);
            rt::call(c, rt::g_base + kOrigPhysicsOff, static_cast<uint64_t>(player_idx), player_obj);
            if (running_on_water) {
                if (rt::ld<float>(player_obj + 0x1d0ULL) < surf_y) {
                    rt::st<float>(player_obj + 0x1d0ULL, surf_y);
                    rt::st<float>(player_obj + 0xacULL,  surf_y);
                }
                rt::st<uint32_t>(player_obj + 0x274ULL, 0u);
                rt::st<uint8_t>(player_obj + 0x5e3ULL, 0u);
            }
        }
        *c = saved;
        rt::st<float>(player_obj + 0x210ULL, vx);
        rt::st<float>(player_obj + 0x214ULL, running_on_water ? std::max(0.0f, cur_vy) : cur_vy);
        rt::st<float>(player_obj + 0x218ULL, vz);
    }

    const float fpx = rt::ld<float>(player_obj + 0x1ccULL);
    const float fpy = rt::ld<float>(player_obj + 0x1d0ULL);
    const float fpz = rt::ld<float>(player_obj + 0x1d4ULL);

    const int tmode = g_trail_mode.load();
    if ((tmode < 5 || running_on_water) && moving_input && hspd_raw > 0.008f) {
        const uint32_t col = lightning_color_for(tmode, target_mult);
        const float inv_h = 1.0f / std::max(hspd_raw, 0.008f);
        const float dx_dir = vx * inv_h;
        const float dz_dir = vz * inv_h;
        uint32_t n = (tmode < 5) ? static_cast<uint32_t>(12 + ratio * 24.0f) : 0u;
        if (n > 72) n = 72;
        uint32_t total_n = n;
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
            pt.kind = 0x83;
        }
        // Add white/cyan water splash spray right at the Flash's feet when sprinting over water!
        if (running_on_water) {
            const uint32_t splash = 18u;
            for (uint32_t j = 0; j < splash && total_n < 96u; ++j, ++total_n) {
                auto& pt = g_pbuf.items[total_n];
                float t = static_cast<float>(j) / static_cast<float>(splash);
                pt.x = fpx - dx_dir * t * 2.2f + (rng_f() - 0.5f) * 0.85f;
                pt.y = water_y + 0.08f + rng_f() * 0.35f;
                pt.z = fpz - dz_dir * t * 2.2f + (rng_f() - 0.5f) * 0.85f;
                pt.vx = -dx_dir * 2.2f + (rng_f() - 0.5f) * 3.0f;
                pt.vy = 0.8f + rng_f() * 2.0f;
                pt.vz = -dz_dir * 2.2f + (rng_f() - 0.5f) * 3.0f;
                pt.size = 0.22f + rng_f() * 0.24f;
                pt.color = (j & 1u) ? 0xD8E8FFFFu : 0xC890E0FFu;
                pt.life = 0.22f + rng_f() * 0.22f;
                pt.kind = 0x83;
            }
        }
        g_pbuf.count = total_n;
        g_ctx.particle_buf = total_n ? reinterpret_cast<uint64_t>(&g_pbuf) : 0;
    } else {
        g_pbuf.count = 0;
        g_ctx.particle_buf = 0;
    }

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
    (void)player_obj; // Time Stop / Slow-Mo now runs directly inside native hooks 0x570720 & 0x570d7c!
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
