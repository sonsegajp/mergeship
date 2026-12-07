// Zelda Engine mod: controls and HUD after the 2026 Ocarina of Time remake (researched 2026-12-05: L and R scroll a
// Quick Select item bar, the item in use is on one button (ZR there, C-down here); Ocarina, masks and the Lens on
// the D-pad, D-pad Right is Navi; Z-targeting shields; HUD modes Normal / Pro (minimal) / Master (none)).
// Included by ZeEngine.inc. Own art (the bar's panel and highlight); the icons are the game's own.
//  - L / R held: the item row over a blur (Link waits); slide along it, release to put the item on the item button.
//    R no longer raises the shield by itself. The item box shows the mapped button's name on a badge above it.
//  - D-pad: left Ocarina, up Lens of Truth, right Navi (C-up's call), down the masks: a tap toggles the last mask,
//    holding opens the mask row (blurred; Link waits) and releasing puts the chosen mask on (its transformation).
//  - Z-targeting raises the shield (normal Link), dropped for a moment when you attack or use something.
//  - HUD mode (gZeldaEngine.HudMode): 0 Normal, 1 Pro (hearts, magic, rupees and the item buttons appear for a few
//    seconds when they change or health is low; action prompts and Navi stay), 2 Master (nothing).

extern "C" {
extern void (*gMergeShipInputFilter)(PlayState* play);
extern void (*gMergeShipInterfaceDrawEnd)(PlayState* play);
extern f32 gMergeShipOverlayBlur;
void Interface_LoadItemIcon1(PlayState* play, u16 button);
void Gfx_SetupDL_39Overlay(GraphicsContext* gfxCtx);
extern PlayState* gPlayState; // z_play.c
extern const char* _gAmmoDigit0Tex[]; // z_parameter.c: the HUD's ammo digits
float OTRGetDimensionFromRightEdge(float v); // OTRGlobals.cpp (widescreen-aware right edge)
float OTRGetDimensionFromLeftEdge(float v);  // and left edge
}

namespace ZeControls {

enum ZeRow { ROW_NONE, ROW_ITEMS, ROW_MASKS };

struct ZeEntry {
    u8 item;
    u8 slot;
};

static ZeRow sShown = ROW_NONE;   // the row on screen
static bool sMaskRowOpen = false; // the mask row is held open (D-pad Down)
static std::vector<ZeEntry> sEntries;
static int sSel = 0;
static int sBarTimer = 0; // frames the item bar stays up after the last step
static int sDownHeld = 0;
static float sOpen = 0.0f; // 0..1, the row's slide/blur
static int sRepeat = 0;
static int sShieldCooldown = 0;
static u16 sInjectNext = 0; // a button press to give the player on the next frame

static const int kHoldFrames = 9; // D-pad Down / the item button held this long opens its row (shorter = a tap)
static int sItemHeld = 0;         // frames the item button (R or L) has been held

static bool CanUse(PlayState* play) {
    Player* p = GET_PLAYER(play);
    return play->pauseCtx.state == 0 && play->pauseCtx.debugState == 0 && play->msgCtx.msgMode == MSGMODE_NONE &&
           play->transitionTrigger == TRANS_TRIGGER_OFF && play->transitionMode == TRANS_MODE_OFF &&
           !Player_InCsMode(play) && !(p->stateFlags1 & PLAYER_STATE1_IN_CUTSCENE) &&
           gSaveContext.gameMode == GAMEMODE_NORMAL;
}

static void CollectItems() {
    sEntries.clear();
    for (u8 slot = 0; slot < 24; slot++) {
        const u8 item = gSaveContext.inventory.items[slot];
        // the Ocarina and the Lens live on the D-pad, not in the bar
        if (item != ITEM_NONE && slot != SLOT_OCARINA && slot != SLOT_LENS) {
            sEntries.push_back({ item, slot });
        }
    }
    sSel = 0;
    for (size_t i = 0; i < sEntries.size(); i++) {
        if (sEntries[i].item == gSaveContext.equips.buttonItems[2]) {
            sSel = (int)i;
        }
    }
}

static void CollectMasks() {
    sEntries.clear();
    // MM order for MergeShip_HasTransformationMask: 0 Fierce Deity, 1 Goron, 2 Zora, 3 Deku
    const struct {
        u8 form;
        u8 item;
    } kMasks[] = { { 3, ITEM_MM_MASK_DEKU }, { 1, ITEM_MM_MASK_GORON }, { 2, ITEM_MM_MASK_ZORA }, { 0, ITEM_MM_MASK_FIERCE_DEITY } };
    for (const auto& m : kMasks) {
        if (MergeShip_HasTransformationMask(m.form)) {
            sEntries.push_back({ m.item, 0xFF });
        }
    }
    if (MergeShip_AdultMask_Owned()) {
        sEntries.push_back({ ITEM_MM_MASK_ADULT, 0xFF }); // (MergeShip's Adult Mask: the Child Mask while adult)
    }
    sSel = 0;
    for (size_t i = 0; i < sEntries.size(); i++) {
        if (sEntries[i].item == gSaveContext.equips.buttonItems[5]) {
            sSel = (int)i;
        }
    }
}

static void EquipItem(PlayState* play) {
    if (sSel < 0 || sSel >= (int)sEntries.size()) {
        return;
    }
    gSaveContext.equips.buttonItems[2] = sEntries[sSel].item; // the item button (C-down)
    gSaveContext.equips.cButtonSlots[1] = sEntries[sSel].slot;
    Interface_LoadItemIcon1(play, 2);
}

static void PutOnMask(PlayState* play) {
    if (sSel < 0 || sSel >= (int)sEntries.size()) {
        return;
    }
    gSaveContext.equips.buttonItems[5] = sEntries[sSel].item; // D-pad Down holds the mask
    gSaveContext.equips.cButtonSlots[4] = 0xFF;               // (a mask has no inventory slot)
    Interface_LoadItemIcon1(play, 5);
    sInjectNext = BTN_DDOWN; // its own use: the transformation
}

// the HUD's Pro mode: when hearts / magic / rupees / items last changed
static int sProStats = 0, sProItems = 0;
static s16 sLastHealth = -1, sLastMagic = -1, sLastRupees = -1;
static u8 sLastItem = 0xFF;

// left/right along a row: the D-pad, or the stick with a repeat
static int NavDir(Input* in) {
    if (in->press.button & BTN_DRIGHT) {
        return 1;
    }
    if (in->press.button & BTN_DLEFT) {
        return -1;
    }
    const s8 sx = in->cur.stick_x;
    if (sx > 40 || sx < -40) {
        if (sRepeat <= 0) {
            const int d = sx > 0 ? 1 : -1;
            sRepeat = sRepeat == 0 ? 10 : 4;
            return d;
        }
        sRepeat--;
        return 0;
    }
    sRepeat = 0;
    return 0;
}

static void InputFilter(PlayState* play) {
    Input* in = &play->state.input[0];
    Player* p = GET_PLAYER(play);
    const u16 cur = in->cur.button;
    const u16 press = in->press.button;
    const bool usable = CanUse(play);

    // R (or L) is the item button: a tap uses the item on it, a hold opens the item row (the remake: hold, slide
    // along the bar, release -- the item goes on the button). Never their N64 meanings: the shield comes from
    // Z-targeting.
    const bool holdLR = CHECK_BTN_ANY(cur, BTN_L | BTN_R);
    in->cur.button &= ~(BTN_L | BTN_R);
    in->press.button &= ~(BTN_L | BTN_R);
    in->rel.button &= ~(BTN_L | BTN_R);
    if (!sMaskRowOpen) {
        if (sShown != ROW_ITEMS) {
            if (holdLR) {
                sItemHeld++;
                if (sItemHeld >= kHoldFrames && usable) {
                    CollectItems();
                    if (!sEntries.empty()) {
                        sShown = ROW_ITEMS;
                        sRepeat = 0;
                    }
                }
            } else {
                if (sItemHeld > 0 && sItemHeld < kHoldFrames && gSaveContext.equips.buttonItems[2] != ITEM_NONE) {
                    sInjectNext = BTN_CDOWN; // (the item button's own slot: C-down)
                }
                sItemHeld = 0;
            }
        }
        if (sShown == ROW_ITEMS) {
            const int dir = NavDir(in);
            if (dir != 0 && !sEntries.empty()) {
                sSel = std::clamp(sSel + dir, 0, (int)sEntries.size() - 1);
                Sfx_PlaySfxCentered(NA_SE_SY_CURSOR);
            }
            if (!holdLR || !usable) {
                if (!holdLR) {
                    EquipItem(play);
                    Sfx_PlaySfxCentered(NA_SE_SY_DECIDE);
                    sProItems = 90;
                }
                sShown = ROW_NONE;
                sItemHeld = 0;
            }
            // Link waits while choosing
            in->cur.button = in->press.button = in->rel.button = 0;
            in->cur.stick_x = in->cur.stick_y = 0;
            in->rel.stick_x = in->rel.stick_y = 0;
            return;
        }
    }

    // D-pad Down: a tap toggles the last mask, a hold opens the mask row
    const bool holdDown = CHECK_BTN_ALL(cur, BTN_DDOWN);
    if (!sMaskRowOpen) {
        if (holdDown) {
            sDownHeld++;
            if (sDownHeld >= kHoldFrames && usable) {
                CollectMasks();
                if (!sEntries.empty()) {
                    sMaskRowOpen = true;
                    sShown = ROW_MASKS;
                    sRepeat = 0;
                }
            }
            in->cur.button &= ~BTN_DDOWN;
            in->press.button &= ~BTN_DDOWN;
        } else {
            if (sDownHeld > 0 && sDownHeld < kHoldFrames && gSaveContext.equips.buttonItems[5] != ITEM_NONE) {
                sInjectNext = BTN_DDOWN;
            }
            sDownHeld = 0;
        }
    } else {
        const int dir = NavDir(in);
        if (dir != 0 && !sEntries.empty()) {
            sSel = std::clamp(sSel + dir, 0, (int)sEntries.size() - 1);
            Sfx_PlaySfxCentered(NA_SE_SY_CURSOR);
        }
        if (!holdDown || !usable) {
            if (!holdDown) {
                PutOnMask(play);
                Sfx_PlaySfxCentered(NA_SE_SY_DECIDE);
            }
            sMaskRowOpen = false;
            sShown = ROW_NONE;
            sDownHeld = 0;
        }
        // Link waits while choosing a mask
        in->cur.button = in->press.button = in->rel.button = 0;
        in->cur.stick_x = in->cur.stick_y = 0;
        in->rel.stick_x = in->rel.stick_y = 0;
    }

    // D-pad Right: Navi (C-up's call)
    if (in->press.button & BTN_DRIGHT) {
        in->press.button = (in->press.button & ~BTN_DRIGHT) | BTN_CUP;
        in->cur.button = (in->cur.button & ~BTN_DRIGHT) | BTN_CUP;
    } else if (in->cur.button & BTN_DRIGHT) {
        in->cur.button = (in->cur.button & ~BTN_DRIGHT) | BTN_CUP;
    }

    // Z-targeting raises the shield (normal Link only: the forms' R does other things)
    if (!sMaskRowOpen && MergeShip_FormToMM(MergeShip_GetPlayerForm()) == MM_FORM_HUMAN &&
        CUR_EQUIP_VALUE(EQUIP_TYPE_SHIELD) != EQUIP_VALUE_SHIELD_NONE) {
        const u16 actions = BTN_A | BTN_B | BTN_CLEFT | BTN_CDOWN | BTN_CRIGHT | BTN_DUP | BTN_DLEFT | BTN_DDOWN;
        if ((in->press.button & actions) || CHECK_BTN_ANY(in->cur.button, BTN_A | BTN_B)) {
            sShieldCooldown = 14;
        }
        const bool targeting = (p->stateFlags1 & (PLAYER_STATE1_HOSTILE_LOCK_ON | PLAYER_STATE1_PARALLEL)) != 0;
        if (sShieldCooldown > 0) {
            sShieldCooldown--;
        } else if (CHECK_BTN_ALL(in->cur.button, BTN_Z) && targeting && !(p->stateFlags1 & PLAYER_STATE1_READY_TO_FIRE)) {
            in->cur.button |= BTN_R;
        }
    }

    if (sInjectNext != 0 && !sMaskRowOpen) {
        in->cur.button |= sInjectNext;
        in->press.button |= sInjectNext;
        sInjectNext = 0;
        sProItems = 90;
    }
}

// HUD modes, applied after the interface works out its fades and before it draws
static void ApplyHudMode() {
    PlayState* play = gPlayState;
    if (play == nullptr) {
        return;
    }
    InterfaceContext* ic = &play->interfaceCtx;
    const int mode = CVarGetInteger("gZeldaEngine.HudMode", 0);
    // what changed (Pro mode shows it for a few seconds)
    const s16 health = gSaveContext.health, magic = gSaveContext.magic, rupees = gSaveContext.rupees;
    if (sLastHealth >= 0 && (health != sLastHealth || magic != sLastMagic || rupees != sLastRupees)) {
        sProStats = 100;
    }
    if (sLastItem != 0xFF && gSaveContext.equips.buttonItems[2] != sLastItem) {
        sProItems = 90;
    }
    sLastHealth = health;
    sLastMagic = magic;
    sLastRupees = rupees;
    sLastItem = gSaveContext.equips.buttonItems[2];
    if (ic->unk_1EE == DO_ACTION_NONE) {
        ic->aAlpha = 0; // (unk_1EE: the A button's action)
    }
    if (sProStats > 0) {
        sProStats--;
    }
    if (sProItems > 0) {
        sProItems--;
    }
    if (mode == 0) {
        return;
    }
    auto fade = [](u16& a, bool show) {
        if (!show) {
            a = 0;
        }
    };
    if (mode >= 2) {
        // Master: nothing at all
        ic->aAlpha = ic->bAlpha = ic->cLeftAlpha = ic->cDownAlpha = ic->cRightAlpha = 0;
        ic->healthAlpha = ic->magicAlpha = ic->minimapAlpha = 0;
        ic->dpadUpAlpha = ic->dpadDownAlpha = ic->dpadLeftAlpha = ic->dpadRightAlpha = 0;
        ic->startAlpha = 0;
        return;
    }
    // Pro: prompts (A) and Navi stay; the rest shows when it matters
    const bool lowHealth = gSaveContext.health <= gSaveContext.healthCapacity / 4;
    const bool stats = sProStats > 0 || lowHealth;
    const bool items = sProItems > 0 || sShown != ROW_NONE;
    fade(ic->magicAlpha, stats); // (also the rupee and key counters)
    fade(ic->minimapAlpha, false);
    fade(ic->bAlpha, items);
    fade(ic->cDownAlpha, items);
    fade(ic->dpadUpAlpha, items);
    fade(ic->dpadDownAlpha, items);
    fade(ic->dpadLeftAlpha, items);
    fade(ic->dpadRightAlpha, items);
    fade(ic->healthAlpha, stats); // (Navi still talks: her speech is a message, not this fade)
}

// ---------------------------------------------------------------------------------------------------------------
// Drawing: a dark rounded panel, the icons in a row, the chosen one larger with a warm glow

static void Rect(GraphicsContext* gfxCtx, f32 x0, f32 y0, f32 x1, f32 y1, u8 r, u8 g, u8 b, u8 a) {
    Gfx* gfx = gfxCtx->overlay.p; // (the HUD list, written directly: no frame-interpolation record needed for 2D)
    gDPPipeSync(gfx++);
    gDPSetCombineMode(gfx++, G_CC_PRIMITIVE, G_CC_PRIMITIVE);
    gDPSetPrimColor(gfx++, 0, 0, r, g, b, a);
    gDPFillWideRectangle(gfx++, (s32)x0, (s32)y0, (s32)x1, (s32)y1);
    gfxCtx->overlay.p = gfx;
}

static void Panel(GraphicsContext* gfxCtx, f32 x0, f32 y0, f32 x1, f32 y1, u8 r, u8 g, u8 b, u8 a) {
    Rect(gfxCtx, x0 + 3, y0, x1 - 3, y1, r, g, b, a);
    Rect(gfxCtx, x0, y0 + 3, x0 + 3, y1 - 3, r, g, b, a);
    Rect(gfxCtx, x1 - 3, y0 + 3, x1, y1 - 3, r, g, b, a);
}

static void Icon(GraphicsContext* gfxCtx, void* tex, f32 cx, f32 cy, f32 size, u8 alpha) {
    if (tex == nullptr) {
        return;
    }
    Gfx* gfx = gfxCtx->overlay.p;
    gDPPipeSync(gfx++);
    gDPSetCombineMode(gfx++, G_CC_MODULATERGBA_PRIM, G_CC_MODULATERGBA_PRIM);
    gDPSetPrimColor(gfx++, 0, 0, 255, 255, 255, alpha);
    gDPLoadTextureBlock(gfx++, tex, G_IM_FMT_RGBA, G_IM_SIZ_32b, 32, 32, 0, G_TX_NOMIRROR | G_TX_CLAMP,
                        G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD, G_TX_NOLOD);
    const s32 x0 = (s32)((cx - size / 2) * 4), y0 = (s32)((cy - size / 2) * 4);
    const s32 x1 = (s32)((cx + size / 2) * 4), y1 = (s32)((cy + size / 2) * 4);
    const s32 d = (s32)((32.0f / size) * 1024.0f);
    gSPWideTextureRectangle(gfx++, x0, y0, x1, y1, G_TX_RENDERTILE, 0, 0, d, d);
    gfxCtx->overlay.p = gfx;
}

static void Digit(GraphicsContext* gfxCtx, int d, f32 x, f32 y, f32 size, u8 alpha) {
    Gfx* gfx = gfxCtx->overlay.p;
    gDPPipeSync(gfx++);
    gDPSetCombineMode(gfx++, G_CC_MODULATEIA_PRIM, G_CC_MODULATEIA_PRIM);
    gDPSetPrimColor(gfx++, 0, 0, 255, 255, 255, alpha);
    gDPLoadTextureBlock(gfx++, (void*)_gAmmoDigit0Tex[d], G_IM_FMT_IA, G_IM_SIZ_8b, 8, 8, 0, G_TX_NOMIRROR | G_TX_CLAMP,
                        G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD, G_TX_NOLOD);
    const s32 dd = (s32)((8.0f / size) * 1024.0f);
    gSPWideTextureRectangle(gfx++, (s32)(x * 4), (s32)(y * 4), (s32)((x + size) * 4), (s32)((y + size) * 4),
                            G_TX_RENDERTILE, 0, 0, dd, dd);
    gfxCtx->overlay.p = gfx;
}

// Tinted I8 texture (colour = primitive, alpha = texel x primitive alpha): the badge font and the round caps
static void TintedTex(GraphicsContext* gfxCtx, const void* tex, int w, int h, f32 x0, f32 y0, f32 x1, f32 y1, s32 s,
                      s32 t, s32 dsdx, s32 dtdy, u8 r, u8 g, u8 b, u8 a) {
    Gfx* gfx = gfxCtx->overlay.p;
    gDPPipeSync(gfx++);
    gDPSetTextureFilter(gfx++, G_TF_BILERP);
    gDPSetCombineLERP(gfx++, 0, 0, 0, PRIMITIVE, TEXEL0, 0, PRIMITIVE, 0, 0, 0, 0, PRIMITIVE, TEXEL0, 0, PRIMITIVE, 0);
    gDPSetPrimColor(gfx++, 0, 0, r, g, b, a);
    gDPLoadTextureBlock(gfx++, (void*)tex, G_IM_FMT_I, G_IM_SIZ_8b, w, h, 0, G_TX_NOMIRROR | G_TX_CLAMP,
                        G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD, G_TX_NOLOD);
    gSPWideTextureRectangle(gfx++, (s32)(x0 * 4), (s32)(y0 * 4), (s32)(x1 * 4), (s32)(y1 * 4), G_TX_RENDERTILE, s, t,
                            dsdx, dtdy);
    gfxCtx->overlay.p = gfx;
}

// Fonts: DejaVu Sans Bold / Serif Bold / Serif baked by tools/gen_ze_font.py (ZeFont.inc), expanded to I8
// textures on first use. Printable ASCII; sizes are the cell height in screen units (capitals are 18/32 of it).
#include "ZeFont.inc"
struct ZeFont {
    const ZeFontSrc* src;
    std::vector<u8> tex; // count cells of cell x cell, I8
};
static ZeFont sFontSans{ &kZeFontSans, {} };
static ZeFont sFontSerif{ &kZeFontSerif, {} };
static ZeFont sFontBody{ &kZeFontBody, {} };
enum ZeAlign { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT };

static int GlyphIndex(char c) {
    return (c >= 32 && c < 127) ? c - 32 : -1;
}

static void BakeFont(ZeFont& f) {
    if (!f.tex.empty()) {
        return;
    }
    const ZeFontSrc& s = *f.src;
    const int n = s.cell * s.cell;
    f.tex.assign((size_t)s.count * n, 0);
    for (int i = 0; i < s.count; i++) {
        u8* out = &f.tex[(size_t)i * n];
        int p = 0;
        for (const char* c = s.glyphs[i]; *c != 0 && p < n; c++) {
            if (*c >= 'g') {
                p += *c - 'g' + 2; // a run of blank pixels
            } else {
                out[p++] = (u8)((*c >= 'a' ? *c - 'a' + 10 : *c - '0') * 17);
            }
        }
    }
}

static f32 TextWidth(ZeFont& f, const std::string& s, f32 size) {
    const f32 k = size / f.src->cell;
    f32 w = 0;
    for (char c : s) {
        const int i = GlyphIndex(c);
        if (i >= 0) {
            w += f.src->adv[i] * k;
        }
    }
    return w;
}

// a line of text, `baseline` its baseline
static void Text(GraphicsContext* g, ZeFont& f, const std::string& s, f32 x, f32 baseline, f32 size, u8 r, u8 gg,
                 u8 b, u8 a, int align = ALIGN_LEFT) {
    BakeFont(f);
    const ZeFontSrc& src = *f.src;
    const f32 k = size / src.cell;
    const s32 d = (s32)(1024.0f / k);
    const int n = src.cell * src.cell;
    f32 pen = x;
    if (align != ALIGN_LEFT) {
        const f32 w = TextWidth(f, s, size);
        pen -= align == ALIGN_CENTER ? w / 2 : w;
    }
    for (char c : s) {
        const int i = GlyphIndex(c);
        if (i < 0) {
            continue;
        }
        if (c != ' ') {
            const f32 x0 = pen - src.pad * k, y0 = baseline - src.base * k;
            TintedTex(g, &f.tex[(size_t)i * n], src.cell, src.cell, x0, y0, x0 + src.cell * k, y0 + src.cell * k, 0, 0,
                      d, d, r, gg, b, a);
        }
        pen += src.adv[i] * k;
    }
}

// text centred on a point (the middle of its capitals)
static void TextCentred(GraphicsContext* g, ZeFont& f, const std::string& s, f32 cx, f32 cy, f32 size, u8 r, u8 gg,
                        u8 b, u8 a) {
    Text(g, f, s, cx, cy + f.src->capHeight * (size / f.src->cell) / 2, size, r, gg, b, a, ALIGN_CENTER);
}

// words wrapped to lines no wider than maxW
static std::vector<std::string> WrapText(ZeFont& f, const std::string& s, f32 size, f32 maxW) {
    std::vector<std::string> lines;
    std::string line, word;
    auto flushWord = [&]() {
        if (word.empty()) {
            return;
        }
        const std::string tryLine = line.empty() ? word : line + " " + word;
        if (!line.empty() && TextWidth(f, tryLine, size) > maxW) {
            lines.push_back(line);
            line = word;
        } else {
            line = tryLine;
        }
        word.clear();
    };
    for (char c : s) {
        if (c == ' ' || c == '\n') {
            flushWord();
            if (c == '\n') {
                lines.push_back(line);
                line.clear();
            }
        } else {
            word += c;
        }
    }
    flushWord();
    if (!line.empty()) {
        lines.push_back(line);
    }
    return lines;
}

// a soft-edged disc, for round ends
alignas(8) static u8 sDiscTex[32 * 32];
static void BakeDisc() {
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            const f32 dx = x + 0.5f - 16, dy = y + 0.5f - 16;
            sDiscTex[y * 32 + x] = (u8)(std::clamp(15.5f - sqrtf(dx * dx + dy * dy), 0.0f, 1.0f) * 255);
        }
    }
}

// a pill: round ends, straight middle
static void Pill(GraphicsContext* g, f32 x0, f32 y0, f32 x1, f32 y1, u8 r, u8 gg, u8 b, u8 a) {
    BakeDisc();
    const f32 h = y1 - y0, rad = h / 2;
    const s32 d = (s32)(32.0f / h * 1024.0f);
    TintedTex(g, sDiscTex, 32, 32, x0, y0, x0 + rad, y1, 0, 0, d, d, r, gg, b, a);
    if (x1 - x0 > h) {
        TintedTex(g, sDiscTex, 32, 32, x0 + rad, y0, x1 - rad, y1, 16 << 5, 0, 0, d, r, gg, b, a);
    }
    TintedTex(g, sDiscTex, 32, 32, x1 - rad, y0, x1, y1, 16 << 5, 0, d, d, r, gg, b, a);
}

// The button that opens the item bar, by the name of what it is mapped to (controller first when one is connected,
// else the keyboard key), shortened to fit the badge. Looked up once a second.
static std::string ShortButtonName(const std::string& name) {
    std::string up;
    for (char c : name) {
        if ((unsigned char)c < 0x80) { // (drops the menu's icon glyphs)
            up += (char)toupper((unsigned char)c);
        }
    }
    while (!up.empty() && up.front() == ' ') {
        up.erase(up.begin());
    }
    while (!up.empty() && up.back() == ' ') {
        up.pop_back();
    }
    static const std::pair<const char*, const char*> kShort[] = {
        { "SPACE", "SPC" },     { "RETURN", "ENT" },     { "ENTER", "ENT" },      { "ESCAPE", "ESC" },
        { "BACKSPACE", "BKS" }, { "LEFT SHIFT", "LSH" }, { "RIGHT SHIFT", "RSH" }, { "LEFT CTRL", "LCT" },
        { "RIGHT CTRL", "RCT" }, { "LEFT ALT", "LALT" }, { "RIGHT ALT", "RALT" }, { "CAPS LOCK", "CAPS" },
        { "LEFT", "<" },        { "RIGHT", ">" },        { "UP", "^" },          { "DOWN", "v" },
        { "LEFT STICK", "LS" }, { "RIGHT STICK", "RS" },
    };
    for (const auto& [from, to] : kShort) {
        if (up == from) {
            return to;
        }
    }
    if (up.size() > 4) {
        const size_t sp = up.rfind(' ');
        up = (sp != std::string::npos && sp + 1 < up.size()) ? up.substr(0, 1) + up.substr(sp + 1, 2) : up.substr(0, 3);
    }
    std::string out;
    for (char c : up) {
        if (c != ' ' && GlyphIndex(c) >= 0) {
            out += c;
        }
    }
    return out;
}

static std::string sBarButton = "R";
static int sBarButtonCheck = 0;
static const std::string& ItemBarButtonName() {
    if (--sBarButtonCheck > 0) {
        return sBarButton;
    }
    sBarButtonCheck = 60;
    auto deck = Ship::Context::GetRawInstance()->GetControlDeck();
    auto pad = deck != nullptr ? deck->GetControllerByPort(0) : nullptr;
    auto button = pad != nullptr ? pad->GetButton(BTN_R) : nullptr;
    if (button == nullptr) {
        return sBarButton;
    }
    const bool gamepad = !deck->GetConnectedPhysicalDeviceManager()->GetConnectedSDLGamepadsForPort(0).empty();
    std::string chosen, fallback;
    for (const auto& [id, mapping] : button->GetAllButtonMappings()) {
        const std::string name = ShortButtonName(mapping->GetPhysicalInputName());
        if (name.empty()) {
            continue;
        }
        const bool isPad = mapping->GetPhysicalDeviceType() == Ship::PhysicalDeviceType::SDLGamepad;
        if (isPad == gamepad && chosen.empty()) {
            chosen = name;
        }
        if (fallback.empty()) {
            fallback = name;
        }
    }
    sBarButton = !chosen.empty() ? chosen : !fallback.empty() ? fallback : "R";
    return sBarButton;
}

static int AmmoOf(u8 item) {
    switch (item) {
        case ITEM_STICK:
        case ITEM_NUT:
        case ITEM_BOMB:
        case ITEM_SLINGSHOT:
        case ITEM_BOMBCHU:
        case ITEM_BEAN:
            return AMMO(item);
        case ITEM_BOW:
        case ITEM_BOW_ARROW_FIRE:
        case ITEM_BOW_ARROW_ICE:
        case ITEM_BOW_ARROW_LIGHT:
            return AMMO(ITEM_BOW);
        default:
            return -1;
    }
}

// The mod's own art (tools/pause_art/bake.py -> <game>/zengine/ui/zeui/<name>): RGBA32 textures loaded at a small
// N64-sized nominal size (the files carry the scale up to their full size, as HD texture packs do).
struct UiTex {
    const char* path;
    int w, h; // nominal size
};
static const UiTex kUiHudBox = { "__OTR__zeui/hud_box", 32, 32 };            // 192 px: the box is 160 of them
// the keys (button glyphs): light keys, 96 px tall inside an 8 px margin; shoulder keys arched, in three widths
static const UiTex kUiKeyShoulder[3] = { { "__OTR__zeui/key_sh1", 54, 28 },
                                         { "__OTR__zeui/key_sh2", 69, 28 },
                                         { "__OTR__zeui/key_sh3", 86, 28 } };
static const f32 kKeyShoulderW[3] = { 200.0f / 96.0f, 260.0f / 96.0f, 328.0f / 96.0f }; // key widths, in heights
static const UiTex kUiKeyFace = { "__OTR__zeui/key_face", 28, 28 };

// a UI picture stretched over (x0, y0)-(x1, y1); `strips` x `strips` pieces keep a large one exact (each piece starts
// on its own texel, so the texture-step rounding never adds up across the screen)
static void DrawUi(GraphicsContext* g, const UiTex& t, f32 x0, f32 y0, f32 x1, f32 y1, u8 a, int strips = 1) {
    Gfx* gfx = g->overlay.p;
    gDPPipeSync(gfx++);
    gDPSetTextureFilter(gfx++, G_TF_BILERP);
    gDPSetCombineMode(gfx++, G_CC_MODULATERGBA_PRIM, G_CC_MODULATERGBA_PRIM);
    gDPSetPrimColor(gfx++, 0, 0, 255, 255, 255, a);
    gDPLoadTextureBlock(gfx++, (void*)t.path, G_IM_FMT_RGBA, G_IM_SIZ_32b, t.w, t.h, 0, G_TX_NOMIRROR | G_TX_CLAMP,
                        G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK, G_TX_NOLOD, G_TX_NOLOD);
    const f32 sw = (x1 - x0) / strips, sh = (y1 - y0) / strips;
    const s32 ds = (s32)lroundf(t.w / (x1 - x0) * 1024.0f), dt = (s32)lroundf(t.h / (y1 - y0) * 1024.0f);
    for (int j = 0; j < strips; j++) {
        for (int i = 0; i < strips; i++) {
            const f32 px = x0 + i * sw, py = y0 + j * sh;
            const s32 s0 = (s32)lroundf((f32)i / strips * t.w * 32.0f), t0 = (s32)lroundf((f32)j / strips * t.h * 32.0f);
            gSPWideTextureRectangle(gfx++, (s32)lroundf(px * 4), (s32)lroundf(py * 4), (s32)lroundf((px + sw) * 4),
                                    (s32)lroundf((py + sh) * 4), G_TX_RENDERTILE, s0, t0, ds, dt);
        }
    }
    g->overlay.p = gfx;
}

// A button glyph: a light key with the button's name in dark letters, `h` tall. Shoulder buttons (L, R) get the
// arched shoulder key, the others a round key; a name too long for the key's shape takes a wider shoulder key.
static f32 KeyLetterSize(f32 h) {
    return h * 0.49f * kZeFontSans.cell / kZeFontSans.capHeight;
}

static int KeyShape(const std::string& name, f32 h, bool shoulder) { // -1: round, else the shoulder key's width
    const f32 tw = TextWidth(sFontSans, name, KeyLetterSize(h));
    if (!shoulder && tw <= h * 0.58f) {
        return -1;
    }
    for (int k = 0; k < 3; k++) {
        if (tw + h * 0.9f <= kKeyShoulderW[k] * h) {
            return k;
        }
    }
    return 2;
}

static f32 GlyphWidth(const std::string& name, f32 h, bool shoulder = false) {
    const int k = KeyShape(name, h, shoulder);
    return k < 0 ? h : kKeyShoulderW[k] * h;
}

static f32 ButtonGlyph(GraphicsContext* g, const std::string& name, f32 cx, f32 cy, f32 h, u8 a,
                       bool shoulder = false) {
    const int k = KeyShape(name, h, shoulder);
    const f32 px = h / 96.0f; // the art's pixels at this size
    f32 w, ty = cy;
    if (k < 0) {
        w = h;
        DrawUi(g, kUiKeyFace, cx - 56 * px, cy - 56 * px, cx + 56 * px, cy + 56 * px, a);
    } else {
        w = kKeyShoulderW[k] * h;
        const f32 half = (w + 16 * px) / 2;
        DrawUi(g, kUiKeyShoulder[k], cx - half, cy - 56 * px, cx + half, cy + 56 * px, a);
        ty = cy + h * 0.08f; // (the arch: the letter sits a little low)
    }
    TextCentred(g, sFontSans, name, cx, ty, KeyLetterSize(h), 24, 26, 34, a);
    return w;
}

// The equipped item in a framed box at the top right (navy glass in a fine gold edge), the button that opens the item
// bar on a glyph over its top edge; in place of the round C-down button (hidden through its cosmetic setting).
static void DrawItemBox(PlayState* play) {
    const u8 alpha = (u8)std::clamp<int>(play->interfaceCtx.cDownAlpha, 0, 255);
    if (alpha == 0 || play->pauseCtx.state != 0) {
        return;
    }
    GraphicsContext* g = play->state.gfxCtx;
    Gfx_SetupDL_39Overlay(g);
    const f32 cx = OTRGetDimensionFromRightEdge(SCREEN_WIDTH - 34.0f);
    const f32 cy = 46.0f;
    const f32 box = 32.0f, art = box * 192.0f / 160.0f;
    DrawUi(g, kUiHudBox, cx - art / 2, cy - art / 2 + 0.6f, cx + art / 2, cy + art / 2 + 0.6f, alpha);
    const u8 item = gSaveContext.equips.buttonItems[2];
    if (item != ITEM_NONE && item < ARRAY_COUNT(gItemIcons)) {
        Icon(g, gItemIcons[item], cx, cy, 27.0f, alpha);
        const int ammo = AmmoOf(item);
        if (ammo >= 0) {
            const std::string n = std::to_string(ammo);
            const f32 ts = 5.6f * kZeFontSans.cell / kZeFontSans.capHeight;
            Text(g, sFontSans, n, cx + 14.0f + 0.4f, cy + 14.2f + 0.5f, ts, 0, 0, 0, (u8)(alpha * 0.85f), ALIGN_RIGHT);
            Text(g, sFontSans, n, cx + 14.0f, cy + 14.2f, ts, 150, 240, 120, alpha, ALIGN_RIGHT);
        }
    }
    const f32 keyH = box * 0.30f;
    ButtonGlyph(g, ItemBarButtonName(), cx, cy - box / 2 - box * 0.08f - keyH / 2, keyH, alpha, true);
}

// Navi in the D-pad's right slot (D-pad Right calls her, as in the remake), glowing brighter and pulsing when she
// has something to say. Own art: a light with wings, made here.
alignas(8) static u8 sNaviTex[32 * 32 * 4];
static void BakeNavi() {
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    auto wing = [](f32 x, f32 y, f32 cx, f32 cy, f32 rx, f32 ry, f32 ang) {
        const f32 c = cosf(ang), s = sinf(ang);
        const f32 u = ((x - cx) * c + (y - cy) * s) / rx, v = (-(x - cx) * s + (y - cy) * c) / ry;
        return std::clamp((1.0f - (u * u + v * v)) * 3.0f, 0.0f, 1.0f);
    };
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            const f32 fx = x + 0.5f - 16, fy = y + 0.5f - 16;
            const f32 d = sqrtf(fx * fx + fy * fy);
            const f32 core = std::clamp(1.0f - (d - 3.5f) / 2.5f, 0.0f, 1.0f);
            const f32 halo = powf(std::clamp(1.0f - d / 15.5f, 0.0f, 1.0f), 1.1f);
            const f32 w = std::max(std::max(wing(fx, fy, -7.0f, -5.0f, 7.0f, 3.2f, 0.55f), wing(fx, fy, 7.0f, -5.0f, 7.0f, 3.2f, -0.55f)),
                                   std::max(wing(fx, fy, -5.5f, 4.5f, 4.6f, 2.4f, -0.45f), wing(fx, fy, 5.5f, 4.5f, 4.6f, 2.4f, 0.45f)));
            f32 r = 110, gg = 185, b = 255, a = std::min(1.0f, halo * 1.15f);
            r += (225 - r) * w * 0.7f;
            gg += (242 - gg) * w * 0.7f;
            b += (255 - b) * w * 0.7f;
            a = std::max(a, w * 0.6f);
            r += (255 - r) * core;
            gg += (255 - gg) * core;
            b += (255 - b) * core;
            a = std::max(a, core);
            u8* p = &sNaviTex[(y * 32 + x) * 4];
            p[0] = (u8)r;
            p[1] = (u8)gg;
            p[2] = (u8)b;
            p[3] = (u8)(a * 255);
        }
    }
}

static void DrawNavi(PlayState* play) {
    const int mode = CVarGetInteger("gZeldaEngine.HudMode", 0);
    if (mode >= 2 || play->pauseCtx.state != 0 || play->csCtx.state != CS_STATE_IDLE) {
        return;
    }
    InterfaceContext* ic = &play->interfaceCtx;
    const bool calling = ic->naviCalling != 0;
    const int alpha = calling ? std::max<int>(ic->dpadRightAlpha, 230) : ic->dpadRightAlpha;
    if (alpha <= 0) {
        return;
    }
    // the D-pad's right slot (z_parameter.c: slot offset {23, 8}, 16 wide), centred
    const int type = CVarGetInteger(CVAR_COSMETIC("HUD.Dpad.PosType"), 0);
    const f32 px = CVarGetInteger(CVAR_COSMETIC("HUD.Dpad.PosX"), 0) + 23 + 8.0f;
    const f32 py = CVarGetInteger(CVAR_COSMETIC("HUD.Dpad.PosY"), 0) + 8 + 8.0f;
    f32 x;
    if (type == 1) {
        x = OTRGetDimensionFromLeftEdge(px);
    } else if (type == 2) {
        x = OTRGetDimensionFromRightEdge(px);
    } else if (type == 3) {
        x = px;
    } else {
        return; // (the original spot or hidden)
    }
    BakeNavi();
    GraphicsContext* g = play->state.gfxCtx;
    Gfx_SetupDL_39Overlay(g);
    const f32 pulse = calling ? 0.5f + 0.5f * sinf(play->gameplayFrames * 0.35f) : 0.0f;
    const f32 size = 19.0f + 5.0f * pulse;
    Icon(g, sNaviTex, x, py, size, (u8)std::clamp<int>((int)(alpha * (calling ? 1.0f : 0.9f)), 0, 255));
}

static void Chevron(GraphicsContext* g, f32 x, f32 y, int dir, u8 a) {
    for (int i = 0; i < 4; i++) {
        const f32 w = 4.0f - (f32)i;
        const f32 px = x + (f32)(dir * i);
        Rect(g, px - 0.5f, y - w, px + 0.5f, y + w, 240, 240, 240, a);
    }
}

static void DrawRow(PlayState* play) {
    const float target = sShown != ROW_NONE ? 1.0f : 0.0f;
    sOpen += (target - sOpen) * 0.35f;
    if (sOpen < 0.01f && sShown == ROW_NONE) {
        sOpen = 0.0f;
        gMergeShipOverlayBlur = 0.0f;
        return;
    }
    gMergeShipOverlayBlur = 0.95f * sOpen; // the whole picture out of focus behind the row
    GraphicsContext* g = play->state.gfxCtx;
    Gfx_SetupDL_39Overlay(g);
    // and darkened
    Rect(g, OTRGetDimensionFromLeftEdge(0.0f), 0, OTRGetDimensionFromRightEdge(SCREEN_WIDTH), SCREEN_HEIGHT, 0, 0, 0,
         (u8)(120 * sOpen));
    const int n = (int)sEntries.size();
    if (n == 0) {
        return;
    }
    const f32 tile = 30.0f, gap = 9.0f;
    const f32 cx = SCREEN_WIDTH / 2.0f;
    const f32 cy = SCREEN_HEIGHT / 2.0f - 14.0f + (1.0f - sOpen) * 10.0f;
    const u8 a = (u8)(255 * sOpen);
    for (int k = -3; k <= 3; k++) {
        const int i = sSel + k;
        if (i < 0 || i >= n) {
            continue;
        }
        const f32 x = cx + k * (tile + gap);
        const bool chosen = k == 0;
        const f32 h = tile / 2;
        if (chosen) {
            Rect(g, x - h - 4, cy - h - 4, x + h + 4, cy + h + 4, 255, 255, 255, (u8)(36 * sOpen)); // glow
            Rect(g, x - h - 2, cy - h - 2, x + h + 2, cy + h + 2, 250, 250, 250, a);              // white border
            Rect(g, x - h, cy - h, x + h, cy + h, 26, 24, 22, a);
        } else {
            Rect(g, x - h - 1, cy - h - 1, x + h + 1, cy + h + 1, 80, 76, 70, (u8)(150 * sOpen));
            Rect(g, x - h, cy - h, x + h, cy + h, 14, 13, 12, (u8)(200 * sOpen));
        }
        const u8 item = sEntries[i].item;
        Icon(g, gItemIcons[item], x, cy - 1, chosen ? 28.0f : 24.0f, chosen ? a : (u8)(190 * sOpen));
        const int ammo = AmmoOf(item);
        if (ammo >= 0) {
            if (ammo >= 10) {
                Digit(g, (ammo / 10) % 10, x + 3, cy + 6, 8.0f, a);
            }
            Digit(g, ammo % 10, x + 9, cy + 6, 8.0f, a);
        }
        if (chosen) {
            if (i > 0) {
                Chevron(g, x - h - 9, cy, -1, a);
            }
            if (i < n - 1) {
                Chevron(g, x + h + 9, cy, 1, a);
            }
        }
    }
}

// The name of the key an N64 button is mapped to (the controller in use first), looked up once a second
static std::string MappedName(u16 n64Button, const char* fallback) {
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

// What A does now, in words (nothing for attacking or no action: no prompt then)
static const char* ActionWord(u16 action) {
    switch (action) {
        case DO_ACTION_CHECK:
            return "Check";
        case DO_ACTION_ENTER:
            return "Enter";
        case DO_ACTION_RETURN:
            return "Return";
        case DO_ACTION_OPEN:
            return "Open";
        case DO_ACTION_JUMP:
            return "Jump";
        case DO_ACTION_DIVE:
            return "Dive";
        case DO_ACTION_FASTER:
            return "Faster";
        case DO_ACTION_THROW:
            return "Throw";
        case DO_ACTION_CLIMB:
            return "Climb";
        case DO_ACTION_DROP:
            return "Drop";
        case DO_ACTION_DOWN:
            return "Down";
        case DO_ACTION_SAVE:
            return "Save";
        case DO_ACTION_SPEAK:
            return "Speak";
        case DO_ACTION_GRAB:
            return "Grab";
        case DO_ACTION_STOP:
            return "Stop";
        case DO_ACTION_PUTAWAY:
            return "Put away";
        case DO_ACTION_REEL:
            return "Reel in";
        default:
            return nullptr;
    }
}

// The A button's action beside Link's head (as the remake shows it): its key and the word, fading in and out
static u16 sPromptAction = DO_ACTION_NONE;
static f32 sPromptFade = 0.0f;
static void DrawActionPrompt(PlayState* play) {
    if (play->pauseCtx.state != 0 || play->frameAdvCtx.enabled) {
        return;
    }
    Player* player = GET_PLAYER(play);
    if (player == nullptr) {
        return;
    }
    const u16 action = play->interfaceCtx.unk_1F0;
    const u8 hud = (u8)std::clamp<int>(play->interfaceCtx.aAlpha, 0, 255);
    const bool show = ActionWord(action) != nullptr && Message_GetState(&play->msgCtx) == TEXT_STATE_NONE &&
                      play->csCtx.state == CS_STATE_IDLE && hud > 0;
    if (show) {
        sPromptAction = action;
    }
    sPromptFade = std::clamp(sPromptFade + (show ? 0.2f : -0.2f), 0.0f, 1.0f);
    const char* word = ActionWord(sPromptAction);
    if (sPromptFade <= 0.0f || word == nullptr) {
        return;
    }
    Vec3f head = player->actor.focus.pos;
    head.y += 10.0f;
    Vec3f proj;
    f32 w;
    SkinMatrix_Vec3fMtxFMultXYZW(&play->viewProjectionMtxF, &head, &proj, &w);
    if (w < 1.0f) {
        return;
    }
    const f32 left = OTRGetDimensionFromLeftEdge(0.0f), right = OTRGetDimensionFromRightEdge((f32)SCREEN_WIDTH);
    const f32 sx = left + (proj.x / w + 1.0f) * 0.5f * (right - left);
    const f32 sy = (1.0f - proj.y / w) * 0.5f * (f32)SCREEN_HEIGHT;
    const f32 rise = (1.0f - sPromptFade) * 4.0f; // (it floats up as it appears)
    const u8 a = (u8)(sPromptFade * 255.0f * std::min(1.0f, hud / 255.0f));
    GraphicsContext* g = play->state.gfxCtx;
    Gfx_SetupDL_39Overlay(g);
    const f32 keyH = 11.0f;
    const std::string key = MappedName(BTN_A, "A");
    const f32 kw = GlyphWidth(key, keyH);
    const f32 kx = std::clamp(sx + 14.0f + kw / 2, left + kw, right - 60.0f);
    const f32 ky = std::clamp(sy - 4.0f + rise, 16.0f, (f32)SCREEN_HEIGHT - 16.0f);
    ButtonGlyph(g, key, kx, ky, keyH, a);
    const f32 ts = 6.6f * kZeFontSans.cell / kZeFontSans.capHeight;
    const f32 tx = kx + kw / 2 + 4.0f, base = ky + 3.3f;
    Text(g, sFontSans, word, tx + 0.6f, base + 0.7f, ts, 0, 0, 0, (u8)(a * 0.75f));
    Text(g, sFontSans, word, tx, base, ts, 255, 255, 255, a);
}

static void Draw(PlayState* play) {
    DrawActionPrompt(play);
    DrawItemBox(play);
    DrawNavi(play);
    DrawRow(play);
}

// The mod's button layout on a new file
static void SetUpButtons(PlayState* play) {
    gSaveContext.equips.buttonItems[1] = ITEM_NONE; // C-left / C-right: no longer item slots
    gSaveContext.equips.buttonItems[3] = ITEM_NONE;
    gSaveContext.equips.cButtonSlots[0] = 0xFF;
    gSaveContext.equips.cButtonSlots[2] = 0xFF;
    if (INV_CONTENT(ITEM_SLINGSHOT) == ITEM_SLINGSHOT) {
        gSaveContext.equips.buttonItems[2] = ITEM_SLINGSHOT; // the item button starts with the slingshot
        gSaveContext.equips.cButtonSlots[1] = SLOT_SLINGSHOT;
    }
    if (INV_CONTENT(ITEM_LENS) == ITEM_LENS) {
        gSaveContext.equips.buttonItems[4] = ITEM_LENS; // D-pad up
        gSaveContext.equips.cButtonSlots[3] = SLOT_LENS;
    }
    if (gSaveContext.inventory.items[SLOT_OCARINA] != ITEM_NONE) {
        gSaveContext.equips.buttonItems[6] = gSaveContext.inventory.items[SLOT_OCARINA]; // D-pad left: the ocarina owned
        gSaveContext.equips.cButtonSlots[5] = SLOT_OCARINA;
    }
    if (MergeShip_HasTransformationMask(3)) {
        gSaveContext.equips.buttonItems[5] = ITEM_MM_MASK_DEKU; // D-pad down: tap toggles it, hold opens the masks
        gSaveContext.equips.cButtonSlots[4] = 0xFF;
    }
    gSaveContext.equips.buttonItems[7] = ITEM_NONE; // D-pad right: Navi
    gSaveContext.equips.cButtonSlots[6] = 0xFF;
    for (u16 b = 1; b < 8; b++) {
        Interface_LoadItemIcon1(play, b);
    }
}

static void Register() {
    // the HUD for this scheme: D-pad items on, C-left/C-right hidden (first run of the mod's folder)
    if (CVarGetInteger(CVAR_ENHANCEMENT("DpadEquips"), -1) == -1) {
        CVarSetInteger(CVAR_ENHANCEMENT("DpadEquips"), 1);
    }
    // the remake's layout (from its screenshots): hearts and magic top left with the D-pad under them, the item in a
    // framed box top right (DrawItemBox), no round C/B buttons, the minimap bottom right. Set once; changeable after.
    if (CVarGetInteger("gZeldaEngine.HudLayout", 0) < 4) {
        CVarSetInteger(CVAR_COSMETIC("HUD.CLeftButton.PosType"), 4); // 4: Hidden
        CVarSetInteger(CVAR_COSMETIC("HUD.CRightButton.PosType"), 4);
        CVarSetInteger(CVAR_COSMETIC("HUD.CDownButton.PosType"), 4);
        CVarSetInteger(CVAR_COSMETIC("HUD.BButton.PosType"), 4);
        CVarSetInteger(CVAR_COSMETIC("HUD.Dpad.PosType"), 1); // 1: anchored to the left edge
        CVarSetInteger(CVAR_COSMETIC("HUD.Dpad.PosX"), 30);
        CVarSetInteger(CVAR_COSMETIC("HUD.Dpad.PosY"), 64); // just under the magic meter
        CVarSetInteger(CVAR_COSMETIC("HUD.AButton.PosType"), 3); // 3: no anchor (N64 space, centred)
        CVarSetInteger(CVAR_COSMETIC("HUD.AButton.PosX"), 160);
        CVarSetInteger(CVAR_COSMETIC("HUD.AButton.PosY"), 214);
        CVarSetInteger(CVAR_COSMETIC("HUD.CUpButton.PosType"), 4); // Navi: drawn in the D-pad's right slot instead
        CVarSetInteger("gZeldaEngine.HudLayout", 4);
    }
    if (CVarGetInteger("gZeldaEngine.HudLayout", 0) < 5) {
        // the A button's action floats beside Link instead (DrawActionPrompt)
        CVarSetInteger(CVAR_COSMETIC("HUD.AButton.PosType"), 4);
        CVarSetInteger("gZeldaEngine.HudLayout", 5);
    }
    gMergeShipInputFilter = InputFilter;
    gMergeShipInterfaceDrawEnd = Draw;
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnPlayDrawBegin>([]() { ApplyHudMode(); });
}

} // namespace ZeControls
