#include "Doom.h"

#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ShipInit.hpp"
#include "soh/ShipUtils.h"
#include "soh/frame_interpolation.h"

extern "C" {
#include <z64.h>
#include "macros.h"
#include "functions.h"
#include "variables.h"
#include "seqcmd.h"
extern PlayState* gPlayState;
extern SaveContext gSaveContext;
void FrameInterpolation_RecordOpenChild(const void* a, int b);
void FrameInterpolation_RecordCloseChild(void);
}

namespace {

enum class DoomState { Idle, Pending, ToField, Cinematic, ToHouse, WakeUp };

std::atomic<DoomState> sState{ DoomState::Idle };
std::mutex sNameMutex;
std::string sSummoner;

s32 sFrame = 0;
bool sArrived = false;
s16 sCamId = CAM_ID_NONE;
s16 sQuakeIdx = -1;
Vec3f sOrigin;
Vec3f sForward;
Vec3f sHolePos;
Vec3f sOrbPos;
std::string sText;

// Cinematic timeline, in game frames (20 per second); about as long as Majora's Mask's moon crash.
constexpr s32 kCrackStart = 60;
constexpr s32 kOrbEmerge = 120;
constexpr s32 kSlowStart = 140;
constexpr s32 kNameShow = 165;
constexpr s32 kAscentStart = 260;
constexpr s32 kHoleOpen = 330;
constexpr s32 kSwallowStart = 470;
constexpr s32 kBlackout = 560;
constexpr s32 kEnd = 600;

constexpr s32 kRingSegments = 48;

struct Band {
    f32 inner, outer;
    Color_RGBA8 innerColor, outerColor;
};

std::vector<Vtx> sHoleVtx;
std::vector<Vtx> sOrbVtx;
std::vector<Vtx> sSwirlVtx;

f32 Lerp(f32 a, f32 b, f32 t) {
    return a + (b - a) * t;
}

f32 Progress(s32 frame, s32 start, s32 end) {
    if (frame <= start) {
        return 0.0f;
    }
    if (frame >= end) {
        return 1.0f;
    }
    f32 t = (f32)(frame - start) / (f32)(end - start);
    return t * t * (3.0f - 2.0f * t);
}

Vtx MakeVtx(f32 x, f32 y, Color_RGBA8 c) {
    Vtx v = {};
    v.v.ob[0] = (s16)x;
    v.v.ob[1] = (s16)y;
    v.v.ob[2] = 0;
    v.v.cn[0] = c.r;
    v.v.cn[1] = c.g;
    v.v.cn[2] = c.b;
    v.v.cn[3] = c.a;
    return v;
}

// Quads of 4 vertices: (inner a, outer a, outer b, inner b), radius 100 = scale 1.
void BuildDisc(std::vector<Vtx>& out, const std::vector<Band>& bands, bool swirl) {
    out.clear();
    for (const Band& band : bands) {
        for (s32 i = 0; i < kRingSegments; i++) {
            f32 a0 = (f32)i / kRingSegments * 2.0f * (f32)M_PI;
            f32 a1 = (f32)(i + 1) / kRingSegments * 2.0f * (f32)M_PI;
            Color_RGBA8 in0 = band.innerColor, out0 = band.outerColor;
            Color_RGBA8 in1 = band.innerColor, out1 = band.outerColor;
            if (swirl) {
                // Three spiral arms: brightness follows the angle, shifted with the radius.
                auto arm = [](f32 angle) { return (u8)(255.0f * (0.5f + 0.5f * sinf(angle * 3.0f))); };
                in0.a = (u8)(in0.a * arm(a0) / 255);
                in1.a = (u8)(in1.a * arm(a1) / 255);
                out0.a = (u8)(out0.a * arm(a0 + 1.2f) / 255);
                out1.a = (u8)(out1.a * arm(a1 + 1.2f) / 255);
            }
            out.push_back(MakeVtx(cosf(a0) * band.inner * 100.0f, sinf(a0) * band.inner * 100.0f, in0));
            out.push_back(MakeVtx(cosf(a0) * band.outer * 100.0f, sinf(a0) * band.outer * 100.0f, out0));
            out.push_back(MakeVtx(cosf(a1) * band.outer * 100.0f, sinf(a1) * band.outer * 100.0f, out1));
            out.push_back(MakeVtx(cosf(a1) * band.inner * 100.0f, sinf(a1) * band.inner * 100.0f, in1));
        }
    }
}

void BuildMeshes() {
    if (!sHoleVtx.empty()) {
        return;
    }
    const Color_RGBA8 black = { 0, 0, 0, 255 };
    const Color_RGBA8 violet = { 150, 40, 255, 255 };
    const Color_RGBA8 violetClear = { 90, 0, 160, 0 };
    BuildDisc(sHoleVtx,
              { { 0.0f, 0.62f, black, black }, { 0.62f, 0.72f, black, violet }, { 0.72f, 1.0f, violet, violetClear } },
              false);
    BuildDisc(sSwirlVtx, { { 0.65f, 1.6f, { 200, 120, 255, 200 }, { 80, 0, 140, 0 } } }, true);
    BuildDisc(sOrbVtx, { { 0.0f, 0.55f, black, black }, { 0.55f, 1.0f, { 120, 30, 220, 230 }, { 60, 0, 120, 0 } } },
              false);
}

void DrawDisc(Gfx*& dl, PlayState* play, std::vector<Vtx>& vtx, Vec3f pos, f32 scale, f32 roll, bool flat, u8 alpha,
              s32 id) {
    if (scale <= 0.0f || alpha == 0) {
        return;
    }
    ::FrameInterpolation_RecordOpenChild(&sState, id);
    Matrix_Translate(pos.x, pos.y, pos.z, MTXMODE_NEW);
    if (flat) {
        Matrix_RotateX(-(f32)M_PI / 2.0f, MTXMODE_APPLY);
    } else {
        Matrix_ReplaceRotation(&play->billboardMtxF);
    }
    Matrix_RotateZ(roll, MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(dl++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gDPSetPrimColor(dl++, 0, 0, 255, 255, 255, alpha);
    for (size_t i = 0; i + 3 < vtx.size(); i += 4) {
        gSPVertex(dl++, (uintptr_t)&vtx[i], 4, 0);
        gSP2Triangles(dl++, 0, 1, 2, 0, 0, 2, 3, 0);
    }
    ::FrameInterpolation_RecordCloseChild();
}

std::string Sanitize(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size() && out.size() < 24; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c >= ' ' && c <= '~') {
            out.push_back((char)c);
        } else if (c == 0xC3 && i + 1 < in.size()) {
            static const char* kLatin = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
            unsigned char n = (unsigned char)in[++i];
            if (n >= 0x80 && n <= 0xBF) {
                out.push_back(kLatin[n - 0x80]);
            }
        }
    }
    return out;
}

f32 TextWidth(const std::string& s, f32 scale) {
    f32 w = 0.0f;
    for (char c : s) {
        w += Ship_GetCharFontWidth((u8)c) * scale;
    }
    return w;
}

void DrawText(Gfx*& dl, const std::string& s, f32 centerX, f32 y, f32 scale, Color_RGBA8 color) {
    f32 x = centerX - TextWidth(s, scale) / 2.0f;
    gDPSetPrimColor(dl++, 0, 0, color.r, color.g, color.b, color.a);
    for (char c : s) {
        uintptr_t tex = (uintptr_t)Ship_GetCharFontTexture((u8)c);
        gDPLoadTextureBlock_4b(dl++, tex, G_IM_FMT_I, FONT_CHAR_TEX_WIDTH, FONT_CHAR_TEX_HEIGHT, 0,
                               G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMIRROR | G_TX_CLAMP, G_TX_NOMASK, G_TX_NOMASK,
                               G_TX_NOLOD, G_TX_NOLOD);
        s32 left = (s32)(x * 4.0f);
        s32 top = (s32)(y * 4.0f);
        s32 right = (s32)((x + FONT_CHAR_TEX_WIDTH * scale) * 4.0f);
        s32 bottom = (s32)((y + FONT_CHAR_TEX_HEIGHT * scale) * 4.0f);
        gSPWideTextureRectangle(dl++, left, top, right, bottom, G_TX_RENDERTILE, 0, 0, (s32)(1024.0f / scale),
                                (s32)(1024.0f / scale));
        x += Ship_GetCharFontWidth((u8)c) * scale;
    }
}

void PlaySfx(u16 sfx) {
    Audio_PlaySfxGeneral(sfx, &gSfxDefaultPos, 4, &gSfxDefaultFreqAndVolScale, &gSfxDefaultFreqAndVolScale,
                         &gSfxDefaultReverb);
}

bool IsBossScene(s16 scene) {
    switch (scene) {
        case SCENE_DEKU_TREE_BOSS:
        case SCENE_DODONGOS_CAVERN_BOSS:
        case SCENE_JABU_JABU_BOSS:
        case SCENE_FOREST_TEMPLE_BOSS:
        case SCENE_FIRE_TEMPLE_BOSS:
        case SCENE_WATER_TEMPLE_BOSS:
        case SCENE_SPIRIT_TEMPLE_BOSS:
        case SCENE_SHADOW_TEMPLE_BOSS:
        case SCENE_GANONDORF_BOSS:
        case SCENE_GANONS_TOWER_COLLAPSE_INTERIOR:
        case SCENE_GANONS_TOWER_COLLAPSE_EXTERIOR:
        case SCENE_GANON_BOSS:
            return true;
        default:
            return false;
    }
}

bool GameIsFree(PlayState* play) {
    Player* player = GET_PLAYER(play);
    return player != nullptr && play->transitionTrigger == TRANS_TRIGGER_OFF &&
           play->transitionMode == TRANS_MODE_OFF && play->pauseCtx.state == 0 && play->pauseCtx.debugState == 0 &&
           play->msgCtx.msgMode == MSGMODE_NONE && play->csCtx.state == CS_STATE_IDLE &&
           !Player_InBlockingCsMode(play, player) && gSaveContext.health > 0;
}

void Warp(PlayState* play, s16 entrance, u8 transition) {
    gSaveContext.respawnFlag = 0;
    gSaveContext.nextCutsceneIndex = 0;
    play->nextEntranceIndex = entrance;
    play->transitionTrigger = TRANS_TRIGGER_START;
    play->transitionType = transition;
    gSaveContext.nextTransitionType = transition;
}

void SetCamera(PlayState* play, Vec3f at, Vec3f eye) {
    if (sCamId != CAM_ID_NONE && Play_GetCamera(play, sCamId) != nullptr) {
        Play_CameraSetAtEye(play, sCamId, &at, &eye);
    }
}

Vec3f Offset(Vec3f base, f32 forward, f32 up) {
    return { base.x + sForward.x * forward, base.y + up, base.z + sForward.z * forward };
}

void StartQuake(PlayState* play, s16 y, s16 duration) {
    if (sQuakeIdx >= 0) {
        Quake_RemoveFromIdx(sQuakeIdx);
    }
    sQuakeIdx = Quake_Add(Play_GetCamera(play, sCamId != CAM_ID_NONE ? sCamId : CAM_ID_MAIN), 3);
    Quake_SetSpeed(sQuakeIdx, 25000);
    Quake_SetQuakeValues(sQuakeIdx, y, 1, 0, 0);
    Quake_SetCountdown(sQuakeIdx, duration);
}

void BeginCinematic(PlayState* play) {
    Player* player = GET_PLAYER(play);
    sOrigin = player->actor.world.pos;
    s16 yaw = player->actor.shape.rot.y;
    sForward = { Math_SinS(yaw), 0.0f, Math_CosS(yaw) };
    sHolePos = Offset(sOrigin, -2600.0f, 1500.0f);
    sOrbPos = Offset(sOrigin, 45.0f, 0.0f);

    Player_SetCsActionWithHaltedActors(play, nullptr, PLAYER_CSACTION_1);
    sCamId = Play_CreateSubCamera(play);
    Play_ChangeCameraStatus(play, CAM_ID_MAIN, CAM_STAT_WAIT);
    Play_ChangeCameraStatus(play, sCamId, CAM_STAT_ACTIVE);
    Letterbox_SetSizeTarget(32);
    Interface_ChangeHudVisibilityMode(HUD_VISIBILITY_NOTHING);
    SEQCMD_STOP_SEQUENCE(SEQ_PLAYER_BGM_MAIN, 20);

    std::lock_guard<std::mutex> lock(sNameMutex);
    std::string name = Sanitize(sSummoner);
    sText = name.empty() ? "" : "invocado por " + name;
    sFrame = 0;
}

void UpdateCinematic(PlayState* play) {
    s32 f = sFrame;
    f32 eyeH = LINK_IS_ADULT ? 50.0f : 34.0f;

    if (f < kCrackStart) {
        f32 t = Progress(f, 0, kCrackStart);
        SetCamera(play, Offset(sOrigin, 0.0f, eyeH), Offset(sOrigin, Lerp(420.0f, 300.0f, t), Lerp(140.0f, 90.0f, t)));
    } else if (f < kSlowStart) {
        f32 t = Progress(f, kCrackStart, kSlowStart);
        SetCamera(play, Offset(sOrigin, 45.0f, 0.0f), Offset(sOrigin, Lerp(170.0f, 140.0f, t), Lerp(45.0f, 30.0f, t)));
    } else if (f < kAscentStart) {
        f32 t = Progress(f, kSlowStart, kAscentStart);
        sOrbPos = Offset(sOrigin, 45.0f, Lerp(4.0f, eyeH + 30.0f, (f32)(f - kSlowStart) / (kAscentStart - kSlowStart)));
        SetCamera(play, Offset(sOrigin, 30.0f, eyeH), Offset(sOrigin, Lerp(120.0f, 110.0f, t), eyeH + 4.0f));
    } else if (f < kHoleOpen) {
        f32 t = (f32)(f - kAscentStart) / (kHoleOpen - kAscentStart);
        Vec3f start = Offset(sOrigin, 45.0f, eyeH + 30.0f);
        sOrbPos = { Lerp(start.x, sHolePos.x, t * t), Lerp(start.y, sHolePos.y, t * t),
                    Lerp(start.z, sHolePos.z, t * t) };
        SetCamera(play, sOrbPos, Offset(sOrigin, 220.0f, 40.0f));
    } else {
        f32 t = Progress(f, kHoleOpen, kSwallowStart);
        Vec3f lookUp = { Lerp(sOrigin.x, sHolePos.x, 0.35f + 0.15f * t), Lerp(sOrigin.y + eyeH, sHolePos.y, 0.4f),
                         Lerp(sOrigin.z, sHolePos.z, 0.35f + 0.15f * t) };
        SetCamera(play, lookUp, Offset(sOrigin, Lerp(220.0f, 280.0f, t), Lerp(40.0f, 20.0f, t)));
    }

    if (f == 30) {
        StartQuake(play, 1, kCrackStart + 20);
    }
    if (f == kOrbEmerge) {
        PlaySfx(NA_SE_EV_GROUND_GATE_OPEN);
    }
    if (f == kNameShow) {
        PlaySfx(NA_SE_EV_FANTOM_WARP_L);
    }
    if (f == kAscentStart) {
        PlaySfx(NA_SE_EV_WARP_HOLE);
    }
    if (f == kHoleOpen) {
        PlaySfx(NA_SE_IT_BOMB_EXPLOSION);
        PlaySfx(NA_SE_EN_GANON_LAUGH);
        StartQuake(play, 4, kBlackout - kHoleOpen);
    }
    if (f == kSwallowStart) {
        StartQuake(play, 9, kBlackout - kSwallowStart);
    }
    if (f >= kCrackStart && f < kBlackout) {
        PlaySfx(NA_SE_EV_EARTHQUAKE);
    }

    f32 dark = Progress(f, kHoleOpen, kSwallowStart);
    for (s32 i = 0; i < 3; i++) {
        play->envCtx.adjAmbientColor[i] = (s16)(-140.0f * dark);
        play->envCtx.adjLight1Color[i] = (s16)(-160.0f * dark);
        play->envCtx.adjFogColor[i] = (s16)(i == 2 ? -60.0f * dark : -150.0f * dark);
    }
    f32 black = Progress(f, kSwallowStart + 40, kBlackout);
    play->envCtx.fillScreen = dark > 0.0f;
    play->envCtx.screenFillColor[0] = (u8)Lerp(40.0f, 0.0f, black);
    play->envCtx.screenFillColor[1] = 0;
    play->envCtx.screenFillColor[2] = (u8)Lerp(70.0f, 0.0f, black);
    play->envCtx.screenFillColor[3] = (u8)Lerp(90.0f * dark, 255.0f, black);

    if (++sFrame >= kEnd) {
        if (sQuakeIdx >= 0) {
            Quake_RemoveFromIdx(sQuakeIdx);
            sQuakeIdx = -1;
        }
        sState = DoomState::ToHouse;
        sArrived = false;
        Warp(play, ENTR_LINKS_HOUSE_CHILD_SPAWN, TRANS_TYPE_FADE_BLACK);
    }
}

} // namespace

// Outside the anonymous namespace: OPEN_DISPS declares the interpolation calls at block scope.
static void DrawCinematic() {
    PlayState* play = gPlayState;
    if (play == nullptr || sState != DoomState::Cinematic) {
        return;
    }
    BuildMeshes();
    s32 f = sFrame;
    f32 time = (f32)f;

    OPEN_DISPS(play->state.gfxCtx);
    Gfx* dl = POLY_XLU_DISP;
    gDPPipeSync(dl++);
    gDPSetCycleType(dl++, G_CYC_1CYCLE);
    gDPSetRenderMode(dl++, G_RM_ZB_XLU_SURF, G_RM_ZB_XLU_SURF2);
    gDPSetCombineLERP(dl++, 0, 0, 0, SHADE, SHADE, 0, PRIMITIVE, 0, 0, 0, 0, SHADE, SHADE, 0, PRIMITIVE, 0);
    gSPLoadGeometryMode(dl++, G_ZBUFFER | G_SHADE | G_SHADING_SMOOTH);

    if (f >= kCrackStart && f < kAscentStart + 20) {
        f32 grow = Progress(f, kCrackStart, kOrbEmerge);
        f32 fade = 1.0f - Progress(f, kAscentStart, kAscentStart + 20);
        DrawDisc(dl, play, sOrbVtx, Offset(sOrigin, 45.0f, 1.5f), 0.35f * grow * (1.0f + 0.08f * sinf(time * 0.7f)),
                 time * 0.05f, true, (u8)(255 * fade), 0);
    }
    if (f >= kOrbEmerge && f < kHoleOpen) {
        f32 grown = f >= kAscentStart ? 0.12f + 0.3f * Progress(f, kAscentStart, kHoleOpen) : 0.12f;
        DrawDisc(dl, play, sOrbVtx, sOrbPos, Progress(f, kOrbEmerge, kSlowStart) * grown, 0.0f, false, 255, 1);
    }
    if (f >= kHoleOpen) {
        f32 open = Progress(f, kHoleOpen, kHoleOpen + 40);
        f32 swallow = Progress(f, kSwallowStart, kBlackout);
        f32 scale = 6.0f * open + 40.0f * swallow * swallow;
        DrawDisc(dl, play, sSwirlVtx, sHolePos, scale, time * 0.06f, false, 255, 2);
        DrawDisc(dl, play, sSwirlVtx, sHolePos, scale * 0.85f, -time * 0.09f, false, 200, 3);
        DrawDisc(dl, play, sHoleVtx, sHolePos, scale, 0.0f, false, 255, 4);
    }
    POLY_XLU_DISP = dl;

    if (!sText.empty() || f >= kNameShow) {
        f32 show = Progress(f, kNameShow, kNameShow + 15) * (1.0f - Progress(f, kAscentStart + 10, kAscentStart + 30));
        if (show > 0.0f) {
            Gfx* o = OVERLAY_DISP;
            gDPPipeSync(o++);
            gDPSetOtherMode(o++,
                            G_AD_DISABLE | G_CD_DISABLE | G_CK_NONE | G_TC_FILT | G_TF_BILERP | G_TT_NONE | G_TL_TILE |
                                G_TD_CLAMP | G_TP_NONE | G_CYC_1CYCLE | G_PM_NPRIMITIVE,
                            G_AC_NONE | G_ZS_PRIM | G_RM_XLU_SURF | G_RM_XLU_SURF2);
            gDPSetCombineLERP(o++, 0, 0, 0, PRIMITIVE, TEXEL0, 0, PRIMITIVE, 0, 0, 0, 0, PRIMITIVE, TEXEL0, 0,
                              PRIMITIVE, 0);
            u8 a = (u8)(255.0f * show);
            DrawText(o, "DOOM", SCREEN_WIDTH / 2.0f + 2.0f, 152.0f, 3.0f, { 0, 0, 0, a });
            DrawText(o, "DOOM", SCREEN_WIDTH / 2.0f, 150.0f, 3.0f, { 190, 90, 255, a });
            if (!sText.empty()) {
                DrawText(o, sText, SCREEN_WIDTH / 2.0f + 1.0f, 201.0f, 1.0f, { 0, 0, 0, a });
                DrawText(o, sText, SCREEN_WIDTH / 2.0f, 200.0f, 1.0f, { 255, 255, 255, a });
            }
            OVERLAY_DISP = o;
        }
    }
    CLOSE_DISPS(play->state.gfxCtx);
}

namespace {

void RestoreHud() {
    Letterbox_SetSizeTarget(0);
    Interface_ChangeHudVisibilityMode(HUD_VISIBILITY_ALL);
}

void Abort(PlayState* play) {
    if (play != nullptr && sCamId != CAM_ID_NONE) {
        Play_ClearCamera(play, sCamId);
        Play_ChangeCameraStatus(play, CAM_ID_MAIN, CAM_STAT_ACTIVE);
        Player_SetCsActionWithHaltedActors(play, nullptr, PLAYER_CSACTION_7);
        play->envCtx.fillScreen = false;
    }
    if (play != nullptr) {
        RestoreHud();
    }
    if (sQuakeIdx >= 0) {
        Quake_RemoveFromIdx(sQuakeIdx);
    }
    sQuakeIdx = -1;
    sCamId = CAM_ID_NONE;
    sState = DoomState::Idle;
}

void OnFrame() {
    PlayState* play = gPlayState;
    DoomState state = sState;
    if (state == DoomState::Idle) {
        return;
    }
    if (play == nullptr) {
        Abort(nullptr);
        return;
    }
    switch (state) {
        case DoomState::Pending:
            if (GameIsFree(play) && !IsBossScene(play->sceneNum)) {
                PlaySfx(NA_SE_SY_WHITE_OUT_T);
                sState = DoomState::ToField;
                sArrived = false;
                Warp(play, ENTR_HYRULE_FIELD_PAST_BRIDGE_SPAWN, TRANS_TYPE_FADE_WHITE);
            }
            break;
        case DoomState::ToField:
            if (sArrived && play->sceneNum == SCENE_HYRULE_FIELD && play->transitionTrigger == TRANS_TRIGGER_OFF &&
                play->csCtx.state == CS_STATE_IDLE && GET_PLAYER(play) != nullptr) {
                sState = DoomState::Cinematic;
                BeginCinematic(play);
            }
            break;
        case DoomState::Cinematic:
            if (play->sceneNum != SCENE_HYRULE_FIELD) {
                sCamId = CAM_ID_NONE;
                Abort(play);
                break;
            }
            UpdateCinematic(play);
            break;
        case DoomState::ToHouse:
            if (sArrived && play->sceneNum == SCENE_LINKS_HOUSE && play->transitionTrigger == TRANS_TRIGGER_OFF) {
                sCamId = CAM_ID_NONE;
                sFrame = 0;
                RestoreHud();
                sState = DoomState::WakeUp;
            }
            break;
        case DoomState::WakeUp:
            if (play->sceneNum != SCENE_LINKS_HOUSE) {
                sState = DoomState::Idle;
                break;
            }
            if (sFrame == 20) {
                PlaySfx(NA_SE_VO_NA_HELLO_0);
            } else if (sFrame == 45) {
                PlaySfx(NA_SE_VO_NA_HELLO_1);
                sState = DoomState::Idle;
            }
            sFrame++;
            break;
        default:
            break;
    }
}

// A scene load starts a new play state: the cinematic's camera and quake are gone with the old one.
void DoomOnSceneInit(int16_t sceneNum) {
    switch (sState.load()) {
        case DoomState::ToField:
        case DoomState::ToHouse:
            sArrived = true;
            break;
        case DoomState::Cinematic:
            sCamId = CAM_ID_NONE;
            sQuakeIdx = -1;
            Abort(gPlayState);
            break;
        default:
            break;
    }
}

void RegisterDoom() {
    COND_HOOK(OnGameFrameUpdate, true, OnFrame);
    COND_HOOK(OnSceneInit, true, DoomOnSceneInit);
    COND_HOOK(OnPlayDrawEnd, true, DrawCinematic);
}

static RegisterShipInitFunc initFunc(RegisterDoom);

} // namespace

extern "C" void Doom_Start(const char* summoner) {
    DoomState expected = DoomState::Idle;
    if (!sState.compare_exchange_strong(expected, DoomState::Pending)) {
        return;
    }
    std::lock_guard<std::mutex> lock(sNameMutex);
    sSummoner = summoner != nullptr ? summoner : "";
}

extern "C" int Doom_IsActive(void) {
    return sState != DoomState::Idle;
}
