// Zelda Engine mod (M1): mergeship.exe copied as "Zelda Engine.exe" into its own folder runs SoH in this mode
// (the host passes --zelda-engine). The mod has its own content: levels are built here from a level description
// into XML resources (the formats SoH's own XML importers read), written to a folder archive and mounted over
// the ROM's archives, then the game boots straight into the first level with the mod's starting kit.
//
// Included by EngineExport.cpp (MERGESHIP_HOSTED only) as an .inc so soh's source glob never changes.
// M2 (level editor) and M3 (cutscene maker) build on ZeLevel / ZeBuildLevel.

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <nlohmann/json.hpp>
#include <ship/resource/ResourceManager.h>
#include <ship/resource/archive/ArchiveManager.h>
#include <ship/controller/controldeck/ControlDeck.h>
#include <ship/controller/controldevice/controller/Controller.h>
#include <ship/controller/physicaldevice/ConnectedPhysicalDeviceManager.h>
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Enhancements/game-interactor/GameInteractor_Hooks.h"
#include "soh/cvar_prefixes.h"
#include "soh/MergeShip/MergeShipForms.h"
#include "soh/MergeShip/MergeShipAdultMask.h" // MergeShip's Adult Mask (the Masks page, the D-pad Down masks)
#include "textures/parameter_static/parameter_static.h" // hearts and the rupee icon (the pause screen)

extern "C" {
#include "z64.h"
#include "functions.h"
#include "macros.h"
#include "variables.h"
void Sram_InitDebugSave(void); // z_sram.c (not in functions.h)
extern char** sequenceMap;  // audio_load.c: sequence id -> resource path
extern size_t sequenceMapSize;
}
#include "soh/ActorDB.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/Enhancements/custom-message/CustomMessageManager.h"
// the NPC models Zelda Engine Studio offers (ZeStudio.inc)
#include "objects/object_sa/object_sa.h"
#include "objects/object_md/object_md.h"
#include "objects/object_ma1/object_ma1.h"
#include "objects/object_ta/object_ta.h"
#include "objects/object_tk/object_tk.h"
#include "objects/object_oF1d_map/object_oF1d_map.h"
#include "objects/object_zo/object_zo.h"

namespace ZeEngine {

static bool sActive = false;
static bool sBooted = false;
static bool sKitGiven = false;

void ParseArgs(int argc, char** argv) {
    for (int i = 0; i < argc; i++) {
        if (argv[i] != nullptr && std::string(argv[i]) == "--zelda-engine") {
            sActive = true;
        }
    }
}

bool Active() {
    return sActive;
}

// The mod's own exe (standalone: soh built as "ZeldaEngine.exe"; hosted: the host copied as "Zelda Engine.exe")
// turns the mode on by its name, so no flag is needed.
static void DetectFromExeName() {
#ifdef _WIN32
    // (the Win32 environment: the host sets it with SetEnvironmentVariableW after the C runtime copied its own)
    char env[8] = {};
    if (GetEnvironmentVariableA("ZELDA_ENGINE", env, sizeof(env)) > 0 && env[0] == '1') {
        sActive = true; // the host in mod mode (also under the test runner, as mergeship.exe)
    }
#else
    if (const char* e = getenv("ZELDA_ENGINE"); e != nullptr && e[0] == '1') {
        sActive = true;
    }
#endif
#ifdef _WIN32
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring name(path, length);
    name = name.substr(name.find_last_of(L"\\/") + 1);
    for (auto& c : name) {
        c = (wchar_t)towlower(c);
    }
    if (name.find(L"engine") != std::wstring::npos) {
        sActive = true;
    }
#endif
}

// ---------------------------------------------------------------------------------------------------------------
// Level description

enum ZeMat : int { MAT_GRASS, MAT_STONE, MAT_BRICK, MAT_WOOD, MAT_SAND, MAT_WATER, MAT_COUNT };

struct ZeMaterialDef {
    const char* name;
    int sfx;        // footstep material (SurfaceType data1 bits 0-3: 2 stone, 3 dirt, 8 grass, 10 wood...)
    bool hookshot;  // the hookshot sticks to it
    float tile;     // world units per texture repeat
    bool xlu;       // drawn translucent (water)
};

static const ZeMaterialDef kMaterials[MAT_COUNT] = {
    { "grass", 8, false, 120.0f, false }, { "stone", 2, false, 100.0f, false }, { "brick", 2, false, 80.0f, false },
    { "wood", 10, true, 80.0f, false },   { "sand", 1, false, 110.0f, false },  { "water", 4, false, 160.0f, true },
};

struct ZeBox {
    float x0, y0, z0, x1, y1, z1;
    int top;  // material of the top face
    int side; // material of the sides
};

// A ramp rising from (y0 at the low edge) to (y1 at the high edge); dir 0: rises toward -z, 1: toward +z,
// 2: toward -x, 3: toward +x.
struct ZeRamp {
    float x0, z0, x1, z1, y0, y1;
    int dir;
    int top, side;
};

struct ZeActor {
    int16_t id;
    int16_t params;
    float x, y, z;
    int16_t rotY;
    int16_t rotZ = 0; // (a treasure chest's switch flag)
};

struct ZeWater {
    float x0, z0, x1, z1, y;
};

struct ZeLevel {
    std::string name;
    std::string sceneFile; // the scene slot this level takes (scenes/shared/<sceneFile>/...)
    std::vector<ZeBox> boxes;
    std::vector<ZeRamp> ramps;
    std::vector<ZeWater> water;
    std::vector<std::array<float, 4>> groundHoles; // x0 z0 x1 z1: no ground there (pits)
    float groundSize = 1800.0f;                     // the ground covers -size..size
    std::vector<ZeActor> actors;
    std::vector<int16_t> objects;
    ZeActor spawn{ ACTOR_PLAYER, 0x0FFF, 0, 0, 0, 0 };
    int seqId = NA_BGM_KOKIRI;
    // the sky (Studio's Sky panel)
    int skyboxId = SKYBOX_NORMAL_SKY;
    int hour = 255, minute = 255; // 255: keep the current time
    int timeSpeed = 10;
    struct Light {
        int amb[3], l1[3], c1[3], l2[3], c2[3], fog[3];
        int fogNear, fogFar;
    };
    std::vector<Light> lights; // dawn, day, dusk, night; empty = the defaults
    // imported models placed in the map (Studio's Models tab), already moved into place: one entry per material
    struct PropMat {
        std::vector<uint8_t> tex; // RGBA16, big-endian (empty: plain white, vertex colours only)
        int w = 8, h = 8;
        bool clampS = false, clampT = false, xlu = false;
        std::vector<float> verts; // x y z u v r g b a, three vertices a triangle, world units
    };
    std::vector<PropMat> propMats;
    std::vector<std::array<float, 9>> propCol; // the props' collision triangles
};

// ---------------------------------------------------------------------------------------------------------------
// Original procedural textures (32x32 RGBA16)

static uint32_t Hash(int x, int y, int seed) {
    uint32_t h = (uint32_t)(x * 374761393 + y * 668265263 + seed * 2246822519u);
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

static float Noise(int x, int y, int seed) {
    return (Hash(x & 31, y & 31, seed) & 0xFFFF) / 65535.0f;
}

static std::vector<uint8_t> MakeTexture(int mat) {
    std::vector<uint8_t> px(32 * 32 * 2);
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            float r = 0, g = 0, b = 0, a = 1;
            float n = Noise(x, y, mat + 1);
            switch (mat) {
                case MAT_GRASS: {
                    float blade = Noise(x, y * 3, 9) > 0.82f ? 0.18f : 0.0f;
                    r = 0.22f + 0.10f * n;
                    g = 0.52f + 0.16f * n + blade;
                    b = 0.16f + 0.06f * n;
                    break;
                }
                case MAT_STONE: {
                    bool line = (x % 16 == 0) || (y % 16 == 0);
                    float v = 0.55f + 0.14f * n - (line ? 0.22f : 0.0f);
                    r = v;
                    g = v * 0.98f;
                    b = v * 0.93f;
                    break;
                }
                case MAT_BRICK: {
                    int row = y / 8;
                    int bx = (x + (row % 2) * 8) % 16;
                    bool mortar = (y % 8 == 0) || (bx == 0);
                    if (mortar) {
                        r = g = b = 0.62f + 0.08f * n;
                    } else {
                        float shade = 0.85f + 0.3f * Noise(row, (x + (row % 2) * 8) / 16, 5);
                        r = (0.55f + 0.12f * n) * shade;
                        g = (0.26f + 0.06f * n) * shade;
                        b = (0.18f + 0.05f * n) * shade;
                    }
                    break;
                }
                case MAT_WOOD: {
                    bool seam = (x % 8 == 0);
                    float grain = 0.5f + 0.5f * std::sin((y + 3 * Noise(x / 8, 0, 4)) * 0.9f + (x / 8) * 2.1f);
                    float v = 0.78f + 0.12f * grain + 0.06f * n - (seam ? 0.3f : 0.0f);
                    r = 0.62f * v;
                    g = 0.42f * v;
                    b = 0.24f * v;
                    break;
                }
                case MAT_SAND: {
                    r = 0.80f + 0.10f * n;
                    g = 0.72f + 0.09f * n;
                    b = 0.52f + 0.08f * n;
                    break;
                }
                case MAT_WATER: {
                    float wave = 0.5f + 0.5f * std::sin(x * 0.39f + std::sin(y * 0.39f) * 2.0f);
                    r = 0.16f + 0.10f * wave;
                    g = 0.42f + 0.16f * wave;
                    b = 0.70f + 0.15f * wave;
                    a = 1;
                    break;
                }
            }
            auto q = [](float v) { return (uint16_t)std::lround(std::fmin(1.0f, std::fmax(0.0f, v)) * 31.0f); };
            uint16_t v = (uint16_t)((q(r) << 11) | (q(g) << 6) | (q(b) << 1) | (a > 0.5f ? 1 : 0));
            px[(y * 32 + x) * 2] = (uint8_t)(v >> 8); // big-endian, as the N64 texture data
            px[(y * 32 + x) * 2 + 1] = (uint8_t)(v & 0xFF);
        }
    }
    return px;
}

// libultraship binary resource header (0x40 bytes) + Texture V1
static std::vector<uint8_t> TextureResource(const std::vector<uint8_t>& pixels, int w = 32, int h = 32) {
    std::vector<uint8_t> out(0x40, 0);
    auto put32 = [&](size_t at, uint32_t v) {
        if (out.size() < at + 4) {
            out.resize(at + 4, 0);
        }
        for (int i = 0; i < 4; i++) {
            out[at + i] = (uint8_t)(v >> (8 * i));
        }
    };
    put32(4, 0x4F544558); // 'OTEX'
    put32(8, 1);          // version 1
    put32(0x0C, 0xDEADBEEF);
    put32(0x10, 0xDEADBEEF);
    size_t p = 0x40;
    auto add32 = [&](uint32_t v) {
        put32(p, v);
        p += 4;
    };
    auto addF = [&](float f) {
        uint32_t v;
        memcpy(&v, &f, 4);
        add32(v);
    };
    add32(2); // RGBA16
    add32((uint32_t)w);
    add32((uint32_t)h);
    add32(0);  // flags
    addF(1.0f);
    addF(1.0f);
    add32((uint32_t)pixels.size());
    out.insert(out.end(), pixels.begin(), pixels.end());
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// Geometry → display lists and collision

struct ZeVec {
    float x, y, z;
};
static ZeVec Sub(ZeVec a, ZeVec b) {
    return { a.x - b.x, a.y - b.y, a.z - b.z };
}
static ZeVec Add(ZeVec a, ZeVec b) {
    return { a.x + b.x, a.y + b.y, a.z + b.z };
}
static ZeVec Mul(ZeVec a, float k) {
    return { a.x * k, a.y * k, a.z * k };
}
static ZeVec Cross(ZeVec a, ZeVec b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
static float Dot(ZeVec a, ZeVec b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
static float Len(ZeVec a) {
    return std::sqrt(Dot(a, a));
}
static ZeVec Norm(ZeVec a) {
    float l = Len(a);
    return l > 1e-6f ? Mul(a, 1.0f / l) : ZeVec{ 0, 1, 0 };
}

struct ZeVtx {
    int x, y, z, s, t;
    uint8_t r, g, b, a;
};

struct ZeColTri {
    int a, b, c;
    ZeVec n;
    int mat;
};

struct ZeBuilder {
    std::vector<ZeVtx> vis[MAT_COUNT]; // 3 per triangle
    std::vector<std::array<int, 3>> colVerts;
    std::map<std::tuple<int, int, int>, int> colIndex;
    std::vector<ZeColTri> colTris;
    int minB[3] = { 32767, 32767, 32767 };
    int maxB[3] = { -32768, -32768, -32768 };

    int ColVertex(ZeVec p) {
        auto key = std::make_tuple((int)std::lround(p.x), (int)std::lround(p.y), (int)std::lround(p.z));
        auto it = colIndex.find(key);
        if (it != colIndex.end()) {
            return it->second;
        }
        int idx = (int)colVerts.size();
        colVerts.push_back({ std::get<0>(key), std::get<1>(key), std::get<2>(key) });
        colIndex[key] = idx;
        int v[3] = { std::get<0>(key), std::get<1>(key), std::get<2>(key) };
        for (int i = 0; i < 3; i++) {
            minB[i] = std::min(minB[i], v[i]);
            maxB[i] = std::max(maxB[i], v[i]);
        }
        return idx;
    }

    // baked light: a soft sun from the upper south-east plus a little ambient
    static uint8_t Shade(ZeVec n, int mat) {
        if (mat == MAT_WATER) {
            return 255;
        }
        ZeVec L = Norm({ 0.45f, 0.85f, 0.35f });
        float k = 0.52f + 0.48f * std::fmax(0.0f, Dot(n, L));
        return (uint8_t)std::lround(std::fmin(1.0f, k) * 255.0f);
    }

    void UV(ZeVec p, ZeVec n, int mat, float& u, float& v) {
        float t = kMaterials[mat].tile;
        float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
        if (ay >= ax && ay >= az) {
            u = p.x / t;
            v = p.z / t;
        } else if (ax >= az) {
            u = p.z / t;
            v = -p.y / t;
        } else {
            u = p.x / t;
            v = -p.y / t;
        }
    }

    void Tri(ZeVec a, ZeVec b, ZeVec c, ZeVec n, int mat, bool collide) {
        if (Dot(Cross(Sub(b, a), Sub(c, a)), n) < 0) {
            std::swap(b, c);
        }
        float ua, va, ub, vb, uc, vc;
        UV(a, n, mat, ua, va);
        UV(b, n, mat, ub, vb);
        UV(c, n, mat, uc, vc);
        // keep the texture coordinates small: shift the triangle's UVs by whole repeats
        float bu = std::floor(std::fmin(ua, std::fmin(ub, uc)));
        float bv = std::floor(std::fmin(va, std::fmin(vb, vc)));
        uint8_t sh = Shade(n, mat);
        auto mk = [&](ZeVec p, float u, float v) {
            ZeVtx o;
            o.x = (int)std::lround(p.x);
            o.y = (int)std::lround(p.y);
            o.z = (int)std::lround(p.z);
            o.s = (int)std::lround((u - bu) * 32.0f * 32.0f);
            o.t = (int)std::lround((v - bv) * 32.0f * 32.0f);
            o.r = o.g = o.b = sh;
            o.a = mat == MAT_WATER ? 170 : 255;
            return o;
        };
        vis[mat].push_back(mk(a, ua, va));
        vis[mat].push_back(mk(b, ub, vb));
        vis[mat].push_back(mk(c, uc, vc));
        if (collide) {
            colTris.push_back({ ColVertex(a), ColVertex(b), ColVertex(c), n, mat });
        }
    }

    // A planar parallelogram p0 p1 p2 p3 (p2 = p1 + p3 - p0), split into cells of at most `cell` units.
    void Quad(ZeVec p0, ZeVec p1, ZeVec p3, ZeVec n, int mat, bool collide = true, float cell = 300.0f) {
        ZeVec eu = Sub(p1, p0);
        ZeVec ev = Sub(p3, p0);
        int nu = std::max(1, (int)std::ceil(Len(eu) / cell - 1e-4f));
        int nv = std::max(1, (int)std::ceil(Len(ev) / cell - 1e-4f));
        for (int i = 0; i < nu; i++) {
            for (int j = 0; j < nv; j++) {
                ZeVec a = Add(p0, Add(Mul(eu, (float)i / nu), Mul(ev, (float)j / nv)));
                ZeVec b = Add(p0, Add(Mul(eu, (float)(i + 1) / nu), Mul(ev, (float)j / nv)));
                ZeVec c = Add(p0, Add(Mul(eu, (float)(i + 1) / nu), Mul(ev, (float)(j + 1) / nv)));
                ZeVec d = Add(p0, Add(Mul(eu, (float)i / nu), Mul(ev, (float)(j + 1) / nv)));
                Tri(a, b, c, n, mat, collide);
                Tri(a, c, d, n, mat, collide);
            }
        }
    }

    void ColTri(ZeVec a, ZeVec b, ZeVec c, int mat) {
        const ZeVec n = Cross(Sub(b, a), Sub(c, a));
        if (Len(n) < 1e-3f) {
            return; // (no area)
        }
        colTris.push_back({ ColVertex(a), ColVertex(b), ColVertex(c), Norm(n), mat });
    }

    void Box(const ZeBox& bx) {
        float x0 = bx.x0, x1 = bx.x1, y0 = bx.y0, y1 = bx.y1, z0 = bx.z0, z1 = bx.z1;
        Quad({ x0, y1, z0 }, { x1, y1, z0 }, { x0, y1, z1 }, { 0, 1, 0 }, bx.top);
        Quad({ x0, y0, z1 }, { x1, y0, z1 }, { x0, y1, z1 }, { 0, 0, 1 }, bx.side);
        Quad({ x1, y0, z0 }, { x0, y0, z0 }, { x1, y1, z0 }, { 0, 0, -1 }, bx.side);
        Quad({ x1, y0, z1 }, { x1, y0, z0 }, { x1, y1, z1 }, { 1, 0, 0 }, bx.side);
        Quad({ x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z0 }, { -1, 0, 0 }, bx.side);
    }

    void Ramp(const ZeRamp& r) {
        float x0 = r.x0, x1 = r.x1, z0 = r.z0, z1 = r.z1, lo = r.y0, hi = r.y1;
        // corner heights: high edge per direction
        auto h = [&](float x, float z) {
            switch (r.dir) {
                case 0: return z == z0 ? hi : lo;
                case 1: return z == z1 ? hi : lo;
                case 2: return x == x0 ? hi : lo;
                default: return x == x1 ? hi : lo;
            }
        };
        ZeVec a{ x0, h(x0, z0), z0 }, b{ x1, h(x1, z0), z0 }, c{ x1, h(x1, z1), z1 }, d{ x0, h(x0, z1), z1 };
        ZeVec n = Norm(Cross(Sub(d, a), Sub(b, a)));
        if (n.y < 0) {
            n = Mul(n, -1);
        }
        Quad(a, b, d, n, r.top);
        // sides down to the low level
        auto wall = [&](ZeVec p, ZeVec q, ZeVec out) {
            ZeVec pl{ p.x, lo, p.z }, ql{ q.x, lo, q.z };
            if (p.y > lo + 0.5f) {
                Tri(pl, ql, p, out, r.side, true);
            }
            if (q.y > lo + 0.5f) {
                Tri(ql, q, p, out, r.side, true);
            }
        };
        wall(a, b, { 0, 0, -1 });
        wall(c, d, { 0, 0, 1 });
        wall(d, a, { -1, 0, 0 });
        wall(b, c, { 1, 0, 0 });
    }
};

// ---------------------------------------------------------------------------------------------------------------
// XML writers

static int Log2(int v) {
    int n = 0;
    while ((1 << n) < v) {
        n++;
    }
    return n;
}

static std::string MaterialDL(const std::string& texPath, bool xlu, int w = 32, int h = 32, bool clampS = false,
                              bool clampT = false) {
    const int words = std::max(1, w * 2 / 8);           // a row in 64-bit words
    const int dxt = (2048 + words - 1) / words;          // CALC_DXT
    const char* cms = clampS ? "G_TX_CLAMP" : "G_TX_WRAP";
    const char* cmt = clampT ? "G_TX_CLAMP" : "G_TX_WRAP";
    std::ostringstream o;
    o << "<DisplayList Version=\"0\">\n"
      << "\t<PipeSync/>\n";
    if (xlu) {
        o << "\t<SetCombineLERP A0=\"G_CCMUX_TEXEL0\" B0=\"G_CCMUX_0\" C0=\"G_CCMUX_SHADE\" D0=\"G_CCMUX_0\" "
             "Aa0=\"G_ACMUX_0\" Ab0=\"G_ACMUX_0\" Ac0=\"G_ACMUX_0\" Ad0=\"G_ACMUX_SHADE\" A1=\"G_CCMUX_COMBINED\" "
             "B1=\"G_CCMUX_0\" C1=\"G_CCMUX_PRIMITIVE\" D1=\"G_CCMUX_0\" Aa1=\"G_ACMUX_0\" Ab1=\"G_ACMUX_0\" "
             "Ac1=\"G_ACMUX_0\" Ad1=\"G_ACMUX_COMBINED\"/>\n";
    } else {
        o << "\t<SetCombineLERP A0=\"G_CCMUX_TEXEL0\" B0=\"G_CCMUX_0\" C0=\"G_CCMUX_SHADE\" D0=\"G_CCMUX_0\" "
             "Aa0=\"G_ACMUX_0\" Ab0=\"G_ACMUX_0\" Ac0=\"G_ACMUX_0\" Ad0=\"G_ACMUX_1\" A1=\"G_CCMUX_COMBINED\" "
             "B1=\"G_CCMUX_0\" C1=\"G_CCMUX_PRIMITIVE\" D1=\"G_CCMUX_0\" Aa1=\"G_ACMUX_0\" Ab1=\"G_ACMUX_0\" "
             "Ac1=\"G_ACMUX_0\" Ad1=\"G_ACMUX_COMBINED\"/>\n";
    }
    o << "\t<SetGeometryMode G_ZBUFFER=\"1\" G_SHADE=\"1\" G_CULL_BACK=\"1\" G_FOG=\"1\" G_SHADING_SMOOTH=\"1\" />\n"
      << "\t<ClearGeometryMode G_CULL_FRONT=\"1\" G_LIGHTING=\"1\" G_TEXTURE_GEN=\"1\" G_TEXTURE_GEN_LINEAR=\"1\" />\n"
      << "\t<SetOtherMode Cmd=\"G_SETOTHERMODE_H\" Sft=\"4\" Length=\"20\" G_AD_NOISE=\"1\" G_CD_MAGICSQ=\"1\" "
         "G_CK_NONE=\"1\" G_TC_FILT=\"1\" G_TF_BILERP=\"1\" G_TL_TILE=\"1\" G_TD_CLAMP=\"1\" G_TP_PERSP=\"1\" "
         "G_CYC_2CYCLE=\"1\" G_PM_NPRIMITIVE=\"1\" />\n"
      << "\t<SetOtherMode Cmd=\"G_SETOTHERMODE_L\" Sft=\"0\" Length=\"32\" G_AC_NONE=\"1\" G_ZS_PIXEL=\"1\" "
         "G_RM_FOG_SHADE_A=\"1\" "
      << (xlu ? "G_RM_AA_ZB_XLU_SURF2=\"1\"" : "G_RM_AA_ZB_OPA_SURF2=\"1\"") << " />\n"
      << "\t<Texture S=\"65535\" T=\"65535\" Level=\"0\" Tile=\"0\" On=\"1\"/>\n"
      << "\t<SetTextureLUT Mode=\"G_TT_NONE\"/>\n"
      << "\t<TileSync/>\n"
      << "\t<SetTextureImage Path=\"" << texPath << "\" Format=\"G_IM_FMT_RGBA\" Size=\"G_IM_SIZ_16b_LOAD_BLOCK\" Width=\"1\"/>\n"
      << "\t<SetTile Format=\"G_IM_FMT_RGBA\" Size=\"G_IM_SIZ_16b_LOAD_BLOCK\" Line=\"0\" TMem=\"0\" Tile=\"7\" "
         "Palette=\"0\" Cms0=\"" << cms << "\" Cms1=\"G_TX_NOMIRROR\" Cmt0=\"" << cmt << "\" Cmt1=\"G_TX_NOMIRROR\" "
         "MaskS=\"" << Log2(w) << "\" ShiftS=\"0\" MaskT=\"" << Log2(h) << "\" ShiftT=\"0\"/>\n"
      << "\t<LoadSync/>\n"
      << "\t<LoadBlock Tile=\"7\" Uls=\"0\" Ult=\"0\" Lrs=\"" << (w * h - 1) << "\" Dxt=\"" << dxt << "\"/>\n"
      << "\t<PipeSync/>\n"
      << "\t<SetTile Format=\"G_IM_FMT_RGBA\" Size=\"G_IM_SIZ_16b\" Line=\"" << words << "\" TMem=\"0\" Tile=\"0\" "
         "Palette=\"0\" Cms0=\"" << cms << "\" Cms1=\"G_TX_NOMIRROR\" Cmt0=\"" << cmt << "\" Cmt1=\"G_TX_NOMIRROR\" "
         "MaskS=\"" << Log2(w) << "\" ShiftS=\"0\" MaskT=\"" << Log2(h) << "\" ShiftT=\"0\"/>\n"
      << "\t<SetTileSize T=\"0\" Uls=\"0\" Ult=\"0\" Lrs=\"" << (w - 1) * 4 << "\" Lrt=\"" << (h - 1) * 4 << "\"/>\n"
      << "\t<SetPrimColor M=\"0\" L=\"0\" R=\"255\" G=\"255\" B=\"255\" A=\"255\"/>\n"
      << "\t<EndDisplayList/>\n"
      << "</DisplayList>\n";
    return o.str();
}

static std::string VertexXML(const std::vector<ZeVtx>& v) {
    std::ostringstream o;
    o << "<Vertex Version=\"0\">\n";
    for (const auto& x : v) {
        o << "\t<Vtx X=\"" << x.x << "\" Y=\"" << x.y << "\" Z=\"" << x.z << "\" S=\"" << x.s << "\" T=\"" << x.t
          << "\" R=\"" << (int)x.r << "\" G=\"" << (int)x.g << "\" B=\"" << (int)x.b << "\" A=\"" << (int)x.a << "\"/>\n";
    }
    o << "</Vertex>\n";
    return o.str();
}

// triangles in batches of 10 (30 vertices per load)
static std::string TrianglesDL(const std::string& vtxPath, size_t count) {
    std::ostringstream o;
    o << "<DisplayList Version=\"0\">\n";
    for (size_t first = 0; first < count; first += 30) {
        size_t n = std::min<size_t>(30, count - first);
        o << "\t<LoadVertices Path=\"" << vtxPath << "\" VertexBufferIndex=\"0\" VertexOffset=\"" << first
          << "\" Count=\"" << n << "\"/>\n";
        for (size_t t = 0; t + 2 < n; t += 3) {
            o << "\t<Triangle1 V00=\"" << t << "\" V01=\"" << t + 1 << "\" V02=\"" << t + 2 << "\"/>\n";
        }
    }
    o << "\t<EndDisplayList/>\n</DisplayList>\n";
    return o.str();
}

static std::string RoomDL(const std::vector<std::string>& calls) {
    std::ostringstream o;
    o << "<DisplayList Version=\"0\">\n";
    for (const auto& c : calls) {
        o << "\t<CallDisplayList Path=\"" << c << "\"/>\n";
    }
    o << "\t<PipeSync/>\n"
      << "\t<SetGeometryMode G_LIGHTING=\"1\" />\n"
      << "\t<ClearGeometryMode G_TEXTURE_GEN=\"1\" />\n"
      << "\t<Texture S=\"65535\" T=\"65535\" Level=\"0\" Tile=\"0\" On=\"0\"/>\n"
      << "\t<EndDisplayList/>\n</DisplayList>\n";
    return o.str();
}

static void WriteFile(const std::filesystem::path& p, const std::string& text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write(text.data(), (std::streamsize)text.size());
}

static void WriteFile(const std::filesystem::path& p, const std::vector<uint8_t>& bytes) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write((const char*)bytes.data(), (std::streamsize)bytes.size());
}

// Build a level's resources into `root` (a folder archive). Returns the number of files written.
static int BuildLevel(const ZeLevel& lv, const std::filesystem::path& root) {
    ZeBuilder b;
    // ground, with holes where pits go
    const float G = lv.groundSize;
    for (float x = -G; x < G - 1; x += 300.0f) {
        for (float z = -G; z < G - 1; z += 300.0f) {
            bool hole = false;
            for (const auto& h : lv.groundHoles) {
                if (x >= h[0] - 1 && x + 300 <= h[2] + 1 && z >= h[1] - 1 && z + 300 <= h[3] + 1) {
                    hole = true;
                }
            }
            if (!hole) {
                b.Quad({ x, 0, z }, { x + 300, 0, z }, { x, 0, z + 300 }, { 0, 1, 0 }, MAT_GRASS);
            }
        }
    }
    for (const auto& bx : lv.boxes) {
        b.Box(bx);
    }
    for (const auto& r : lv.ramps) {
        b.Ramp(r);
    }
    for (const auto& w : lv.water) {
        b.Quad({ w.x0, w.y, w.z0 }, { w.x1, w.y, w.z0 }, { w.x0, w.y, w.z1 }, { 0, 1, 0 }, MAT_WATER, false);
    }
    for (const auto& t : lv.propCol) {
        b.ColTri({ t[0], t[1], t[2] }, { t[3], t[4], t[5] }, { t[6], t[7], t[8] }, MAT_STONE);
    }

    const std::string base = "zengine/" + lv.name;
    int files = 0;
    std::vector<std::string> opaCalls, xluCalls;
    for (int m = 0; m < MAT_COUNT; m++) {
        if (b.vis[m].empty()) {
            continue;
        }
        const std::string texPath = base + "/tex_" + kMaterials[m].name;
        const std::string matPath = base + "/mat_" + kMaterials[m].name;
        const std::string vtxPath = base + "/vtx_" + kMaterials[m].name;
        const std::string triPath = base + "/tri_" + kMaterials[m].name;
        WriteFile(root / texPath, TextureResource(MakeTexture(m)));
        WriteFile(root / matPath, MaterialDL(texPath, kMaterials[m].xlu));
        WriteFile(root / vtxPath, VertexXML(b.vis[m]));
        WriteFile(root / triPath, TrianglesDL(vtxPath, b.vis[m].size()));
        files += 4;
        auto& calls = kMaterials[m].xlu ? xluCalls : opaCalls;
        calls.push_back(matPath);
        calls.push_back(triPath);
    }
    // imported models (one texture each material, vertex colours, no lighting)
    for (size_t k = 0; k < lv.propMats.size(); k++) {
        const auto& pm = lv.propMats[k];
        std::vector<ZeVtx> verts;
        const int w = pm.tex.empty() ? 8 : pm.w, h = pm.tex.empty() ? 8 : pm.h;
        for (size_t v = 0; v + 27 <= pm.verts.size(); v += 27) {
            // keep the texture coordinates small: shift the triangle by whole repeats (wrapping materials)
            float bu = 0, bv = 0;
            if (!pm.clampS) {
                bu = std::floor(std::fmin(pm.verts[v + 3], std::fmin(pm.verts[v + 12], pm.verts[v + 21])));
            }
            if (!pm.clampT) {
                bv = std::floor(std::fmin(pm.verts[v + 4], std::fmin(pm.verts[v + 13], pm.verts[v + 22])));
            }
            for (int c = 0; c < 3; c++) {
                const float* q = &pm.verts[v + c * 9];
                ZeVtx o;
                o.x = (int)std::lround(q[0]);
                o.y = (int)std::lround(q[1]);
                o.z = (int)std::lround(q[2]);
                o.s = (int)std::lround((q[3] - bu) * w * 32.0f);
                o.t = (int)std::lround((q[4] - bv) * h * 32.0f);
                o.r = (uint8_t)std::clamp((int)q[5], 0, 255);
                o.g = (uint8_t)std::clamp((int)q[6], 0, 255);
                o.b = (uint8_t)std::clamp((int)q[7], 0, 255);
                o.a = (uint8_t)std::clamp((int)q[8], 0, 255);
                verts.push_back(o);
            }
        }
        if (verts.empty()) {
            continue;
        }
        const std::string name = base + "/prop" + std::to_string(k);
        std::vector<uint8_t> tex = pm.tex;
        if (tex.empty()) {
            tex.assign(8 * 8 * 2, 0xFF); // white
        }
        WriteFile(root / (name + "_tex"), TextureResource(tex, w, h));
        WriteFile(root / (name + "_mat"), MaterialDL(name + "_tex", pm.xlu, w, h, pm.clampS, pm.clampT));
        WriteFile(root / (name + "_vtx"), VertexXML(verts));
        WriteFile(root / (name + "_tri"), TrianglesDL(name + "_vtx", verts.size()));
        files += 4;
        auto& calls = pm.xlu ? xluCalls : opaCalls;
        calls.push_back(name + "_mat");
        calls.push_back(name + "_tri");
    }
    const std::string opaPath = base + "/room0_opa";
    const std::string xluPath = base + "/room0_xlu";
    WriteFile(root / opaPath, RoomDL(opaCalls));
    files++;
    if (!xluCalls.empty()) {
        WriteFile(root / xluPath, RoomDL(xluCalls));
        files++;
    }

    // collision
    {
        std::ostringstream o;
        o << "<CollisionHeader Version=\"0\" MinBoundsX=\"" << b.minB[0] << "\" MinBoundsY=\"" << b.minB[1] - 50
          << "\" MinBoundsZ=\"" << b.minB[2] << "\" MaxBoundsX=\"" << b.maxB[0] << "\" MaxBoundsY=\"" << b.maxB[1] + 50
          << "\" MaxBoundsZ=\"" << b.maxB[2] << "\">\n";
        for (const auto& v : b.colVerts) {
            o << "\t<Vertex X=\"" << v[0] << "\" Y=\"" << v[1] << "\" Z=\"" << v[2] << "\"/>\n";
        }
        for (const auto& t : b.colTris) {
            ZeVec n = Norm(t.n);
            const auto& p = b.colVerts[t.a];
            int dist = (int)std::lround(-(n.x * p[0] + n.y * p[1] + n.z * p[2]));
            o << "\t<Polygon Type=\"" << t.mat << "\" VertexA=\"" << t.a << "\" VertexB=\"" << t.b << "\" VertexC=\""
              << t.c << "\" NormalX=\"" << (int)std::lround(n.x * 32767) << "\" NormalY=\""
              << (int)std::lround(n.y * 32767) << "\" NormalZ=\"" << (int)std::lround(n.z * 32767) << "\" Dist=\""
              << dist << "\"/>\n";
        }
        for (int m = 0; m < MAT_COUNT; m++) {
            uint32_t data1 = (uint32_t)kMaterials[m].sfx | (kMaterials[m].hookshot ? (1u << 17) : 0u);
            o << "\t<PolygonType Data1=\"0\" Data2=\"" << data1 << "\"/>\n";
        }
        o << "\t<CameraData SType=\"" << CAM_SET_NORMAL0 << "\" NumData=\"0\" CameraPosDataSeg=\"0\"/>\n";
        for (const auto& w : lv.water) {
            o << "\t<WaterBox XMin=\"" << (int)w.x0 << "\" Ysurface=\"" << (int)w.y << "\" ZMin=\"" << (int)w.z0
              << "\" XLength=\"" << (int)(w.x1 - w.x0) << "\" ZLength=\"" << (int)(w.z1 - w.z0)
              << "\" Properties=\"0\"/>\n";
        }
        o << "</CollisionHeader>\n";
        WriteFile(root / (base + "/collision"), o.str());
        files++;
    }

    const std::string scenePath = "scenes/shared/" + lv.sceneFile + "/" + lv.sceneFile;
    const std::string roomPath = "scenes/shared/" + lv.sceneFile + "/" + lv.name + "_room_0";
    // room
    {
        std::ostringstream o;
        o << "<Room Version=\"0\">\n"
          << "\t<SetRoomBehavior GameplayFlags1=\"0\" GameplayFlags2=\"0\"/>\n"
          // (without it the sky keeps whatever "disabled" the scene before left: a black sky)
          << "\t<SetSkyboxModifier SkyboxDisabled=\"0\" SunMoonDisabled=\"0\"/>\n"
          << "\t<SetTimeSettings Hour=\"" << lv.hour << "\" Minute=\"" << lv.minute << "\" TimeIncrement=\"" << lv.timeSpeed
          << "\"/>\n"
          << "\t<SetMesh Data=\"0\" MeshHeaderType=\"0\" PolyNum=\"1\">\n"
          << "\t\t<Polygon PolyType=\"0\" MeshOpa=\"" << opaPath << "\" MeshXlu=\"" << (xluCalls.empty() ? "" : xluPath)
          << "\"/>\n"
          << "\t</SetMesh>\n"
          << "\t<SetObjectList>\n";
        for (int16_t obj : lv.objects) {
            o << "\t\t<ObjectEntry Id=\"" << obj << "\"/>\n";
        }
        o << "\t</SetObjectList>\n\t<SetActorList>\n";
        for (const auto& a : lv.actors) {
            o << "\t\t<ActorEntry Id=\"" << a.id << "\" PosX=\"" << (int)a.x << "\" PosY=\"" << (int)a.y << "\" PosZ=\""
              << (int)a.z << "\" RotX=\"0\" RotY=\"" << a.rotY << "\" RotZ=\"" << a.rotZ << "\" Params=\"" << a.params << "\"/>\n";
        }
        o << "\t</SetActorList>\n\t<EndMarker/>\n</Room>\n";
        WriteFile(root / roomPath, o.str());
        files++;
    }
    // scene
    {
        std::ostringstream o;
        o << "<Room Version=\"0\">\n"
          << "\t<SetSoundSettings Reverb=\"0\" NatureAmbienceId=\"" << NATURE_ID_NONE << "\" SeqId=\"" << lv.seqId
          << "\"/>\n"
          << "\t<SetRoomList>\n\t\t<RoomEntry Path=\"" << roomPath << "\" VromStart=\"0\" VromEnd=\"0\"/>\n\t</SetRoomList>\n"
          << "\t<SetCollisionHeader FileName=\"" << base << "/collision\"/>\n"
          << "\t<SetEntranceList>\n\t\t<EntranceEntry Spawn=\"0\" Room=\"0\"/>\n\t</SetEntranceList>\n"
          << "\t<SetSpecialObjects ElfMessage=\"0\" GlobalObject=\"" << OBJECT_GAMEPLAY_FIELD_KEEP << "\"/>\n"
          << "\t<SetStartPositionList>\n\t\t<StartPositionEntry Id=\"" << lv.spawn.id << "\" PosX=\"" << (int)lv.spawn.x
          << "\" PosY=\"" << (int)lv.spawn.y << "\" PosZ=\"" << (int)lv.spawn.z << "\" RotX=\"0\" RotY=\"" << lv.spawn.rotY
          << "\" RotZ=\"0\" Params=\"" << lv.spawn.params << "\"/>\n\t</SetStartPositionList>\n"
          << "\t<SetSkyboxSettings Unknown=\"0\" SkyboxId=\"" << lv.skyboxId << "\" Weather=\"0\" Indoors=\"0\"/>\n"
          << "\t<SetCameraSettings CameraMovement=\"0\" WorldMapArea=\"0\"/>\n"
          << "\t<SetLightingSettings>\n";
        // dawn, day, dusk, night (outdoor scenes pick by the time of day)
        struct L {
            int amb[3], l1[3], c1[3], l2[3], c2[3], fog[3];
        } ls[4] = {
            { { 70, 45, 57 }, { 73, 73, 73 }, { 180, 154, 138 }, { -73, -73, -73 }, { 20, 20, 60 }, { 140, 120, 100 } },
            { { 105, 90, 90 }, { 73, 73, 73 }, { 255, 255, 240 }, { -73, -73, -73 }, { 50, 50, 90 }, { 100, 150, 220 } },
            { { 120, 90, 0 }, { 73, 73, 73 }, { 250, 135, 50 }, { -73, -73, -73 }, { 30, 30, 60 }, { 120, 70, 50 } },
            { { 40, 70, 100 }, { 73, 73, 73 }, { 20, 20, 35 }, { -73, -73, -73 }, { 50, 50, 100 }, { 0, 0, 30 } },
        };
        std::vector<ZeLevel::Light> chosen;
        if (lv.lights.size() >= 4) {
            chosen = lv.lights;
        } else {
            for (const auto& l : ls) {
                ZeLevel::Light x;
                memcpy(x.amb, l.amb, sizeof(x.amb));
                memcpy(x.l1, l.l1, sizeof(x.l1));
                memcpy(x.c1, l.c1, sizeof(x.c1));
                memcpy(x.l2, l.l2, sizeof(x.l2));
                memcpy(x.c2, l.c2, sizeof(x.c2));
                memcpy(x.fog, l.fog, sizeof(x.fog));
                x.fogNear = 0x07E1;
                x.fogFar = 0x3200;
                chosen.push_back(x);
            }
        }
        for (const auto& l : chosen) {
            o << "\t\t<LightingSetting AmbientColorR=\"" << l.amb[0] << "\" AmbientColorG=\"" << l.amb[1]
              << "\" AmbientColorB=\"" << l.amb[2] << "\" Light1DirX=\"" << l.l1[0] << "\" Light1DirY=\"" << l.l1[1]
              << "\" Light1DirZ=\"" << l.l1[2] << "\" Light1ColorR=\"" << l.c1[0] << "\" Light1ColorG=\"" << l.c1[1]
              << "\" Light1ColorB=\"" << l.c1[2] << "\" Light2DirX=\"" << l.l2[0] << "\" Light2DirY=\"" << l.l2[1]
              << "\" Light2DirZ=\"" << l.l2[2] << "\" Light2ColorR=\"" << l.c2[0] << "\" Light2ColorG=\"" << l.c2[1]
              << "\" Light2ColorB=\"" << l.c2[2] << "\" FogColorR=\"" << l.fog[0] << "\" FogColorG=\"" << l.fog[1]
              << "\" FogColorB=\"" << l.fog[2] << "\" FogNear=\"" << l.fogNear << "\" FogFar=\"" << l.fogFar << "\"/>\n";
        }
        o << "\t</SetLightingSettings>\n\t<EndMarker/>\n</Room>\n";
        WriteFile(root / scenePath, o.str());
        files++;
    }
    SPDLOG_INFO("Zelda Engine: built level {} ({} files, {} collision polygons, {} actors)", lv.name, files,
                b.colTris.size(), lv.actors.size());
    return files;
}

// ---------------------------------------------------------------------------------------------------------------
// The first level: an original arena

static ZeLevel ArenaLevel() {
    ZeLevel lv;
    lv.name = "arena";
    lv.sceneFile = "sasatest_scene";
    lv.groundSize = 1800;
    const float W = 1800, T = 110, H = 360;
    // perimeter walls and corner towers
    lv.boxes.push_back({ -W - T, 0, -W - T, W + T, H, -W, MAT_STONE, MAT_BRICK });
    lv.boxes.push_back({ -W - T, 0, W, W + T, H, W + T, MAT_STONE, MAT_BRICK });
    lv.boxes.push_back({ -W - T, 0, -W, -W, H, W, MAT_STONE, MAT_BRICK });
    lv.boxes.push_back({ W, 0, -W, W + T, H, W, MAT_STONE, MAT_BRICK });
    for (int sx = -1; sx <= 1; sx += 2) {
        for (int sz = -1; sz <= 1; sz += 2) {
            float cx = sx * (W - 60), cz = sz * (W - 60);
            lv.boxes.push_back({ cx - 150, 0, cz - 150, cx + 150, 560, cz + 150, MAT_STONE, MAT_STONE });
        }
    }
    // the central plaza (a low stone platform)
    lv.boxes.push_back({ -600, 0, -600, 600, 10, 600, MAT_STONE, MAT_STONE });
    // north stage with a wooden ramp up from the south
    lv.boxes.push_back({ -500, 0, -1500, 500, 120, -1100, MAT_STONE, MAT_BRICK });
    lv.ramps.push_back({ -150, -1100, 150, -800, 0, 120, 0, MAT_WOOD, MAT_BRICK });
    // east steps up to a lookout
    lv.boxes.push_back({ 900, 0, -200, 1100, 30, 200, MAT_WOOD, MAT_WOOD });
    lv.boxes.push_back({ 1100, 0, -200, 1300, 60, 200, MAT_WOOD, MAT_WOOD });
    lv.boxes.push_back({ 1300, 0, -200, 1500, 90, 200, MAT_WOOD, MAT_WOOD });
    lv.boxes.push_back({ 1500, 0, -250, 1700, 120, 250, MAT_STONE, MAT_BRICK });
    // the west pond: a pit with a sandy floor, stone banks and water
    lv.groundHoles.push_back({ -1500, -300, -900, 300 });
    lv.boxes.push_back({ -1500, -160, -300, -900, -140, 300, MAT_SAND, MAT_SAND });
    // the banks (inner pit walls) as thin boxes whose inner faces show
    lv.boxes.push_back({ -1520, -140, -320, -1500, 0, 320, MAT_STONE, MAT_STONE });
    lv.boxes.push_back({ -900, -140, -320, -880, 0, 320, MAT_STONE, MAT_STONE });
    lv.boxes.push_back({ -1500, -140, -320, -900, 0, -300, MAT_STONE, MAT_STONE });
    lv.boxes.push_back({ -1500, -140, 300, -900, 0, 320, MAT_STONE, MAT_STONE });
    lv.water.push_back({ -1500, -300, -900, 300, -25 });
    // cover in the south field
    lv.boxes.push_back({ 260, 0, 860, 360, 90, 960, MAT_WOOD, MAT_WOOD });
    lv.boxes.push_back({ -460, 0, 980, -360, 90, 1080, MAT_WOOD, MAT_WOOD });
    lv.boxes.push_back({ 660, 0, 560, 760, 90, 660, MAT_WOOD, MAT_WOOD });

    lv.spawn = { ACTOR_PLAYER, 0x0FFF, 0, 0, 1350, (int16_t)0x8000 };
    lv.objects = { OBJECT_SK2, OBJECT_FIREFLY, OBJECT_DEKUBABA, OBJECT_WF, OBJECT_OKUTA, OBJECT_TSUBO };
    lv.actors = {
        { ACTOR_EN_TEST, 1, 0, 10, -150, 0 }, // Stalfos (STALFOS_TYPE_1)
        { ACTOR_EN_FIREFLY, 2, -1350, 160, -1350, 0 },
        { ACTOR_EN_FIREFLY, 2, 1350, 160, -1350, 0 },
        { ACTOR_EN_DEKUBABA, 0, -700, 0, 900, 0 },
        { ACTOR_EN_DEKUBABA, 0, -950, 0, 1150, 0 },
        { ACTOR_EN_DEKUBABA, 0, 950, 0, 1050, 0 },
        { ACTOR_EN_WF, (int16_t)0xFF00, 0, 120, -1300, 0 },
        { ACTOR_EN_OKUTA, 0, -1200, -25, 0, 0 },
        { ACTOR_OBJ_TSUBO, 0, 520, 10, 520, 0 },
        { ACTOR_OBJ_TSUBO, 0, -520, 10, 520, 0 },
        { ACTOR_OBJ_TSUBO, 0, 520, 10, -520, 0 },
    };
    lv.seqId = NA_BGM_KOKIRI;
    return lv;
}

#include "ZeControls.inc" // the item/mask rows, D-pad slots, Z-target shield
#include "ZePause.inc"    // the pause screen (START)
#include "ZeStudio.inc"   // the Studio's NPCs and dialog, cutscenes, composed song

// ---------------------------------------------------------------------------------------------------------------
// The map from Zelda Engine Studio: <app>/zengine/project/level.json (written by the Studio's Play button)

static int MaterialByName(const std::string& name, int fallback) {
    for (int m = 0; m < MAT_COUNT; m++) {
        if (name == kMaterials[m].name) {
            return m;
        }
    }
    return fallback;
}

static std::vector<uint8_t> Base64(const std::string& in) {
    static int table[256];
    static bool init = false;
    if (!init) {
        const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int& v : table) {
            v = -1;
        }
        for (int i = 0; i < 64; i++) {
            table[(unsigned char)chars[i]] = i;
        }
        init = true;
    }
    std::vector<uint8_t> out;
    int acc = 0, bits = 0;
    for (unsigned char c : in) {
        if (table[c] < 0) {
            continue;
        }
        acc = (acc << 6) | table[c];
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((uint8_t)((acc >> bits) & 0xFF));
        }
    }
    return out;
}

// An imported model placed in the map: its materials moved into place (Studio: project/models/<name>.json)
static void LoadProp(const nlohmann::json& p, const std::filesystem::path& dir, ZeLevel& lv) {
    const std::string name = p.value("model", std::string());
    std::ifstream in(dir / "models" / (name + ".json"));
    if (name.empty() || !in) {
        SPDLOG_ERROR("Zelda Engine: the model \"{}\" is missing", name);
        return;
    }
    nlohmann::json m = nlohmann::json::parse(in, nullptr, false);
    if (m.is_discarded()) {
        SPDLOG_ERROR("Zelda Engine: could not read the model \"{}\"", name);
        return;
    }
    const float px = p.value("x", 0.0f), py = p.value("y", 0.0f), pz = p.value("z", 0.0f);
    const float sc = p.value("scale", 1.0f) * m.value("scale", 1.0f);
    const float a = p.value("rotY", 0) * (2.0f * 3.14159265f / 65536.0f);
    const float ca = std::cos(a), sa = std::sin(a);
    const bool collide = p.value("collide", true);
    for (const auto& mat : m.value("materials", nlohmann::json::array())) {
        ZeLevel::PropMat pm;
        if (mat.contains("texture") && mat["texture"].is_object()) {
            const auto& t = mat["texture"];
            pm.w = t.value("w", 0);
            pm.h = t.value("h", 0);
            pm.tex = Base64(t.value("rgba16", std::string()));
            const bool pow2 = pm.w >= 4 && pm.h >= 4 && (pm.w & (pm.w - 1)) == 0 && (pm.h & (pm.h - 1)) == 0;
            if (!pow2 || pm.w * pm.h > 2048 || pm.tex.size() != (size_t)(pm.w * pm.h * 2)) {
                SPDLOG_ERROR("Zelda Engine: model \"{}\": a texture is not a power-of-two RGBA16 of up to 2048 texels", name);
                pm.tex.clear();
            }
        }
        pm.clampS = mat.value("clampS", false);
        pm.clampT = mat.value("clampT", false);
        pm.xlu = mat.value("xlu", false);
        const auto verts = mat.value("verts", nlohmann::json::array());
        for (size_t v = 0; v + 9 <= verts.size(); v += 9) {
            const float x = verts[v].get<float>() * sc, y = verts[v + 1].get<float>() * sc, z = verts[v + 2].get<float>() * sc;
            pm.verts.push_back(px + x * ca + z * sa);
            pm.verts.push_back(py + y);
            pm.verts.push_back(pz - x * sa + z * ca);
            for (int c = 3; c < 9; c++) {
                pm.verts.push_back(verts[v + c].get<float>());
            }
        }
        if (collide && !pm.xlu) {
            for (size_t v = 0; v + 27 <= pm.verts.size(); v += 27) {
                lv.propCol.push_back({ pm.verts[v], pm.verts[v + 1], pm.verts[v + 2], pm.verts[v + 9], pm.verts[v + 10],
                                       pm.verts[v + 11], pm.verts[v + 18], pm.verts[v + 19], pm.verts[v + 20] });
            }
        }
        lv.propMats.push_back(std::move(pm));
    }
}

static bool LoadLevelJson(const std::filesystem::path& file, ZeLevel& lv) {
    std::ifstream in(file);
    if (!in) {
        return false;
    }
    try {
        nlohmann::json j = nlohmann::json::parse(in);
        lv = ZeLevel();
        lv.name = "arena";
        lv.sceneFile = "sasatest_scene"; // the one test map takes the sasatest slot
        lv.groundSize = j.value("groundSize", 1800.0f);
        lv.seqId = j.value("music", (int)NA_BGM_KOKIRI);
        if (j.contains("sky")) {
            const auto& s = j["sky"];
            lv.skyboxId = s.value("skybox", (int)SKYBOX_NORMAL_SKY);
            lv.hour = s.value("hour", 255);
            lv.minute = s.value("minute", lv.hour == 255 ? 255 : 0);
            lv.timeSpeed = s.value("timeSpeed", 10);
            auto rgb = [](const nlohmann::json& a, int* out) {
                for (int i = 0; i < 3; i++) {
                    out[i] = (a.is_array() && a.size() > (size_t)i) ? a[i].get<int>() : 0;
                }
            };
            for (const auto& l : s.value("lights", nlohmann::json::array())) {
                ZeLevel::Light x;
                rgb(l.value("ambient", nlohmann::json::array()), x.amb);
                rgb(l.value("sunDir", nlohmann::json::array({ 73, 73, 73 })), x.l1);
                rgb(l.value("sun", nlohmann::json::array()), x.c1);
                rgb(l.value("fillDir", nlohmann::json::array({ -73, -73, -73 })), x.l2);
                rgb(l.value("fill", nlohmann::json::array()), x.c2);
                rgb(l.value("fog", nlohmann::json::array()), x.fog);
                x.fogNear = l.value("fogNear", 0x07E1);
                x.fogFar = l.value("fogFar", 0x3200);
                lv.lights.push_back(x);
            }
        }
        for (const auto& h : j.value("groundHoles", nlohmann::json::array())) {
            lv.groundHoles.push_back({ h[0].get<float>(), h[1].get<float>(), h[2].get<float>(), h[3].get<float>() });
        }
        for (const auto& b : j.value("boxes", nlohmann::json::array())) {
            lv.boxes.push_back({ b.value("x0", 0.0f), b.value("y0", 0.0f), b.value("z0", 0.0f), b.value("x1", 100.0f),
                                 b.value("y1", 100.0f), b.value("z1", 100.0f),
                                 MaterialByName(b.value("top", "stone"), MAT_STONE),
                                 MaterialByName(b.value("side", "brick"), MAT_BRICK) });
        }
        for (const auto& r : j.value("ramps", nlohmann::json::array())) {
            lv.ramps.push_back({ r.value("x0", 0.0f), r.value("z0", 0.0f), r.value("x1", 100.0f), r.value("z1", 100.0f),
                                 r.value("y0", 0.0f), r.value("y1", 100.0f), r.value("dir", 0),
                                 MaterialByName(r.value("top", "wood"), MAT_WOOD),
                                 MaterialByName(r.value("side", "brick"), MAT_BRICK) });
        }
        for (const auto& w : j.value("water", nlohmann::json::array())) {
            lv.water.push_back({ w.value("x0", 0.0f), w.value("z0", 0.0f), w.value("x1", 100.0f), w.value("z1", 100.0f),
                                 w.value("y", 0.0f) });
        }
        if (j.contains("spawn")) {
            const auto& s = j["spawn"];
            lv.spawn = { ACTOR_PLAYER, 0x0FFF, s.value("x", 0.0f), s.value("y", 0.0f), s.value("z", 0.0f),
                         (int16_t)s.value("rotY", 0) };
        }
        std::vector<int16_t> objects;
        for (const auto& a : j.value("actors", nlohmann::json::array())) {
            lv.actors.push_back({ (int16_t)a.value("actorId", 0), (int16_t)a.value("params", 0), a.value("x", 0.0f),
                                  a.value("y", 0.0f), a.value("z", 0.0f), (int16_t)a.value("rotY", 0),
                                  (int16_t)a.value("rotZ", 0) });
            int16_t obj = (int16_t)a.value("objectId", -1);
            if (obj > 3 && std::find(objects.begin(), objects.end(), obj) == objects.end()) {
                objects.push_back(obj); // (0-3 are the keep objects every scene has)
            }
        }
        lv.objects = objects;
        for (const auto& p : j.value("props", nlohmann::json::array())) {
            LoadProp(p, file.parent_path(), lv);
        }
        ZeStudio::Load(j, lv, file.parent_path());
        SPDLOG_INFO("Zelda Engine: loaded the Studio map {}", file.string());
        return true;
    } catch (const std::exception& e) {
        SPDLOG_ERROR("Zelda Engine: could not read {}: {}", file.string(), e.what());
        return false;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Boot

static std::filesystem::path BuildRoot() {
    return std::filesystem::path(Ship::Context::GetAppDirectoryPath()) / "zengine" / "build";
}

static void BuildAndMount() {
    const auto root = BuildRoot();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    ZeLevel level;
    const auto studioMap = std::filesystem::path(Ship::Context::GetAppDirectoryPath()) / "zengine" / "project" / "level.json";
    if (!LoadLevelJson(studioMap, level)) {
        level = ArenaLevel(); // no Studio map yet: the built-in arena
    }
    ZeStudio::WriteSongs(root); // (before the folder is mounted: the archive lists its files then)
    if (level.seqId < 0) {
        const int slot = ZeStudio::SongSlot(-1 - level.seqId); // "music": -1 the first song, -2 the second...
        level.seqId = slot >= 0 ? slot : (int)NA_BGM_KOKIRI;
    }
    BuildLevel(level, root);
    auto archives = Ship::Context::GetRawInstance()->GetResourceManager()->GetArchiveManager();
    // generic (forward-slash) form: FolderArchive cuts this prefix off the forward-slash paths its listing returns
    if (archives->AddArchive(root.generic_string()) == nullptr) {
        SPDLOG_ERROR("Zelda Engine: could not mount {}", root.string());
    }
    // the mod's own HUD and pause-screen art (tools/pause_art/bake.py): "zeui/<name>"
    static bool sUiMounted = false;
    const auto ui = std::filesystem::path(Ship::Context::GetAppDirectoryPath()) / "zengine" / "ui";
    if (!sUiMounted && std::filesystem::exists(ui)) {
        sUiMounted = archives->AddArchive(ui.generic_string()) != nullptr;
        if (!sUiMounted) {
            SPDLOG_ERROR("Zelda Engine: could not mount {}", ui.string());
        }
    }
}

static void Boot(TitleContext* title) {
    gSaveContext.gameMode = GAMEMODE_NORMAL;
    gSaveContext.fileNum = 0xFE;
    Sram_InitDebugSave();
    gSaveContext.fileNum = 0xFF;
    gSaveContext.sceneLayer = 0;
    gSaveContext.cutsceneIndex = 0;
    gSaveContext.linkAge = LINK_AGE_CHILD;
    gSaveContext.nightFlag = 0;
    gSaveContext.skyboxTime = gSaveContext.dayTime = 0x6000;
    for (int i = 0; i < ARRAY_COUNT(gSaveContext.buttonStatus); i++) {
        gSaveContext.buttonStatus[i] = BTN_ENABLED;
    }
    gSaveContext.nextHudVisibilityMode = gSaveContext.hudVisibilityMode = gSaveContext.hudVisibilityModeTimer = 0;
    gSaveContext.forceRisingButtonAlphas = 0;
    gSaveContext.entranceIndex = ENTR_SASATEST_0;
    gSaveContext.respawnFlag = 0;
    gSaveContext.seqId = (u8)NA_BGM_DISABLED;
    gSaveContext.natureAmbienceId = 0xFF;
    gSaveContext.showTitleCard = false;
    gWeatherMode = 0;
    title->state.running = false;
    SET_NEXT_GAMESTATE(&title->state, Play_Init, PlayState);
    GameInteractor_ExecuteOnLoadGame(gSaveContext.fileNum);
    SPDLOG_INFO("Zelda Engine: booting into the arena");
}

// The mod's starting kit, given once the level is up (after every load-game hook has run)
static void GiveKit() {
    for (u8 form = 0; form < 4; form++) { // MM order: Fierce Deity, Goron, Zora, Deku
        if (!MergeShip_HasTransformationMask(form)) {
            MergeShip_GiveTransformationMask(form);
        }
    }
    for (u8 mask = MM_MASK_TRUTH; mask < MM_MASK_MAX; mask++) { // and Majora's Mask's other twenty masks
        MergeShip_GiveMMMask(mask);
    }
    gSaveContext.inventory.items[SLOT_OCARINA] = ITEM_OCARINA_TIME; // the Ocarina of Time (the debug file has the Fairy one)
    if (gPlayState != nullptr) {
        ZeControls::SetUpButtons(gPlayState); // one Item button + D-pad slots (ZeControls.inc)
    }
    SPDLOG_INFO("Zelda Engine: starting kit given (all Majora's Mask masks, debug inventory)");
}

void Register() {
    DetectFromExeName();
    if (!sActive) {
        return;
    }
    // the mod's own folder keeps its own settings: smooth motion at the monitor's refresh rate by default
    if (CVarGetInteger(CVAR_SETTING("MatchRefreshRate"), -1) == -1) {
        CVarSetInteger(CVAR_SETTING("MatchRefreshRate"), 1);
    }
    ZeControls::Register();
    ZePause::Register(); // (after ZeControls: it wraps its HUD drawing)
    ZeStudio::Register(); // the Studio's NPCs (an actor of its own), dialog text, cutscene triggers
    // the mod's rules: eye switches take the hookshot (z_obj_switch.c)
    if (CVarGetInteger("gMergeShip.EyeSwitchHookshot", -1) == -1) {
        CVarSetInteger("gMergeShip.EyeSwitchHookshot", 1);
    }
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnZTitleUpdate>([](void* gameState) {
        if (sBooted) {
            return;
        }
        sBooted = true;
        BuildAndMount();
        Boot((TitleContext*)gameState);
    });
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSceneInit>([](int16_t sceneNum) {
        if (sceneNum == SCENE_SASATEST && !sKitGiven) {
            sKitGiven = true;
            GiveKit();
        }
    });
}

} // namespace ZeEngine

static RegisterShipInitFunc sZeEngineInit(ZeEngine::Register, {});
