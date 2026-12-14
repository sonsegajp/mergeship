#include <libultraship/bridge/consolevariablebridge.h>
#include "2s2h/GameInteractor/GameInteractor.h"
#include "2s2h/ShipInit.hpp"
#include "2s2h/Rando/Rando.h"

extern "C" {
#include "overlays/actors/ovl_Bg_Umajump/z_bg_umajump.h"
}

#define CVAR_NAME "gEnhancements.Cutscenes.SkipMiscInteractions"
#define CVAR CVarGetInteger(CVAR_NAME, 0)

// Romani Ranch's "L-look! Isn't that your horse??" (Tatl, WEEKEVENTREG_89_20). The cutscene belongs to the type-2
// Bg_Umajump (the ranch's other Bg_Umajumps are the jump fences): match that actor and ITS csId, not the nearest
// Bg_Umajump and a fixed id 20 (the csId comes from the scene's cutscene list, so a fixed number missed it and the
// cutscene still played: BUG-0180). Always skipped in rando, like Epona's Song.
static BgUmajump* FindEponaReveal() {
    for (Actor* actor = gPlayState->actorCtx.actorLists[ACTORCAT_PROP].first; actor != nullptr; actor = actor->next) {
        if ((actor->id == ACTOR_BG_UMAJUMP) && (actor->params == BG_UMAJUMP_TYPE_2)) {
            return (BgUmajump*)actor;
        }
    }
    return nullptr;
}

void RegisterSkipEponaReveal() {
    COND_VB_SHOULD(VB_QUEUE_CUTSCENE, CVAR || IS_RANDO, {
        s16* csId = va_arg(args, s16*);

        if (gPlayState->sceneId != SCENE_F01) { // Romani Ranch
            return;
        }

        BgUmajump* bgUmajump = FindEponaReveal();
        if ((bgUmajump == nullptr) || (*csId == CS_ID_NONE) || (*csId != bgUmajump->dyna.actor.csId)) {
            return;
        }

        *should = false;
        SET_WEEKEVENTREG(WEEKEVENTREG_89_20);
        bgUmajump->dyna.actor.update = Actor_Noop;
    });
}

static RegisterShipInitFunc initFunc(RegisterSkipEponaReveal, { CVAR_NAME, "IS_RANDO" });
