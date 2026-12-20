#include <libultraship/bridge/consolevariablebridge.h>
#include "soh/frame_interpolation.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/ResourceManagerHelpers.h"

extern "C" {
#include "z64.h"
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "src/overlays/actors/ovl_En_Elf/z_en_elf.h"
extern PlayState* gPlayState;
}

// Navi drawn as a custom moth model from objects/ral_navi (Ral_Navi_Polilla_SoH.o2r). Other fairies are untouched.

static const char sNaviBodyPath[] = "objects/ral_navi/cuerpo";
static const char sNaviBodyDL[] = "__OTR__objects/ral_navi/cuerpo";
static const char sNaviWingUpperDL[] = "__OTR__objects/ral_navi/ala_sup";
static const char sNaviWingLowerDL[] = "__OTR__objects/ral_navi/ala_inf";

static s32 NaviPolilla_OverrideLimbDraw(PlayState* play, s32 limbIndex, Gfx** dList, Vec3f* pos, Vec3s* rot,
                                        void* thisx) {
    static Vec3f zeroVec = { 0.0f, 0.0f, 0.0f };
    EnElf* elf = (EnElf*)thisx;

    if (limbIndex == 4 || limbIndex == 7 || limbIndex == 11 || limbIndex == 14) {
        *dList = NULL;
    } else if (limbIndex == 8) {
        Vec3f center;
        f32 scale = ((Math_SinS(elf->timer * 4096) * 0.1f) + 1.0f) * 0.012f * 2.2f;

        scale *= CVarGetFloat(CVAR_COSMETIC("Fairies.Size"), 1.0f);
        scale *= elf->actor.scale.x * 124.99999f;
        Matrix_MultVec3f(&zeroVec, &center);

        // The color glow stays visible as a halo slightly behind the moth.
        Vec3f* eye = &GET_ACTIVE_CAM(play)->eye;
        Vec3f dir = { center.x - eye->x, center.y - eye->y, center.z - eye->z };
        f32 len = sqrtf(SQ(dir.x) + SQ(dir.y) + SQ(dir.z));
        if (len > 1.0f) {
            center.x += dir.x / len * 12.0f;
            center.y += dir.y / len * 12.0f;
            center.z += dir.z / len * 12.0f;
        }
        Matrix_Translate(center.x, center.y, center.z, MTXMODE_NEW);
        Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    }
    return false;
}

static void NaviPolilla_DrawMoth(EnElf* elf, PlayState* play, f32 alphaScale) {
    static const f32 sHingeY[2] = { 80.0f, 0.0f };
    static const f32 sBaseAngle[2] = { 0.12f, 0.22f };
    static const f32 sTilt[2] = { 0.18f, -0.10f };
    f32 scale = 0.0115f * CVarGetFloat(CVAR_COSMETIC("Fairies.Size"), 1.0f);
    f32 flap = Math_SinS(elf->timer * 0x1C00);
    s16 yaw = Camera_GetCamDirYaw(GET_ACTIVE_CAM(play)) + 0x8000 + (s16)(Math_SinS(elf->timer * 0x300) * 0x700);

    OPEN_DISPS(play->state.gfxCtx);

    Matrix_Translate(elf->actor.world.pos.x, elf->actor.world.pos.y, elf->actor.world.pos.z, MTXMODE_NEW);
    Matrix_RotateY(BINANG_TO_RAD(yaw), MTXMODE_APPLY);
    Matrix_RotateX(Math_SinS(elf->timer * 0x400) * 0.08f, MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, (Gfx*)sNaviBodyDL);

    Gfx_SetupDL_25Xlu(play->state.gfxCtx);
    gDPSetPrimColor(POLY_XLU_DISP++, 0, 0, 255, 255, 255, (u8)(200.0f * alphaScale));
    for (s32 wing = 0; wing < 2; wing++) {
        for (s32 side = 0; side < 2; side++) {
            f32 sign = side == 0 ? 1.0f : -1.0f;
            Matrix_Push();
            Matrix_Translate(sign * 95.0f, sHingeY[wing], -215.0f, MTXMODE_APPLY);
            Matrix_Scale(sign, 1.0f, 1.0f, MTXMODE_APPLY);
            Matrix_RotateY(sBaseAngle[wing] + 0.35f * (flap + 1.0f), MTXMODE_APPLY);
            Matrix_RotateZ(sTilt[wing], MTXMODE_APPLY);
            gSPMatrix(POLY_XLU_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
            gSPDisplayList(POLY_XLU_DISP++, (Gfx*)(wing == 0 ? sNaviWingUpperDL : sNaviWingLowerDL));
            Matrix_Pop();
        }
    }

    CLOSE_DISPS(play->state.gfxCtx);
}

// Same as EnElf_Draw, with the moth limb override and the moth model on top.
static void NaviPolilla_Draw(Actor* thisx, PlayState* play) {
    EnElf* elf = (EnElf*)thisx;
    Player* player = GET_PLAYER(play);

    // The light's own glow sprite toggles on and off as the moth body covers its center in the depth buffer.
    elf->lightInfoGlow.params.point.drawGlow = false;

    if ((elf->unk_2A8 == 8) || (elf->fairyFlags & 8)) {
        return;
    }
    if ((player->stateFlags1 & PLAYER_STATE1_FIRST_PERSON) && (kREG(90) >= elf->actor.projectedPos.z)) {
        return;
    }

    Gfx* dListHead = (Gfx*)Graph_Alloc(play->state.gfxCtx, sizeof(Gfx) * 4);
    s32 envAlpha = (elf->timer * 50) & 0x1FF;
    envAlpha = (envAlpha > 255) ? 511 - envAlpha : envAlpha;
    f32 alphaScale = elf->disappearTimer < 0 ? (elf->disappearTimer * (7.0f / 6000.0f)) + 1.0f : 1.0f;

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_27Xlu(play->state.gfxCtx);
    gSPSegment(POLY_XLU_DISP++, 0x08, (uintptr_t)dListHead);
    gDPPipeSync(dListHead++);
    // The halo uses the depth buffer so it stays behind the moth instead of covering it.
    gDPSetPrimColor(dListHead++, 0, 0x01, (u8)elf->innerColor.r, (u8)elf->innerColor.g, (u8)elf->innerColor.b,
                    (u8)(elf->innerColor.a * alphaScale * 0.6f));
    gDPSetRenderMode(dListHead++, G_RM_PASS, G_RM_ZB_CLD_SURF2);
    gSPEndDisplayList(dListHead++);
    gDPSetEnvColor(POLY_XLU_DISP++, (u8)elf->outerColor.r, (u8)elf->outerColor.g, (u8)elf->outerColor.b,
                   (u8)(envAlpha * alphaScale * 0.6f));
    POLY_XLU_DISP = SkelAnime_DrawSkeleton2(play, &elf->skelAnime, NaviPolilla_OverrideLimbDraw, NULL, elf,
                                            POLY_XLU_DISP);

    CLOSE_DISPS(play->state.gfxCtx);

    if (alphaScale > 0.3f) {
        NaviPolilla_DrawMoth(elf, play, alphaScale);
    }
}

static void RegisterNaviPolilla() {
    COND_ID_HOOK(OnActorInit, ACTOR_EN_ELF, ResourceMgr_FileExists(sNaviBodyPath), [](void* actorRef) {
        Actor* actor = (Actor*)actorRef;
        if (actor->params == FAIRY_NAVI && actor->draw != NULL) {
            actor->draw = NaviPolilla_Draw;
        }
    });
}

static RegisterShipInitFunc initFunc(RegisterNaviPolilla, { CVAR_SETTING("AltAssets") });
