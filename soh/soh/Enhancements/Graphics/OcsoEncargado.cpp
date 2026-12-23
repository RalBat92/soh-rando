#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/ResourceManagerHelpers.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "src/overlays/actors/ovl_En_Ossan/z_en_ossan.h"
extern PlayState* gPlayState;
void EnOssan_DrawPotionShopkeeper(Actor* thisx, PlayState* play);
}

// Potion shopkeeper from Ral_OCSO_SoH.o2r: when Link is a child, the clean-shaven skeleton is drawn instead.

static const char sChildSkelPath[] = "objects/ral_ocso/skel_nino";
static const char sChildSkelName[] = "__OTR__objects/ral_ocso/skel_nino";

static void OcsoEncargado_Draw(Actor* thisx, PlayState* play) {
    EnOssan* ossan = (EnOssan*)thisx;
    void** original = ossan->skelAnime.skeleton;

    if (LINK_IS_CHILD) {
        SkeletonHeader* header = ResourceMgr_LoadSkeletonByName(sChildSkelName, NULL);
        if (header != NULL && header->limbCount + 1 == ossan->skelAnime.limbCount) {
            ossan->skelAnime.skeleton = (void**)SEGMENTED_TO_VIRTUAL(header->segment);
        }
    }

    EnOssan_DrawPotionShopkeeper(thisx, play);
    ossan->skelAnime.skeleton = original;
}

static void RegisterOcsoEncargado() {
    COND_ID_HOOK(OnActorUpdate, ACTOR_EN_OSSAN, ResourceMgr_FileExists(sChildSkelPath), [](void* actorRef) {
        Actor* actor = (Actor*)actorRef;
        if (actor->draw == EnOssan_DrawPotionShopkeeper) {
            actor->draw = OcsoEncargado_Draw;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterOcsoEncargado, { CVAR_SETTING("AltAssets") });
