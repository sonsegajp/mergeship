// Zelda Engine mod: the pause screen. Own design after the layout of the 2026 Ocarina of Time remake's menu
// (researched 2026-12-05 from its Items and Equipment screenshots): a tab bar with L / R and the hearts and rupees in
// its corners; Items: item-shaped slots on the left, the chosen item large on the right with its name, count and a
// description; Equipment: Link in an oval in the middle, swords / shields / tunics on the right, the D-pad's items
// and boots on the left; Collection: medallions, stones, songs, upgrades and the transformation masks; System:
// options. All art here is drawn in code (panels, slots, trim, fonts: DejaVu); the item icons and Link are the
// game's own, from the player's ROM.
//
// START opens it in place of the game's own pause (KaleidoSetup_Update -> gMergeShipPauseOpen). The world stops
// (the frame-advance gate in Play_Update) and keeps being drawn, blurred, behind the screen.
// Included by ZeEngine.inc after ZeControls.inc (uses its drawing helpers).

extern "C" {
extern s32 (*gMergeShipPauseOpen)(PlayState* play); // z_kaleido_setup.c
extern int gPauseLinkFrameBuffer;                   // game.c: the pause Link's own framebuffer
extern u8 gEquipAgeReqs[][4];                       // z_kaleido_scope_PAL.c
u8 MergeShip_SohFd_PauseForm(void);
s32 MergeShip_SohFd_PauseIsChildSized(void);
s32 MergeShip_FormMayEquip(s32 equipType, s32 equipValue);
s32 MergeShip_FormMayUseEquipItem(s32 item);
s32 MergeShip_MMEquip_EquipSlotIgnoresAge(s32 equipType, s32 equipValue);
u32 OTRGetGameRenderWidth(void);
u32 OTRGetGameRenderHeight(void);
extern s32 gMergeShipPauseLinkClear; // z_player_lib.c: the pause Link on a clear background
typedef struct {
    s16 gid;   // Ocarina of Time get-item draw id, or -1
    s16 mmGid; // Majora's Mask get-item draw id, or -1
    s16 rotX;
    s16 rotY;
    f32 scale;
    f32 lift;
} MergeShipPauseModel;
void MergeShip_DrawPauseModels(PlayState* play, s32* fb, s32 cols, s32 rows, const MergeShipPauseModel* models,
                               s32 count, f32 distance);
}

#ifndef AGE_REQ_NONE
#define AGE_REQ_NONE 9 // (z_kaleido_scope.h: usable at either age)
#endif

namespace ZePause {

using namespace ZeControls; // Rect, TintedTex, Text, Pill, Icon, Digit, fonts, AmmoOf, ShortButtonName

static const f32 kPi = 3.14159265f;

enum Tab { TAB_COLLECTION, TAB_EQUIPMENT, TAB_ITEMS, TAB_MASKS, TAB_SYSTEM, TAB_COUNT };
static const char* const kTabNames[TAB_COUNT] = { "Collection", "Equipment", "Items", "Masks", "System" };

static bool sOpen = false;
static float sFade = 0.0f;
static int sTab = TAB_ITEMS;
static int sCursor[TAB_COUNT] = { 0, 0, 0, 0, 0 };
static int sStickHeld = 0;
static s16 sSpin = 0;      // the model turned with the C buttons
static int sQuitArmed = 0; // System > Quit: frames left to press A again
static int sNoteTimer = 0; // a line of feedback under the description
static std::string sNote;
static int sFrames = 0;
static bool sSkipInput = false; // the frame START opened it (that press is still in the input)

// ---------------------------------------------------------------------------------------------------------------
// Layout: a 16:9 design (426.67 x 240 screen units), centred; narrower screens shrink it

struct Lay {
    f32 ox, oy, s;
    f32 X(f32 v) const {
        return ox + v * s;
    }
    f32 Y(f32 v) const {
        return oy + v * s;
    }
    f32 S(f32 v) const {
        return v * s;
    }
};

static Lay MakeLay(bool page) {
    const f32 left = OTRGetDimensionFromLeftEdge(0.0f), right = OTRGetDimensionFromRightEdge(SCREEN_WIDTH);
    const f32 w = right - left;
    const f32 s = std::min(w / 426.67f, 1.0f);
    return { left + (w - 426.67f * s) / 2, page ? (SCREEN_HEIGHT - 240.0f * s) * 0.5f : 0.0f, s };
}

// ---------------------------------------------------------------------------------------------------------------
// Own art: slot shapes (signed distance fields baked to I8 masks), walnut grain, trim

enum Shape { SH_SQUARE, SH_TALL, SH_HEX, SH_OCT, SH_CHEVRON, SH_TRAP, SH_SHIELD, SH_BOTTLE, SH_DIAMOND, SH_CIRCLE, SH_ARCH, SH_COUNT };
static const int kShapeTex = 64;    // texture size
static const f32 kShapeR = 23.0f;   // shape radius in texels (room for the glow around it)
alignas(8) static u8 sShapeFill[SH_COUNT][kShapeTex * kShapeTex];
alignas(8) static u8 sShapeLine[SH_COUNT][kShapeTex * kShapeTex];
alignas(8) static u8 sShapeGlow[SH_COUNT][kShapeTex * kShapeTex];
alignas(8) static u8 sWood[64 * 64];
alignas(8) static u8 sSoft[64 * 64]; // a soft round light

struct V2 {
    f32 x, y;
};

static f32 SdPolygon(V2 p, const V2* v, int n) {
    f32 d = (p.x - v[0].x) * (p.x - v[0].x) + (p.y - v[0].y) * (p.y - v[0].y);
    f32 sign = 1.0f;
    for (int i = 0, j = n - 1; i < n; j = i, i++) {
        const V2 e = { v[j].x - v[i].x, v[j].y - v[i].y };
        const V2 w = { p.x - v[i].x, p.y - v[i].y };
        const f32 t = std::clamp((w.x * e.x + w.y * e.y) / (e.x * e.x + e.y * e.y), 0.0f, 1.0f);
        const V2 b = { w.x - e.x * t, w.y - e.y * t };
        d = std::min(d, b.x * b.x + b.y * b.y);
        const bool c1 = p.y >= v[i].y, c2 = p.y < v[j].y, c3 = e.x * w.y > e.y * w.x;
        if ((c1 && c2 && c3) || (!c1 && !c2 && !c3)) {
            sign = -sign;
        }
    }
    return sign * sqrtf(d);
}

static f32 SdBox(V2 p, f32 hx, f32 hy, f32 r) {
    const f32 qx = fabsf(p.x) - (hx - r), qy = fabsf(p.y) - (hy - r);
    const f32 ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    return sqrtf(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

// distance in shape units (the shape spans about -1..1)
static f32 ShapeDistance(int shape, V2 p) {
    switch (shape) {
        case SH_TALL:
            return SdBox(p, 0.55f, 0.97f, 0.1f);
        case SH_HEX: {
            V2 v[6];
            for (int i = 0; i < 6; i++) {
                const f32 a = (90.0f + 60.0f * i) * kPi / 180.0f;
                v[i] = { cosf(a) * 0.98f, sinf(a) * 0.98f };
            }
            return SdPolygon(p, v, 6);
        }
        case SH_OCT: {
            V2 v[8];
            for (int i = 0; i < 8; i++) {
                const f32 a = (22.5f + 45.0f * i) * kPi / 180.0f;
                v[i] = { cosf(a) * 0.98f, sinf(a) * 0.98f };
            }
            return SdPolygon(p, v, 8);
        }
        case SH_CHEVRON: {
            const V2 v[6] = { { -0.85f, -0.9f }, { 0.15f, -0.9f }, { 0.92f, 0.0f },
                              { 0.15f, 0.9f },   { -0.85f, 0.9f }, { -0.1f, 0.0f } };
            return SdPolygon(p, v, 6);
        }
        case SH_TRAP: {
            const V2 v[4] = { { -0.62f, -0.9f }, { 0.62f, -0.9f }, { 0.92f, 0.9f }, { -0.92f, 0.9f } };
            return SdPolygon(p, v, 4);
        }
        case SH_SHIELD: {
            const V2 v[5] = { { -0.8f, -0.9f }, { 0.8f, -0.9f }, { 0.8f, 0.15f }, { 0.0f, 0.97f }, { -0.8f, 0.15f } };
            return SdPolygon(p, v, 5);
        }
        case SH_BOTTLE: {
            const f32 body = sqrtf(p.x * p.x + (p.y - 0.32f) * (p.y - 0.32f)) - 0.64f;
            const f32 neck = SdBox({ p.x, p.y + 0.45f }, 0.27f, 0.5f, 0.05f);
            const f32 lip = SdBox({ p.x, p.y + 0.86f }, 0.38f, 0.1f, 0.05f);
            return std::min(body, std::min(neck, lip));
        }
        case SH_DIAMOND: {
            const V2 v[4] = { { 0.0f, -0.98f }, { 0.98f, 0.0f }, { 0.0f, 0.98f }, { -0.98f, 0.0f } };
            return SdPolygon(p, v, 4);
        }
        case SH_CIRCLE:
            return sqrtf(p.x * p.x + p.y * p.y) - 0.95f;
        case SH_ARCH: {
            const f32 box = SdBox({ p.x, p.y - 0.4f }, 0.78f, 0.55f, 0.06f);
            const f32 top = sqrtf(p.x * p.x + (p.y + 0.15f) * (p.y + 0.15f)) - 0.78f;
            return std::min(box, top);
        }
        case SH_SQUARE:
        default:
            return SdBox(p, 0.9f, 0.9f, 0.16f);
    }
}

static void BakeArt() {
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    for (int s = 0; s < SH_COUNT; s++) {
        for (int y = 0; y < kShapeTex; y++) {
            for (int x = 0; x < kShapeTex; x++) {
                const V2 p = { (x + 0.5f - kShapeTex / 2) / kShapeR, (y + 0.5f - kShapeTex / 2) / kShapeR };
                const f32 d = ShapeDistance(s, p) * kShapeR; // texels
                const int i = y * kShapeTex + x;
                sShapeFill[s][i] = (u8)(std::clamp(0.5f - d, 0.0f, 1.0f) * 255);
                sShapeLine[s][i] = (u8)(std::clamp(1.0f - fabsf(d + 1.0f), 0.0f, 1.0f) * 255);
                const f32 gl = d > -1.0f ? std::clamp(1.0f - d / 8.0f, 0.0f, 1.0f) : 0.0f;
                sShapeGlow[s][i] = (u8)(gl * gl * 255);
            }
        }
    }
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            const f32 dx = (x + 0.5f - 32) / 32.0f, dy = (y + 0.5f - 32) / 32.0f;
            const f32 v = std::clamp(1.0f - sqrtf(dx * dx + dy * dy), 0.0f, 1.0f);
            sSoft[y * 64 + x] = (u8)(v * v * 255);
        }
    }
    // walnut grain, tiling in 64 (every term repeats over 64 texels)
    const f32 tau = 2.0f * kPi;
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            const f32 u = x / 64.0f, v = y / 64.0f;
            const f32 warp = 0.06f * sinf(tau * (2 * v + u)) + 0.03f * sinf(tau * (5 * v - u * 2));
            const f32 grain = 0.5f + 0.5f * sinf(tau * (7 * u + warp * 6));
            const f32 fine = 0.5f + 0.5f * sinf(tau * (23 * u + 3 * v + warp * 9));
            const f32 val = 0.72f + 0.18f * grain + 0.07f * fine;
            sWood[y * 64 + x] = (u8)(std::clamp(val, 0.0f, 1.0f) * 255);
        }
    }
}

// a shape mask, centred, `size` across (the shape itself, not its texture)
static void ShapeTex(GraphicsContext* g, const u8* tex, f32 cx, f32 cy, f32 size, u8 r, u8 gg, u8 b, u8 a) {
    const f32 full = size * kShapeTex / (2.0f * kShapeR);
    const s32 d = (s32)(kShapeTex / full * 1024.0f);
    TintedTex(g, tex, kShapeTex, kShapeTex, cx - full / 2, cy - full / 2, cx + full / 2, cy + full / 2, 0, 0, d, d, r,
              gg, b, a);
}

// a solid fill placed to a quarter of a unit (Rect fills whole units)
static void Fill(GraphicsContext* g, f32 x0, f32 y0, f32 x1, f32 y1, u8 r, u8 gg, u8 b, u8 a) {
    BakeDisc();
    TintedTex(g, sDiscTex, 32, 32, x0, y0, x1, y1, 16 << 5, 16 << 5, 0, 0, r, gg, b, a);
}

// The palette (own): warm near-black panels, warm off-white text, one muted gold accent
static const u8 kText[3] = { 244, 237, 224 };
static const u8 kText2[3] = { 172, 160, 141 };
static const u8 kAccent[3] = { 222, 190, 130 };

// a hairline that fades out toward both ends
static void Hairline(GraphicsContext* g, f32 x0, f32 x1, f32 y, f32 thick, const u8* c, u8 a) {
    const int n = 24;
    const f32 w = (x1 - x0) / n;
    for (int i = 0; i < n; i++) {
        const f32 t = (i + 0.5f) / n;
        const f32 k = std::min(1.0f, std::min(t, 1.0f - t) * 4.0f);
        Fill(g, x0 + i * w, y - thick / 2, x0 + (i + 1) * w, y + thick / 2, c[0], c[1], c[2], (u8)(a * k));
    }
}

static void VHairline(GraphicsContext* g, f32 x, f32 y0, f32 y1, f32 thick, const u8* c, u8 a) {
    const int n = 24;
    const f32 h = (y1 - y0) / n;
    for (int i = 0; i < n; i++) {
        const f32 t = (i + 0.5f) / n;
        const f32 k = std::min(1.0f, std::min(t, 1.0f - t) * 4.0f);
        Fill(g, x - thick / 2, y0 + i * h, x + thick / 2, y0 + (i + 1) * h, c[0], c[1], c[2], (u8)(a * k));
    }
}

// a soft round light (or shade), stretched to rx x ry
static void Soft(GraphicsContext* g, f32 cx, f32 cy, f32 rx, f32 ry, u8 r, u8 gg, u8 b, u8 a) {
    const s32 ds = (s32)(64.0f / (2 * rx) * 1024.0f), dt = (s32)(64.0f / (2 * ry) * 1024.0f);
    TintedTex(g, sSoft, 64, 64, cx - rx, cy - ry, cx + rx, cy + ry, 0, 0, ds, dt, r, gg, b, a);
}

// under a name: a fading gold hairline with a small diamond in the middle
static void Divider(GraphicsContext* g, const Lay& L, f32 cx, f32 y, f32 half, u8 a) {
    Hairline(g, L.X(cx - half), L.X(cx + half), L.Y(y), std::max(L.S(0.5f), 0.5f), kAccent, (u8)(a * 0.6f));
    ShapeTex(g, sShapeFill[SH_DIAMOND], L.X(cx), L.Y(y), L.S(3.0f), kAccent[0], kAccent[1], kAccent[2], (u8)(a * 0.9f));
}

// an icon of any size and format from the game's tables
static void IconAny(GraphicsContext* g, const void* tex, int w, int h, bool ia8, f32 cx, f32 cy, f32 height, u8 r,
                    u8 gg, u8 b, u8 a) {
    if (tex == nullptr) {
        return;
    }
    const f32 width = height * w / h;
    Gfx* gfx = g->overlay.p;
    gDPPipeSync(gfx++);
    gDPSetTextureFilter(gfx++, G_TF_BILERP);
    if (ia8) {
        gDPSetCombineMode(gfx++, G_CC_MODULATEIA_PRIM, G_CC_MODULATEIA_PRIM);
        gDPSetPrimColor(gfx++, 0, 0, r, gg, b, a);
        gDPLoadTextureBlock(gfx++, (void*)tex, G_IM_FMT_IA, G_IM_SIZ_8b, w, h, 0, G_TX_NOMIRROR | G_TX_CLAMP,
                            G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD, G_TX_NOLOD);
    } else {
        gDPSetCombineMode(gfx++, G_CC_MODULATERGBA_PRIM, G_CC_MODULATERGBA_PRIM);
        gDPSetPrimColor(gfx++, 0, 0, r, gg, b, a);
        gDPLoadTextureBlock(gfx++, (void*)tex, G_IM_FMT_RGBA, G_IM_SIZ_32b, w, h, 0, G_TX_NOMIRROR | G_TX_CLAMP,
                            G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD, G_TX_NOLOD);
    }
    const s32 ds = (s32)(w / width * 1024.0f), dt = (s32)(h / height * 1024.0f);
    gSPWideTextureRectangle(gfx++, (s32)((cx - width / 2) * 4), (s32)((cy - height / 2) * 4),
                            (s32)((cx + width / 2) * 4), (s32)((cy + height / 2) * 4), G_TX_RENDERTILE, 0, 0, ds, dt);
    g->overlay.p = gfx;
}

// an item's icon: 32x32 items, 24x24 quest items, the song note
static void ItemIcon(GraphicsContext* g, u8 item, f32 cx, f32 cy, f32 size, u8 a, bool dim = false) {
    if (item == ITEM_NONE || item >= ARRAY_COUNT(gItemIcons)) {
        return;
    }
    const u8 c = (u8)(dim ? 70 : 255);
    if (item >= ITEM_SONG_MINUET && item <= ITEM_SONG_STORMS) {
        IconAny(g, gItemIcons[item], 16, 24, true, cx, cy, size, c, c, c, a);
    } else if (item >= ITEM_MEDALLION_FOREST && item <= ITEM_MAGIC_LARGE) {
        IconAny(g, gItemIcons[item], 24, 24, false, cx, cy, size * 0.85f, c, c, c, a);
    } else {
        IconAny(g, gItemIcons[item], 32, 32, false, cx, cy, size, c, c, c, a);
    }
}

// the name of what an N64 button is mapped to (controller first when one is connected), shortened
static std::string ButtonName(u16 n64Button, const char* fallback) {
    static std::map<u16, std::pair<int, std::string>> sCache;
    auto& entry = sCache[n64Button];
    if (entry.first-- > 0 && !entry.second.empty()) {
        return entry.second;
    }
    entry.first = 60;
    entry.second = fallback;
    auto deck = Ship::Context::GetRawInstance()->GetControlDeck();
    auto pad = deck != nullptr ? deck->GetControllerByPort(0) : nullptr;
    auto button = pad != nullptr ? pad->GetButton(n64Button) : nullptr;
    if (button == nullptr) {
        return entry.second;
    }
    const bool gamepad = !deck->GetConnectedPhysicalDeviceManager()->GetConnectedSDLGamepadsForPort(0).empty();
    std::string chosen, any;
    for (const auto& [id, mapping] : button->GetAllButtonMappings()) {
        const std::string name = ShortButtonName(mapping->GetPhysicalInputName());
        if (name.empty()) {
            continue;
        }
        if ((mapping->GetPhysicalDeviceType() == Ship::PhysicalDeviceType::SDLGamepad) == gamepad && chosen.empty()) {
            chosen = name;
        }
        if (any.empty()) {
            any = name;
        }
    }
    if (!chosen.empty() || !any.empty()) {
        entry.second = !chosen.empty() ? chosen : any;
    }
    return entry.second;
}

// a button glyph: a light rounded badge with the button's name (outline: a light edge around dark, for L / R)
static f32 BadgeWidth(const Lay& L, const std::string& name) {
    return std::max(L.S(9.5f), TextWidth(sFontSans, name, L.S(4.8f * 48.0f / 23.0f)) + L.S(5.0f));
}

static f32 ButtonBadge(GraphicsContext* g, const Lay& L, const std::string& name, f32 x, f32 cy, u8 a,
                       bool outline = false) {
    const f32 size = L.S(4.8f * 48.0f / 23.0f);
    const f32 h = L.S(9.5f);
    const f32 w = BadgeWidth(L, name);
    if (outline) {
        Pill(g, x, cy - h / 2, x + w, cy + h / 2, 232, 224, 210, (u8)(a * 0.7f));
        const f32 e = std::max(L.S(0.8f), 0.75f);
        Pill(g, x + e, cy - h / 2 + e, x + w - e, cy + h / 2 - e, 14, 12, 10, a);
        TextCentred(g, sFontSans, name, x + w / 2, cy, size, 236, 228, 214, a);
    } else {
        Pill(g, x, cy - h / 2, x + w, cy + h / 2, 236, 230, 220, (u8)(a * 0.95f));
        TextCentred(g, sFontSans, name, x + w / 2, cy, size, 22, 18, 15, a);
    }
    return w;
}

// ---------------------------------------------------------------------------------------------------------------
// Words (own text)

static const char* ItemName(u8 item) {
    switch (item) {
        case ITEM_STICK: return "Deku Stick";
        case ITEM_NUT: return "Deku Nut";
        case ITEM_BOMB: return "Bomb";
        case ITEM_BOW: return "Fairy Bow";
        case ITEM_ARROW_FIRE: return "Fire Arrow";
        case ITEM_DINS_FIRE: return "Din's Fire";
        case ITEM_SLINGSHOT: return "Fairy Slingshot";
        case ITEM_OCARINA_FAIRY: return "Fairy Ocarina";
        case ITEM_OCARINA_TIME: return "Ocarina of Time";
        case ITEM_BOMBCHU: return "Bombchu";
        case ITEM_HOOKSHOT: return "Hookshot";
        case ITEM_LONGSHOT: return "Longshot";
        case ITEM_ARROW_ICE: return "Ice Arrow";
        case ITEM_FARORES_WIND: return "Farore's Wind";
        case ITEM_BOOMERANG: return "Boomerang";
        case ITEM_LENS: return "Lens of Truth";
        case ITEM_BEAN: return "Magic Bean";
        case ITEM_HAMMER: return "Megaton Hammer";
        case ITEM_ARROW_LIGHT: return "Light Arrow";
        case ITEM_NAYRUS_LOVE: return "Nayru's Love";
        case ITEM_BOTTLE: return "Empty Bottle";
        case ITEM_POTION_RED: return "Red Potion";
        case ITEM_POTION_GREEN: return "Green Potion";
        case ITEM_POTION_BLUE: return "Blue Potion";
        case ITEM_FAIRY: return "Bottled Fairy";
        case ITEM_FISH: return "Fish";
        case ITEM_MILK_BOTTLE: return "Lon Lon Milk";
        case ITEM_MILK_HALF: return "Lon Lon Milk (Half)";
        case ITEM_LETTER_RUTO: return "Letter in a Bottle";
        case ITEM_BLUE_FIRE: return "Blue Fire";
        case ITEM_BUG: return "Bug";
        case ITEM_BIG_POE: return "Big Poe";
        case ITEM_POE: return "Poe";
        case ITEM_WEIRD_EGG: return "Weird Egg";
        case ITEM_CHICKEN: return "Cucco";
        case ITEM_LETTER_ZELDA: return "Zelda's Letter";
        case ITEM_MASK_KEATON: return "Keaton Mask";
        case ITEM_MASK_SKULL: return "Skull Mask";
        case ITEM_MASK_SPOOKY: return "Spooky Mask";
        case ITEM_MASK_BUNNY: return "Bunny Hood";
        case ITEM_MASK_GORON: return "Goron Mask";
        case ITEM_MASK_ZORA: return "Zora Mask";
        case ITEM_MASK_GERUDO: return "Gerudo Mask";
        case ITEM_MASK_TRUTH: return "Mask of Truth";
        case ITEM_SOLD_OUT: return "Sold Out";
        case ITEM_POCKET_EGG: return "Pocket Egg";
        case ITEM_POCKET_CUCCO: return "Pocket Cucco";
        case ITEM_COJIRO: return "Cojiro";
        case ITEM_ODD_MUSHROOM: return "Odd Mushroom";
        case ITEM_ODD_POTION: return "Odd Potion";
        case ITEM_SAW: return "Poacher's Saw";
        case ITEM_SWORD_BROKEN: return "Broken Goron's Sword";
        case ITEM_PRESCRIPTION: return "Prescription";
        case ITEM_FROG: return "Eyeball Frog";
        case ITEM_EYEDROPS: return "World's Finest Eye Drops";
        case ITEM_CLAIM_CHECK: return "Claim Check";
        case ITEM_BOW_ARROW_FIRE: return "Fire Arrow";
        case ITEM_BOW_ARROW_ICE: return "Ice Arrow";
        case ITEM_BOW_ARROW_LIGHT: return "Light Arrow";
        case ITEM_SWORD_KOKIRI: return "Kokiri Sword";
        case ITEM_SWORD_MASTER: return "Master Sword";
        case ITEM_SWORD_BGS: return "Biggoron's Sword";
        case ITEM_SWORD_KNIFE: return "Giant's Knife";
        case ITEM_SHIELD_DEKU: return "Deku Shield";
        case ITEM_SHIELD_HYLIAN: return "Hylian Shield";
        case ITEM_SHIELD_MIRROR: return "Mirror Shield";
        case ITEM_TUNIC_KOKIRI: return "Kokiri Tunic";
        case ITEM_TUNIC_GORON: return "Goron Tunic";
        case ITEM_TUNIC_ZORA: return "Zora Tunic";
        case ITEM_BOOTS_KOKIRI: return "Kokiri Boots";
        case ITEM_BOOTS_IRON: return "Iron Boots";
        case ITEM_BOOTS_HOVER: return "Hover Boots";
        case ITEM_BULLET_BAG_30: return "Bullet Seed Bag";
        case ITEM_BULLET_BAG_40: return "Bigger Seed Bag";
        case ITEM_BULLET_BAG_50: return "Biggest Seed Bag";
        case ITEM_QUIVER_30: return "Quiver";
        case ITEM_QUIVER_40: return "Big Quiver";
        case ITEM_QUIVER_50: return "Biggest Quiver";
        case ITEM_BOMB_BAG_20: return "Bomb Bag";
        case ITEM_BOMB_BAG_30: return "Big Bomb Bag";
        case ITEM_BOMB_BAG_40: return "Biggest Bomb Bag";
        case ITEM_BRACELET: return "Goron's Bracelet";
        case ITEM_GAUNTLETS_SILVER: return "Silver Gauntlets";
        case ITEM_GAUNTLETS_GOLD: return "Golden Gauntlets";
        case ITEM_SCALE_SILVER: return "Silver Scale";
        case ITEM_SCALE_GOLDEN: return "Golden Scale";
        case ITEM_WALLET_ADULT: return "Adult's Wallet";
        case ITEM_WALLET_GIANT: return "Giant's Wallet";
        case ITEM_SONG_MINUET: return "Minuet of Forest";
        case ITEM_SONG_BOLERO: return "Bolero of Fire";
        case ITEM_SONG_SERENADE: return "Serenade of Water";
        case ITEM_SONG_REQUIEM: return "Requiem of Spirit";
        case ITEM_SONG_NOCTURNE: return "Nocturne of Shadow";
        case ITEM_SONG_PRELUDE: return "Prelude of Light";
        case ITEM_SONG_LULLABY: return "Zelda's Lullaby";
        case ITEM_SONG_EPONA: return "Epona's Song";
        case ITEM_SONG_SARIA: return "Saria's Song";
        case ITEM_SONG_SUN: return "Sun's Song";
        case ITEM_SONG_TIME: return "Song of Time";
        case ITEM_SONG_STORMS: return "Song of Storms";
        case ITEM_MEDALLION_FOREST: return "Forest Medallion";
        case ITEM_MEDALLION_FIRE: return "Fire Medallion";
        case ITEM_MEDALLION_WATER: return "Water Medallion";
        case ITEM_MEDALLION_SPIRIT: return "Spirit Medallion";
        case ITEM_MEDALLION_SHADOW: return "Shadow Medallion";
        case ITEM_MEDALLION_LIGHT: return "Light Medallion";
        case ITEM_KOKIRI_EMERALD: return "Kokiri's Emerald";
        case ITEM_GORON_RUBY: return "Goron's Ruby";
        case ITEM_ZORA_SAPPHIRE: return "Zora's Sapphire";
        case ITEM_STONE_OF_AGONY: return "Stone of Agony";
        case ITEM_GERUDO_CARD: return "Gerudo's Card";
        case ITEM_SKULL_TOKEN: return "Gold Skulltula Tokens";
        case ITEM_HEART_PIECE_2: return "Pieces of Heart";
        case ITEM_MM_MASK_DEKU: return "Deku Mask";
        case ITEM_MM_MASK_TRUTH: return "Mask of Truth (MM)";
        case ITEM_MM_MASK_KAFEIS_MASK: return "Kafei's Mask (MM)";
        case ITEM_MM_MASK_ALL_NIGHT: return "All-Night Mask (MM)";
        case ITEM_MM_MASK_BUNNY: return "Bunny Hood (MM)";
        case ITEM_MM_MASK_KEATON: return "Keaton Mask (MM)";
        case ITEM_MM_MASK_GARO: return "Garo's Mask (MM)";
        case ITEM_MM_MASK_ROMANI: return "Romani's Mask (MM)";
        case ITEM_MM_MASK_CIRCUS_LEADER: return "Circus Leader's Mask (MM)";
        case ITEM_MM_MASK_POSTMAN: return "Postman's Hat (MM)";
        case ITEM_MM_MASK_COUPLE: return "Couple's Mask (MM)";
        case ITEM_MM_MASK_GREAT_FAIRY: return "Great Fairy's Mask (MM)";
        case ITEM_MM_MASK_GIBDO: return "Gibdo Mask (MM)";
        case ITEM_MM_MASK_DON_GERO: return "Don Gero's Mask (MM)";
        case ITEM_MM_MASK_KAMARO: return "Kamaro's Mask (MM)";
        case ITEM_MM_MASK_CAPTAIN: return "Captain's Hat (MM)";
        case ITEM_MM_MASK_STONE: return "Stone Mask (MM)";
        case ITEM_MM_MASK_BREMEN: return "Bremen Mask (MM)";
        case ITEM_MM_MASK_BLAST: return "Blast Mask (MM)";
        case ITEM_MM_MASK_SCENTS: return "Mask of Scents (MM)";
        case ITEM_MM_MASK_GIANT: return "Giant's Mask (MM)";
        case ITEM_MM_MASK_GORON: return "Goron Mask (MM)";
        case ITEM_MM_MASK_ZORA: return "Zora Mask (MM)";
        case ITEM_MM_MASK_FIERCE_DEITY: return "Fierce Deity's Mask";
        case ITEM_MM_MASK_ADULT: return MergeShip_AdultMask_IsChildMask() ? "Child Mask" : "Adult Mask";
        default: return "";
    }
}

static const char* ItemText(u8 item) {
    switch (item) {
        case ITEM_STICK: return "A sturdy branch from the forest. Swing it, or carry a flame from one torch to the next. It snaps after a few good hits.";
        case ITEM_NUT: return "Throw it down and it bursts in a blinding flash, leaving nearby enemies dazed for a moment.";
        case ITEM_BOMB: return "Light the fuse and stand clear. It blasts open cracked walls and boulders, and anything caught nearby.";
        case ITEM_BOW: return "A finely strung bow. Draw, aim and loose to hit switches and enemies from far away.";
        case ITEM_ARROW_FIRE: case ITEM_BOW_ARROW_FIRE: return "Arrows wrapped in flame. They light torches from afar and melt red ice. Each one costs magic.";
        case ITEM_DINS_FIRE: return "A ring of fire bursts out around you and scorches everything close by. Costs magic.";
        case ITEM_SLINGSHOT: return "A forked slingshot that fires Deku Seeds at things just out of reach.";
        case ITEM_OCARINA_FAIRY: return "A simple wooden ocarina, given by a friend. Its songs can do more than you'd think. (D-pad Left)";
        case ITEM_OCARINA_TIME: return "A royal ocarina with a deep blue glow. Its songs reach across time itself. (D-pad Left)";
        case ITEM_BOMBCHU: return "A bomb on wheels. It races along floors and up walls before it blows.";
        case ITEM_HOOKSHOT: return "A spring-loaded chain with a hook on the end. Latch onto wood or targets and it pulls you across.";
        case ITEM_LONGSHOT: return "A hookshot with twice the reach. Gaps that once looked hopeless are now one shot away.";
        case ITEM_ARROW_ICE: case ITEM_BOW_ARROW_ICE: return "Arrows charged with deep cold. Whatever they strike freezes solid. Each one costs magic.";
        case ITEM_FARORES_WIND: return "Marks a spot with a soft green light. Cast it again to return there in an instant. Costs magic.";
        case ITEM_BOOMERANG: return "Throw it and it comes right back. It stuns enemies and fetches items from a distance.";
        case ITEM_LENS: return "Look through it to see what is hidden: false walls, secret paths and worse. Costs magic while in use. (D-pad Up)";
        case ITEM_BEAN: return "A magic bean. Plant it in soft soil and see what grows.";
        case ITEM_HAMMER: return "A massive hammer. One swing breaks rusted switches, drives stakes down and cracks stone.";
        case ITEM_ARROW_LIGHT: case ITEM_BOW_ARROW_LIGHT: return "Arrows of pure light that cut through darkness and evil alike. Each one costs magic.";
        case ITEM_NAYRUS_LOVE: return "A crystal barrier forms around you and turns all harm aside for a while. Costs magic.";
        case ITEM_BOTTLE: return "An empty glass bottle. Carry potions, fairies, bugs, fish and more in it.";
        case ITEM_POTION_RED: return "A red potion. Drink it to recover a good deal of health.";
        case ITEM_POTION_GREEN: return "A green potion. Drink it to refill your magic.";
        case ITEM_POTION_BLUE: return "A blue potion. It restores your health and magic completely.";
        case ITEM_FAIRY: return "A fairy in a bottle. If you fall, she brings you back. You can also let her out any time.";
        case ITEM_FISH: return "A fish swimming in a bottle. Someone might be hungry for it.";
        case ITEM_MILK_BOTTLE: case ITEM_MILK_HALF: return "Fresh milk from the ranch. Drink it to restore a few hearts.";
        case ITEM_LETTER_RUTO: return "A letter rolled up in a bottle. Who could it be meant for?";
        case ITEM_BLUE_FIRE: return "A cold blue flame that never goes out. It melts ice that nothing else can.";
        case ITEM_BUG: return "A few bugs in a bottle. Let them go over soft soil.";
        case ITEM_BIG_POE: case ITEM_POE: return "A ghost caught in a bottle. Some people pay well for these.";
        case ITEM_SWORD_KOKIRI: return "A short blade forged in the forest. Light and quick in a young hand.";
        case ITEM_SWORD_MASTER: return "The blade of evil's bane. It answers only to the hero meant to wield it.";
        case ITEM_SWORD_BGS: return "A towering blade swung with both hands. Mighty, but it leaves no room for a shield.";
        case ITEM_SWORD_KNIFE: return "A giant's blade snapped in two. It still hits hard, but it will not last.";
        case ITEM_SHIELD_DEKU: return "A wooden shield. It blocks most attacks, but it burns.";
        case ITEM_SHIELD_HYLIAN: return "A heavy shield carried by the royal guard. Fire does not harm it.";
        case ITEM_SHIELD_MIRROR: return "A polished shield that reflects light and turns magic back on its caster.";
        case ITEM_TUNIC_KOKIRI: return "A light green tunic, the everyday clothes of the forest folk.";
        case ITEM_TUNIC_GORON: return "A heat-proof tunic made by the Gorons. Breathe easy in scorching places.";
        case ITEM_TUNIC_ZORA: return "A tunic made by the Zoras. Breathe freely underwater.";
        case ITEM_BOOTS_KOKIRI: return "Comfortable everyday boots.";
        case ITEM_BOOTS_IRON: return "Heavy iron boots. Sink to the bottom of deep water and stand firm against strong winds.";
        case ITEM_BOOTS_HOVER: return "Boots that let you float over a gap for a moment. Traction is poor.";
        case ITEM_BULLET_BAG_30: case ITEM_BULLET_BAG_40: case ITEM_BULLET_BAG_50: return "Holds the Deku Seeds your slingshot fires.";
        case ITEM_QUIVER_30: case ITEM_QUIVER_40: case ITEM_QUIVER_50: return "Holds the arrows your bow fires.";
        case ITEM_BOMB_BAG_20: case ITEM_BOMB_BAG_30: case ITEM_BOMB_BAG_40: return "A bag made from a Dodongo's stomach. Carries your bombs.";
        case ITEM_BRACELET: return "Lets you pull up Bomb Flowers and lift heavier things.";
        case ITEM_GAUNTLETS_SILVER: return "Gauntlets that give you the strength to lift great boulders.";
        case ITEM_GAUNTLETS_GOLD: return "With these on, even the heaviest pillars of stone can be lifted.";
        case ITEM_SCALE_SILVER: return "A Zora's scale. Dive much deeper underwater.";
        case ITEM_SCALE_GOLDEN: return "A golden Zora's scale. Dive to the deepest places.";
        case ITEM_WALLET_ADULT: case ITEM_WALLET_GIANT: return "Holds your rupees.";
        case ITEM_MEDALLION_FOREST: case ITEM_MEDALLION_FIRE: case ITEM_MEDALLION_WATER:
        case ITEM_MEDALLION_SPIRIT: case ITEM_MEDALLION_SHADOW: case ITEM_MEDALLION_LIGHT:
            return "A medallion holding the power of one of the Sages.";
        case ITEM_KOKIRI_EMERALD: case ITEM_GORON_RUBY: case ITEM_ZORA_SAPPHIRE:
            return "One of the three Spiritual Stones.";
        case ITEM_STONE_OF_AGONY: return "It trembles when something is hidden close by.";
        case ITEM_GERUDO_CARD: return "Proof of membership. The Gerudo let you pass freely.";
        case ITEM_MM_MASK_DEKU: return "Put it on to take the form of a Deku Scrub. Spin, hop across water and fly from Deku Flowers.";
        case ITEM_MM_MASK_GORON: return "Put it on to take the form of a Goron. Roll at speed and pound the ground.";
        case ITEM_MM_MASK_ZORA: return "Put it on to take the form of a Zora. Swim swiftly and throw your fins.";
        case ITEM_MM_MASK_FIERCE_DEITY: return "A mask holding a fearsome power. Its wearer swings a great double helix blade.";
        case ITEM_MM_MASK_ADULT:
            return MergeShip_AdultMask_IsChildMask() ? "A mask with a boy's face. Wearing it, Link becomes a child again."
                                                     : "A mask with a grown hero's face. Wearing it, Link grows up on the spot.";
        case ITEM_MM_MASK_TRUTH: return "See into the hearts of animals, and hear what the Gossip Stones keep to themselves.";
        case ITEM_MM_MASK_KAFEIS_MASK: return "A mask made in one man's likeness. Wear it to ask around town after him.";
        case ITEM_MM_MASK_ALL_NIGHT: return "Keeps you wide awake through even the longest of tales.";
        case ITEM_MM_MASK_BUNNY: return "Long ears and a spring in your step. You run much faster while wearing it.";
        case ITEM_MM_MASK_KEATON: return "A fox-faced mask. Wear it where the grass rustles and someone may come out to play.";
        case ITEM_MM_MASK_GARO: return "The mask of a shadowy clan. Some will take you for one of their own.";
        case ITEM_MM_MASK_ROMANI: return "Proof of membership. It gets you into places that serve milk to members only.";
        case ITEM_MM_MASK_CIRCUS_LEADER: return "A face brimming with tears. It moves those who see it.";
        case ITEM_MM_MASK_POSTMAN: return "A postman's cap. Look into mailboxes, and walk where only the post may go.";
        case ITEM_MM_MASK_COUPLE: return "A mask that celebrates two people brought back together.";
        case ITEM_MM_MASK_GREAT_FAIRY: return "Draws stray fairies to you. Its hair shimmers when one is close.";
        case ITEM_MM_MASK_GIBDO: return "A bandaged face. The restless dead will talk to you as one of their own.";
        case ITEM_MM_MASK_DON_GERO: return "A frog's face. Frogs will take you for their conductor.";
        case ITEM_MM_MASK_KAMARO: return "Dance like a legend. The moves have a way of catching on.";
        case ITEM_MM_MASK_CAPTAIN: return "A captain's helmet. Skeleton soldiers take you for their commander.";
        case ITEM_MM_MASK_STONE: return "Become so plain and still that hardly anyone notices you.";
        case ITEM_MM_MASK_BREMEN: return "March to its beat and small animals fall in step behind you.";
        case ITEM_MM_MASK_BLAST: return "Set it off on your own face. It stings, unless you raise your shield.";
        case ITEM_MM_MASK_SCENTS: return "A snout that sniffs out what lies underground. You run a little faster too.";
        case ITEM_MM_MASK_GIANT: return "Grow to a giant's size where there is room for it. Drains magic while worn.";
        default:
            if (item >= ITEM_SONG_MINUET && item <= ITEM_SONG_STORMS) {
                return "A melody you have learned. Play it on your ocarina.";
            }
            if ((item >= ITEM_WEIRD_EGG && item <= ITEM_SOLD_OUT) || (item >= ITEM_POCKET_EGG && item <= ITEM_CLAIM_CHECK)) {
                return "Something to trade. Somebody out there may be looking for it.";
            }
            return "";
    }
}

static void ShowNote(const std::string& s) {
    sNote = s;
    sNoteTimer = 60;
}

// ---------------------------------------------------------------------------------------------------------------
// Slots: what each page shows, where

struct Slot {
    f32 x, y, size; // design units
    u8 shape;
    u8 item;        // shown icon (ITEM_NONE: empty)
    int kind, arg;  // what A does
    bool owned, equipped, dim;
};

enum Kind { K_NONE, K_ITEM, K_GEAR, K_BOOTS, K_DPAD, K_MASKSLOT, K_INFO, K_SYSTEM, K_MASK };

static u8 ShapeForItem(u8 item) {
    switch (item) {
        case ITEM_STICK: case ITEM_BOW: case ITEM_HOOKSHOT: case ITEM_LONGSHOT: case ITEM_HAMMER:
            return SH_TALL;
        case ITEM_NUT: case ITEM_BEAN:
            return SH_HEX;
        case ITEM_BOMB: case ITEM_BOMBCHU:
            return SH_OCT;
        case ITEM_ARROW_FIRE: case ITEM_ARROW_ICE: case ITEM_ARROW_LIGHT:
            return SH_CHEVRON;
        case ITEM_DINS_FIRE: case ITEM_FARORES_WIND: case ITEM_NAYRUS_LOVE:
            return SH_DIAMOND;
        case ITEM_SLINGSHOT: case ITEM_BOOMERANG:
            return SH_TRAP;
        case ITEM_OCARINA_FAIRY: case ITEM_OCARINA_TIME: case ITEM_LENS:
            return SH_ARCH;
        default:
            return SH_SQUARE;
    }
}

// The item grid in the game's own order (6 x 4), bottles along the bottom
static void ItemsSlots(std::vector<Slot>& out) {
    static const u8 kShapeBySlot[24] = { // (as painted: tools/pause_art/bake.py ITEM_KINDS)
        SH_ARCH,   SH_CIRCLE, SH_CIRCLE, SH_ARCH, SH_HEX, SH_HEX, // stick nut bomb bow fire din
        SH_SQUARE, SH_ARCH,   SH_CIRCLE, SH_ARCH, SH_HEX, SH_HEX, // sling ocarina chu hook ice farore
        SH_SQUARE, SH_ARCH,   SH_CIRCLE, SH_ARCH, SH_HEX, SH_HEX, // boomerang lens bean hammer light nayru
        SH_ARCH,   SH_ARCH,   SH_ARCH,   SH_ARCH, SH_CIRCLE, SH_SQUARE, // bottles, child trade, adult trade
    };
    for (int slot = 0; slot < 24; slot++) {
        const int col = slot % 6, row = slot / 6;
        Slot s{};
        s.x = 34.0f + col * 38.0f + (col >= 3 ? 6.0f : 0.0f);
        s.y = 72.0f + row * 42.0f + (row == 3 ? 6.0f : 0.0f);
        s.size = 33.0f;
        s.shape = kShapeBySlot[slot];
        s.item = gSaveContext.inventory.items[slot];
        s.owned = s.item != ITEM_NONE;
        s.kind = K_ITEM;
        s.arg = slot;
        s.equipped = s.owned && (gSaveContext.equips.buttonItems[2] == s.item ||
                                 (s.item == ITEM_BOW && gSaveContext.equips.buttonItems[2] >= ITEM_BOW_ARROW_FIRE &&
                                  gSaveContext.equips.buttonItems[2] <= ITEM_BOW_ARROW_LIGHT));
        s.dim = s.owned && !((gItemAgeReqs[s.item] == AGE_REQ_NONE || gItemAgeReqs[s.item] == gSaveContext.linkAge) &&
                             MergeShip_FormMayUseEquipItem(s.item));
        out.push_back(s);
    }
}

static bool GearOwned(int type, int value) {
    if (type == EQUIP_TYPE_SWORD && value == 3) {
        return CHECK_OWNED_EQUIP(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_BIGGORON) ||
               CHECK_OWNED_EQUIP_ALT(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_BROKENGIANTKNIFE);
    }
    return CHECK_OWNED_EQUIP(type, value - 1) != 0;
}

static bool GearAgeOk(int type, int value) {
    return ((gEquipAgeReqs[type][value] == AGE_REQ_NONE || gEquipAgeReqs[type][value] == gSaveContext.linkAge) ||
            MergeShip_MMEquip_EquipSlotIgnoresAge(type, value)) &&
           MergeShip_FormMayEquip(type, value);
}

static u8 GearItem(int type, int value) {
    if (type == EQUIP_TYPE_SWORD && value == 3 && !gSaveContext.bgsFlag &&
        CHECK_OWNED_EQUIP_ALT(EQUIP_TYPE_SWORD, EQUIP_INV_SWORD_BROKENGIANTKNIFE)) {
        return ITEM_SWORD_KNIFE;
    }
    return (u8)(ITEM_SWORD_KOKIRI + type * 3 + value - 1);
}

static int sMaskCycle = 0;
static const u8 kTransformMasks[5] = { ITEM_MM_MASK_DEKU, ITEM_MM_MASK_GORON, ITEM_MM_MASK_ZORA, ITEM_MM_MASK_FIERCE_DEITY,
                                       ITEM_MM_MASK_ADULT };
static const int kTransformMaskIndex[5] = { 3, 1, 2, 0, -1 }; // MergeShip_HasTransformationMask indices (-1: the Adult Mask)
static bool OwnsTransformMask(int i) {
    return kTransformMaskIndex[i] < 0 ? MergeShip_AdultMask_Owned() != 0 : MergeShip_HasTransformationMask(kTransformMaskIndex[i]);
}

static void EquipmentSlots(std::vector<Slot>& out) {
    // right: swords, shields, tunics (3 x 3)
    static const u8 kRowShape[3] = { SH_ARCH, SH_SHIELD, SH_SQUARE };
    for (int type = 0; type < 3; type++) {
        for (int value = 1; value <= 3; value++) {
            Slot s{};
            s.x = 320.0f + (value - 1) * 38.0f;
            s.y = 74.0f + type * 55.0f;
            s.size = 35.0f;
            s.shape = kRowShape[type];
            s.owned = GearOwned(type, value);
            s.item = s.owned ? GearItem(type, value) : ITEM_NONE;
            s.equipped = s.owned && CUR_EQUIP_VALUE(type) == value;
            s.dim = s.owned && !GearAgeOk(type, value);
            s.kind = K_GEAR;
            s.arg = type * 4 + value;
            out.push_back(s);
        }
    }
    // left: the D-pad's items above, the boots below, the mask (D-pad Down) at the bottom
    auto add = [&](f32 x, f32 y, u8 shape, u8 item, int kind, int arg, bool equipped) {
        Slot s{};
        s.x = x;
        s.y = y;
        s.size = 33.0f;
        s.shape = shape;
        s.item = item;
        s.owned = item != ITEM_NONE;
        s.equipped = s.owned && equipped;
        s.kind = kind;
        s.arg = arg;
        out.push_back(s);
    };
    add(50.0f, 96.0f, SH_ARCH, (u8)(INV_CONTENT(ITEM_LENS) == ITEM_LENS ? ITEM_LENS : ITEM_NONE), K_DPAD, 4, false);
    add(96.0f, 96.0f, SH_ARCH, gSaveContext.inventory.items[SLOT_OCARINA], K_DPAD, 6, false);
    add(50.0f, 152.0f, SH_SQUARE, (u8)(GearOwned(EQUIP_TYPE_BOOTS, 2) ? ITEM_BOOTS_IRON : ITEM_NONE), K_BOOTS, 2,
        CUR_EQUIP_VALUE(EQUIP_TYPE_BOOTS) == 2);
    add(96.0f, 152.0f, SH_SQUARE, (u8)(GearOwned(EQUIP_TYPE_BOOTS, 3) ? ITEM_BOOTS_HOVER : ITEM_NONE), K_BOOTS, 3,
        CUR_EQUIP_VALUE(EQUIP_TYPE_BOOTS) == 3);
    const u8 mask = gSaveContext.equips.buttonItems[5];
    add(73.0f, 204.0f, SH_HEX,
        (u8)(((mask >= ITEM_MM_MASK_FIERCE_DEITY && mask <= ITEM_MM_MASK_DEKU) || mask == ITEM_MM_MASK_ADULT) ? mask : ITEM_NONE),
        K_MASKSLOT, 0, false);
}

static void CollectionSlots(std::vector<Slot>& out) {
    auto add = [&](f32 x, f32 y, f32 size, u8 shape, u8 item, bool owned) {
        Slot s{};
        s.x = x;
        s.y = y;
        s.size = size;
        s.shape = shape;
        s.item = item;
        s.owned = owned;
        s.kind = K_INFO;
        s.arg = item;
        out.push_back(s);
    };
    // medallions in a ring, the stones below
    for (int i = 0; i < 6; i++) {
        const f32 a = (-90.0f + 60.0f * i) * kPi / 180.0f;
        add(70.0f + cosf(a) * 32.0f, 98.0f + sinf(a) * 32.0f, 27.0f, SH_CIRCLE, (u8)(ITEM_MEDALLION_FOREST + i),
            CHECK_QUEST_ITEM(QUEST_MEDALLION_FOREST + i) != 0);
    }
    for (int i = 0; i < 3; i++) {
        add(40.0f + i * 30.0f, 158.0f, 27.0f, SH_HEX, (u8)(ITEM_KOKIRI_EMERALD + i),
            CHECK_QUEST_ITEM(QUEST_KOKIRI_EMERALD + i) != 0);
    }
    // songs: two rows of six
    for (int i = 0; i < 12; i++) {
        add(144.0f + (i % 6) * 27.0f, 80.0f + (i / 6) * 42.0f, 26.0f, SH_ARCH, (u8)(ITEM_SONG_MINUET + i),
            CHECK_QUEST_ITEM(QUEST_SONG_MINUET + i) != 0);
    }
    // upgrades and counts (right, 2 x 4)
    const int quiver = CUR_UPG_VALUE(UPG_QUIVER), bullet = CUR_UPG_VALUE(UPG_BULLET_BAG);
    const int bombs = CUR_UPG_VALUE(UPG_BOMB_BAG), strength = CUR_UPG_VALUE(UPG_STRENGTH);
    const int scale = CUR_UPG_VALUE(UPG_SCALE), wallet = CUR_UPG_VALUE(UPG_WALLET);
    const bool child = LINK_IS_CHILD;
    const u8 bag = (u8)(child ? (bullet > 0 ? ITEM_BULLET_BAG_30 + bullet - 1 : ITEM_BULLET_BAG_30)
                              : (quiver > 0 ? ITEM_QUIVER_30 + quiver - 1 : ITEM_QUIVER_30));
    const bool bagOwned = child ? bullet > 0 : quiver > 0;
    add(330.0f, 70.0f, 27.0f, SH_SQUARE, bag, bagOwned);
    add(362.0f, 70.0f, 27.0f, SH_SQUARE, (u8)(bombs > 0 ? ITEM_BOMB_BAG_20 + bombs - 1 : ITEM_BOMB_BAG_20), bombs > 0);
    add(394.0f, 70.0f, 27.0f, SH_SQUARE, (u8)(strength > 0 ? ITEM_BRACELET + strength - 1 : ITEM_BRACELET), strength > 0);
    add(330.0f, 104.0f, 27.0f, SH_SQUARE, (u8)(scale > 0 ? ITEM_SCALE_SILVER + scale - 1 : ITEM_SCALE_SILVER), scale > 0);
    add(362.0f, 104.0f, 27.0f, SH_SQUARE, (u8)(wallet > 0 ? ITEM_WALLET_ADULT + wallet - 1 : ITEM_WALLET_ADULT), wallet > 0);
    add(394.0f, 104.0f, 27.0f, SH_SQUARE, ITEM_STONE_OF_AGONY, CHECK_QUEST_ITEM(QUEST_STONE_OF_AGONY) != 0);
    add(330.0f, 138.0f, 27.0f, SH_SQUARE, ITEM_GERUDO_CARD, CHECK_QUEST_ITEM(QUEST_GERUDO_CARD) != 0);
    add(362.0f, 138.0f, 27.0f, SH_SQUARE, ITEM_SKULL_TOKEN, gSaveContext.inventory.gsTokens > 0);
    add(394.0f, 138.0f, 27.0f, SH_SQUARE, ITEM_HEART_PIECE_2,
        ((gSaveContext.inventory.questItems & 0xF0000000) >> 28) > 0);
}

static const u8 kMMMaskGrid[24] = {
    ITEM_MM_MASK_POSTMAN, ITEM_MM_MASK_ALL_NIGHT,     ITEM_MM_MASK_BLAST,       ITEM_MM_MASK_STONE,  ITEM_MM_MASK_GREAT_FAIRY, ITEM_MM_MASK_DEKU,
    ITEM_MM_MASK_KEATON,  ITEM_MM_MASK_BREMEN,        ITEM_MM_MASK_BUNNY,       ITEM_MM_MASK_DON_GERO, ITEM_MM_MASK_SCENTS,    ITEM_MM_MASK_GORON,
    ITEM_MM_MASK_ROMANI,  ITEM_MM_MASK_CIRCUS_LEADER, ITEM_MM_MASK_KAFEIS_MASK, ITEM_MM_MASK_COUPLE, ITEM_MM_MASK_TRUTH,       ITEM_MM_MASK_ZORA,
    ITEM_MM_MASK_KAMARO,  ITEM_MM_MASK_GIBDO,         ITEM_MM_MASK_GARO,        ITEM_MM_MASK_CAPTAIN, ITEM_MM_MASK_GIANT,      ITEM_MM_MASK_FIERCE_DEITY,
};

static bool IsTransformMask(u8 item) {
    return (item >= ITEM_MM_MASK_FIERCE_DEITY && item <= ITEM_MM_MASK_DEKU) || item == ITEM_MM_MASK_ADULT;
}

static void MasksSlots(std::vector<Slot>& out) {
    // Majora's Mask's grid; its last column (the transformation masks) a rail of five with MergeShip's Adult Mask
    for (int i = 0; i < 25; i++) {
        const int col = i < 24 ? i % 6 : 5, row = i < 24 ? i / 6 : 4;
        const u8 item = i < 24 ? kMMMaskGrid[i] : (u8)ITEM_MM_MASK_ADULT;
        Slot s{};
        s.x = 36.0f + col * 38.0f;
        s.y = col == 5 ? 74.0f + row * 33.0f : 74.0f + row * 44.0f;
        s.size = col == 5 ? 30.0f : 33.0f;
        s.shape = (u8)(col == 5 ? SH_HEX : SH_CIRCLE);
        s.owned = i < 24 ? MergeShip_HasMMMaskItem(item) != 0 : MergeShip_AdultMask_Owned() != 0;
        s.item = s.owned ? item : ITEM_NONE;
        s.kind = K_MASK;
        s.arg = item;
        s.equipped = s.owned && (gSaveContext.equips.buttonItems[2] == item || gSaveContext.equips.buttonItems[5] == item);
        out.push_back(s);
    }
}

static void PageSlots(int tab, std::vector<Slot>& out) {
    out.clear();
    switch (tab) {
        case TAB_ITEMS:
            ItemsSlots(out);
            break;
        case TAB_EQUIPMENT:
            EquipmentSlots(out);
            break;
        case TAB_COLLECTION:
            CollectionSlots(out);
            break;
        case TAB_MASKS:
            MasksSlots(out);
            break;
        default:
            break;
    }
}

// the nearest slot in a direction (or -1)
static int Neighbour(const std::vector<Slot>& slots, int cur, int dx, int dy) {
    int best = -1;
    f32 bestScore = 1e9f;
    for (int i = 0; i < (int)slots.size(); i++) {
        if (i == cur) {
            continue;
        }
        const f32 vx = slots[i].x - slots[cur].x, vy = slots[i].y - slots[cur].y;
        const f32 along = vx * dx + vy * dy;
        if (along <= 4.0f) {
            continue;
        }
        const f32 across = fabsf(vx * dy) + fabsf(vy * dx);
        const f32 score = along + across * 2.2f;
        if (score < bestScore) {
            bestScore = score;
            best = i;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------------------------------------------
// System page

enum SysRow { SYS_RESUME, SYS_RESTART, SYS_HUD, SYS_EYE, SYS_REFRESH, SYS_QUIT, SYS_COUNT };
static const char* const kHudModes[3] = { "Normal", "Pro", "Master" };

static std::string SysLabel(int row) {
    switch (row) {
        case SYS_RESUME: return "Resume";
        case SYS_RESTART: return "Restart Map";
        case SYS_HUD: return "HUD";
        case SYS_EYE: return "Eye Switches & Hookshot";
        case SYS_REFRESH: return "Match Refresh Rate";
        case SYS_QUIT: return sQuitArmed > 0 ? "Press again to quit" : "Quit Game";
        default: return "";
    }
}

static std::string SysValue(int row) {
    switch (row) {
        case SYS_HUD: return kHudModes[std::clamp(CVarGetInteger("gZeldaEngine.HudMode", 0), 0, 2)];
        case SYS_EYE: return CVarGetInteger("gMergeShip.EyeSwitchHookshot", 1) ? "On" : "Off";
        case SYS_REFRESH: return CVarGetInteger(CVAR_SETTING("MatchRefreshRate"), 1) ? "On" : "Off";
        default: return "";
    }
}

static const char* SysText(int row) {
    switch (row) {
        case SYS_RESUME: return "Close this screen and return to the game.";
        case SYS_RESTART: return "Start this map again from its entrance.";
        case SYS_HUD: return "Normal shows everything. Pro shows hearts, magic and items only when they change. Master shows nothing at all.";
        case SYS_EYE: return "Eye switches can be struck with the hookshot as well as arrows and seeds. Takes effect when a room loads.";
        case SYS_REFRESH: return "Run the picture at your monitor's own refresh rate.";
        case SYS_QUIT: return "Close the game.";
        default: return "";
    }
}

static void SysChange(PlayState* play, int row, int dir) {
    (void)play;
    switch (row) {
        case SYS_HUD: {
            const int m = (CVarGetInteger("gZeldaEngine.HudMode", 0) + dir + 3) % 3;
            CVarSetInteger("gZeldaEngine.HudMode", m);
            Sfx_PlaySfxCentered(NA_SE_SY_CURSOR);
            break;
        }
        case SYS_EYE:
            CVarSetInteger("gMergeShip.EyeSwitchHookshot", !CVarGetInteger("gMergeShip.EyeSwitchHookshot", 1));
            Sfx_PlaySfxCentered(NA_SE_SY_CURSOR);
            break;
        case SYS_REFRESH:
            CVarSetInteger(CVAR_SETTING("MatchRefreshRate"), !CVarGetInteger(CVAR_SETTING("MatchRefreshRate"), 1));
            Sfx_PlaySfxCentered(NA_SE_SY_CURSOR);
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Open / close

static void Close(PlayState* play) {
    sOpen = false;
    play->frameAdvCtx.enabled = 0;
    Player_SetEquipmentData(play, GET_PLAYER(play));
    Sfx_PlaySfxCentered(NA_SE_SY_WIN_CLOSE);
}

alignas(16) static u8 sLinkSegment[0x8800 + 0x20000]; // (func_80091738's layout: keep, Link, then the joint tables)
static SkelAnime sLinkSkel;

static s32 Open(PlayState* play) {
    if (play->msgCtx.msgMode != MSGMODE_NONE) {
        return 1; // (no pause while someone is talking; START does nothing)
    }
    sOpen = true;
    sQuitArmed = 0;
    sNoteTimer = 0;
    sSpin = 0;
    sStickHeld = 0;
    sSkipInput = true;
    play->frameAdvCtx.enabled = 1; // the world stops (Play_Update's frame-advance gate)
    func_80091738(play, sLinkSegment, &sLinkSkel); // the Equipment page's Link (the form he is in)
    Sfx_PlaySfxCentered(NA_SE_SY_WIN_OPEN);
    return 1;
}

static void SwitchTab(int dir) {
    sTab = (sTab + dir + TAB_COUNT) % TAB_COUNT;
    sQuitArmed = 0;
    sNoteTimer = 0;
    Sfx_PlaySfxCentered(dir < 0 ? NA_SE_SY_WIN_SCROLL_LEFT : NA_SE_SY_WIN_SCROLL_RIGHT);
}

static void Activate(PlayState* play, const Slot& s) {
    switch (s.kind) {
        case K_ITEM: {
            if (!s.owned) {
                return;
            }
            if (s.dim) {
                Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
                ShowNote(LINK_IS_CHILD ? "You can't use that yet." : "You can't use that now.");
                return;
            }
            u8 item = s.item;
            if (item == ITEM_ARROW_FIRE || item == ITEM_ARROW_ICE || item == ITEM_ARROW_LIGHT) {
                if (INV_CONTENT(ITEM_BOW) != ITEM_BOW) {
                    Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
                    ShowNote("You need a bow to fire these.");
                    return;
                }
                item = (u8)(ITEM_BOW_ARROW_FIRE + (item == ITEM_ARROW_ICE ? 1 : item == ITEM_ARROW_LIGHT ? 2 : 0));
            }
            gSaveContext.equips.buttonItems[2] = item;
            gSaveContext.equips.cButtonSlots[1] = (u8)s.arg;
            Interface_LoadItemIcon1(play, 2);
            Sfx_PlaySfxCentered(NA_SE_SY_DECIDE);
            ShowNote("Set to the item button.");
            break;
        }
        case K_GEAR: {
            const int type = s.arg / 4, value = s.arg % 4;
            if (!s.owned) {
                return;
            }
            if (!GearAgeOk(type, value)) {
                Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
                ShowNote("That doesn't fit you right now.");
                return;
            }
            Inventory_ChangeEquipment((s16)type, (u16)value);
            if (type == EQUIP_TYPE_SWORD) {
                gSaveContext.infTable[29] = 0;
                u8 item = (u8)(ITEM_SWORD_KOKIRI + value - 1);
                if (value == 3) {
                    item = GearItem(type, value) == ITEM_SWORD_KNIFE ? ITEM_SWORD_KNIFE : ITEM_SWORD_BGS;
                    if (gSaveContext.bgsFlag) {
                        gSaveContext.swordHealth = 8;
                    }
                }
                gSaveContext.equips.buttonItems[0] = item;
                Interface_LoadItemIcon1(play, 0);
            }
            Player_SetEquipmentData(play, GET_PLAYER(play));
            Sfx_PlaySfxCentered(NA_SE_SY_DECIDE);
            break;
        }
        case K_BOOTS: {
            if (!s.owned) {
                return;
            }
            const int value = CUR_EQUIP_VALUE(EQUIP_TYPE_BOOTS) == s.arg ? EQUIP_VALUE_BOOTS_KOKIRI : s.arg;
            Inventory_ChangeEquipment(EQUIP_TYPE_BOOTS, (u16)value);
            Player_SetEquipmentData(play, GET_PLAYER(play));
            Sfx_PlaySfxCentered(NA_SE_SY_DECIDE);
            break;
        }
        case K_MASK: {
            if (!s.owned) {
                return;
            }
            if (IsTransformMask(s.item)) {
                gSaveContext.equips.buttonItems[5] = s.item;
                gSaveContext.equips.cButtonSlots[4] = 0xFF;
                Interface_LoadItemIcon1(play, 5);
                for (int i = 0; i < 5; i++) {
                    if (kTransformMasks[i] == s.item) {
                        sMaskCycle = i;
                    }
                }
                ShowNote("Set to D-pad Down.");
            } else {
                gSaveContext.equips.buttonItems[2] = s.item;
                gSaveContext.equips.cButtonSlots[1] = 0xFF;
                Interface_LoadItemIcon1(play, 2);
                ShowNote("Set to the item button.");
            }
            Sfx_PlaySfxCentered(NA_SE_SY_DECIDE);
            break;
        }
        case K_DPAD:
            if (s.owned) {
                ShowNote(s.arg == 4 ? "Always on D-pad Up." : "Always on D-pad Left.");
            }
            break;
        case K_MASKSLOT: {
            // A: the next transformation mask owned goes on D-pad Down
            for (int step = 1; step <= 5; step++) {
                const int i = (sMaskCycle + step) % 5;
                if (OwnsTransformMask(i)) {
                    sMaskCycle = i;
                    gSaveContext.equips.buttonItems[5] = kTransformMasks[i];
                    gSaveContext.equips.cButtonSlots[4] = 0xFF;
                    Interface_LoadItemIcon1(play, 5);
                    Sfx_PlaySfxCentered(NA_SE_SY_DECIDE);
                    return;
                }
            }
            Sfx_PlaySfxCentered(NA_SE_SY_ERROR);
            break;
        }
        default:
            break;
    }
}

static void Update(PlayState* play) {
    Input* in = &play->state.input[0];
    const u16 press = in->press.button;
    sFrames++;
    if (sSkipInput) {
        sSkipInput = false;
        return;
    }
    if (sNoteTimer > 0) {
        sNoteTimer--;
    }
    if (sQuitArmed > 0) {
        sQuitArmed--;
    }
    if (CHECK_BTN_ANY(press, BTN_START | BTN_B)) {
        Close(play);
        return;
    }
    if (press & BTN_L) {
        SwitchTab(-1);
        return;
    }
    if (press & BTN_R) {
        SwitchTab(1);
        return;
    }
    // turn the model (C-left / C-right, the right stick by default)
    if (CHECK_BTN_ANY(in->cur.button, BTN_CLEFT)) {
        sSpin = (s16)(sSpin - 900);
    }
    if (CHECK_BTN_ANY(in->cur.button, BTN_CRIGHT)) {
        sSpin = (s16)(sSpin + 900);
    }
    // direction: the D-pad, or the stick with a repeat
    int dx = 0, dy = 0;
    if (press & BTN_DLEFT) {
        dx = -1;
    } else if (press & BTN_DRIGHT) {
        dx = 1;
    } else if (press & BTN_DUP) {
        dy = -1;
    } else if (press & BTN_DDOWN) {
        dy = 1;
    } else {
        const s8 sx = in->cur.stick_x, sy = in->cur.stick_y;
        int ndx = 0, ndy = 0;
        if (abs(sx) > abs(sy)) {
            ndx = sx > 40 ? 1 : sx < -40 ? -1 : 0;
        } else {
            ndy = sy > 40 ? -1 : sy < -40 ? 1 : 0;
        }
        if (ndx == 0 && ndy == 0) {
            sStickHeld = 0;
        } else {
            if (sStickHeld == 0 || (sStickHeld >= 8 && (sStickHeld - 8) % 3 == 0)) {
                dx = ndx;
                dy = ndy;
            }
            sStickHeld++;
        }
    }

    int& cur = sCursor[sTab];
    if (sTab == TAB_SYSTEM) {
        if (dy != 0) {
            cur = std::clamp(cur + dy, 0, SYS_COUNT - 1);
            sQuitArmed = 0;
            Sfx_PlaySfxCentered(NA_SE_SY_CURSOR);
        } else if (dx != 0) {
            if (cur == SYS_HUD || cur == SYS_EYE || cur == SYS_REFRESH) {
                SysChange(play, cur, dx);
            } else {
                SwitchTab(dx);
            }
        }
        if (press & BTN_A) {
            switch (cur) {
                case SYS_RESUME:
                    Close(play);
                    return;
                case SYS_RESTART:
                    Close(play);
                    play->nextEntranceIndex = gSaveContext.entranceIndex;
                    play->transitionTrigger = TRANS_TRIGGER_START;
                    play->transitionType = TRANS_TYPE_FADE_BLACK;
                    return;
                case SYS_QUIT:
                    if (sQuitArmed > 0) {
                        Ship::Context::GetRawInstance()->GetWindow()->Close();
                    } else {
                        sQuitArmed = 90;
                        Sfx_PlaySfxCentered(NA_SE_SY_CURSOR);
                    }
                    break;
                default:
                    SysChange(play, cur, 1);
                    break;
            }
        }
        return;
    }

    std::vector<Slot> slots;
    PageSlots(sTab, slots);
    if (slots.empty()) {
        return;
    }
    cur = std::clamp(cur, 0, (int)slots.size() - 1);
    if (dx != 0 || dy != 0) {
        const int next = Neighbour(slots, cur, dx, dy);
        if (next >= 0) {
            cur = next;
            sNoteTimer = 0;
            Sfx_PlaySfxCentered(NA_SE_SY_CURSOR);
        } else if (dx != 0) {
            // off the edge: the next page, entering from its far side
            SwitchTab(dx);
            std::vector<Slot> next2;
            PageSlots(sTab, next2);
            int pick = 0;
            for (int i = 0; i < (int)next2.size(); i++) {
                if ((dx > 0 && next2[i].x < next2[pick].x) || (dx < 0 && next2[i].x > next2[pick].x)) {
                    pick = i;
                }
            }
            sCursor[sTab] = pick;
            return;
        }
    }
    if (press & BTN_A) {
        Activate(play, slots[cur]);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Drawing

static std::string Num(int v) {
    return std::to_string(v);
}

static int MaxAmmo(u8 item) {
    switch (item) {
        case ITEM_STICK: return CUR_CAPACITY(UPG_STICKS);
        case ITEM_NUT: return CUR_CAPACITY(UPG_NUTS);
        case ITEM_BOMB: return CUR_CAPACITY(UPG_BOMB_BAG);
        case ITEM_BOW: return CUR_CAPACITY(UPG_QUIVER);
        case ITEM_SLINGSHOT: return CUR_CAPACITY(UPG_BULLET_BAG);
        case ITEM_BOMBCHU: return 50;
        case ITEM_BEAN: return 10;
        default: return -1;
    }
}

// the font size whose capitals stand capUnits tall
static f32 Cap(ZeFont& f, f32 capUnits) {
    return capUnits * f.src->cell / f.src->capHeight;
}

// letter-spaced capitals (section labels)
static void Caps(GraphicsContext* g, ZeFont& f, const std::string& s, f32 x, f32 baseline, f32 size, f32 track,
                 const u8* c, u8 a, int align) {
    f32 w = 0;
    for (char ch : s) {
        w += TextWidth(f, std::string(1, ch), size) + track;
    }
    w -= track;
    f32 pen = align == ALIGN_CENTER ? x - w / 2 : align == ALIGN_RIGHT ? x - w : x;
    for (char ch : s) {
        const std::string one(1, ch);
        Text(g, f, one, pen, baseline, size, c[0], c[1], c[2], a);
        pen += TextWidth(f, one, size) + track;
    }
}

// The item's own model (GetItem_Draw) for the big picture; -1: none (the icon is shown)
static s16 ItemGid(u8 item) {
    switch (item) {
        case ITEM_STICK: return GID_STICK;
        case ITEM_NUT: return GID_NUTS;
        case ITEM_BOMB: return GID_BOMB;
        case ITEM_BOW: return GID_BOW;
        case ITEM_ARROW_FIRE: case ITEM_BOW_ARROW_FIRE: return GID_ARROW_FIRE;
        case ITEM_DINS_FIRE: return GID_DINS_FIRE;
        case ITEM_SLINGSHOT: return GID_SLINGSHOT;
        case ITEM_OCARINA_FAIRY: return GID_OCARINA_FAIRY;
        case ITEM_OCARINA_TIME: return GID_OCARINA_TIME;
        case ITEM_BOMBCHU: return GID_BOMBCHU;
        case ITEM_HOOKSHOT: return GID_HOOKSHOT;
        case ITEM_LONGSHOT: return GID_LONGSHOT;
        case ITEM_ARROW_ICE: case ITEM_BOW_ARROW_ICE: return GID_ARROW_ICE;
        case ITEM_FARORES_WIND: return GID_FARORES_WIND;
        case ITEM_BOOMERANG: return GID_BOOMERANG;
        case ITEM_LENS: return GID_LENS;
        case ITEM_BEAN: return GID_BEAN;
        case ITEM_HAMMER: return GID_HAMMER;
        case ITEM_ARROW_LIGHT: case ITEM_BOW_ARROW_LIGHT: return GID_ARROW_LIGHT;
        case ITEM_NAYRUS_LOVE: return GID_NAYRUS_LOVE;
        case ITEM_BOTTLE: return GID_BOTTLE;
        case ITEM_POTION_RED: return GID_POTION_RED;
        case ITEM_POTION_GREEN: return GID_POTION_GREEN;
        case ITEM_POTION_BLUE: return GID_POTION_BLUE;
        case ITEM_FAIRY: return GID_FAIRY;
        case ITEM_FISH: return GID_FISH;
        case ITEM_MILK_BOTTLE: case ITEM_MILK_HALF: return GID_MILK;
        case ITEM_LETTER_RUTO: return GID_LETTER_RUTO;
        case ITEM_BLUE_FIRE: return GID_BLUE_FIRE;
        case ITEM_BUG: return GID_BUG;
        case ITEM_BIG_POE: return GID_BIG_POE;
        case ITEM_POE: return GID_POE;
        case ITEM_WEIRD_EGG: case ITEM_POCKET_EGG: return GID_EGG;
        case ITEM_CHICKEN: case ITEM_POCKET_CUCCO: return GID_CHICKEN;
        case ITEM_LETTER_ZELDA: return GID_LETTER_ZELDA;
        case ITEM_MASK_KEATON: return GID_MASK_KEATON;
        case ITEM_MASK_SKULL: return GID_MASK_SKULL;
        case ITEM_MASK_SPOOKY: return GID_MASK_SPOOKY;
        case ITEM_MASK_BUNNY: return GID_MASK_BUNNY;
        case ITEM_MASK_GORON: return GID_MASK_GORON;
        case ITEM_MASK_ZORA: return GID_MASK_ZORA;
        case ITEM_MASK_GERUDO: return GID_MASK_GERUDO;
        case ITEM_MASK_TRUTH: return GID_MASK_TRUTH;
        case ITEM_COJIRO: return GID_COJIRO;
        case ITEM_ODD_MUSHROOM: return GID_ODD_MUSHROOM;
        case ITEM_ODD_POTION: return GID_ODD_POTION;
        case ITEM_SAW: return GID_SAW;
        case ITEM_SWORD_BROKEN: return GID_SWORD_BROKEN;
        case ITEM_PRESCRIPTION: return GID_PRESCRIPTION;
        case ITEM_FROG: return GID_FROG;
        case ITEM_EYEDROPS: return GID_EYEDROPS;
        case ITEM_CLAIM_CHECK: return GID_CLAIM_CHECK;
        default: return -1;
    }
}

// Majora's Mask's get-item draw ids of its masks (2Ship's GetItemDrawId)
static s16 MaskMMGid(u8 item) {
    switch (item) {
        case ITEM_MM_MASK_KAMARO: return 0x02;
        case ITEM_MM_MASK_COUPLE: return 0x03;
        case ITEM_MM_MASK_STONE: return 0x0C;
        case ITEM_MM_MASK_KAFEIS_MASK: return 0x0D;
        case ITEM_MM_MASK_CIRCUS_LEADER: return 0x0E;
        case ITEM_MM_MASK_BREMEN: return 0x0F;
        case ITEM_MM_MASK_ALL_NIGHT: return 0x10;
        case ITEM_MM_MASK_DON_GERO: return 0x22;
        case ITEM_MM_MASK_KEATON: return 0x2C;
        case ITEM_MM_MASK_BLAST: return 0x3A;
        case ITEM_MM_MASK_SCENTS: return 0x3C;
        case ITEM_MM_MASK_CAPTAIN: return 0x3D;
        case ITEM_MM_MASK_BUNNY: return 0x3E;
        case ITEM_MM_MASK_TRUTH: return 0x3F;
        case ITEM_MM_MASK_GORON: return 0x44;
        case ITEM_MM_MASK_ZORA: return 0x45;
        case ITEM_MM_MASK_DEKU: return 0x5B;
        case ITEM_MM_MASK_GARO: return 0x69;
        case ITEM_MM_MASK_GREAT_FAIRY: return 0x6A;
        case ITEM_MM_MASK_GIBDO: return 0x6B;
        case ITEM_MM_MASK_ROMANI: return 0x70;
        case ITEM_MM_MASK_POSTMAN: return 0x71;
        case ITEM_MM_MASK_GIANT: return 0x72;
        case ITEM_MM_MASK_FIERCE_DEITY:
        case ITEM_MM_MASK_ADULT: // (made from the Fierce Deity's Mask)
            return 0x75;
        default: return -1;
    }
}

// an item's own model, if it has one
static bool ModelFor(u8 item, MergeShipPauseModel& m) {
    m = { -1, -1, 0, 0, 1.0f, 0.0f };
    if (item == ITEM_NONE) {
        return false;
    }
    m.mmGid = MaskMMGid(item);
    if (m.mmGid >= 0) {
        return true;
    }
    s16 gid = ItemGid(item);
    if (gid < 0) {
        switch (item) {
            case ITEM_SWORD_KOKIRI: gid = GID_SWORD_KOKIRI; break;
            case ITEM_SWORD_BGS: case ITEM_SWORD_KNIFE: gid = GID_SWORD_BGS; break;
            case ITEM_SHIELD_DEKU: gid = GID_SHIELD_DEKU; break;
            case ITEM_SHIELD_HYLIAN: gid = GID_SHIELD_HYLIAN; break;
            case ITEM_SHIELD_MIRROR: gid = GID_SHIELD_MIRROR; break;
            case ITEM_TUNIC_GORON: gid = GID_TUNIC_GORON; break;
            case ITEM_TUNIC_ZORA: gid = GID_TUNIC_ZORA; break;
            case ITEM_BOOTS_IRON: gid = GID_BOOTS_IRON; break;
            case ITEM_BOOTS_HOVER: gid = GID_BOOTS_HOVER; break;
            case ITEM_MEDALLION_FOREST: gid = GID_MEDALLION_FOREST; break;
            case ITEM_MEDALLION_FIRE: gid = GID_MEDALLION_FIRE; break;
            case ITEM_MEDALLION_WATER: gid = GID_MEDALLION_WATER; break;
            case ITEM_MEDALLION_SPIRIT: gid = GID_MEDALLION_SPIRIT; break;
            case ITEM_MEDALLION_SHADOW: gid = GID_MEDALLION_SHADOW; break;
            case ITEM_MEDALLION_LIGHT: gid = GID_MEDALLION_LIGHT; break;
            case ITEM_KOKIRI_EMERALD: gid = GID_KOKIRI_EMERALD; break;
            case ITEM_GORON_RUBY: gid = GID_GORON_RUBY; break;
            case ITEM_ZORA_SAPPHIRE: gid = GID_ZORA_SAPPHIRE; break;
            case ITEM_SONG_MINUET: gid = GID_SONG_MINUET; break;
            case ITEM_SONG_BOLERO: gid = GID_SONG_BOLERO; break;
            case ITEM_SONG_SERENADE: gid = GID_SONG_SERENADE; break;
            case ITEM_SONG_REQUIEM: gid = GID_SONG_REQUIEM; break;
            case ITEM_SONG_NOCTURNE: gid = GID_SONG_NOCTURNE; break;
            case ITEM_SONG_PRELUDE: gid = GID_SONG_PRELUDE; break;
            case ITEM_SONG_LULLABY: gid = GID_SONG_ZELDA; break;
            case ITEM_SONG_EPONA: gid = GID_SONG_EPONA; break;
            case ITEM_SONG_SARIA: gid = GID_SONG_SARIA; break;
            case ITEM_SONG_SUN: gid = GID_SONG_SUN; break;
            case ITEM_SONG_TIME: gid = GID_SONG_TIME; break;
            case ITEM_SONG_STORMS: gid = GID_SONG_STORM; break;
            case ITEM_STONE_OF_AGONY: gid = GID_STONE_OF_AGONY; break;
            case ITEM_GERUDO_CARD: gid = GID_GERUDO_CARD; break;
            case ITEM_SKULL_TOKEN: gid = GID_SKULL_TOKEN; break;
            case ITEM_HEART_PIECE_2: gid = GID_HEART_PIECE; break;
            case ITEM_QUIVER_30: gid = GID_QUIVER_30; break;
            case ITEM_QUIVER_40: gid = GID_QUIVER_40; break;
            case ITEM_QUIVER_50: gid = GID_QUIVER_50; break;
            case ITEM_BOMB_BAG_20: gid = GID_BOMB_BAG_20; break;
            case ITEM_BOMB_BAG_30: gid = GID_BOMB_BAG_30; break;
            case ITEM_BOMB_BAG_40: gid = GID_BOMB_BAG_40; break;
            case ITEM_BRACELET: gid = GID_BRACELET; break;
            case ITEM_GAUNTLETS_SILVER: gid = GID_GAUNTLETS_SILVER; break;
            case ITEM_GAUNTLETS_GOLD: gid = GID_GAUNTLETS_GOLD; break;
            case ITEM_SCALE_SILVER: gid = GID_SCALE_SILVER; break;
            case ITEM_SCALE_GOLDEN: gid = GID_SCALE_GOLDEN; break;
            case ITEM_WALLET_ADULT: gid = GID_WALLET_ADULT; break;
            case ITEM_WALLET_GIANT: gid = GID_WALLET_GIANT; break;
            case ITEM_BULLET_BAG_30: case ITEM_BULLET_BAG_40: gid = GID_BULLET_BAG; break;
            case ITEM_BULLET_BAG_50: gid = GID_BULLET_BAG_50; break;
            default: break;
        }
    }
    m.gid = gid;
    return gid >= 0;
}

// ---------------------------------------------------------------------------------------------------------------
// The painted art (tools/pause_art/bake.py; midnight velvet and gold). Positions below are the mockup's, in design
// units (1920 x 1080 pixels / 4.5).

static const UiTex kUiPage[TAB_COUNT] = {
    { "__OTR__zeui/pause_collection", 48, 27 }, { "__OTR__zeui/pause_equipment", 48, 27 },
    { "__OTR__zeui/pause_items", 48, 27 },      { "__OTR__zeui/pause_masks", 48, 27 },
    { "__OTR__zeui/pause_system", 48, 27 },
};
static const UiTex kUiHeart[5] = {
    { "__OTR__zeui/heart_empty", 16, 16 }, { "__OTR__zeui/heart_q1", 16, 16 }, { "__OTR__zeui/heart_half", 16, 16 },
    { "__OTR__zeui/heart_q3", 16, 16 },    { "__OTR__zeui/heart_full", 16, 16 },
};
static const UiTex kUiRupee = { "__OTR__zeui/rupee", 16, 16 };
static const UiTex kUiOrnament = { "__OTR__zeui/ornament", 40, 4 }; // 640 x 64 px

// the selection / equipped overlays of a slot's shape (192 px, the niche 148 of them)
static const UiTex* SlotOverlay(u8 shape, bool selected) {
    static const UiTex sel[5] = { { "__OTR__zeui/sel_arch", 32, 32 }, { "__OTR__zeui/sel_round", 32, 32 },
                                  { "__OTR__zeui/sel_hex", 32, 32 },  { "__OTR__zeui/sel_square", 32, 32 },
                                  { "__OTR__zeui/sel_shield", 32, 32 } };
    static const UiTex eq[5] = { { "__OTR__zeui/equip_arch", 32, 32 }, { "__OTR__zeui/equip_round", 32, 32 },
                                 { "__OTR__zeui/equip_hex", 32, 32 },  { "__OTR__zeui/equip_square", 32, 32 },
                                 { "__OTR__zeui/equip_shield", 32, 32 } };
    int k;
    switch (shape) {
        case SH_ARCH: k = 0; break;
        case SH_CIRCLE: k = 1; break;
        case SH_HEX: k = 2; break;
        case SH_SHIELD: k = 4; break;
        default: k = 3; break;
    }
    return selected ? &sel[k] : &eq[k];
}

static const f32 kPx = 1.0f / 4.5f; // one mockup pixel in design units

// the chosen item's model (Items, Masks), on its own
static s16 sItemSpin = 0;
static s32 sBigFb = -1;
static const f32 kModelDistance = 175.0f;

static void DrawSlot(GraphicsContext* g, const Lay& L, const Slot& s, bool selected, u8 a) {
    const f32 cx = L.X(s.x), cy = L.Y(s.y), size = L.S(s.size);
    const f32 over = size * 192.0f / 148.0f;
    if (s.equipped) {
        DrawUi(g, *SlotOverlay(s.shape, false), cx - over / 2, cy - over / 2, cx + over / 2, cy + over / 2, a);
    }
    if (selected) {
        const f32 pulse = 0.85f + 0.15f * sinf(sFrames * 0.22f);
        DrawUi(g, *SlotOverlay(s.shape, true), cx - over / 2, cy - over / 2, cx + over / 2, cy + over / 2,
               (u8)(a * pulse));
    }
    if (s.item == ITEM_NONE) {
        return;
    }
    if (s.item >= ITEM_SONG_MINUET && s.item <= ITEM_SONG_STORMS) {
        static const u8 kSong[12][3] = { { 150, 255, 100 }, { 255, 90, 50 },   { 100, 160, 255 }, { 255, 170, 30 },
                                         { 230, 110, 255 }, { 255, 240, 70 },  { 240, 236, 228 }, { 240, 236, 228 },
                                         { 240, 236, 228 }, { 240, 236, 228 }, { 240, 236, 228 }, { 240, 236, 228 } };
        const u8* c = kSong[s.item - ITEM_SONG_MINUET];
        const f32 k = s.owned ? 1.0f : 0.22f;
        IconAny(g, gItemIcons[s.item], 16, 24, true, cx, cy, size * 0.62f, (u8)(c[0] * k), (u8)(c[1] * k),
                (u8)(c[2] * k), (u8)(a * (s.owned ? 1.0f : 0.6f)));
        return;
    }
    ItemIcon(g, s.item, cx, cy, size * (selected ? 0.86f : 0.80f), s.owned ? a : (u8)(a * 0.3f), !s.owned || s.dim);
    // ammo at the corner: light numbers with a shadow, green when full
    const int ammo = s.kind == K_ITEM ? AmmoOf(s.item) : -1;
    if (ammo >= 0 && s.owned) {
        const std::string n = Num(ammo);
        const f32 ts = L.S(53.0f * kPx);
        const f32 ax = cx + size * 0.445f, ay = cy + size * 0.43f;
        const bool full = MaxAmmo(s.item) > 0 && ammo >= MaxAmmo(s.item);
        Text(g, sFontSans, n, ax + L.S(0.5f), ay + L.S(0.6f), ts, 0, 0, 0, (u8)(a * 0.9f), ALIGN_RIGHT);
        Text(g, sFontSans, n, ax, ay, ts, (u8)(full ? 150 : 255), (u8)(full ? 240 : 252), (u8)(full ? 120 : 240), a,
             ALIGN_RIGHT);
    }
}

// the name / count / ornament / description block (centred on cx; nameY its baseline)
static void DrawInfo(GraphicsContext* g, const Lay& L, f32 cx, f32 nameY, f32 halfW, const std::string& name,
                     const std::string& count, const std::string& countMax, const std::string& text, u8 a,
                     f32 scale = 1.0f) {
    if (name.empty()) {
        return;
    }
    const f32 nameSize = L.S(105.8f * kPx * scale);
    const f32 countSize = L.S(93.3f * kPx * scale), maxSize = L.S(58.7f * kPx * scale);
    const f32 nameW = TextWidth(sFontSerif, name, nameSize);
    f32 countW = 0;
    if (!count.empty()) {
        countW = L.S(34.0f * kPx * scale) + TextWidth(sFontSans, count, countSize) + TextWidth(sFontSans, countMax, maxSize);
    }
    const f32 x0 = L.X(cx) - (nameW + countW) / 2;
    const f32 base = L.Y(nameY);
    Text(g, sFontSerif, name, x0, base + L.S(1.0f * scale), nameSize, 0, 0, 0, (u8)(a * 0.55f));
    Text(g, sFontSerif, name, x0, base, nameSize, 246, 240, 226, a);
    if (!count.empty()) {
        f32 x = x0 + nameW + L.S(34.0f * kPx * scale);
        const bool full = !countMax.empty() && ("/" + count) == countMax;
        Text(g, sFontSans, count, x, base, countSize, (u8)(full ? 150 : 255), (u8)(full ? 240 : 255),
             (u8)(full ? 120 : 255), a);
        x += TextWidth(sFontSans, count, countSize);
        Text(g, sFontSans, countMax, x, base, maxSize, 170, 176, 204, a);
    }
    const f32 ow = L.S(142.2f * scale), oh = L.S(14.2f * scale);
    DrawUi(g, kUiOrnament, L.X(cx) - ow / 2, L.Y(nameY + 8.0f * scale) - oh / 2, L.X(cx) + ow / 2,
           L.Y(nameY + 8.0f * scale) + oh / 2, a);
    const f32 bodySize = L.S(50.5f * kPx * scale);
    const auto lines = WrapText(sFontBody, text, bodySize, L.S(halfW * 2));
    f32 y = nameY + 22.7f * scale;
    for (const auto& line : lines) {
        Text(g, sFontBody, line, L.X(cx), L.Y(y) + L.S(0.45f), bodySize, 0, 0, 0, (u8)(a * 0.6f), ALIGN_CENTER);
        Text(g, sFontBody, line, L.X(cx), L.Y(y), bodySize, 226, 214, 194, a, ALIGN_CENTER);
        y += 11.6f * scale;
    }
    if (sNoteTimer > 0 && !sNote.empty()) {
        Text(g, sFontSans, sNote, L.X(cx), L.Y(y + 2.0f), L.S(44.0f * kPx * scale), 222, 190, 120,
             (u8)(a * std::min(1.0f, sNoteTimer / 15.0f)), ALIGN_CENTER);
    }
}

// the count beside an item's name ("5" "/20")
static void ItemCount(u8 item, std::string& count, std::string& max) {
    count.clear();
    max.clear();
    const int cap = MaxAmmo(item);
    const int ammo = AmmoOf(item);
    if (ammo >= 0) {
        count = Num(ammo);
        if (cap > 0) {
            max = "/" + Num(cap);
        }
    }
}

// the page's painted background, and plain velvet wherever the screen is wider or taller than it
static void DrawBackground(GraphicsContext* g, const Lay& L, u8 a) {
    const f32 left = OTRGetDimensionFromLeftEdge(0.0f), right = OTRGetDimensionFromRightEdge(SCREEN_WIDTH);
    const f32 x0 = L.X(0.0f), x1 = L.X(426.67f), y0 = L.Y(0.0f), y1 = L.Y(240.0f);
    if (x0 > left || x1 < right || y0 > 0 || y1 < SCREEN_HEIGHT) {
        Fill(g, left, 0, right, SCREEN_HEIGHT, 12, 15, 29, a);
    }
    DrawUi(g, kUiPage[sTab], x0, y0, x1, y1, a, 6);
}

// letter-spaced capitals; returns the width
static f32 SpacedWidth(ZeFont& f, const char* s, f32 size, f32 track) {
    f32 w = 0;
    for (const char* c = s; *c != 0; c++) {
        w += TextWidth(f, std::string(1, *c), size) + track;
    }
    return w - track;
}

// a caption in small capitals: a full capital first, smaller capitals after (book style)
static f32 SmallCapsWidth(const char* s, f32 capBig, f32 capSmall, f32 track) {
    f32 w = 0;
    for (const char* c = s; *c != 0; c++) {
        const std::string one(1, (char)toupper((unsigned char)*c));
        w += TextWidth(sFontSerif, one, c == s ? capBig : capSmall) + track;
    }
    return w - track;
}

static void SmallCaps(GraphicsContext* g, const char* s, f32 x, f32 base, f32 capBig, f32 capSmall, f32 track, u8 r, u8 gg,
                      u8 b, u8 a, f32 shadow) {
    for (const char* c = s; *c != 0; c++) {
        const std::string one(1, (char)toupper((unsigned char)*c));
        const f32 size = c == s ? capBig : capSmall;
        Text(g, sFontSerif, one, x, base + shadow, size, 0, 0, 0, (u8)(a * 0.7f));
        Text(g, sFontSerif, one, x, base, size, r, gg, b, a);
        x += TextWidth(sFontSerif, one, size) + track;
    }
}

static void DrawHeader(GraphicsContext* g, const Lay& L, u8 a) {
    // the tabs in small capitals, small gold diamonds between them; the chosen one bright, underlined in gold
    const f32 capBig = L.S(52.0f * kPx), capSmall = L.S(40.0f * kPx), track = L.S(2.3f * kPx), gap = L.S(64.0f * kPx);
    f32 widths[TAB_COUNT];
    f32 total = gap * (TAB_COUNT - 1);
    for (int t = 0; t < TAB_COUNT; t++) {
        widths[t] = SmallCapsWidth(kTabNames[t], capBig, capSmall, track);
        total += widths[t];
    }
    const f32 tabsLeft = L.X(213.33f) - total / 2;
    f32 x = tabsLeft;
    for (int t = 0; t < TAB_COUNT; t++) {
        const bool on = t == sTab;
        if (on) {
            Fill(g, x, L.Y(22.4f), x + widths[t], L.Y(22.85f), 214, 180, 110, a);
        }
        SmallCaps(g, kTabNames[t], x, L.Y(17.8f), capBig, capSmall, track, (u8)(on ? 250 : 156), (u8)(on ? 244 : 164),
                  (u8)(on ? 230 : 196), a, L.S(0.6f));
        if (t < TAB_COUNT - 1) {
            ShapeTex(g, sShapeFill[SH_DIAMOND], x + widths[t] + gap / 2, L.Y(14.9f), L.S(2.6f), 214, 180, 110,
                     (u8)(a * 0.7f));
        }
        x += widths[t] + gap;
    }
    // L / R as mapped, on shoulder keys just outside the tabs
    const std::string lName = ButtonName(BTN_L, "L"), rName = ButtonName(BTN_R, "R");
    const f32 kh = L.S(8.4f);
    ButtonGlyph(g, lName, tabsLeft - L.S(9.0f) - GlyphWidth(lName, kh, true) / 2, L.Y(14.2f), kh, a, true);
    ButtonGlyph(g, rName, tabsLeft + total + L.S(9.0f) + GlyphWidth(rName, kh, true) / 2, L.Y(14.2f), kh, a, true);
    // hearts (painted; quarters as the game counts them)
    const int hearts = gSaveContext.healthCapacity / 16;
    const int health = gSaveContext.health;
    for (int i = 0; i < hearts && i < 20; i++) {
        const int fill = std::clamp(health - i * 16, 0, 16);
        const int k = fill >= 16 ? 4 : fill >= 12 ? 3 : fill >= 8 ? 2 : fill >= 1 ? 1 : 0;
        const f32 hx = L.X((42.0f + (i % 10) * 25.0f) * kPx), hy = L.Y((46.0f + (i / 10) * 26.0f) * kPx);
        const f32 hs = L.S(24.0f * kPx) / 2;
        DrawUi(g, kUiHeart[k], hx - hs, hy - hs, hx + hs, hy + hs, a);
    }
    // rupees
    const f32 gs = L.S(52.0f * kPx) / 2;
    DrawUi(g, kUiRupee, L.X(371.5f) - gs, L.Y(14.2f) - gs, L.X(371.5f) + gs, L.Y(14.2f) + gs, a);
    const std::string cnt = Num(gSaveContext.rupees), cap = "/" + Num(CUR_CAPACITY(UPG_WALLET));
    const f32 cs = L.S(85.3f * kPx), ms = L.S(53.3f * kPx);
    Text(g, sFontSans, cnt, L.X(379.0f), L.Y(18.7f) + L.S(0.6f), cs, 0, 0, 0, (u8)(a * 0.7f));
    Text(g, sFontSans, cnt, L.X(379.0f), L.Y(18.7f), cs, 246, 240, 226, a);
    Text(g, sFontSans, cap, L.X(379.0f) + TextWidth(sFontSans, cnt, cs), L.Y(18.7f), ms, 170, 176, 204, a);
}

static void DrawPrompts(GraphicsContext* g, const Lay& L, u8 a, const char* aWord, bool rotate) {
    f32 x = L.X(413.3f);
    const f32 cy = L.Y(227.1f), gh = L.S(9.8f);
    const f32 size = L.S(53.3f * kPx);
    auto prompt = [&](const char* word, const std::string& button) {
        const f32 gw = GlyphWidth(button, gh);
        ButtonGlyph(g, button, x - gw / 2, cy, gh, a);
        x -= gw + L.S(14.0f * kPx);
        const f32 tw = TextWidth(sFontSans, word, size);
        Text(g, sFontSans, word, x - tw, L.Y(230.2f) + L.S(0.45f), size, 0, 0, 0, (u8)(a * 0.7f));
        Text(g, sFontSans, word, x - tw, L.Y(230.2f), size, 236, 226, 208, a);
        x -= tw + L.S(46.0f * kPx);
    };
    prompt("Back", ButtonName(BTN_B, "B"));
    if (aWord != nullptr) {
        prompt(aWord, ButtonName(BTN_A, "A"));
    }
    if (rotate) {
        prompt("Rotate", ButtonName(BTN_CRIGHT, "C"));
    }
}

// a framebuffer picture (premultiplied, clear around the subject)
static void DrawFbPicture(GraphicsContext* g, int fb, f32 x0, f32 y0, f32 w, f32 h, u8 a) {
    const u32 fbw = OTRGetGameRenderWidth(), fbh = OTRGetGameRenderHeight();
    Gfx* gfx = g->overlay.p;
    gDPPipeSync(gfx++);
    gDPSetOtherMode(gfx++,
                    G_AD_DISABLE | G_CD_DISABLE | G_CK_NONE | G_TC_FILT | G_TF_BILERP | G_TT_NONE | G_TL_TILE |
                        G_TD_CLAMP | G_TP_NONE | G_CYC_1CYCLE | G_PM_NPRIMITIVE,
                    G_AC_NONE | G_ZS_PRIM | G_RM_XLU_SURF | G_RM_XLU_SURF2);
    gDPSetCombineLERP(gfx++, TEXEL0, 0, ENV_ALPHA, 0, TEXEL0, 0, ENVIRONMENT, 0, TEXEL0, 0, ENV_ALPHA, 0, TEXEL0, 0,
                      ENVIRONMENT, 0);
    gDPSetEnvColor(gfx++, 255, 255, 255, a);
    gfx->words.w0 = (0x4Bu << 24) | (2u << 8) | (6u << 4); // G_SETBLENDMODE_EX: one, one minus source alpha, add
    gfx->words.w1 = 0;
    gfx++;
    gDPSetTextureImageFB(gfx++, 0, 0, 0, fb);
    gDPImageRectangle(gfx++, (s32)(x0 * 4), (s32)(y0 * 4), 0, 0, (s32)((x0 + w) * 4), (s32)((y0 + h) * 4), fbw, fbh,
                      G_TX_RENDERTILE, fbw, fbh);
    gfx->words.w0 = (0x4Bu << 24); // (the usual blending again)
    gfx->words.w1 = 0;
    gfx++;
    g->overlay.p = gfx;
    Gfx_SetupDL_39Overlay(g);
}

// the chosen item's model into its framebuffer (work list; drawn before the overlay samples it)
static bool RenderItem(PlayState* play, u8 item) {
    MergeShipPauseModel m;
    if (!ModelFor(item, m)) {
        return false;
    }
    m.rotX = 0x600;
    m.rotY = (s16)(sItemSpin + sSpin);
    MergeShip_DrawPauseModels(play, &sBigFb, 1, 1, &m, 1, kModelDistance);
    return true;
}

static void DrawItemsPage(GraphicsContext* g, const Lay& L, u8 a, const std::vector<Slot>& slots, bool model) {
    for (int i = 0; i < (int)slots.size(); i++) {
        DrawSlot(g, L, slots[i], i == sCursor[sTab], a);
    }
    const Slot& s = slots[sCursor[sTab]];
    const f32 stage = 339.3f;
    if (s.owned) {
        if (model) {
            const f32 sz = L.S(97.8f);
            DrawFbPicture(g, sBigFb, L.X(stage) - sz / 2, L.Y(86.7f) - sz / 2, sz, sz, a);
        } else {
            const f32 bob = sinf(sFrames * 0.08f) * 1.2f;
            ItemIcon(g, s.item, L.X(stage), L.Y(86.7f + bob), L.S(64.0f), a, s.dim);
        }
        std::string count, max;
        ItemCount(s.item, count, max);
        DrawInfo(g, L, stage, 159.1f, 76.0f, ItemName(s.item), count, max, ItemText(s.item), a);
    }
    DrawPrompts(g, L, a, s.owned ? "Set" : nullptr, model);
}

// Link on the pause Link framebuffer, in the work list (drawn before the overlay samples it)
static void RenderLink(PlayState* play) {
    GraphicsContext* g = play->state.gfxCtx;
    Vec3f pos;
    f32 scale;
    if (MergeShip_SohFd_PauseIsChildSized()) {
        pos = { 2.0f, -130.0f, -150.0f };
        scale = 0.046f;
    } else if (CUR_EQUIP_VALUE(EQUIP_TYPE_SWORD) != EQUIP_VALUE_SWORD_MASTER &&
               MergeShip_SohFd_PauseForm() != PLAYER_FORM_GORON && MergeShip_SohFd_PauseForm() != PLAYER_FORM_ZORA) {
        pos = { 25.0f, -228.0f, 60.0f };
        scale = 0.056f;
    } else {
        pos = { 20.0f, -180.0f, -40.0f };
        scale = 0.047f;
    }
    Vec3s rot = { 0, (s16)(32300 + sSpin), 0 };
    Gfx* w = g->work.p;
    gsSPSetFB(w++, gPauseLinkFrameBuffer);
    g->work.p = w;
    gMergeShipPauseLinkClear = 1;
    Player_DrawPause(play, sLinkSegment, &sLinkSkel, &pos, &rot, scale,
                     SWORD_EQUIP_TO_PLAYER(CUR_EQUIP_VALUE(EQUIP_TYPE_SWORD)),
                     TUNIC_EQUIP_TO_PLAYER(CUR_EQUIP_VALUE(EQUIP_TYPE_TUNIC)),
                     SHIELD_EQUIP_TO_PLAYER(CUR_EQUIP_VALUE(EQUIP_TYPE_SHIELD)),
                     BOOTS_EQUIP_TO_PLAYER(CUR_EQUIP_VALUE(EQUIP_TYPE_BOOTS)));
    gMergeShipPauseLinkClear = 0;
    w = g->work.p;
    gsSPResetFB(w++);
    g->work.p = w;
}

static void DrawEquipmentPage(GraphicsContext* g, const Lay& L, u8 a, const std::vector<Slot>& slots) {
    // Link on the stage (its spotlight and dotted ring are painted on the page)
    const f32 h = L.S(184.0f), w = h * PAUSE_EQUIP_PLAYER_WIDTH / PAUSE_EQUIP_PLAYER_HEIGHT;
    DrawFbPicture(g, gPauseLinkFrameBuffer, L.X(213.0f) - w / 2, L.Y(38.0f), w, h, a);
    for (int i = 0; i < (int)slots.size(); i++) {
        DrawSlot(g, L, slots[i], i == sCursor[TAB_EQUIPMENT], a);
    }
    const Slot& s = slots[sCursor[TAB_EQUIPMENT]];
    if (s.owned || s.kind == K_MASKSLOT) {
        Soft(g, L.X(213.0f), L.Y(200.0f), L.S(92.0f), L.S(30.0f), 4, 6, 14, (u8)(a * 0.75f)); // behind the words
    }
    if (s.owned) {
        DrawInfo(g, L, 213.0f, 188.0f, 66.0f, ItemName(s.item), "", "", ItemText(s.item), a, 0.82f);
    } else if (s.kind == K_MASKSLOT) {
        DrawInfo(g, L, 213.0f, 188.0f, 66.0f, "Mask (D-pad Down)", "", "",
                 "Choose which transformation mask D-pad Down puts on.", a, 0.82f);
    }
    const char* word = nullptr;
    if (s.owned && (s.kind == K_GEAR || s.kind == K_BOOTS)) {
        word = "Set";
    } else if (s.kind == K_MASKSLOT) {
        word = "Change";
    }
    DrawPrompts(g, L, a, word, true);
}

static void DrawCollectionPage(GraphicsContext* g, const Lay& L, u8 a, const std::vector<Slot>& slots) {
    for (int i = 0; i < (int)slots.size(); i++) {
        DrawSlot(g, L, slots[i], i == sCursor[TAB_COLLECTION], a);
    }
    const int tokens = gSaveContext.inventory.gsTokens;
    const int pieces = (int)((gSaveContext.inventory.questItems & 0xF0000000) >> 28);
    const f32 ns = L.S(44.0f * kPx);
    Text(g, sFontSans, Num(tokens), L.X(362.0f), L.Y(161.0f), ns, 236, 226, 208, a, ALIGN_CENTER);
    Text(g, sFontSans, Num(pieces) + "/4", L.X(394.0f), L.Y(161.0f), ns, 236, 226, 208, a, ALIGN_CENTER);
    const Slot& s = slots[sCursor[TAB_COLLECTION]];
    std::string text = ItemText(s.item);
    if (s.item == ITEM_SKULL_TOKEN) {
        text = "Proof of each Gold Skulltula defeated. You have " + Num(tokens) + ".";
    } else if (s.item == ITEM_HEART_PIECE_2) {
        text = "Four pieces make a new heart. You have " + Num(pieces) + " of 4.";
    }
    if (s.owned) {
        DrawInfo(g, L, 213.0f, 194.0f, 110.0f, ItemName(s.item), "", "", text, a, 0.82f);
    } else {
        DrawInfo(g, L, 213.0f, 194.0f, 110.0f, "Not Found Yet", "", "", "Keep exploring.", a, 0.82f);
    }
    DrawPrompts(g, L, a, nullptr, false);
}

static void DrawSystemPage(GraphicsContext* g, const Lay& L, u8 a) {
    const int cur = sCursor[TAB_SYSTEM];
    const f32 ls = L.S(11.7f), vs = L.S(53.3f * kPx);
    for (int row = 0; row < SYS_COUNT; row++) {
        const f32 y = 64.0f + row * 24.0f;
        const bool sel = row == cur;
        const bool changeable = row == SYS_HUD || row == SYS_EYE || row == SYS_REFRESH;
        if (sel) {
            Soft(g, L.X(145.0f), L.Y(y - 1.5f), L.S(110.0f), L.S(12.0f), 120, 150, 255, (u8)(a * 0.20f));
            Fill(g, L.X(44.0f), L.Y(y - 10.5f), L.X(45.2f), L.Y(y + 7.5f), 214, 180, 110, a);
        }
        const u8 r = (u8)(sel ? 248 : 170), gg = (u8)(sel ? 242 : 176), b = (u8)(sel ? 228 : 204);
        Text(g, sFontSerif, SysLabel(row), L.X(56.0f), L.Y(y + 2.0f) + L.S(0.5f), ls, 0, 0, 0, (u8)(a * 0.6f));
        Text(g, sFontSerif, SysLabel(row), L.X(56.0f), L.Y(y + 2.0f), ls, r, gg, b, a);
        const std::string v = SysValue(row);
        if (!v.empty()) {
            const f32 vw = TextWidth(sFontSans, v, vs);
            const f32 vx = L.X(234.0f);
            Text(g, sFontSans, v, vx, L.Y(y + 1.5f), vs, (u8)(sel ? 222 : 170), (u8)(sel ? 190 : 176),
                 (u8)(sel ? 130 : 204), a, ALIGN_RIGHT);
            if (sel && changeable) {
                Text(g, sFontSans, "<", vx - vw - L.S(5.0f), L.Y(y + 1.5f), vs, 170, 176, 204, a, ALIGN_RIGHT);
                Text(g, sFontSans, ">", vx + L.S(5.0f), L.Y(y + 1.5f), vs, 170, 176, 204, a);
            }
        }
    }
    DrawInfo(g, L, 343.0f, 100.0f, 66.0f, cur == SYS_QUIT ? "Quit Game" : SysLabel(cur), "", "", SysText(cur), a, 0.82f);
    DrawPrompts(g, L, a, cur == SYS_HUD || cur == SYS_EYE || cur == SYS_REFRESH ? "Change" : "Select", false);
}

static void Draw(PlayState* play) {
    if (sOpen) {
        Update(play);
    }
    const float target = sOpen ? 1.0f : 0.0f;
    sFade += (target - sFade) * 0.4f;
    if (!sOpen && sFade < 0.02f) {
        sFade = 0.0f;
        return;
    }
    gMergeShipOverlayBlur = std::max(gMergeShipOverlayBlur, sFade); // the world out of focus as the screen fades
    BakeArt();
    std::vector<Slot> slots;
    PageSlots(sTab, slots);
    if (!slots.empty()) {
        sCursor[sTab] = std::clamp(sCursor[sTab], 0, (int)slots.size() - 1);
    }
    // the 3D pictures first (work list)
    bool model = false;
    sItemSpin = (s16)(sItemSpin + 260);
    if (sOpen && sTab == TAB_EQUIPMENT) {
        RenderLink(play);
    } else if (sOpen && (sTab == TAB_ITEMS || sTab == TAB_MASKS) && !slots.empty() && slots[sCursor[sTab]].owned) {
        model = RenderItem(play, slots[sCursor[sTab]].item);
    }
    GraphicsContext* g = play->state.gfxCtx;
    Gfx_SetupDL_39Overlay(g);
    const Lay L = MakeLay(true);
    const u8 a = (u8)std::clamp<int>((int)(255 * sFade), 0, 255);
    DrawBackground(g, L, a);
    switch (sTab) {
        case TAB_ITEMS:
        case TAB_MASKS:
            DrawItemsPage(g, L, a, slots, model);
            break;
        case TAB_EQUIPMENT:
            DrawEquipmentPage(g, L, a, slots);
            break;
        case TAB_COLLECTION:
            DrawCollectionPage(g, L, a, slots);
            break;
        case TAB_SYSTEM:
        default:
            DrawSystemPage(g, L, a);
            break;
    }
    DrawHeader(g, L, a);
}

static bool IsOpen() {
    return sOpen || sFade > 0.0f;
}

static void Register() {
    gMergeShipPauseOpen = Open;
    // the game's own HUD stays hidden behind the screen, and comes back as it was once the screen has closed (the
    // game raises its alphas only when the HUD's visibility mode changes, which the pause screen never does)
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnPlayDrawBegin>([]() {
        static u16 sSaved[13];
        static bool sHidden = false;
        if (gPlayState == nullptr) {
            sHidden = false;
            return;
        }
        InterfaceContext* ic = &gPlayState->interfaceCtx;
        u16* alphas[13] = { &ic->aAlpha,        &ic->bAlpha,       &ic->cLeftAlpha,    &ic->cDownAlpha, &ic->cRightAlpha,
                            &ic->healthAlpha,   &ic->magicAlpha,   &ic->minimapAlpha,  (u16*)&ic->startAlpha, &ic->dpadUpAlpha,
                            &ic->dpadDownAlpha, &ic->dpadLeftAlpha, &ic->dpadRightAlpha };
        if (IsOpen()) {
            if (!sHidden) {
                for (int i = 0; i < 13; i++) {
                    sSaved[i] = *alphas[i];
                }
                sHidden = true;
            }
            for (u16* a : alphas) {
                *a = 0;
            }
        } else if (sHidden) {
            for (int i = 0; i < 13; i++) {
                *alphas[i] = sSaved[i];
            }
            sHidden = false;
        }
    });
    // the HUD's own drawing (item box, Navi, the item row) stays off while the screen is up
    gMergeShipInterfaceDrawEnd = [](PlayState* play) {
        if (!IsOpen()) {
            ZeControls::Draw(play);
        }
        Draw(play);
    };
}

} // namespace ZePause
